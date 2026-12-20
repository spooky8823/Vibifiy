#include "newtab_preview.h"

#include <algorithm>
using std::min;
using std::max;
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>

#include <functional>
#include <wincodec.h>
#include <shlwapi.h>

#include "icon_util.h"
#include "picture_cache.h"
#include "theme.h"

namespace vibrium {
namespace {

constexpr size_t kMaxBytes = 32u * 1024u * 1024u;

// ---- A small JSON reader (newtab.json is an object of string values) ---------

struct Json {
  enum Type { kNull, kString, kOther, kObject, kArray } type = kNull;
  std::string text;                              // kString / kOther (raw token)
  std::vector<std::pair<std::string, Json>> members;  // kObject
  std::vector<Json> items;                       // kArray
  const Json* Find(const std::string& key) const {
    for (const auto& m : members) {
      if (m.first == key) return &m.second;
    }
    return nullptr;
  }
};

class JsonReader {
 public:
  explicit JsonReader(const std::string& s) : s_(s) {}
  bool Parse(Json* out) {
    Skip();
    return Value(out, 0) && (Skip(), true);
  }

 private:
  void Skip() {
    while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' ||
                              s_[p_] == '\n' || s_[p_] == '\r')) {
      ++p_;
    }
  }
  static void AppendUtf8(std::string* out, unsigned cp) {
    if (cp < 0x80) {
      out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  bool Hex4(unsigned* v) {
    if (p_ + 4 > s_.size()) return false;
    unsigned r = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = s_[p_++];
      r <<= 4;
      if (c >= '0' && c <= '9') r |= static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f') r |= static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') r |= static_cast<unsigned>(c - 'A' + 10);
      else return false;
    }
    *v = r;
    return true;
  }
  bool String(std::string* out) {
    if (p_ >= s_.size() || s_[p_] != '"') return false;
    ++p_;
    while (p_ < s_.size()) {
      const char c = s_[p_++];
      if (c == '"') return true;
      if (c != '\\') {
        out->push_back(c);
        continue;
      }
      if (p_ >= s_.size()) return false;
      const char e = s_[p_++];
      switch (e) {
        case 'n': out->push_back('\n'); break;
        case 't': out->push_back('\t'); break;
        case 'r': out->push_back('\r'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'u': {
          unsigned cp = 0;
          if (!Hex4(&cp)) return false;
          if (cp >= 0xD800 && cp < 0xDC00 && p_ + 1 < s_.size() &&
              s_[p_] == '\\' && s_[p_ + 1] == 'u') {
            p_ += 2;
            unsigned low = 0;
            if (!Hex4(&low)) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          }
          AppendUtf8(out, cp);
          break;
        }
        default: out->push_back(e); break;  // \" \\ \/
      }
    }
    return false;
  }
  bool Value(Json* out, int depth) {
    if (depth > 16 || p_ >= s_.size()) return false;
    const char c = s_[p_];
    if (c == '"') {
      out->type = Json::kString;
      return String(&out->text);
    }
    if (c == '{') {
      ++p_;
      out->type = Json::kObject;
      Skip();
      if (p_ < s_.size() && s_[p_] == '}') { ++p_; return true; }
      for (;;) {
        Skip();
        std::string key;
        if (!String(&key)) return false;
        Skip();
        if (p_ >= s_.size() || s_[p_++] != ':') return false;
        Skip();
        Json child;
        if (!Value(&child, depth + 1)) return false;
        out->members.emplace_back(std::move(key), std::move(child));
        Skip();
        if (p_ >= s_.size()) return false;
        const char d = s_[p_++];
        if (d == '}') return true;
        if (d != ',') return false;
      }
    }
    if (c == '[') {
      ++p_;
      out->type = Json::kArray;
      Skip();
      if (p_ < s_.size() && s_[p_] == ']') { ++p_; return true; }
      for (;;) {
        Skip();
        Json child;
        if (!Value(&child, depth + 1)) return false;
        out->items.push_back(std::move(child));
        Skip();
        if (p_ >= s_.size()) return false;
        const char d = s_[p_++];
        if (d == ']') return true;
        if (d != ',') return false;
      }
    }
    out->type = Json::kOther;  // number, true, false, null
    while (p_ < s_.size() && s_[p_] != ',' && s_[p_] != '}' && s_[p_] != ']' &&
           s_[p_] != ' ' && s_[p_] != '\n' && s_[p_] != '\r' && s_[p_] != '\t') {
      out->text.push_back(s_[p_++]);
    }
    return !out->text.empty();
  }

  const std::string& s_;
  size_t p_ = 0;
};

bool ReadFile(const std::filesystem::path& file, std::string* out) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec || size == 0 || size > kMaxBytes) return false;
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !out->empty();
}

std::wstring Widen(const std::string& utf8) {
  if (utf8.empty()) return L"";
  const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                    static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(std::max(n, 0)), L'\0');
  if (n > 0) {
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                        out.data(), n);
  }
  return out;
}

std::string Base64Decode(const std::string& in) {
  static int table[256];
  static bool ready = false;
  if (!ready) {
    std::fill(std::begin(table), std::end(table), -1);
    const char* chars =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i) table[static_cast<unsigned char>(chars[i])] = i;
    ready = true;
  }
  std::string out;
  out.reserve(in.size() * 3 / 4);
  unsigned buffer = 0;
  int bits = 0;
  for (unsigned char c : in) {
    const int v = table[c];
    if (v < 0) continue;  // '=', whitespace
    buffer = (buffer << 6) | static_cast<unsigned>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  return out;
}

const Json* Child(const Json& object, const char* key) { return object.Find(key); }

std::string StringOf(const Json* value) {
  return value && value->type == Json::kString ? value->text : std::string();
}

// "id" can be a number or a string in the saved backgrounds.
std::string IdOf(const Json* value) { return value ? value->text : std::string(); }


