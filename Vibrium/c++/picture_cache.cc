#include "picture_cache.h"

#include <algorithm>
using std::min;
using std::max;
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <winhttp.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "icon_util.h"

namespace vibrium {
namespace {

constexpr ULONGLONG kDayTicks = 24ull * 60 * 60 * 10000000ull;  // 100 ns units
constexpr int kFaviconSize = 64;
constexpr size_t kMaxIconBytes = 1u << 20;

using BitmapPtr = std::unique_ptr<Gdiplus::Bitmap>;

bool EncoderClsid(const wchar_t* mime, CLSID* out) {
  UINT count = 0, bytes = 0;
  if (Gdiplus::GetImageEncodersSize(&count, &bytes) != Gdiplus::Ok || !bytes) {
    return false;
  }
  std::vector<BYTE> buffer(bytes);
  auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
  if (Gdiplus::GetImageEncoders(count, bytes, codecs) != Gdiplus::Ok) {
    return false;
  }
  for (UINT i = 0; i < count; ++i) {
    if (wcscmp(codecs[i].MimeType, mime) == 0) {
      *out = codecs[i].Clsid;
      return true;
    }
  }
  return false;
}

bool SavePng(Gdiplus::Bitmap& bitmap, const std::filesystem::path& target) {
  CLSID png{};
  if (!EncoderClsid(L"image/png", &png)) return false;
  std::error_code ec;
  std::filesystem::create_directories(target.parent_path(), ec);
  std::filesystem::path temp = target;
  temp += L".tmp";
  if (bitmap.Save(temp.c_str(), &png, nullptr) != Gdiplus::Ok) {
    std::filesystem::remove(temp, ec);
    return false;
  }
  if (!MoveFileExW(temp.c_str(), target.c_str(),
                   MOVEFILE_REPLACE_EXISTING)) {
    std::filesystem::remove(temp, ec);
    return false;
  }
  return true;
}

// A decoded, premultiplied copy that does not keep the file locked.
BitmapPtr DecodeFile(const std::filesystem::path& file) {
  EnsureGdiplus();
  Gdiplus::Bitmap source(file.c_str());
  if (source.GetLastStatus() != Gdiplus::Ok) return nullptr;
  BitmapPtr copy(source.Clone(0, 0, source.GetWidth(), source.GetHeight(),
                              PixelFormat32bppPARGB));
  if (!copy || copy->GetLastStatus() != Gdiplus::Ok) return nullptr;
  return copy;
}

// Draws `source` centre-cropped into a new size x size PNG-ready bitmap.
BitmapPtr SquareOf(Gdiplus::Image& source, int size) {
  const int w = static_cast<int>(source.GetWidth());
  const int h = static_cast<int>(source.GetHeight());
  if (w <= 0 || h <= 0) return nullptr;
  const int side = std::min(w, h);
  auto out = std::make_unique<Gdiplus::Bitmap>(size, size,
                                               PixelFormat32bppARGB);
  Gdiplus::Graphics g(out.get());
  g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  g.Clear(Gdiplus::Color(0, 0, 0, 0));
  g.DrawImage(&source, Gdiplus::Rect(0, 0, size, size), (w - side) / 2,
              (h - side) / 2, side, side, Gdiplus::UnitPixel);
  return out;
}

std::wstring IconFile(const wchar_t* name) {
  wchar_t exe[MAX_PATH * 4]{};
  const DWORD n =
      GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
  if (!n || n >= std::size(exe)) return L"";
  std::wstring path(exe);
  const size_t slash = path.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return L"";
  return path.substr(0, slash) + L"\\icons\\" + name;
}

// In-memory pictures (UI thread only).
std::map<std::wstring, BitmapPtr>& Pictures() {
  static auto* pictures = new std::map<std::wstring, BitmapPtr>();  // see icon_util.cc
  return *pictures;
}

bool ValidHost(const std::wstring& host) {
  if (host.empty() || host.size() > 253 || host.front() == L'.') return false;
  for (wchar_t ch : host) {
    const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') ||
                    ch == L'.' || ch == L'-';
    if (!ok) return false;
  }
  return host.find(L"..") == std::wstring::npos;
}

// "https://www.Example.com:8080/x" -> "example.com" ("" if not http(s)).
std::wstring HostOfUrl(std::wstring url) {
  const size_t scheme = url.find(L"://");
  if (scheme == std::wstring::npos) return L"";
  std::wstring kind = url.substr(0, scheme);
  for (wchar_t& ch : kind) ch = static_cast<wchar_t>(towlower(ch));
  if (kind != L"http" && kind != L"https") return L"";
  size_t start = scheme + 3;
  size_t end = url.find_first_of(L"/?#", start);
  std::wstring host = url.substr(
      start, end == std::wstring::npos ? std::wstring::npos : end - start);
  const size_t at = host.rfind(L'@');
  if (at != std::wstring::npos) host.erase(0, at + 1);
  const size_t colon = host.find(L':');
  if (colon != std::wstring::npos) host.resize(colon);
  for (wchar_t& ch : host) ch = static_cast<wchar_t>(towlower(ch));
  if (host.rfind(L"www.", 0) == 0) host.erase(0, 4);
  return ValidHost(host) ? host : L"";
}

// 0 = missing, otherwise the age of the file in 100 ns units.
bool FileAge(const std::filesystem::path& file, ULONGLONG* age) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) {
    return false;
  }
  FILETIME now{};
  GetSystemTimeAsFileTime(&now);
  ULARGE_INTEGER a{}, b{};
  a.LowPart = now.dwLowDateTime;
  a.HighPart = now.dwHighDateTime;
  b.LowPart = data.ftLastWriteTime.dwLowDateTime;
  b.HighPart = data.ftLastWriteTime.dwHighDateTime;
  *age = a.QuadPart > b.QuadPart ? a.QuadPart - b.QuadPart : 0;
  return true;
}

