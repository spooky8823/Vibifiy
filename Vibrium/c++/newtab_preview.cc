#include "newtab_preview.h"

#include <algorithm>
using std::min;
using std::max;
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>

#include "icon_util.h"
#include "picture_cache.h"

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

}  // namespace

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

  // Shortcut names.
  Json apps;
  const std::string appsText = StringOf(Child(root, "appsV2"));
  if (!appsText.empty() && JsonReader(appsText).Parse(&apps) &&
      apps.type == Json::kArray) {
    for (const Json& app : apps.items) {
      const std::wstring name = Widen(StringOf(Child(app, "name")));
      if (!name.empty()) look.shortcuts.push_back(name);
      if (look.shortcuts.size() >= 8) break;
    }
  }

  // Wallpaper.
  const std::string type = StringOf(Child(root, "backgroundType"));
  if (type == "custom") {
    const std::string activeId = StringOf(Child(root, "activeCustomBackground"));
    Json list;
    const std::string listText = StringOf(Child(root, "customBackgrounds"));
    if (!activeId.empty() && !listText.empty() &&
        JsonReader(listText).Parse(&list) && list.type == Json::kArray) {
      for (const Json& entry : list.items) {
        if (IdOf(Child(entry, "id")) != activeId) continue;
        const std::string data = StringOf(Child(entry, "image"));
        const size_t comma = data.find(',');
        if (data.rfind("data:", 0) == 0 && comma != std::string::npos &&
            data.find(";base64") < comma) {
          const std::string bytes = Base64Decode(data.substr(comma + 1));
          if (StorePictureBytes(L"newtab:wallpaper", bytes.data(), bytes.size())) {
            look.wallpaper = NewTabLook::Wallpaper::kImage;
            return look;
          }
        }
        break;
      }
    }
  } else if (type == "default") {
    const std::string id = StringOf(Child(root, "defaultBackground"));
    if (id.rfind("default-", 0) == 0 && id.size() == 9 && id[8] >= '1' &&
        id[8] <= '6') {
      look.wallpaper = NewTabLook::Wallpaper::kGradient;
      look.gradient = id[8] - '0';
    }
  }
  return look;
}

bool WriteShortcutIcons(const std::filesystem::path& profileRoot, bool on) {
  if (profileRoot.empty()) return false;
  const std::filesystem::path file = profileRoot / L"newtab" / L"newtab.json";
  std::string text;
  if (!ReadFile(file, &text)) return false;  // nothing saved yet: the page seeds it
  Json root;
  if (!JsonReader(text).Parse(&root) || root.type != Json::kObject) return false;

  const std::string value = on ? "1" : "0";
  const std::string member = "\"shortcutIcons\":\"" + value + "\"";
  // Replace the existing member in place, else insert one after the '{'.
  const size_t at = text.find("\"shortcutIcons\"");
  if (at != std::string::npos) {
    const size_t colon = text.find(':', at);
    const size_t open = colon == std::string::npos ? colon : text.find('"', colon);
    const size_t close = open == std::string::npos ? open : text.find('"', open + 1);
    if (close == std::string::npos) return false;
    text.replace(at, close + 1 - at, member);
  } else {
    const size_t brace = text.find('{');
    if (brace == std::string::npos) return false;
    const bool empty = root.members.empty();
    text.insert(brace + 1, member + (empty ? "" : ","));
  }
  std::filesystem::path temp = file;
  temp += L".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) return false;
  }
  return MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// ---- Drawing -----------------------------------------------------------------