std::string Base64Encode(const unsigned char* data, size_t size) {
  static const char* chars =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  for (size_t i = 0; i < size; i += 3) {
    unsigned v = static_cast<unsigned>(data[i]) << 16;
    if (i + 1 < size) v |= static_cast<unsigned>(data[i + 1]) << 8;
    if (i + 2 < size) v |= data[i + 2];
    out.push_back(chars[(v >> 18) & 63]);
    out.push_back(chars[(v >> 12) & 63]);
    out.push_back(i + 1 < size ? chars[(v >> 6) & 63] : '=');
    out.push_back(i + 2 < size ? chars[v & 63] : '=');
  }
  return out;
}

void Quote(const std::string& in, std::string* out) {
  out->push_back('"');
  for (unsigned char c : in) {
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          *out += buf;
        } else {
          out->push_back(static_cast<char>(c));
        }
    }
  }
  out->push_back('"');
}

void Dump(const Json& v, std::string* out) {
  switch (v.type) {
    case Json::kString: Quote(v.text, out); break;
    case Json::kObject: {
      out->push_back('{');
      bool first = true;
      for (const auto& m : v.members) {
        if (!first) out->push_back(',');
        first = false;
        Quote(m.first, out);
        out->push_back(':');
        Dump(m.second, out);
      }
      out->push_back('}');
      break;
    }
    case Json::kArray: {
      out->push_back('[');
      for (size_t i = 0; i < v.items.size(); ++i) {
        if (i) out->push_back(',');
        Dump(v.items[i], out);
      }
      out->push_back(']');
      break;
    }
    case Json::kOther: *out += v.text; break;
    default: *out += "null"; break;
  }
}

Json* Member(Json& object, const std::string& key) {
  for (auto& m : object.members) {
    if (m.first == key) return &m.second;
  }
  return nullptr;
}

void SetString(Json& object, const std::string& key, const std::string& value) {
  Json* existing = Member(object, key);
  if (!existing) {
    object.members.emplace_back(key, Json{});
    existing = &object.members.back().second;
  }
  existing->type = Json::kString;
  existing->text = value;
  existing->members.clear();
  existing->items.clear();
}

void Erase(Json& object, const std::string& key) {
  object.members.erase(
      std::remove_if(object.members.begin(), object.members.end(),
                     [&](const auto& m) { return m.first == key; }),
      object.members.end());
}

Json StringJson(const std::string& text) {
  Json j;
  j.type = Json::kString;
  j.text = text;
  return j;
}

// Rewrites newtab.json. The page creates that file itself the first time it
// is used; before that there is nothing to edit.
bool EditState(const std::filesystem::path& root,
               const std::function<bool(Json&)>& edit, std::wstring* error) {
  auto fail = [&](const wchar_t* why) {
    if (error) *error = why;
    return false;
  };
  if (root.empty()) return fail(L"No profile folder.");
  const std::filesystem::path file = root / L"newtab" / L"newtab.json";
  std::string text;
  if (!ReadFile(file, &text)) {
    return fail(L"Open a new tab once first, so its settings exist.");
  }
  Json state;
  if (!JsonReader(text).Parse(&state) || state.type != Json::kObject) {
    return fail(L"The new-tab settings file could not be read.");
  }
  if (!edit(state)) return fail(L"That change could not be made.");
  std::string out;
  Dump(state, &out);
  if (out.size() > 23u * 1024u * 1024u) {
    return fail(L"Too many saved pictures. Remove one first.");
  }
  std::filesystem::path temp = file;
  temp += L".tmp";
  {
    std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
    if (!stream) return fail(L"Could not write the settings file.");
    stream.write(out.data(), static_cast<std::streamsize>(out.size()));
    if (!stream) return fail(L"Could not write the settings file.");
  }
  if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    return fail(L"Could not write the settings file.");
  }
  return true;
}

bool JpegDataUrl(const std::filesystem::path& source, std::string* url) {
  EnsureGdiplus();
  Gdiplus::Bitmap image(source.c_str());
  if (image.GetLastStatus() != Gdiplus::Ok) return false;
  int w = static_cast<int>(image.GetWidth());
  int h = static_cast<int>(image.GetHeight());
  if (w <= 0 || h <= 0) return false;
  const double scale = std::min({1920.0 / w, 1080.0 / h, 1.0});
  w = std::max(1, static_cast<int>(w * scale + 0.5));
  h = std::max(1, static_cast<int>(h * scale + 0.5));
  Gdiplus::Bitmap canvas(w, h, PixelFormat24bppRGB);
  {
    Gdiplus::Graphics g(&canvas);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(Gdiplus::Color(255, 255, 255, 255));
    g.DrawImage(&image, Gdiplus::Rect(0, 0, w, h));
  }
  UINT count = 0, bytes = 0;
  Gdiplus::GetImageEncodersSize(&count, &bytes);
  if (!bytes) return false;
  std::vector<BYTE> buffer(bytes);
  auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
  Gdiplus::GetImageEncoders(count, bytes, codecs);
  CLSID jpeg{};
  bool found = false;
  for (UINT i = 0; i < count; ++i) {
    if (wcscmp(codecs[i].MimeType, L"image/jpeg") == 0) {
      jpeg = codecs[i].Clsid;
      found = true;
    }
  }
  if (!found) return false;
  ULONG quality = 82;
  Gdiplus::EncoderParameters params{};
  params.Count = 1;
  params.Parameter[0].Guid = Gdiplus::EncoderQuality;
  params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
  params.Parameter[0].NumberOfValues = 1;
  params.Parameter[0].Value = &quality;
  IStream* stream = nullptr;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
  bool ok = canvas.Save(stream, &jpeg, &params) == Gdiplus::Ok;
  if (ok) {
    STATSTG stat{};
    HGLOBAL global = nullptr;
    if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) &&
        SUCCEEDED(GetHGlobalFromStream(stream, &global)) && global) {
      void* data = GlobalLock(global);
      if (data) {
        *url = "data:image/jpeg;base64," +
               Base64Encode(static_cast<const unsigned char*>(data),
                            static_cast<size_t>(stat.cbSize.QuadPart));
        GlobalUnlock(global);
      } else {
        ok = false;
      }
    } else {
      ok = false;
    }
  }
  stream->Release();
  return ok;
}