bool HttpsGet(const std::wstring& host, const std::wstring& path,
              std::string* body) {
  HINTERNET session = WinHttpOpen(L"Vibrium", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) return false;
  WinHttpSetTimeouts(session, 5000, 5000, 8000, 8000);
  bool ok = false;
  HINTERNET connect =
      WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET request =
      connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr,
                                   WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   WINHTTP_FLAG_SECURE)
              : nullptr;
  if (request &&
      WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                         WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
      WinHttpReceiveResponse(request, nullptr)) {
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (status == 200) {
      ok = true;
      for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available) || !available) {
          break;
        }
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &read) ||
            !read) {
          break;
        }
        body->append(chunk.data(), read);
        if (body->size() > kMaxIconBytes) {
          ok = false;
          break;
        }
      }
      ok = ok && !body->empty();
    }
  }
  if (request) WinHttpCloseHandle(request);
  if (connect) WinHttpCloseHandle(connect);
  WinHttpCloseHandle(session);
  return ok;
}

}  // namespace

// ---- Pictures ---------------------------------------------------------------

bool DrawPicture(HDC hdc, const std::wstring& key,
                 const std::filesystem::path& file, int cx, int cy, int size,
                 bool circle) {
  auto& pictures = Pictures();
  auto it = pictures.find(key);
  if (it == pictures.end()) {
    it = pictures.emplace(key, DecodeFile(file)).first;  // misses are cached
  }
  if (!it->second) return false;
  Gdiplus::Graphics g(hdc);
  g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const int left = cx - size / 2;
  const int top = cy - size / 2;
  if (circle) {
    Gdiplus::GraphicsPath path;
    path.AddEllipse(left, top, size, size);
    g.SetClip(&path);
  }
  g.DrawImage(it->second.get(), Gdiplus::Rect(left, top, size, size));
  return true;
}

void ForgetPicture(const std::wstring& key) { Pictures().erase(key); }

bool StorePictureBytes(const std::wstring& key, const void* data, size_t size,
                       int maxWidth) {
  Pictures().erase(key);
  if (!data || !size) return false;
  EnsureGdiplus();
  IStream* stream = SHCreateMemStream(static_cast<const BYTE*>(data),
                                      static_cast<UINT>(size));
  if (!stream) return false;
  BitmapPtr copy;
  {
    Gdiplus::Bitmap source(stream);
    if (source.GetLastStatus() == Gdiplus::Ok) {
      copy.reset(source.Clone(0, 0, source.GetWidth(), source.GetHeight(),
                              PixelFormat32bppPARGB));
    }
  }
  stream->Release();
  if (!copy || copy->GetLastStatus() != Gdiplus::Ok) return false;
  if (maxWidth > 0 && static_cast<int>(copy->GetWidth()) > maxWidth) {
    const int w = maxWidth;
    const int h = std::max(1, static_cast<int>(copy->GetHeight()) * maxWidth /
                                  static_cast<int>(copy->GetWidth()));
    auto reduced = std::make_unique<Gdiplus::Bitmap>(w, h, PixelFormat32bppPARGB);
    {
      Gdiplus::Graphics g(reduced.get());
      g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
      g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
      g.DrawImage(copy.get(), Gdiplus::Rect(0, 0, w, h));
    }
    copy = std::move(reduced);
  }
  Pictures()[key] = std::move(copy);
  return true;
}