namespace {

Gdiplus::Color Rgb(COLORREF c, BYTE a = 255) {
  return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

void RoundedPath(Gdiplus::GraphicsPath* path, const RECT& r, int radius) {
  const int d = radius * 2;
  path->AddArc(r.left, r.top, d, d, 180, 90);
  path->AddArc(r.right - d - 1, r.top, d, d, 270, 90);
  path->AddArc(r.right - d - 1, r.bottom - d - 1, d, d, 0, 90);
  path->AddArc(r.left, r.bottom - d - 1, d, d, 90, 90);
  path->CloseFigure();
}

struct Stops {
  COLORREF a, b, c;
};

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

void FillWallpaper(Gdiplus::Graphics& g, const RECT& r, const NewTabLook& look,
                   COLORREF accent) {
  const int w = r.right - r.left;
  const int h = r.bottom - r.top;
  const Gdiplus::Rect rect(r.left, r.top, w, h);
  using Wp = NewTabLook::Wallpaper;
  if (look.wallpaper == Wp::kGradient && look.gradient != 5) {
    const Stops s = GradientStops(look.gradient);
    Gdiplus::LinearGradientBrush brush(Gdiplus::Point(r.left, r.top),
                                       Gdiplus::Point(r.right, r.bottom),
                                       Rgb(s.a), Rgb(s.c));
    const Gdiplus::Color colors[3] = {Rgb(s.a), Rgb(s.b), Rgb(s.c)};
    const Gdiplus::REAL pos[3] = {0.0f, 0.5f, 1.0f};
    brush.SetInterpolationColors(colors, pos, 3);
    g.FillRectangle(&brush, rect);
    return;
  }
  if (look.wallpaper == Wp::kGradient) {  // default-5: radial
    const Stops s = GradientStops(5);
    Gdiplus::SolidBrush base(Rgb(s.c));
    g.FillRectangle(&base, rect);
    Gdiplus::GraphicsPath path;
    path.AddEllipse(r.left - w / 3, r.top - h / 2, w * 4 / 3 + w / 3, h * 2);
    Gdiplus::PathGradientBrush brush(&path);
    brush.SetCenterPoint(Gdiplus::Point(r.left + w * 3 / 10, r.top + h * 4 / 10));
    brush.SetCenterColor(Rgb(s.a));
    const Gdiplus::Color edge = Rgb(s.c);
    int count = 1;
    brush.SetSurroundColors(&edge, &count);
    g.FillRectangle(&brush, rect);
    return;
  }
  // Accent wave (the default): a dark base with a glow of the accent along the
  // bottom edge, like the page's CSS.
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

}  // namespace

void DrawNewTabPreview(HDC hdc, const RECT& r, const NewTabLook& look,
                       COLORREF accent, HFONT labelFont) {
  EnsureGdiplus();
  const int w = r.right - r.left;
  const int h = r.bottom - r.top;
  Gdiplus::GraphicsPath clip;
  RoundedPath(&clip, r, 14);
  {
    // Both GDI and GDI+ drawing below stay inside the rounded corners.
    const int saved = SaveDC(hdc);
    HRGN region = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, 28, 28);
    SelectClipRgn(hdc, region);
    DeleteObject(region);
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    if (look.wallpaper == NewTabLook::Wallpaper::kImage &&
        DrawPictureRect(hdc, L"newtab:wallpaper", r)) {
      // drawn by the picture cache (cover-fit)
    } else {
      FillWallpaper(g, r, look, accent);
    }
    Gdiplus::SolidBrush shade(Gdiplus::Color(look.wallpaper == NewTabLook::Wallpaper::kGradient && look.gradient == 6 ? 0 : 46, 10, 10, 16));
    g.FillRectangle(&shade, Gdiplus::Rect(r.left, r.top, w, h));
    RestoreDC(hdc, saved);
  }
  {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen border(Rgb(accent, 150), 1.5f);
    g.DrawPath(&border, &clip);
  }

  const bool lightBackground = look.wallpaper == NewTabLook::Wallpaper::kGradient &&
                               look.gradient == 6;
  const COLORREF ink = lightBackground ? RGB(30, 24, 60) : RGB(245, 243, 255);

  // Layout proportions follow the real page at a 520 px tall preview.
  const double sc = std::clamp(h / 520.0, 0.5, 1.25);
  auto px = [&](int v) { return static_cast<int>(v * sc + 0.5); };

  // Mock search bar.
  const int barW = std::min(w * 65 / 100, px(470));
  const int barH = std::max(24, px(34));
  const RECT bar{r.left + (w - barW) / 2, r.top + px(105),
                 r.left + (w + barW) / 2, r.top + px(105) + barH};
  {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath pill;
    RoundedPath(&pill, bar, barH / 2);
    Gdiplus::SolidBrush fill(Rgb(lightBackground ? RGB(255, 255, 255) : RGB(31, 17, 27),
                                 lightBackground ? 225 : 230));
    g.FillPath(&fill, &pill);
    Gdiplus::Pen pen(Rgb(accent), 1.5f);
    g.DrawPath(&pen, &pill);
  }
  HGDIOBJ oldFont = SelectObject(hdc, labelFont);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, ink);
  RECT hint{bar.left + 16, bar.top, bar.right - 10, bar.bottom};
  DrawTextW(hdc, L"Search the web", -1, &hint,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);