std::string NowMillisId() {
  FILETIME ft{};
  GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER t{};
  t.LowPart = ft.dwLowDateTime;
  t.HighPart = ft.dwHighDateTime;
  return std::to_string((t.QuadPart - 116444736000000000ull) / 10000ull);
}

std::string Narrow(const std::wstring& w) {
  if (w.empty()) return "";
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(std::max(n, 0)), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
  return out;
}

}  // namespace

const std::vector<std::pair<std::string, std::wstring>>& DefaultBackgrounds() {
  static const std::vector<std::pair<std::string, std::wstring>> list = {
      {"default-1", L"Midnight Purple"}, {"default-2", L"Ocean Blue"},
      {"default-3", L"Forest Green"},    {"default-4", L"Sunset"},
      {"default-5", L"Dark Nebula"},     {"default-6", L"Minimal Light"},
      {"accent-wave", L"Accent Wave"}};
  return list;
}

NewTabLook ReadNewTabLook(const std::filesystem::path& profileRoot) {
  NewTabLook look;
  ForgetPicture(L"newtab:wallpaper");
  std::string text;
  Json root;
  if (profileRoot.empty() ||
      !ReadFile(profileRoot / L"newtab" / L"newtab.json", &text) ||
      !JsonReader(text).Parse(&root) || root.type != Json::kObject) {
    return look;
  }
  look.dark = StringOf(Child(root, "dark")) == "1";
  look.shortcutIcons = StringOf(Child(root, "shortcutIcons")) != "0";
  const std::string se = StringOf(Child(root, "se"));
  if (!se.empty()) look.searchEngine = Widen(se);

  Json apps;
  const std::string appsText = StringOf(Child(root, "appsV2"));
  if (!appsText.empty() && JsonReader(appsText).Parse(&apps) &&
      apps.type == Json::kArray) {
    for (const Json& app : apps.items) {
      NewTabLook::Shortcut shortcut;
      shortcut.name = Widen(StringOf(Child(app, "name")));
      const Json* folder = Child(app, "folder");
      shortcut.folder = folder && folder->type == Json::kOther && folder->text == "true";
      if (!shortcut.folder) shortcut.host = FaviconHost(Widen(StringOf(Child(app, "url"))));
      look.shortcuts.push_back(std::move(shortcut));
      if (look.shortcuts.size() >= 8) break;
    }
  }

  // Wallpaper: the chosen one, plus a thumbnail of every saved picture.
  const std::string type = StringOf(Child(root, "backgroundType"));
  const std::string activeId = StringOf(Child(root, "activeCustomBackground"));
  Json list;
  const std::string listText = StringOf(Child(root, "customBackgrounds"));
  if (!listText.empty() && JsonReader(listText).Parse(&list) &&
      list.type == Json::kArray) {
    for (const Json& entry : list.items) {
      const std::string id = IdOf(Child(entry, "id"));
      const std::string data = StringOf(Child(entry, "image"));
      const size_t comma = data.find(',');
      if (id.empty() || data.rfind("data:", 0) != 0 || comma == std::string::npos ||
          data.find(";base64") > comma) {
        continue;
      }
      const std::string bytes = Base64Decode(data.substr(comma + 1));
      NewTabLook::Saved saved;
      saved.id = id;
      saved.name = Widen(StringOf(Child(entry, "name")));
      saved.key = L"newtab:thumb:" + Widen(id);
      if (!StorePictureBytes(saved.key, bytes.data(), bytes.size(), 480)) continue;
      if (type == "custom" && id == activeId &&
          StorePictureBytes(L"newtab:wallpaper", bytes.data(), bytes.size(), 1400)) {
        look.wallpaper = NewTabLook::Wallpaper::kImage;
        look.activeCustomId = id;
      }
      look.saved.push_back(std::move(saved));
    }
  }
  if (look.wallpaper != NewTabLook::Wallpaper::kImage && type == "default") {
    const std::string id = StringOf(Child(root, "defaultBackground"));
    if (id.rfind("default-", 0) == 0 && id.size() == 9 && id[8] >= '1' && id[8] <= '6') {
      look.wallpaper = NewTabLook::Wallpaper::kGradient;
      look.gradient = id[8] - '0';
      look.defaultId = id;
    }
  }
  return look;
}

bool WriteShortcutIcons(const std::filesystem::path& profileRoot, bool on) {
  return EditState(profileRoot, [&](Json& state) {
    SetString(state, "shortcutIcons", on ? "1" : "0");
    return true;
  }, nullptr);
}

bool UseDefaultBackground(const std::filesystem::path& root, const std::string& id, std::wstring* error) {
  return EditState(root, [&](Json& state) {
    SetString(state, "backgroundType", "default");
    SetString(state, "defaultBackground", id);
    Erase(state, "bgImage");
    return true;
  }, error);
}

bool UseSavedBackground(const std::filesystem::path& root, const std::string& id, std::wstring* error) {
  return EditState(root, [&](Json& state) {
    SetString(state, "backgroundType", "custom");
    SetString(state, "activeCustomBackground", id);
    Erase(state, "defaultBackground");
    Erase(state, "bgImage");
    return true;
  }, error);
}