bool DrawPictureFit(HDC hdc, const std::wstring& key,
                    const std::filesystem::path& file, const RECT& dest) {
  auto& pictures = Pictures();
  auto it = pictures.find(key);
  if (it == pictures.end()) {
    it = pictures.emplace(key, file.empty() ? nullptr : DecodeFile(file)).first;
  }
  if (!it->second) return false;
  const int sw = static_cast<int>(it->second->GetWidth());
  const int sh = static_cast<int>(it->second->GetHeight());
  const int dw = static_cast<int>(dest.right - dest.left);
  const int dh = static_cast<int>(dest.bottom - dest.top);
  if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return false;
  int w = dw, h = sh * dw / sw;
  if (h > dh) {
    h = dh;
    w = sw * dh / sh;
  }
  Gdiplus::Graphics g(hdc);
  g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  g.DrawImage(it->second.get(),
              Gdiplus::Rect(dest.left + (dw - w) / 2, dest.top + (dh - h) / 2, w, h));
  return true;
}

bool DrawIconPicture(HDC hdc, const wchar_t* name, const RECT& dest) {
  const std::wstring path = IconFile(name);
  if (path.empty()) return false;
  return DrawPictureFit(hdc, std::wstring(L"icon:") + name, path, dest);
}

std::wstring FaviconHost(const std::wstring& url) { return HostOfUrl(url); }

bool DrawPictureRect(HDC hdc, const std::wstring& key, const RECT& dest) {
  auto it = Pictures().find(key);
  if (it == Pictures().end() || !it->second) return false;
  const int sw = static_cast<int>(it->second->GetWidth());
  const int sh = static_cast<int>(it->second->GetHeight());
  const int dw = dest.right - dest.left;
  const int dh = dest.bottom - dest.top;
  if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return false;
  // Largest centred source area with the destination's proportions.
  int cw = sw, ch = sw * dh / dw;
  if (ch > sh) {
    ch = sh;
    cw = sh * dw / dh;
  }
  Gdiplus::Graphics g(hdc);
  g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  g.DrawImage(it->second.get(), Gdiplus::Rect(dest.left, dest.top, dw, dh),
              (sw - cw) / 2, (sh - ch) / 2, cw, ch, Gdiplus::UnitPixel);
  return true;
}

HBITMAP LoadIconBitmap(const wchar_t* name, int size) {
  EnsureGdiplus();
  const std::wstring path = IconFile(name);
  if (path.empty()) return nullptr;
  Gdiplus::Bitmap source(path.c_str());
  if (source.GetLastStatus() != Gdiplus::Ok) return nullptr;

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(info.bmiHeader);
  info.bmiHeader.biWidth = size;
  info.bmiHeader.biHeight = -size;  // top-down, as the tab strip requires
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP dib = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits,
                                 nullptr, 0);
  if (!dib || !bits) return nullptr;
  {
    Gdiplus::Bitmap target(size, size, size * 4, PixelFormat32bppPARGB,
                           static_cast<BYTE*>(bits));
    Gdiplus::Graphics g(&target);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    g.DrawImage(&source, Gdiplus::Rect(0, 0, size, size));
  }
  return dib;
}

bool SaveSquareAvatar(const std::filesystem::path& source,
                      const std::filesystem::path& target, int size) {
  EnsureGdiplus();
  Gdiplus::Bitmap image(source.c_str());
  if (image.GetLastStatus() != Gdiplus::Ok) return false;
  BitmapPtr square = SquareOf(image, size);
  return square && SavePng(*square, target);
}

// ---- Favicons ---------------------------------------------------------------

struct FaviconCache::State {
  std::filesystem::path dir;
  std::mutex mutex;
  std::condition_variable wake;
  std::vector<std::wstring> queue;
  std::set<std::wstring> queued;
  std::set<std::wstring> failed;   // not retried until the next launch
  std::set<std::wstring> arrived;  // finished in the background
  std::atomic<bool> updated{false};
  bool workerStarted = false;
};

FaviconCache& FaviconCache::Get() {
  static FaviconCache* instance = new FaviconCache();
  return *instance;
}

FaviconCache::State& FaviconCache::state() {
  static State* value = new State();
  return *value;
}

void FaviconCache::Init(const std::filesystem::path& profileRoot) {
  State& s = state();
  s.dir = profileRoot / L"cache" / L"favicons";
  std::error_code ec;
  std::filesystem::create_directories(s.dir, ec);
}