  // Shortcuts.
  std::vector<std::wstring> names = look.shortcuts;
  if (names.empty()) names = {L"YouTube", L"GitHub", L"Gmail", L"Reddit", L"Maps", L"Wikipedia"};
  const int count = std::max(1, std::min<int>(static_cast<int>(names.size()), 6));
  Gdiplus::Graphics g(hdc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const Gdiplus::Color chipFill = Rgb(RGB(255, 255, 255), lightBackground ? 205 : 46);
  const int bottomEdge = r.bottom - px(65);
  if (look.shortcutIcons) {
    const int tile = px(44);
    const int left = r.left + w * 18 / 100;
    const int span = (r.right - w * 18 / 100) - left;
    const int top = bottomEdge - tile - px(26);
    for (int i = 0; i < count; ++i) {
      const int x = count == 1 ? left + (span - tile) / 2
                               : left + i * (span - tile) / (count - 1);
      Gdiplus::SolidBrush fill(chipFill);
      g.FillEllipse(&fill, x, top, tile, tile);
      Gdiplus::Pen pen(Rgb(accent, 110), 1.0f);
      g.DrawEllipse(&pen, x, top, tile, tile);
      std::wstring letter(1, static_cast<wchar_t>(towupper(names[static_cast<size_t>(i)][0])));
      RECT lr{x, top, x + tile, top + tile};
      DrawTextW(hdc, letter.c_str(), -1, &lr, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
      const int labelW = std::max(tile + 24, span / std::max(1, count));
      RECT label{x + tile / 2 - labelW / 2, top + tile + px(6), x + tile / 2 + labelW / 2, top + tile + px(26)};
      DrawTextW(hdc, names[static_cast<size_t>(i)].c_str(), -1, &label,
                DT_SINGLELINE | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
  } else {
    // Text-only chips, side by side.
    const int chipH = px(32), gap = px(12);
    std::vector<int> widths;
    int total = 0;
    for (int i = 0; i < std::min(count, 5); ++i) {
      RECT m{0, 0, 0, 0};
      DrawTextW(hdc, names[static_cast<size_t>(i)].c_str(), -1, &m,
                DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
      widths.push_back(std::min<int>(static_cast<int>(m.right - m.left) + px(30), px(130)));
      total += widths.back() + (i ? gap : 0);
    }
    int x = r.left + (w - total) / 2;
    const int y = bottomEdge - chipH - px(8);
    for (size_t i = 0; i < widths.size(); ++i) {
      const RECT t{x, y, x + widths[i], y + chipH};
      Gdiplus::GraphicsPath path;
      RoundedPath(&path, t, chipH / 2);
      Gdiplus::SolidBrush fill(chipFill);
      g.FillPath(&fill, &path);
      Gdiplus::Pen pen(Rgb(accent, 110), 1.0f);
      g.DrawPath(&pen, &path);
      RECT tr = t;
      DrawTextW(hdc, names[i].c_str(), -1, &tr,
                DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
      x += widths[i] + gap;
    }
  }
  SelectObject(hdc, oldFont);
}

}  // namespace vibrium