bool AddSavedBackground(const std::filesystem::path& root, const std::filesystem::path& image, std::wstring* error) {
  std::string url;
  if (!JpegDataUrl(image, &url)) {
    if (error) *error = L"That file is not a picture Vibrium can read.";
    return false;
  }
  const std::string id = NowMillisId();
  const std::string name = Narrow(image.filename().wstring());
  return EditState(root, [&](Json& state) {
    Json list;
    list.type = Json::kArray;
    if (const Json* current = state.Find("customBackgrounds")) {
      Json parsed;
      if (current->type == Json::kString && JsonReader(current->text).Parse(&parsed) &&
          parsed.type == Json::kArray) {
        list = std::move(parsed);
      }
    }
    Json entry;
    entry.type = Json::kObject;
    entry.members.emplace_back("id", StringJson(id));
    entry.members.emplace_back("image", StringJson(url));
    entry.members.emplace_back("name", StringJson(name));
    list.items.insert(list.items.begin(), std::move(entry));  // newest first, like the page
    std::string dumped;
    Dump(list, &dumped);
    SetString(state, "customBackgrounds", dumped);
    SetString(state, "backgroundType", "custom");
    SetString(state, "activeCustomBackground", id);
    Erase(state, "defaultBackground");
    Erase(state, "bgImage");
    return true;
  }, error);
}

bool RemoveSavedBackground(const std::filesystem::path& root, const std::string& id, std::wstring* error) {
  return EditState(root, [&](Json& state) {
    Json* current = Member(state, "customBackgrounds");
    Json parsed;
    if (!current || current->type != Json::kString ||
        !JsonReader(current->text).Parse(&parsed) || parsed.type != Json::kArray) {
      return false;
    }
    parsed.items.erase(
        std::remove_if(parsed.items.begin(), parsed.items.end(),
                       [&](const Json& e) { return IdOf(e.Find("id")) == id; }),
        parsed.items.end());
    std::string dumped;
    Dump(parsed, &dumped);
    SetString(state, "customBackgrounds", dumped);
    const Json* active = state.Find("activeCustomBackground");
    if (active && active->text == id) {  // the page then falls back to its default
      Erase(state, "activeCustomBackground");
      Erase(state, "backgroundType");
    }
    return true;
  }, error);
}

// ---- Drawing -----------------------------------------------------------------