void FaviconCache::Store(const std::wstring& pageUrl, HBITMAP bitmap) {
  State& s = state();
  const std::wstring host = HostOfUrl(pageUrl);
  if (s.dir.empty() || host.empty() || !bitmap) return;
  const std::filesystem::path file = s.dir / (host + L".png");
  // The browser's icon is better than a /favicon.ico download (or a stale
  // file), so it replaces the file on the first visit of each session.
  static auto* stored = new std::set<std::wstring>();  // UI thread only
  ULONGLONG age = 0;
  if (stored->count(host) && FileAge(file, &age) && age < kDayTicks) return;

  std::vector<BYTE> pixels;
  int width = 0, height = 0;
  if (!ReadBitmapPixels(bitmap, &pixels, &width, &height)) return;
  EnsureGdiplus();
  Gdiplus::Bitmap view(width, height, width * 4, PixelFormat32bppPARGB,
                       pixels.data());
  BitmapPtr square = SquareOf(view, kFaviconSize);
  if (square && SavePng(*square, file)) {
    stored->insert(host);
    ForgetPicture(L"fav:" + host);
  }
}

bool FaviconCache::Draw(HDC hdc, const std::wstring& host, int cx, int cy,
                        int size) {
  State& s = state();
  if (s.dir.empty() || !ValidHost(host)) return false;
  const std::filesystem::path file = s.dir / (host + L".png");
  const std::wstring key = L"fav:" + host;
  // Light disc behind it: many icons are dark and vanish on a dark tile.
  auto& pictures = Pictures();
  if (pictures.find(key) == pictures.end() &&
      !std::filesystem::exists(file)) {
    return false;
  }
  {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, 238, 238, 242));
    g.FillEllipse(&brush, cx - size / 2, cy - size / 2, size, size);
  }
  const int inner = size * 62 / 100;
  return DrawPicture(hdc, key, file, cx, cy, inner, false);
}

bool FaviconCache::DrawPlain(HDC hdc, const std::wstring& host, int cx, int cy,
                             int size) {
  State& s = state();
  if (s.dir.empty() || !ValidHost(host)) return false;
  const std::filesystem::path file = s.dir / (host + L".png");
  const std::wstring key = L"fav:" + host;
  if (Pictures().find(key) == Pictures().end() && !std::filesystem::exists(file)) {
    return false;
  }
  return DrawPicture(hdc, key, file, cx, cy, size, false);
}

void FaviconCache::Request(const std::vector<std::wstring>& hosts) {
  State& s = state();
  if (s.dir.empty()) return;
  bool added = false;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    for (const std::wstring& host : hosts) {
      if (!ValidHost(host) || s.queued.count(host) || s.failed.count(host)) {
        continue;
      }
      ULONGLONG age = 0;
      if (FileAge(s.dir / (host + L".png"), &age) && age < kDayTicks) continue;
      s.queued.insert(host);
      s.queue.push_back(host);
      added = true;
    }
    if (added && !s.workerStarted) {
      s.workerStarted = true;
      std::thread([&s]() {
        for (;;) {
          std::wstring host;
          {
            std::unique_lock<std::mutex> lock(s.mutex);
            s.wake.wait(lock, [&s]() { return !s.queue.empty(); });
            host = s.queue.front();
            s.queue.erase(s.queue.begin());
          }
          std::string body;
          bool saved = false;
          if (HttpsGet(host, L"/favicon.ico", &body)) {
            EnsureGdiplus();
            IStream* stream = SHCreateMemStream(
                reinterpret_cast<const BYTE*>(body.data()),
                static_cast<UINT>(body.size()));
            if (stream) {
              {
                Gdiplus::Bitmap image(stream);
                if (image.GetLastStatus() == Gdiplus::Ok) {
                  BitmapPtr square = SquareOf(image, kFaviconSize);
                  saved = square && SavePng(*square, s.dir / (host + L".png"));
                }
              }
              stream->Release();
            }
          }
          std::lock_guard<std::mutex> lock(s.mutex);
          s.queued.erase(host);
          if (saved) {
            s.arrived.insert(host);
            s.updated = true;
          } else {
            s.failed.insert(host);
          }
        }
      }).detach();
    }
  }
  if (added) s.wake.notify_one();
}

bool FaviconCache::TakeUpdated() {
  State& s = state();
  if (!s.updated.exchange(false)) return false;
  std::set<std::wstring> hosts;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    hosts.swap(s.arrived);
  }
  for (const std::wstring& host : hosts) ForgetPicture(L"fav:" + host);
  return true;
}

}  // namespace vibrium