namespace {

Gdiplus::Color Rgb(COLORREF c, BYTE a = 255) {
  return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

void RoundedPath(Gdiplus::GraphicsPath* path, const RECT& r, int radius) {
  const int d = std::max(2, radius * 2);
  path->AddArc(r.left, r.top, d, d, 180, 90);
  path->AddArc(r.right - d - 1, r.top, d, d, 270, 90);
  path->AddArc(r.right - d - 1, r.bottom - d - 1, d, d, 0, 90);
  path->AddArc(r.left, r.bottom - d - 1, d, d, 90, 90);
  path->CloseFigure();
}

void RoundedPathF(Gdiplus::GraphicsPath* path, const Gdiplus::RectF& r, float radius) {
  const float d = std::max(1.0f, std::min(radius * 2.0f, std::min(r.Width, r.Height)));
  path->AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
  path->AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
  path->AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
  path->AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
  path->CloseFigure();
}

// Forces interior pixels opaque (GDI text clears alpha) and anti-aliases the
// four rounded corners directly against `bg` so we can blit with fast BitBlt.
void ApplyRoundedBg(uint32_t* pixels, int w, int h, float radius, COLORREF bg) {
  if (!pixels || w <= 0 || h <= 0) return;
  const float bgR = static_cast<float>(GetRValue(bg));
  const float bgG = static_cast<float>(GetGValue(bg));
  const float bgB = static_cast<float>(GetBValue(bg));
  const float r = std::max(0.0f, std::min(radius, 0.5f * std::min(w, h)));
  const int xLimit = r > 0.0f ? std::min(w, static_cast<int>(std::ceil(r)) + 1) : 0;
  auto maskPixel = [&](uint32_t p, float dx, float dy) -> uint32_t {
    const float qx = std::max(dx, 0.0f);
    const float qy = std::max(dy, 0.0f);
    const float dist = std::sqrt(qx * qx + qy * qy) - r;
    if (dist <= -0.5f) return p | 0xFF000000u;
    const float cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
    const float inv = 1.0f - cov;
    const uint32_t red = static_cast<uint32_t>(std::lround(((p >> 16) & 0xFFu) * cov + bgR * inv));
    const uint32_t grn = static_cast<uint32_t>(std::lround(((p >> 8) & 0xFFu) * cov + bgG * inv));
    const uint32_t blu = static_cast<uint32_t>(std::lround((p & 0xFFu) * cov + bgB * inv));
    return 0xFF000000u | (red << 16) | (grn << 8) | blu;
  };
  for (int y = 0; y < h; ++y) {
    uint32_t* row = pixels + static_cast<size_t>(y) * w;
    const float dy = r > 0.0f ? std::max(r - (y + 0.5f), (y + 0.5f) - (h - r)) : -1.0f;
    if (dy <= -1.0f) {
      for (int x = 0; x < w; ++x) row[x] |= 0xFF000000u;
      continue;
    }
    for (int x = 0; x < xLimit; ++x) {
      const float dx = std::max(r - (x + 0.5f), (x + 0.5f) - (w - r));
      row[x] = dx <= -1.0f ? (row[x] | 0xFF000000u) : maskPixel(row[x], dx, dy);
    }
    const int midEnd = std::max(xLimit, w - xLimit);
    for (int x = xLimit; x < midEnd; ++x) row[x] |= 0xFF000000u;
    for (int x = midEnd; x < w; ++x) {
      const float dx = std::max(r - (x + 0.5f), (x + 0.5f) - (w - r));
      row[x] = dx <= -1.0f ? (row[x] | 0xFF000000u) : maskPixel(row[x], dx, dy);
    }
  }
}

struct RoundedDib {
  HBITMAP bitmap = nullptr;
  uint32_t* bits = nullptr;
  int w = 0;
  int h = 0;
  void Release() {
    if (bitmap) DeleteObject(bitmap);
    bitmap = nullptr;
    bits = nullptr;
    w = h = 0;
  }
  bool Create(HDC refDc, int width, int height) {
    Release();
    if (width <= 0 || height <= 0) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    bitmap = CreateDIBSection(refDc, &info, DIB_RGB_COLORS, &raw, nullptr, 0);
    if (!bitmap || !raw) {
      Release();
      return false;
    }
    bits = static_cast<uint32_t*>(raw);
    w = width;
    h = height;
    return true;
  }
  void Blit(HDC dst, int x, int y) const {
    if (!bitmap || w <= 0 || h <= 0) return;
    HDC mem = CreateCompatibleDC(dst);
    HGDIOBJ old = SelectObject(mem, bitmap);
    BitBlt(dst, x, y, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
  }
};

struct BgThumbKey {
  int gradient = 0;
  int w = 0;
  int h = 0;
  int radius = 0;
  COLORREF accent = 0;
  COLORREF bg = 0;
  bool operator<(const BgThumbKey& o) const {
    if (gradient != o.gradient) return gradient < o.gradient;
    if (w != o.w) return w < o.w;
    if (h != o.h) return h < o.h;
    if (radius != o.radius) return radius < o.radius;
    if (accent != o.accent) return accent < o.accent;
    return bg < o.bg;
  }
};

struct PreviewCacheState {
  std::map<BgThumbKey, RoundedDib> bgThumbs;
  RoundedDib preview;
  int pw = 0, ph = 0;
  COLORREF pAccent = 0;
  COLORREF pBg = 0;
  NewTabLook::Wallpaper pWallpaper = NewTabLook::Wallpaper::kAccentWave;
  int pGradient = 0;
  bool pShortcutIcons = true;
  std::wstring pSearchEngine;
  std::string pActiveCustomId;
  size_t pShortcutCount = 0;
  int pMinuteKey = -1;
  bool valid = false;
  void Clear() {
    for (auto& kv : bgThumbs) kv.second.Release();
    bgThumbs.clear();
    preview.Release();
    valid = false;
  }
};

PreviewCacheState& CacheState() {
  static PreviewCacheState* state = new PreviewCacheState();  // process lifetime
  return *state;
}

struct Stops { COLORREF a, b, c; };

Stops GradientStops(int id) {
  switch (id) {
    case 1: return {RGB(0x12, 0x0b, 0x2e), RGB(0x5a, 0x3f, 0xa0), RGB(0xa8, 0x55, 0xf7)};
    case 2: return {RGB(0x00, 0x1d, 0x3d), RGB(0x00, 0x77, 0xb6), RGB(0x48, 0xca, 0xe4)};
    case 3: return {RGB(0x08, 0x1c, 0x15), RGB(0x2d, 0x6a, 0x4f), RGB(0x95, 0xd5, 0xb2)};
    case 4: return {RGB(0x64, 0x12, 0x20), RGB(0xe8, 0x5d, 0x04), RGB(0xff, 0xba, 0x08)};
    case 6: return {RGB(0xff, 0xff, 0xff), RGB(0xe8, 0xe0, 0xff), RGB(0xc4, 0xb5, 0xfd)};
    default: return {RGB(0x68, 0x2c, 0x91), RGB(0x17, 0x10, 0x2d), RGB(0x05, 0x05, 0x10)};
  }
}

// "default-N" / "accent-wave" -> N (0 for the accent wave).
int GradientNumber(const std::string& id) {
  if (id.rfind("default-", 0) == 0 && id.size() == 9 && id[8] >= '1' && id[8] <= '6') {
    return id[8] - '0';
  }
  return 0;
}

void FillBackground(Gdiplus::Graphics& g, const RECT& r, int gradient, COLORREF accent) {
  const int w = static_cast<int>(r.right - r.left);
  const int h = static_cast<int>(r.bottom - r.top);
  const Gdiplus::Rect rect(r.left, r.top, w, h);
  if (gradient >= 1 && gradient != 5) {
    const Stops s = GradientStops(gradient);
    Gdiplus::LinearGradientBrush brush(Gdiplus::Point(r.left, r.top), Gdiplus::Point(r.right, r.bottom),
                                       Rgb(s.a), Rgb(s.c));
    const Gdiplus::Color colors[3] = {Rgb(s.a), Rgb(s.b), Rgb(s.c)};
    const Gdiplus::REAL pos[3] = {0.0f, 0.5f, 1.0f};
    brush.SetInterpolationColors(colors, pos, 3);
    g.FillRectangle(&brush, rect);
    return;
  }
  if (gradient == 5) {
    const Stops s = GradientStops(5);
    Gdiplus::SolidBrush base(Rgb(s.c));
    g.FillRectangle(&base, rect);
    Gdiplus::GraphicsPath path;
    path.AddEllipse(r.left - w / 3, r.top - h / 2, w * 5 / 3, h * 2);
    Gdiplus::PathGradientBrush brush(&path);
    brush.SetCenterPoint(Gdiplus::Point(r.left + w * 3 / 10, r.top + h * 4 / 10));
    brush.SetCenterColor(Rgb(s.a));
    const Gdiplus::Color edge = Rgb(s.c);
    int count = 1;
    brush.SetSurroundColors(&edge, &count);
    g.FillRectangle(&brush, rect);
    return;
  }
  Gdiplus::SolidBrush base(Rgb(RGB(7, 16, 27)));
  g.FillRectangle(&base, rect);
  Gdiplus::GraphicsPath glow;
  glow.AddEllipse(r.left - w / 8, r.top + h * 55 / 100, w * 5 / 4, h);
  Gdiplus::PathGradientBrush brush(&glow);
  brush.SetCenterPoint(Gdiplus::Point(r.left + w / 2, r.bottom));
  brush.SetCenterColor(Rgb(accent, 235));
  const Gdiplus::Color edge = Rgb(accent, 0);
  int count = 1;
  brush.SetSurroundColors(&edge, &count);
  g.FillRectangle(&brush, rect);
}

HFONT Font(int px, int weight) {
  return CreateFontW(-std::max(6, px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

// Text with a 1 px soft shadow so it reads on any wallpaper.
void Text(HDC hdc, const std::wstring& text, RECT r, HFONT font, COLORREF color,
          UINT flags, bool shadow) {
  HGDIOBJ old = SelectObject(hdc, font);
  SetBkMode(hdc, TRANSPARENT);
  if (shadow) {
    RECT s = r;
    OffsetRect(&s, 1, 1);
    SetTextColor(hdc, RGB(0, 0, 0));
    DrawTextW(hdc, text.c_str(), -1, &s, flags | DT_NOPREFIX);
  }
  SetTextColor(hdc, color);
  DrawTextW(hdc, text.c_str(), -1, &r, flags | DT_NOPREFIX);
  SelectObject(hdc, old);
}

int MeasureText(HDC hdc, const std::wstring& text, HFONT font) {
  HGDIOBJ old = SelectObject(hdc, font);
  SIZE size{};
  GetTextExtentPoint32W(hdc, text.c_str(), static_cast<int>(text.size()), &size);
  SelectObject(hdc, old);
  return size.cx;
}

const wchar_t* EngineLogo(const std::wstring& id) {
  if (id == L"ddg") return L"duckduckgo.png";
  if (id == L"bing") return L"bing.png";
  if (id == L"brave") return L"brave.png";
  if (id == L"yahoo") return L"yahoo.png";
  return L"google.png";
}

const wchar_t* EngineName(const std::wstring& id) {
  if (id == L"ddg") return L"DuckDuckGo";
  if (id == L"bing") return L"Bing";
  if (id == L"brave") return L"Brave Search";
  if (id == L"yahoo") return L"Yahoo";
  return L"Google";
}

}  // namespace

void InvalidateNewTabPreviewCache() {
  CacheState().Clear();
}

void DrawDefaultBackground(HDC hdc, const RECT& r, const std::string& id,
                           COLORREF accent, int radius) {
  const int w = static_cast<int>(r.right - r.left);
  const int h = static_cast<int>(r.bottom - r.top);
  if (w <= 0 || h <= 0) return;
  const int grad = GradientNumber(id);
  const COLORREF pageBg = Theme::Tinted(RGB(18, 18, 20), 18);
  const BgThumbKey key{grad, w, h, radius, accent, pageBg};
  auto& cache = CacheState().bgThumbs;
  auto it = cache.find(key);
  if (it == cache.end()) {
    if (cache.size() > 32) {
      for (auto& kv : cache) kv.second.Release();
      cache.clear();
    }
    RoundedDib dib;
    if (!dib.Create(hdc, w, h)) return;
    EnsureGdiplus();
    HDC mem = CreateCompatibleDC(hdc);
    HGDIOBJ old = SelectObject(mem, dib.bitmap);
    {
      Gdiplus::Graphics g(mem);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      FillBackground(g, RECT{0, 0, w, h}, grad, accent);
    }
    GdiFlush();
    ApplyRoundedBg(dib.bits, w, h, static_cast<float>(radius), pageBg);
    SelectObject(mem, old);
    DeleteDC(mem);
    it = cache.emplace(key, dib).first;
  }
  it->second.Blit(hdc, r.left, r.top);
}

void DrawNewTabPreview(HDC hdc, const RECT& r, const NewTabLook& look, COLORREF accent) {
  const int w = static_cast<int>(r.right - r.left);
  const int h = static_cast<int>(r.bottom - r.top);
  if (w <= 0 || h <= 0) return;

  SYSTEMTIME now{};
  GetLocalTime(&now);
  const int minuteKey = now.wHour * 60 + now.wMinute;
  const COLORREF pageBg = Theme::Tinted(RGB(18, 18, 20), 18);

  PreviewCacheState& cache = CacheState();
  const bool hit = cache.valid && cache.pw == w && cache.ph == h &&
                   cache.pAccent == accent && cache.pBg == pageBg &&
                   cache.pWallpaper == look.wallpaper &&
                   cache.pGradient == look.gradient &&
                   cache.pShortcutIcons == look.shortcutIcons &&
                   cache.pSearchEngine == look.searchEngine &&
                   cache.pActiveCustomId == look.activeCustomId &&
                   cache.pShortcutCount == look.shortcuts.size() &&
                   cache.pMinuteKey == minuteKey;
  if (!hit) {
    EnsureGdiplus();
    if (!cache.preview.Create(hdc, w, h)) return;
    HDC mem = CreateCompatibleDC(hdc);
    HGDIOBJ oldBmp = SelectObject(mem, cache.preview.bitmap);
    const RECT local{0, 0, w, h};
    // The real page, 1917 x 924 at a typical window size, scaled to fit.
    const double sc = w / 1917.0;
    auto P = [&](double v) { return static_cast<int>(v * sc + 0.5); };
    auto X = [&](double v) { return static_cast<int>(v * sc + 0.5); };
    auto Y = [&](double v) { return static_cast<int>(v * sc + 0.5); };
    const bool light = look.wallpaper == NewTabLook::Wallpaper::kGradient && look.gradient == 6;
    const COLORREF ink = light ? RGB(30, 24, 60) : RGB(245, 243, 255);
    const COLORREF soft = light ? RGB(70, 60, 110) : RGB(214, 208, 232);
    const bool shadow = !light;

    // Wallpaper and a faint shade for legibility.
    {
      Gdiplus::Graphics g(mem);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      if (look.wallpaper == NewTabLook::Wallpaper::kImage && DrawPictureRect(mem, L"newtab:wallpaper", local)) {
      } else {
        FillBackground(g, local, look.wallpaper == NewTabLook::Wallpaper::kGradient ? look.gradient : 0, accent);
      }
      if (!light) {
        Gdiplus::SolidBrush shade(Gdiplus::Color(48, 10, 10, 16));
        g.FillRectangle(&shade, Gdiplus::Rect(0, 0, w, h));
      }
    }

    Gdiplus::Graphics g(mem);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    const Gdiplus::Color glass = Rgb(RGB(255, 255, 255), light ? 200 : 40);
    const Gdiplus::Color glassEdge = Rgb(RGB(255, 255, 255), light ? 255 : 70);
    const int midX = w / 2;

    // Greeting and clock.
    const wchar_t* greeting = now.wHour < 12 ? L"Good morning" : (now.wHour < 18 ? L"Good afternoon" : L"Good evening");
    wchar_t clock[32];
    swprintf_s(clock, L"%d:%02d %s", now.wHour % 12 == 0 ? 12 : now.wHour % 12, now.wMinute, now.wHour < 12 ? L"AM" : L"PM");
    HFONT big = Font(P(26), FW_BOLD), mid = Font(P(22), FW_MEDIUM), smallFont = Font(P(15), FW_NORMAL),
          tiny = Font(P(12), FW_NORMAL), bold13 = Font(P(13), FW_BOLD), nano = Font(P(9), FW_NORMAL);
    Text(mem, greeting, RECT{0, Y(26), w, Y(70)}, big, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE, shadow);
    Text(mem, clock, RECT{0, Y(76), w, Y(112)}, mid, soft, DT_CENTER | DT_VCENTER | DT_SINGLELINE, shadow);

    // Search engine logo, search bar and engine selector.
    DrawIconPicture(mem, EngineLogo(look.searchEngine), RECT{midX - P(220), Y(126), midX + P(220), Y(126 + 140)});
    const RECT bar{X(960 - 290), Y(290), X(960 + 160), Y(290 + 46)};
    {
      Gdiplus::GraphicsPath pill;
      RoundedPath(&pill, bar, P(23));
      Gdiplus::SolidBrush fill(glass);
      g.FillPath(&fill, &pill);
      Gdiplus::Pen edge(glassEdge, 1.0f);
      g.DrawPath(&edge, &pill);
      const int d = P(34);
      Gdiplus::SolidBrush go(Rgb(accent));
      g.FillEllipse(&go, bar.right - P(6) - d, bar.top + (bar.bottom - bar.top - d) / 2, d, d);
    }
    Text(mem, L"Search the web...", RECT{bar.left + P(22), bar.top, bar.right - P(60), bar.bottom}, smallFont, soft,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE, shadow);
    Text(mem, L"\u2192", RECT{bar.right - P(6) - P(34), bar.top, bar.right - P(6), bar.bottom}, smallFont, RGB(255, 255, 255),
         DT_CENTER | DT_VCENTER | DT_SINGLELINE, false);
    const RECT engine{X(960 + 172), Y(290), X(960 + 172 + 150), Y(290 + 46)};
    {
      Gdiplus::GraphicsPath pill;
      RoundedPath(&pill, engine, P(14));
      Gdiplus::SolidBrush fill(glass);
      g.FillPath(&fill, &pill);
      Gdiplus::Pen edge(glassEdge, 1.0f);
      g.DrawPath(&edge, &pill);
    }
    Text(mem, EngineName(look.searchEngine), RECT{engine.left + P(14), engine.top, engine.right - P(26), engine.bottom},
         smallFont, ink, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, shadow);
    Text(mem, L"\u25BE", RECT{engine.right - P(30), engine.top, engine.right - P(8), engine.bottom}, smallFont, soft,
         DT_CENTER | DT_VCENTER | DT_SINGLELINE, false);

    // Shortcuts.
    std::vector<NewTabLook::Shortcut> shortcuts = look.shortcuts;
    if (shortcuts.empty()) {
      for (const wchar_t* name : {L"YouTube", L"GitHub", L"Gmail", L"Reddit", L"Maps", L"Wikipedia"}) {
        NewTabLook::Shortcut s;
        s.name = name;
        shortcuts.push_back(s);
      }
    }
    const int count = static_cast<int>(std::min<size_t>(shortcuts.size(), 8));
    if (look.shortcutIcons) {
      const double step = 122.6;
      const double first = 960 - step * (count - 1) / 2.0;
      const int tile = P(66);
      HFONT letterFont = Font(P(26), FW_BOLD);
      for (int i = 0; i < count; ++i) {
        const NewTabLook::Shortcut& s = shortcuts[static_cast<size_t>(i)];
        const int cx = X(first + step * i);
        const RECT box{cx - tile / 2, Y(770), cx + tile / 2, Y(770) + tile};
        Gdiplus::GraphicsPath path;
        RoundedPath(&path, box, P(18));
        Gdiplus::SolidBrush fill(glass);
        g.FillPath(&fill, &path);
        Gdiplus::Pen edge(glassEdge, 1.0f);
        g.DrawPath(&edge, &path);
        const int mx = (box.left + box.right) / 2, my = (box.top + box.bottom) / 2;
        if (s.folder) {  // 2 x 2 mini tiles
          const int q = P(14), gap = P(4);
          for (int k = 0; k < 4; ++k) {
            Gdiplus::SolidBrush mini(Rgb(RGB(255, 255, 255), light ? 150 : 90));
            g.FillRectangle(&mini, mx - q - gap / 2 + (k % 2) * (q + gap), my - q - gap / 2 + (k / 2) * (q + gap), q, q);
          }
        } else if (!FaviconCache::Get().DrawPlain(mem, s.host, mx, my, P(38))) {
          std::wstring letter(1, s.name.empty() ? L'?' : static_cast<wchar_t>(towupper(s.name[0])));
          Text(mem, letter, box, letterFont, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE, false);
        }
        Text(mem, s.name, RECT{cx - P(60), box.bottom + P(8), cx + P(60), box.bottom + P(32)}, smallFont, ink,
             DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS, shadow);
      }
      DeleteObject(letterFont);
    } else {
      // Text-only chips.
      const int chipH = P(40), gap = P(12);
      std::vector<int> widths;
      int total = 0;
      for (int i = 0; i < count; ++i) {
        widths.push_back(std::min(MeasureText(mem, shortcuts[static_cast<size_t>(i)].name, smallFont) + P(44), P(190)));
        total += widths.back() + (i ? gap : 0);
      }
      int x = midX - total / 2;
      const int y = Y(790);
      for (int i = 0; i < count; ++i) {
        const RECT box{x, y, x + widths[static_cast<size_t>(i)], y + chipH};
        Gdiplus::GraphicsPath path;
        RoundedPath(&path, box, chipH / 2);
        Gdiplus::SolidBrush fill(glass);
        g.FillPath(&fill, &path);
        Gdiplus::Pen edge(glassEdge, 1.0f);
        g.DrawPath(&edge, &path);
        Text(mem, shortcuts[static_cast<size_t>(i)].name, box, smallFont, ink,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, false);
        x += widths[static_cast<size_t>(i)] + gap;
      }
    }

    // Top right: isolation selector and theme button.
    Text(mem, L"Isolation", RECT{X(1560), Y(30), X(1640), Y(70)}, tiny, soft, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, shadow);
    const RECT select{X(1650), Y(30), X(1824), Y(70)};
    {
      Gdiplus::GraphicsPath path;
      RoundedPath(&path, select, P(12));
      Gdiplus::SolidBrush fill(Rgb(RGB(12, 12, 16), 150));
      g.FillPath(&fill, &path);
      Gdiplus::Pen edge(glassEdge, 1.0f);
      g.DrawPath(&edge, &path);
    }
    Text(mem, L"Normal", RECT{select.left + P(14), select.top, select.right - P(28), select.bottom}, smallFont, RGB(245, 243, 255),
         DT_LEFT | DT_VCENTER | DT_SINGLELINE, false);
    Text(mem, L"\u2304", RECT{select.right - P(28), select.top, select.right - P(8), select.bottom}, smallFont, RGB(245, 243, 255),
         DT_CENTER | DT_VCENTER | DT_SINGLELINE, false);
    {
      Gdiplus::SolidBrush fill(Rgb(RGB(255, 255, 255), light ? 230 : 40));
      g.FillEllipse(&fill, X(1846), Y(28), P(44), P(44));
      Gdiplus::Pen edge(glassEdge, 1.0f);
      g.DrawEllipse(&edge, X(1846), Y(28), P(44), P(44));
      Gdiplus::SolidBrush dot(Rgb(RGB(255, 255, 255), 230));
      g.FillEllipse(&dot, X(1868) - P(5), Y(50) - P(5), P(10), P(10));
    }

    // Bottom left: RAM / CPU gauges. Bottom right: edit button.
    for (int i = 0; i < 2; ++i) {
      const int cx = X(58 + i * 81), cy = Y(867), rad = P(28);
      Gdiplus::Pen track(Rgb(RGB(255, 255, 255), 50), static_cast<float>(std::max(2, P(4))));
      g.DrawEllipse(&track, cx - rad, cy - rad, rad * 2, rad * 2);
      Text(mem, L"0%", RECT{cx - rad, cy - P(14), cx + rad, cy + P(2)}, bold13, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE, shadow);
      Text(mem, i == 0 ? L"RAM" : L"CPU", RECT{cx - rad, cy + P(2), cx + rad, cy + P(16)}, nano, soft,
           DT_CENTER | DT_VCENTER | DT_SINGLELINE, shadow);
    }
    {
      const int cx = X(1868), cy = Y(873), rad = P(22);
      Gdiplus::SolidBrush fill(Rgb(RGB(255, 255, 255), 230));
      g.FillEllipse(&fill, cx - rad, cy - rad, rad * 2, rad * 2);
      DrawIconPicture(mem, L"pencil.png", RECT{cx - P(11), cy - P(11), cx + P(11), cy + P(11)});
    }
    DeleteObject(big); DeleteObject(mid); DeleteObject(smallFont);
    DeleteObject(tiny); DeleteObject(bold13); DeleteObject(nano);

    GdiFlush();
    ApplyRoundedBg(cache.preview.bits, w, h, 14.0f, pageBg);
    SelectObject(mem, oldBmp);
    DeleteDC(mem);

    cache.pw = w;
    cache.ph = h;
    cache.pAccent = accent;
    cache.pBg = pageBg;
    cache.pWallpaper = look.wallpaper;
    cache.pGradient = look.gradient;
    cache.pShortcutIcons = look.shortcutIcons;
    cache.pSearchEngine = look.searchEngine;
    cache.pActiveCustomId = look.activeCustomId;
    cache.pShortcutCount = look.shortcuts.size();
    cache.pMinuteKey = minuteKey;
    cache.valid = true;
  }

  cache.preview.Blit(hdc, r.left, r.top);

  EnsureGdiplus();
  Gdiplus::Graphics frame(hdc);
  frame.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  Gdiplus::GraphicsPath outline;
  RoundedPathF(&outline, Gdiplus::RectF(r.left + 0.75f, r.top + 0.75f, w - 1.5f, h - 1.5f), 13.25f);
  Gdiplus::Pen border(Rgb(accent, 150), 1.5f);
  frame.DrawPath(&border, &outline);
}

}  // namespace vibrium