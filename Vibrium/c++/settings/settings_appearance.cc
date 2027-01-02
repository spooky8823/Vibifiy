#include "settings/settings_appearance.h"
#include "../smooth_gdi.h"

#include <algorithm>
using std::min;
using std::max;
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <map>

#include <commdlg.h>

#include "icon_util.h"
#include "picture_cache.h"
#include "themed_dialog.h"
#include "tabbar.h"
#include "theme.h"

namespace vibrium {

using namespace settings;

namespace {

constexpr int kHitResetAccent = 506;

struct Pinned {
  const wchar_t* name;
  COLORREF color;
};
constexpr Pinned kPinned[20] = {
    {L"Blue", RGB(0, 120, 215)},     {L"Teal", RGB(0, 153, 102)},
    {L"Green", RGB(16, 124, 16)},    {L"Orange", RGB(232, 90, 35)},
    {L"Pink", RGB(190, 70, 160)},    {L"Purple", RGB(124, 58, 237)},
    {L"Crimson", RGB(200, 30, 60)},  {L"Gold", RGB(214, 158, 0)},
    {L"Cyan", RGB(0, 170, 200)},     {L"Indigo", RGB(63, 81, 181)},
    {L"Lime", RGB(110, 170, 20)},    {L"Magenta", RGB(214, 36, 150)},
    {L"Rose", RGB(232, 90, 120)},    {L"Coral", RGB(240, 100, 80)},
    {L"Mint", RGB(40, 190, 140)},    {L"Sky", RGB(60, 150, 235)},
    {L"Lavender", RGB(150, 120, 210)}, {L"Plum", RGB(140, 50, 110)},
    {L"Rust", RGB(170, 70, 30)},     {L"Slate", RGB(70, 100, 130)}};
constexpr int kPinnedCount = 20;

constexpr double kPillMs = 150.0;
constexpr double kFadeMs = 160.0;
constexpr ULONGLONG kPushMs = 33;  // how often the rest of the window follows a drag

double EaseOut(double t) {
  t = std::clamp(t, 0.0, 1.0);
  const double u = 1.0 - t;
  return 1.0 - u * u * u;
}

COLORREF Lerp(COLORREF a, COLORREF b, double t) {
  auto ch = [&](int x, int y) {
    return static_cast<int>(std::lround(x + (y - x) * t));
  };
  return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)),
             ch(GetBValue(a), GetBValue(b)));
}

void RgbToHsv(COLORREF c, double* h, double* s, double* v) {
  const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0,
               b = GetBValue(c) / 255.0;
  const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
  const double d = mx - mn;
  *v = mx;
  *s = mx <= 0.0 ? 0.0 : d / mx;
  if (d > 1e-6) {  // hue is only defined for coloured pixels
    double hue;
    if (mx == r) hue = std::fmod((g - b) / d, 6.0);
    else if (mx == g) hue = (b - r) / d + 2.0;
    else hue = (r - g) / d + 4.0;
    hue *= 60.0;
    if (hue < 0) hue += 360.0;
    *h = hue;
  }
}

COLORREF HsvToRgb(double h, double s, double v) {
  h = std::fmod(std::max(h, 0.0), 360.0);
  const double c = v * s;
  const double x = c * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
  const double m = v - c;
  double r = 0, g = 0, b = 0;
  if (h < 60) { r = c; g = x; }
  else if (h < 120) { r = x; g = c; }
  else if (h < 180) { g = c; b = x; }
  else if (h < 240) { g = x; b = c; }
  else if (h < 300) { r = x; b = c; }
  else { r = c; b = x; }
  auto to8 = [&](double q) { return static_cast<int>(std::lround((q + m) * 255.0)); };
  return RGB(to8(r), to8(g), to8(b));
}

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
    if (bitmap && w == width && h == height && bits) return true;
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
  void BlitWithDc(HDC dst, HDC mem, int x, int y) const {
    if (!bitmap || w <= 0 || h <= 0) return;
    HGDIOBJ old = SelectObject(mem, bitmap);
    BitBlt(dst, x, y, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
  }
  void Blit(HDC dst, int x, int y) const {
    if (!bitmap || w <= 0 || h <= 0) return;
    HDC mem = CreateCompatibleDC(dst);
    BlitWithDc(dst, mem, x, y);
    DeleteDC(mem);
  }
};

struct CardKey {
  COLORREF accent = 0;
  COLORREF bg = 0;
  int w = 0;
  int h = 0;
  int tint = 0;
  bool light = false;
  bool operator<(const CardKey& o) const {
    if (accent != o.accent) return accent < o.accent;
    if (bg != o.bg) return bg < o.bg;
    if (w != o.w) return w < o.w;
    if (h != o.h) return h < o.h;
    if (tint != o.tint) return tint < o.tint;
    return light < o.light;
  }
};

struct CustomThumbKey {
  std::string id;
  COLORREF bg = 0;
  int w = 0;
  int h = 0;
  bool operator<(const CustomThumbKey& o) const {
    if (id != o.id) return id < o.id;
    if (bg != o.bg) return bg < o.bg;
    if (w != o.w) return w < o.w;
    return h < o.h;
  }
};

struct AppearanceCacheState {
  std::map<CardKey, RoundedDib> cards;
  std::map<CustomThumbKey, RoundedDib> customThumbs;
  RoundedDib svDib;
  double svDibHue = -1.0;
  COLORREF svDibBg = 0;
  int svDibW = 0;
  int svDibH = 0;
  RoundedDib hueDib;
  COLORREF hueDibBg = 0;
  int hueDibW = 0;
  int hueDibH = 0;
  RoundedDib tintDib;
  COLORREF tintDibAccent = 0;
  COLORREF tintDibBg = 0;
  bool tintDibLight = false;
  int tintDibW = 0;
  int tintDibH = 0;
  void ClearCustomThumbs() {
    for (auto& kv : customThumbs) kv.second.Release();
    customThumbs.clear();
  }
};

AppearanceCacheState& AppearanceCache() {
  static AppearanceCacheState* state = new AppearanceCacheState();  // process lifetime
  return *state;
}

int Width(const RECT& r) { return static_cast<int>(r.right - r.left); }
int Height(const RECT& r) { return static_cast<int>(r.bottom - r.top); }

int TextWidth(HDC hdc, HFONT font, const wchar_t* text) {
  HGDIOBJ old = SelectObject(hdc, font);
  SIZE size{};
  GetTextExtentPoint32W(hdc, text, static_cast<int>(wcslen(text)), &size);
  SelectObject(hdc, old);
  return size.cx;
}

}  // namespace

std::filesystem::path AppearanceSection::ProfileRoot() { return Theme::profileDirectory; }

// ---- Showing / hiding --------------------------------------------------------

void AppearanceSection::OnShow(bool /*page_opened*/) {
  ReloadLook();
  pillPlaced_ = false;  // the pill appears under the current tab without sliding
  scrollY_ = 0;
  scrollPos_ = 0.0;
  scrollTargetY_ = 0;
  scrollAnimating_ = false;
  SyncPickerFromAccent();
  Arrange();
}

void AppearanceSection::OnHide() {
  if (fading_) {  // finish instantly so the saved accent is what was chosen
    fading_ = false;
    if (fadeIsReset_) Theme::ResetAccent(); else Theme::SetAccent(fadeTo_);
    PushNow();
  }
  if (drag_ == Drag::kSv || drag_ == Drag::kHue || drag_ == Drag::kTint) CaptureLost();
  scrollAnimating_ = false;
  host_->SetFrameTimer(false);
}

void AppearanceSection::ReloadLook() {
  look_ = ReadNewTabLook(ProfileRoot());
  AppearanceCache().ClearCustomThumbs();
  InvalidateNewTabPreviewCache();
  // Shortcut icons are fetched in the background when they are missing.
  std::vector<std::wstring> hosts;
  for (const auto& s : look_.shortcuts) {
    if (!s.host.empty()) hosts.push_back(s.host);
  }
  FaviconCache::Get().Request(hosts);
}

void AppearanceSection::Layout(const RECT& area) {
  width_ = area.right;
  height_ = area.bottom;
  Arrange();
}

// ---- Layout --------------------------------------------------------------------

int AppearanceSection::AddHit(const RECT& rect, int id) {
  RECT visible{};
  if (!IntersectRect(&visible, &rect, &clip_)) return 0;
  hits_.Add(visible, id);
  return id;
}

void AppearanceSection::Arrange() {
  if (width_ <= 0 || !host_) return;
  hits_.Clear();
  card_.clear();
  bgThumb_.clear();
  bgDelete_.clear();
  const PageFrame frame = MakePageFrame(width_);
  const SettingsFonts& f = fonts();
  title_ = frame.title;
  subtitle_ = frame.subtitle;
  const int mid = frame.cx + frame.cw / 2;

  // Navigation pill (fixed), centred.
  if (!metricsMeasured_) {
    HDC dc = GetDC(host_->window());
    const wchar_t* navNames[2] = {L"Colours", L"New Tab"};
    const wchar_t* optNames[2] = {L"New Tab Page with Icons", L"New Tab Page without Icons"};
    const wchar_t* bgTabNames[2] = {L"Default Vibrium Backgrounds", L"Custom Background"};
    for (int i = 0; i < 2; ++i) {
      navW_[i] = TextWidth(dc, f.ui, navNames[i]) + 50;
      optW_[i] = TextWidth(dc, f.ui, optNames[i]);
      bgW_[i] = TextWidth(dc, f.ui, bgTabNames[i]);
    }
    ReleaseDC(host_->window(), dc);
    metricsMeasured_ = true;
  }
  const int inner = navW_[0] + navW_[1] + 6;
  const int navTop = subtitle_.bottom + 18;
  navBox_ = RECT{mid - (inner + 12) / 2, navTop, mid + (inner + 12) / 2, navTop + 48};
  int x = navBox_.left + 6;
  hits_.Add(RECT{0, 0, 0, 0}, 0);  // keep the hit list non-empty
  for (int i = 0; i < 2; ++i) {
    navButton_[i] = RECT{x, navBox_.top + 6, x + navW_[i], navBox_.bottom - 6};
    hits_.Add(navButton_[i], kHitNav + i);
    x += navW_[i] + 6;
  }
  pillToX_ = navButton_[tab_].left;
  pillToW_ = navButton_[tab_].right - navButton_[tab_].left;
  if (!pillPlaced_) {
    pillX_ = pillToX_;
    pillW_ = pillToW_;
    pillPlaced_ = true;
    pillMoving_ = false;
  }

  // Everything below scrolls.
  clip_ = RECT{0, navBox_.bottom + 14, width_, std::max<int>(navBox_.bottom + 60, height_ - 6)};
  const int top = static_cast<int>(clip_.top) - scrollY_ + 8;
  const int colW = std::min(frame.cw, 900);
  const int left = mid - colW / 2;
  int y = top;

  if (tab_ == 0) {
    // Mode: dark / light / system.
    modeLabel_ = RECT{left, y, left + colW, y + 26};
    y += 34;
    const int gap = 12;
    const int mw = (std::min(colW, 660) - 2 * gap) / 3;
    for (int i = 0; i < 3; ++i) {
      modeButton_[i] = RECT{left + i * (mw + gap), y, left + i * (mw + gap) + mw, y + 54};
      AddHit(modeButton_[i], kHitMode + i);
    }
    y += 54 + 30;

    // Custom colour picker + draggable tint strength bar.
    svW_ = std::min(360, std::max(200, colW - 380));
    svH_ = 200;
    picker_ = RECT{left, y, left + colW, y + svH_ + 50};
    sv_ = RECT{picker_.left + 20, picker_.top + 25, picker_.left + 20 + svW_, picker_.top + 25 + svH_};
    hue_ = RECT{sv_.right + 16, sv_.top, sv_.right + 16 + 28, sv_.bottom};
    tint_ = RECT{hue_.right + 16, sv_.top, hue_.right + 16 + 28, sv_.bottom};
    tintLabel_ = RECT{tint_.left - 12, picker_.top + 4, tint_.right + 12, tint_.top - 3};
    tintPct_ = RECT{tint_.left - 14, tint_.bottom + 3, tint_.right + 14, picker_.bottom - 4};
    AddHit(sv_, kHitSv);
    AddHit(hue_, kHitHue);
    AddHit(tint_, kHitTint);
    const int sideLeft = tint_.right + 28;
    chip_ = RECT{sideLeft, sv_.top, sideLeft + 72, sv_.top + 72};
    hexRect_ = RECT{chip_.right + 16, sv_.top + 6, picker_.right - 20, sv_.top + 66};
    resetRect_ = RECT{sideLeft, sv_.bottom - 40, std::min<int>(sideLeft + 190, static_cast<int>(picker_.right) - 20), sv_.bottom};
    AddHit(resetRect_, kHitResetAccent);
    y = picker_.bottom + 30;

    // Pinned colours: miniature browsers, fitting as many per row as fit across the page.
    const int cgap = 16;
    constexpr int kCardBaseW = 260;
    const int perRow = std::max(1, (frame.cw + cgap) / (kCardBaseW + cgap));
    const int cw = (frame.cw - (perRow - 1) * cgap) / perRow;
    const int ch = cw * 60 / 100;
    pinnedLabel_ = RECT{frame.cx, y, frame.right, y + 26};
    y += 36;
    for (int i = 0; i < kPinnedCount; ++i) {
      const int col = i % perRow, row = i / perRow;
      const int rx = frame.cx + col * (cw + cgap);
      const int ry = y + row * (ch + 30 + cgap);
      const RECT r{rx, ry, rx + cw, ry + ch};
      card_.push_back(r);
      AddHit(r, kHitCard + i);
    }
    y += ((kPinnedCount + perRow - 1) / perRow) * (ch + 30 + cgap);
  } else {
    // New Tab: options, faithful preview, wallpaper picker.
    const int total = optW_[0] + optW_[1] + 34;
    int ox = mid - total / 2;
    for (int i = 0; i < 2; ++i) {
      option_[i] = RECT{ox, y, ox + optW_[i], y + 32};
      AddHit(RECT{option_[i].left - 6, option_[i].top, option_[i].right + 6, option_[i].bottom}, kHitOption + i);
      ox += optW_[i] + 34;
    }
    y += 32 + 16;
    const int pw = std::min(frame.cw, 1100);
    const int ph = pw * 924 / 1917;
    preview_ = RECT{mid - pw / 2, y, mid + pw / 2, y + ph};
    y += ph + 30;

    // Wallpaper picker.
    const int px = mid - pw / 2;
    bgLabel_ = RECT{px, y, px + pw, y + 26};
    y += 34;
    int tx = px;
    for (int i = 0; i < 2; ++i) {
      bgTabRect_[i] = RECT{tx, y, tx + bgW_[i], y + 32};
      AddHit(RECT{bgTabRect_[i].left - 6, bgTabRect_[i].top, bgTabRect_[i].right + 6, bgTabRect_[i].bottom}, kHitBgTab + i);
      tx += bgW_[i] + 34;
    }
    y += 32 + 18;
    const int gap = 16;
    const int perRow = pw >= 760 ? 4 : 3;
    const int tw = (pw - (perRow - 1) * gap) / perRow;
    const int th = tw * 9 / 16;
    const int count = bgTab_ == 0 ? static_cast<int>(DefaultBackgrounds().size()) : static_cast<int>(look_.saved.size());
    uploadRect_ = RECT{};
    emptyNote_ = RECT{};
    if (bgTab_ == 1) {
      uploadRect_ = RECT{px, y, px + 190, y + 42};
      AddHit(uploadRect_, kHitUpload);
      emptyNote_ = RECT{px + 206, y, px + pw, y + 42};
      y += 42 + 18;
    }
    for (int i = 0; i < count; ++i) {
      const int col = i % perRow, row = i / perRow;
      const RECT r{px + col * (tw + gap), y + row * (th + 30 + gap),
                   px + col * (tw + gap) + tw, y + row * (th + 30 + gap) + th};
      bgThumb_.push_back(r);
      if (bgTab_ == 1) {
        const RECT del{r.right - 34, r.top + 8, r.right - 8, r.top + 34};
        bgDelete_.push_back(del);
        AddHit(del, kHitBgDelete + i);  // first: wins over the thumbnail
        AddHit(r, kHitBgSaved + i);
      } else {
        AddHit(r, kHitBgDefault + i);
      }
    }
    if (count > 0) y += ((count + perRow - 1) / perRow) * (th + 30 + gap);
  }

  contentHeight_ = (y - top) + 24;
  const int viewH = static_cast<int>(clip_.bottom - clip_.top);
  const int maxScroll = std::max(0, contentHeight_ - viewH);
  if (scrollY_ > maxScroll) {  // content shrank
    scrollY_ = maxScroll;
    scrollPos_ = static_cast<double>(maxScroll);
    scrollTargetY_ = std::min(scrollTargetY_, maxScroll);
    Arrange();
  }
  if (scrollTargetY_ > maxScroll) scrollTargetY_ = maxScroll;
}

// ---- Scrolling -------------------------------------------------------------------

bool AppearanceSection::Thumb(RECT* out) const {
  const int view = static_cast<int>(clip_.bottom - clip_.top) - 8;
  if (view <= 0 || contentHeight_ <= view) return false;
  const int thumbHeight = std::max(32, view * view / contentHeight_);
  const int travel = view - thumbHeight;
  const int maxScroll = contentHeight_ - static_cast<int>(clip_.bottom - clip_.top);
  const int top = static_cast<int>(clip_.top) + 4 + (maxScroll > 0 ? travel * scrollY_ / maxScroll : 0);
  *out = RECT{width_ - kScrollbarWidth - 6, top, width_ - 6, top + thumbHeight};
  return true;
}

void AppearanceSection::ScrollBy(int delta) {
  const int view = static_cast<int>(clip_.bottom - clip_.top);
  const int maxScroll = std::max(0, contentHeight_ - view);
  const int next = std::clamp(scrollY_ + delta, 0, maxScroll);
  if (next == scrollY_) return;
  scrollY_ = next;
  scrollPos_ = static_cast<double>(next);
  scrollTargetY_ = next;
  scrollAnimating_ = false;
  Arrange();
  const RECT dirty{0, clip_.top, width_, height_};
  RepaintRect(dirty);
}

void AppearanceSection::MouseWheel(int notches) {
  const int view = static_cast<int>(clip_.bottom - clip_.top);
  const int maxScroll = std::max(0, contentHeight_ - view);
  const int nextTarget = std::clamp(scrollTargetY_ - notches * 100, 0, maxScroll);
  if (nextTarget == scrollTargetY_ && !scrollAnimating_) return;
  scrollTargetY_ = nextTarget;
  scrollAnimating_ = true;
  scrollLastTick_ = GetTickCount64();
  host_->SetFrameTimer(true);
}

bool AppearanceSection::KeyDown(WPARAM key) {
  const int view = static_cast<int>(clip_.bottom - clip_.top);
  const int maxScroll = std::max(0, contentHeight_ - view);
  const int page = std::max(60, view - 60);
  int delta = 0;
  switch (key) {
    case VK_UP: delta = -80; break;
    case VK_DOWN: delta = 80; break;
    case VK_PRIOR: delta = -page; break;
    case VK_NEXT: delta = page; break;
    case VK_HOME: delta = -maxScroll; break;
    case VK_END: delta = maxScroll; break;
    default: return false;
  }
  const int nextTarget = std::clamp(scrollTargetY_ + delta, 0, maxScroll);
  if (nextTarget != scrollTargetY_ || scrollAnimating_) {
    scrollTargetY_ = nextTarget;
    scrollAnimating_ = true;
    scrollLastTick_ = GetTickCount64();
    host_->SetFrameTimer(true);
  }
  return true;
}

// ---- Behaviour ------------------------------------------------------------------

void AppearanceSection::SelectTab(int tab) {
  if (tab == tab_) return;
  tab_ = tab;
  scrollY_ = 0;
  scrollPos_ = 0.0;
  scrollTargetY_ = 0;
  scrollAnimating_ = false;
  Arrange();  // sets pillToX_/pillToW_
  pillFromX_ = pillX_;
  pillFromW_ = pillW_;
  pillStart_ = GetTickCount64();
  pillMoving_ = true;
  host_->SetFrameTimer(true);
  RepaintContent();
}

void AppearanceSection::SetMode(int mode) {
  if (mode == Theme::themeMode) return;
  Theme::SetThemeMode(mode);
  TabBar::SetAccentColor(Theme::Accent());
  host_->NotifyAccentChanged(Theme::Accent());  // the main window re-reads its colours
  host_->RepaintEverything();
}

void AppearanceSection::SetShortcutIcons(bool on) {
  look_.shortcutIcons = on;
  WriteShortcutIcons(ProfileRoot(), on);  // for pages opened later
  host_->NotifyShortcutIcons(on);         // for pages that are open now
  RepaintContent();
}

void AppearanceSection::ChooseDefaultBackground(int index) {
  const auto& list = DefaultBackgrounds();
  if (index < 0 || index >= static_cast<int>(list.size())) return;
  std::wstring error;
  if (!UseDefaultBackground(ProfileRoot(), list[static_cast<size_t>(index)].first, &error)) {
    Flash(error);
    return;
  }
  ReloadLook();
  host_->ReloadNewTabPages();
  Arrange();
  RepaintContent();
}

void AppearanceSection::ChooseSavedBackground(int index) {
  if (index < 0 || index >= static_cast<int>(look_.saved.size())) return;
  std::wstring error;
  if (!UseSavedBackground(ProfileRoot(), look_.saved[static_cast<size_t>(index)].id, &error)) {
    Flash(error);
    return;
  }
  ReloadLook();
  host_->ReloadNewTabPages();
  Arrange();
  RepaintContent();
}

void AppearanceSection::UploadBackground() {
  wchar_t file[MAX_PATH * 2]{};
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = host_->window();
  dialog.lpstrFilter = L"Pictures (png, jpg, bmp, gif, webp)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp\0";
  dialog.lpstrFile = file;
  dialog.nMaxFile = static_cast<DWORD>(std::size(file));
  dialog.lpstrTitle = L"Choose a new-tab background";
  dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
  if (!GetOpenFileNameW(&dialog)) return;  // cancelled
  std::wstring error;
  if (!AddSavedBackground(ProfileRoot(), file, &error)) {
    Flash(error);
    return;
  }
  ReloadLook();
  host_->ReloadNewTabPages();
  Flash(L"Background added.");
  Arrange();
  RepaintContent();
}

void AppearanceSection::DeleteSavedBackground(int index) {
  if (index < 0 || index >= static_cast<int>(look_.saved.size())) return;
  const NewTabLook::Saved saved = look_.saved[static_cast<size_t>(index)];
  DialogSpec spec;
  spec.title = L"Remove background";
  spec.message = L"Remove this picture from your saved backgrounds?";
  spec.hint = saved.name;
  spec.okLabel = L"Remove";
  spec.dangerous = true;
  if (!ShowThemedDialog(host_->window(), Theme::Accent(), &spec)) return;
  std::wstring error;
  if (!RemoveSavedBackground(ProfileRoot(), saved.id, &error)) {
    Flash(error);
    return;
  }
  ReloadLook();
  host_->ReloadNewTabPages();
  Arrange();
  RepaintContent();
}

COLORREF AppearanceSection::PickerColour() const { return HsvToRgb(h_, s_, v_); }

void AppearanceSection::SyncPickerFromAccent() {
  double h = h_, s = s_, v = v_;
  RgbToHsv(Theme::Accent(), &h, &s, &v);
  h_ = h; s_ = s; v_ = v;
}

void AppearanceSection::ApplyLive(COLORREF color) {
  Theme::accent = color;
  Theme::manual = true;
  Theme::NotifyPaletteChanged();
  TabBar::SetAccentColor(color);
}

void AppearanceSection::PushNow() {
  lastPush_ = GetTickCount64();
  pendingPush_ = false;
  host_->NotifyAccentChanged(Theme::Accent());
  host_->RepaintEverything();
}

void AppearanceSection::PushThrottled() {
  if (GetTickCount64() - lastPush_ >= kPushMs) {
    PushNow();
  } else {
    pendingPush_ = true;  // OnFrame() flushes it
    host_->SetFrameTimer(true);
    RepaintContent();
  }
}

void AppearanceSection::FadeAccentTo(COLORREF target, bool reset) {
  fadeFrom_ = Theme::Accent();
  fadeTo_ = target;
  fadeIsReset_ = reset;
  fadeStart_ = GetTickCount64();
  fading_ = true;
  host_->SetFrameTimer(true);
}

void AppearanceSection::StopFrameTimerIfIdle() {
  if (!pillMoving_ && !fading_ && !pendingPush_ && !scrollAnimating_) host_->SetFrameTimer(false);
}

void AppearanceSection::OnFrame() {
  const ULONGLONG now = GetTickCount64();
  bool repaintAll = false;
  bool repaintPill = false;
  bool repaintScroll = false;
  if (scrollAnimating_) {
    const double diff = scrollTargetY_ - scrollPos_;
    if (std::fabs(diff) < 0.75) {
      scrollPos_ = static_cast<double>(scrollTargetY_);
      scrollAnimating_ = false;
    } else {
      const double dt = std::clamp(static_cast<double>(now - scrollLastTick_), 1.0, 50.0);
      const double k = 1.0 - std::exp(-dt / 45.0);
      scrollPos_ += diff * k;
    }
    scrollLastTick_ = now;
    const int nextY = static_cast<int>(std::lround(scrollPos_));
    if (nextY != scrollY_) {
      scrollY_ = nextY;
      Arrange();
      repaintScroll = true;
    }
  }
  if (pillMoving_) {
    const double t = static_cast<double>(now - pillStart_) / kPillMs;
    const double e = EaseOut(t);
    pillX_ = pillFromX_ + (pillToX_ - pillFromX_) * e;
    pillW_ = pillFromW_ + (pillToW_ - pillFromW_) * e;
    if (t >= 1.0) pillMoving_ = false;
    repaintPill = true;
  }
  if (fading_) {
    const double t = static_cast<double>(now - fadeStart_) / kFadeMs;
    if (t >= 1.0) {
      fading_ = false;
      if (fadeIsReset_) Theme::ResetAccent(); else Theme::SetAccent(fadeTo_);
      TabBar::SetAccentColor(Theme::Accent());
      SyncPickerFromAccent();
      PushNow();
    } else {
      ApplyLive(Lerp(fadeFrom_, fadeTo_, EaseOut(t)));
      SyncPickerFromAccent();
      PushThrottled();
    }
    repaintAll = true;
  }
  if (pendingPush_ && now - lastPush_ >= kPushMs) PushNow();
  if (FaviconCache::Get().TakeUpdated()) {
    InvalidateNewTabPreviewCache();
    repaintAll = true;  // icons arrived
  }
  if (repaintAll) {
    RepaintContent();
  } else {
    if (repaintPill) RepaintRect(Inflated(navBox_, 4, 4));
    if (repaintScroll) {
      const RECT dirty{0, clip_.top, width_, height_};
      RepaintRect(dirty);
    }
  }
  StopFrameTimerIfIdle();
}

void AppearanceSection::UpdateFromMouse(int x, int y) {
  if (drag_ == Drag::kSv) {
    s_ = std::clamp(static_cast<double>(x - sv_.left) / std::max(1, Width(sv_) - 1), 0.0, 1.0);
    v_ = 1.0 - std::clamp(static_cast<double>(y - sv_.top) / std::max(1, Height(sv_) - 1), 0.0, 1.0);
    ApplyLive(PickerColour());
  } else if (drag_ == Drag::kHue) {
    h_ = std::clamp(static_cast<double>(y - hue_.top) / std::max(1, Height(hue_) - 1), 0.0, 1.0) * 359.99;
    ApplyLive(PickerColour());
  } else if (drag_ == Drag::kTint) {
    const double frac = 1.0 - std::clamp(static_cast<double>(y - tint_.top) / std::max(1, Height(tint_) - 1), 0.0, 1.0);
    const int strength = std::clamp(static_cast<int>(std::lround(1.0 + frac * 99.0)), 1, 100);
    Theme::ApplyTintStrengthLive(strength);
    TabBar::SetAccentColor(Theme::Accent());
  } else {
    return;
  }
  PushThrottled();
}

bool AppearanceSection::MouseDown(int x, int y) {
  RECT thumb{};
  if (Thumb(&thumb) && InRect(Inflated(thumb, 4, 0), x, y)) {
    drag_ = Drag::kScroll;
    scrollAnimating_ = false;
    dragStartY_ = y;
    dragStartScroll_ = scrollY_;
    return true;
  }
  if (tab_ == 0 && InRect(clip_, x, y) && (InRect(sv_, x, y) || InRect(hue_, x, y) || InRect(tint_, x, y))) {
    fading_ = false;  // the user took over
    if (InRect(sv_, x, y)) drag_ = Drag::kSv;
    else if (InRect(hue_, x, y)) drag_ = Drag::kHue;
    else drag_ = Drag::kTint;
    UpdateFromMouse(x, y);
    return true;  // capture the mouse: the drag continues outside the control
  }
  return SettingsSection::MouseDown(x, y);
}

void AppearanceSection::MouseMove(int x, int y) {
  if (drag_ == Drag::kScroll) {
    RECT thumb{};
    if (!Thumb(&thumb)) return;
    const int view = static_cast<int>(clip_.bottom - clip_.top) - 8;
    const int travel = view - Height(thumb);
    if (travel <= 0) return;
    const int maxScroll = contentHeight_ - static_cast<int>(clip_.bottom - clip_.top);
    ScrollBy(dragStartScroll_ + (y - dragStartY_) * maxScroll / travel - scrollY_);
    return;
  }
  if (drag_ != Drag::kNone) {
    UpdateFromMouse(x, y);
    return;
  }
  SettingsSection::MouseMove(x, y);
}

void AppearanceSection::MouseUp(int x, int y) {
  if (drag_ == Drag::kScroll) {
    drag_ = Drag::kNone;
    RepaintContent();
    return;
  }
  if (drag_ != Drag::kNone) {
    UpdateFromMouse(x, y);
    CaptureLost();
    return;
  }
  SettingsSection::MouseUp(x, y);
}

void AppearanceSection::CaptureLost() {
  if (drag_ == Drag::kScroll) {
    drag_ = Drag::kNone;
    return;
  }
  if (drag_ == Drag::kNone) return;
  const Drag finished = drag_;
  drag_ = Drag::kNone;
  if (finished == Drag::kTint) {
    Theme::SetTintStrength(Theme::tintStrength);  // save the tint strength
  } else {
    Theme::SetAccent(PickerColour());  // save the colour that was picked
  }
  TabBar::SetAccentColor(Theme::Accent());
  PushNow();
  RepaintContent();
}

void AppearanceSection::OnClick(int id) {
  if (id >= kHitNav && id < kHitNav + 2) { SelectTab(id - kHitNav); return; }
  if (id >= kHitMode && id < kHitMode + 3) {
    static const int modes[3] = {1, 2, 0};  // Dark, Light, System default
    SetMode(modes[id - kHitMode]);
    return;
  }
  if (id == kHitOption || id == kHitOption + 1) { SetShortcutIcons(id == kHitOption); return; }
  if (id >= kHitCard && id < kHitCard + kPinnedCount) { FadeAccentTo(kPinned[id - kHitCard].color, false); return; }
  if (id == kHitResetAccent) { FadeAccentTo(Theme::ProfileDefaultAccent(), true); return; }
  if (id == kHitBgTab || id == kHitBgTab + 1) {
    bgTab_ = id - kHitBgTab;
    scrollY_ = 0;
    scrollPos_ = 0.0;
    scrollTargetY_ = 0;
    scrollAnimating_ = false;
    Arrange();
    RepaintContent();
    return;
  }
  if (id >= kHitBgDefault && id < kHitBgDefault + 15) { ChooseDefaultBackground(id - kHitBgDefault); return; }
  if (id == kHitUpload) { UploadBackground(); return; }
  if (id >= kHitBgSaved && id < kHitBgSaved + 100) { ChooseSavedBackground(id - kHitBgSaved); return; }
  if (id >= kHitBgDelete && id < kHitBgDelete + 100) { DeleteSavedBackground(id - kHitBgDelete); return; }
}

// ---- Painting ---------------------------------------------------------------------

void AppearanceSection::BuildSvPixels() {
  const int w = std::max(1, Width(sv_));
  const int h = std::max(1, Height(sv_));
  if (svHue_ == h_ && svW_ == w && svH_ == h && !svPixels_.empty()) return;
  svW_ = w;
  svH_ = h;
  svHue_ = h_;
  svPixels_.resize(static_cast<size_t>(w) * h);
  for (int y = 0; y < h; ++y) {
    const double v = 1.0 - static_cast<double>(y) / std::max(1, h - 1);
    for (int x = 0; x < w; ++x) {
      const double s = static_cast<double>(x) / std::max(1, w - 1);
      const COLORREF c = HsvToRgb(h_, s, v);
      svPixels_[static_cast<size_t>(y) * w + x] =
          0xFF000000u | (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
    }
  }
}

// A tiny browser window in the accent `acc`, rendered once into a cached
// anti-aliased rounded-corner DIB and blitted on subsequent paints.
void AppearanceSection::PaintMiniBrowser(HDC hdc, const RECT& r, COLORREF acc, bool selected, bool hover) {
  const bool light = Theme::IsLight();
  const int w = Width(r), h = Height(r);
  if (w <= 0 || h <= 0) return;

  const CardKey key{acc, kBg, w, h, Theme::tintStrength, light};
  auto& cache = AppearanceCache().cards;
  auto it = cache.find(key);
  if (it == cache.end()) {
    if (cache.size() > static_cast<size_t>(kPinnedCount * 2)) {
      for (auto& kv : cache) kv.second.Release();
      cache.clear();
    }
    RoundedDib dib;
    if (!dib.Create(hdc, w, h)) return;
    const COLORREF pageBg = Theme::TintedFor(acc, RGB(18, 18, 20), 18);
    const COLORREF pill = Theme::TintedFor(acc, RGB(35, 35, 39), 30);
    const int barTint = std::clamp(8 + Theme::tintStrength * 58 / 100, 8, 85);
    const COLORREF barBg = Theme::Mix(light ? RGB(240, 240, 244) : RGB(0, 0, 0), acc, barTint);
    const COLORREF ink = light ? RGB(28, 26, 38) : RGB(238, 238, 238);
    const int stripH = h * 20 / 100;
    const int toolH = h * 17 / 100;
    const int tabX = w * 4 / 100, tabW = w * 34 / 100;

    HDC mem = CreateCompatibleDC(hdc);
    HGDIOBJ oldBmp = SelectObject(mem, dib.bitmap);
    {
      Gdiplus::Graphics g(mem);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      // Tab strip.
      Gdiplus::SolidBrush strip(Rgb(barBg));
      g.FillRectangle(&strip, Gdiplus::Rect(0, 0, w, stripH));
      // Active tab merges into the toolbar.
      Gdiplus::PointF tab[4] = {
          {static_cast<float>(tabX - stripH / 3), static_cast<float>(stripH)},
          {static_cast<float>(tabX + stripH / 4), 3.0f},
          {static_cast<float>(tabX + tabW - stripH / 4), 3.0f},
          {static_cast<float>(tabX + tabW + stripH / 3), static_cast<float>(stripH)}};
      Gdiplus::SolidBrush tabFill(Rgb(pageBg));
      g.FillPolygon(&tabFill, tab, 4);
      Gdiplus::Pen tabEdge(Rgb(Theme::Mix(pageBg, acc, 60)), 1.5f);
      g.DrawLines(&tabEdge, tab, 4);
      // "+" button.
      Gdiplus::Pen plus(Rgb(ink, 200), 1.5f);
      const int px = tabX + tabW + stripH, py = stripH / 2;
      g.DrawLine(&plus, px - 4, py, px + 4, py);
      g.DrawLine(&plus, px, py - 4, px, py + 4);
      // Window buttons.
      for (int i = 0; i < 3; ++i) {
        const int bx = w - 14 - i * 16, by = stripH / 2;
        if (i == 0) { g.DrawLine(&plus, bx - 3, by - 3, bx + 3, by + 3); g.DrawLine(&plus, bx - 3, by + 3, bx + 3, by - 3); }
        else if (i == 1) g.DrawRectangle(&plus, bx - 3, by - 3, 6, 6);
        else g.DrawLine(&plus, bx - 3, by, bx + 3, by);
      }
      // Toolbar.
      Gdiplus::SolidBrush tool(Rgb(pageBg));
      g.FillRectangle(&tool, Gdiplus::Rect(0, stripH, w, toolH));
      const RECT pillR{w * 17 / 100, stripH + 4, w - w * 8 / 100, stripH + toolH - 4};
      Gdiplus::GraphicsPath pillPath;
      RoundedPath(&pillPath, pillR, Height(pillR) / 2);
      Gdiplus::SolidBrush pillFill(Rgb(pill));
      g.FillPath(&pillFill, &pillPath);
      for (int i = 0; i < 4; ++i) {  // back / home / reload / forward as dots in the accent
        Gdiplus::SolidBrush dot(Rgb(acc));
        g.FillEllipse(&dot, 10 + i * 12, stripH + toolH / 2 - 3, 6, 6);
      }
      // Page.
      const RECT page{0, stripH + toolH, w, h};
      Gdiplus::SolidBrush pageFill(Rgb(Theme::Mix(RGB(7, 16, 27), acc, 8)));
      g.FillRectangle(&pageFill, Gdiplus::Rect(page.left, page.top, Width(page), Height(page)));
      Gdiplus::GraphicsPath glow;
      glow.AddEllipse(page.left - Width(page) / 8, page.top + Height(page) / 2, Width(page) * 5 / 4, Height(page));
      Gdiplus::PathGradientBrush glowBrush(&glow);
      glowBrush.SetCenterPoint(Gdiplus::Point(page.left + Width(page) / 2, page.bottom));
      glowBrush.SetCenterColor(Rgb(acc, 230));
      const Gdiplus::Color edge = Rgb(acc, 0);
      int count = 1;
      glowBrush.SetSurroundColors(&edge, &count);
      g.FillRectangle(&glowBrush, Gdiplus::Rect(page.left, page.top, Width(page), Height(page)));
      // Search bar and shortcut circles.
      const RECT bar{page.left + Width(page) * 22 / 100, page.top + Height(page) * 30 / 100,
                     page.right - Width(page) * 22 / 100, page.top + Height(page) * 30 / 100 + std::max(8, Height(page) / 7)};
      Gdiplus::GraphicsPath barPath;
      RoundedPath(&barPath, bar, Height(bar) / 2);
      Gdiplus::SolidBrush barFill(Gdiplus::Color(70, 255, 255, 255));
      g.FillPath(&barFill, &barPath);
      Gdiplus::Pen barEdge(Rgb(acc), 1.0f);
      g.DrawPath(&barEdge, &barPath);
      for (int i = 0; i < 5; ++i) {
        Gdiplus::SolidBrush circle(Gdiplus::Color(80, 255, 255, 255));
        const int d = std::max(8, Height(page) / 9);
        g.FillEllipse(&circle, page.left + Width(page) * 22 / 100 + i * (Width(page) * 56 / 100 / 4) - d / 2,
                      page.bottom - Height(page) * 28 / 100, d, d);
      }
    }
    // The app icon and title in the active tab, as in the real tab strip.
    const int icon = std::max(10, stripH - 8);
    DrawIconPicture(mem, L"appicon.png", RECT{tabX + 6, (stripH - icon) / 2 + 1, tabX + 6 + icon, (stripH - icon) / 2 + 1 + icon});
    HFONT tiny = CreateFontW(-std::max(8, stripH * 45 / 100), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ old = SelectObject(mem, tiny);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, ink);
    RECT label{tabX + 8 + icon, 2, tabX + tabW - 4, stripH};
    DrawTextW(mem, L"New Tab", -1, &label, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(mem, old);
    DeleteObject(tiny);

    GdiFlush();
    ApplyRoundedBg(dib.bits, w, h, 10.0f, kBg);
    SelectObject(mem, oldBmp);
    DeleteDC(mem);
    it = cache.emplace(key, dib).first;
  }

  it->second.Blit(hdc, r.left, r.top);

  const int stripH = h * 20 / 100;
  Gdiplus::Graphics g(hdc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const float pw = selected ? 3.0f : (hover ? 2.0f : 1.0f);
  const float half = pw * 0.5f;
  Gdiplus::GraphicsPath outline;
  RoundedPathF(&outline, Gdiplus::RectF(r.left + half, r.top + half, w - pw, h - pw), std::max(1.0f, 10.0f - half));
  Gdiplus::Pen border(selected ? Rgb(RGB(255, 255, 255)) : (hover ? Rgb(acc) : Rgb(kBorderStrong)), pw);
  g.DrawPath(&border, &outline);
  if (selected) {  // check badge
    const int bx = r.right - 24, by = r.top + stripH + 8;
    Gdiplus::SolidBrush badge(Rgb(RGB(255, 255, 255)));
    g.FillEllipse(&badge, bx - 2, by - 2, 20, 20);
    Gdiplus::Pen tick(Rgb(acc), 2.0f);
    g.DrawLine(&tick, bx + 3, by + 8, bx + 7, by + 12);
    g.DrawLine(&tick, bx + 7, by + 12, bx + 14, by + 4);
  }
}

void AppearanceSection::Paint(HDC hdc) {
  const SettingsFonts& f = fonts();
  const COLORREF accent = Theme::Accent();
  EnsureGdiplus();
  DrawLabel(hdc, L"Appearance", title_, f.title, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
  DrawLabel(hdc, L"Make Vibrium look like yours.", subtitle_, f.ui, kMuted, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);

  // Pill navigation with its sliding highlight.
  {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath box;
    RoundedPath(&box, navBox_, Height(navBox_) / 2);
    Gdiplus::SolidBrush fill(Rgb(Theme::Mix(kBg, accent, 10)));
    g.FillPath(&fill, &box);
    Gdiplus::Pen pen(Rgb(Theme::Mix(kBg, accent, 25)), 1.0f);
    g.DrawPath(&pen, &box);
    const RECT pill{static_cast<LONG>(std::lround(pillX_)), navBox_.top + 6,
                    static_cast<LONG>(std::lround(pillX_ + pillW_)), navBox_.bottom - 6};
    Gdiplus::GraphicsPath pillPath;
    RoundedPath(&pillPath, pill, Height(pill) / 2);
    Gdiplus::SolidBrush pillFill(Rgb(accent));
    g.FillPath(&pillFill, &pillPath);
  }
  const wchar_t* navNames[2] = {L"Colours", L"New Tab"};
  for (int i = 0; i < 2; ++i) {
    const bool active = tab_ == i;
    const bool hover = hoverId_ == kHitNav + i;
    DrawLabel(hdc, navNames[i], navButton_[i], f.ui, (active || hover) ? RGB(255, 255, 255) : kMuted,
              DT_SINGLELINE | DT_CENTER | DT_VCENTER);
  }

  // The scrolling area.
  const int saved = SaveDC(hdc);
  IntersectClipRect(hdc, clip_.left, clip_.top, clip_.right, clip_.bottom);
  auto underlined = [&](const wchar_t* text, const RECT& rc, bool active, bool hover) {
    DrawLabel(hdc, text, rc, f.ui, (active || hover) ? kText : kMuted, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    if (active || hover) {
      const RECT line{rc.left, rc.bottom - 2, rc.right, rc.bottom};
      HBRUSH b = CreateSolidBrush(active ? accent : Theme::Mix(kBg, accent, 60));
      FillRect(hdc, &line, b);
      DeleteObject(b);
    }
  };

  if (tab_ == 1) {
    const wchar_t* optNames[2] = {L"New Tab Page with Icons", L"New Tab Page without Icons"};
    for (int i = 0; i < 2; ++i) underlined(optNames[i], option_[i], look_.shortcutIcons == (i == 0), hoverId_ == kHitOption + i);
    DrawNewTabPreview(hdc, preview_, look_, accent);

    DrawLabel(hdc, L"Background", bgLabel_, f.brand, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    const wchar_t* bgNames[2] = {L"Default Vibrium Backgrounds", L"Custom Background"};
    for (int i = 0; i < 2; ++i) underlined(bgNames[i], bgTabRect_[i], bgTab_ == i, hoverId_ == kHitBgTab + i);

    if (bgTab_ == 1) {
      FillRound(hdc, uploadRect_, 12, hoverId_ == kHitUpload ? Theme::Mix(accent, RGB(255, 255, 255), 14) : accent, accent);
      DrawLabel(hdc, L"Upload image...", uploadRect_, f.ui, RGB(255, 255, 255), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
      DrawLabel(hdc, look_.saved.empty() ? L"No saved pictures yet. Uploaded pictures are shrunk to fit 1920 x 1080."
                                          : L"Click a picture to use it. Uploaded pictures are shrunk to fit 1920 x 1080.",
                emptyNote_, f.label, kMuted, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    }
    for (size_t i = 0; i < bgThumb_.size(); ++i) {
      const RECT& r = bgThumb_[i];
      if (r.bottom < clip_.top || r.top > clip_.bottom) continue;
      bool selected = false;
      std::wstring name;
      if (bgTab_ == 0) {
        const auto& entry = DefaultBackgrounds()[i];
        DrawDefaultBackground(hdc, r, entry.first, accent, 12);
        name = entry.second;
        selected = look_.wallpaper != NewTabLook::Wallpaper::kImage &&
                   (look_.wallpaper == NewTabLook::Wallpaper::kGradient
                        ? entry.first == look_.defaultId
                        : entry.first == "accent-wave");
      } else {
        const NewTabLook::Saved& s = look_.saved[i];
        const int tw = Width(r), th = Height(r);
        if (tw > 0 && th > 0) {
          const CustomThumbKey key{s.id, kBg, tw, th};
          auto& thumbs = AppearanceCache().customThumbs;
          auto it = thumbs.find(key);
          if (it == thumbs.end()) {
            RoundedDib dib;
            if (dib.Create(hdc, tw, th)) {
              HDC mem = CreateCompatibleDC(hdc);
              HGDIOBJ oldBmp = SelectObject(mem, dib.bitmap);
              DrawPictureRect(mem, s.key, RECT{0, 0, tw, th});
              GdiFlush();
              ApplyRoundedBg(dib.bits, tw, th, 12.0f, kBg);
              SelectObject(mem, oldBmp);
              DeleteDC(mem);
              it = thumbs.emplace(key, dib).first;
            }
          }
          if (it != thumbs.end()) it->second.Blit(hdc, r.left, r.top);
        }
        name = s.name;
        selected = s.id == look_.activeCustomId;
      }
      Gdiplus::Graphics g(hdc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      const bool hover = hoverId_ == (bgTab_ == 0 ? kHitBgDefault : kHitBgSaved) + static_cast<int>(i);
      const float pw = selected ? 3.0f : 1.0f;
      const float half = pw * 0.5f;
      Gdiplus::GraphicsPath outline;
      RoundedPathF(&outline, Gdiplus::RectF(r.left + half, r.top + half, Width(r) - pw, Height(r) - pw), std::max(1.0f, 12.0f - half));
      Gdiplus::Pen border(selected ? Rgb(accent) : (hover ? Rgb(RGB(255, 255, 255), 200) : Rgb(kBorderStrong)), pw);
      g.DrawPath(&border, &outline);
      if (selected) {
        Gdiplus::SolidBrush badge(Rgb(accent));
        g.FillEllipse(&badge, r.left + 8, r.top + 8, 22, 22);
        Gdiplus::Pen tick(Gdiplus::Color(255, 255, 255, 255), 2.2f);
        const int tl = static_cast<int>(r.left), tt = static_cast<int>(r.top);
        g.DrawLine(&tick, tl + 14, tt + 19, tl + 18, tt + 23);
        g.DrawLine(&tick, tl + 18, tt + 23, tl + 25, tt + 14);
      }
      if (bgTab_ == 1) {
        const RECT& del = bgDelete_[i];
        const bool dh = hoverId_ == kHitBgDelete + static_cast<int>(i);
        Gdiplus::SolidBrush back(Gdiplus::Color(dh ? 235 : 170, dh ? 220 : 20, dh ? 40 : 20, dh ? 70 : 24));
        g.FillEllipse(&back, del.left, del.top, Width(del), Height(del));
        Gdiplus::Pen x(Gdiplus::Color(255, 255, 255, 255), 2.0f);
        const int dl = static_cast<int>(del.left), dt = static_cast<int>(del.top);
        const int dr = static_cast<int>(del.right), db = static_cast<int>(del.bottom);
        g.DrawLine(&x, dl + 8, dt + 8, dr - 8, db - 8);
        g.DrawLine(&x, dr - 8, dt + 8, dl + 8, db - 8);
      }
      DrawLabel(hdc, name, RECT{r.left, r.bottom + 6, r.right, r.bottom + 26}, f.label, selected ? kText : kMuted,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    }
  } else {
    // ---- Colours ----
    DrawLabel(hdc, L"Mode", modeLabel_, f.brand, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    const wchar_t* modeNames[3] = {L"Dark", L"Light", L"System default"};
    static const int modeOf[3] = {1, 2, 0};
    for (int i = 0; i < 3; ++i) {
      const bool selected = Theme::themeMode == modeOf[i];
      const bool hover = hoverId_ == kHitMode + i;
      const RECT& b = modeButton_[i];
      FillRound(hdc, b, 14, selected ? Theme::Mix(kPanel, accent, 22) : (hover ? kPanel2 : kPanel),
                selected ? accent : kBorder, selected ? 2 : 1);
      // A small glyph: moon, sun or monitor.
      Gdiplus::Graphics g(hdc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      const int gx = b.left + 30, gy = (b.top + b.bottom) / 2;
      const COLORREF glyph = selected ? accent : kMuted;
      Gdiplus::Pen pen(Rgb(glyph), 2.0f);
      Gdiplus::SolidBrush brush(Rgb(glyph));
      if (i == 0) {
        g.FillEllipse(&brush, gx - 9, gy - 9, 18, 18);
        Gdiplus::SolidBrush cut(Rgb(selected ? Theme::Mix(kPanel, accent, 22) : (hover ? kPanel2 : kPanel)));
        g.FillEllipse(&cut, gx - 3, gy - 12, 16, 16);
      } else if (i == 1) {
        g.FillEllipse(&brush, gx - 6, gy - 6, 12, 12);
        for (int k = 0; k < 8; ++k) {
          const double a = k * 3.14159265 / 4;
          g.DrawLine(&pen, gx + static_cast<int>(std::cos(a) * 9), gy + static_cast<int>(std::sin(a) * 9),
                     gx + static_cast<int>(std::cos(a) * 12), gy + static_cast<int>(std::sin(a) * 12));
        }
      } else {
        g.DrawRectangle(&pen, gx - 11, gy - 9, 22, 15);
        g.DrawLine(&pen, gx - 5, gy + 11, gx + 5, gy + 11);
        g.DrawLine(&pen, gx, gy + 6, gx, gy + 11);
      }
      DrawLabel(hdc, modeNames[i], RECT{b.left + 58, b.top, b.right - 10, b.bottom}, f.ui, selected ? kText : kMuted,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }

    // Picker card.
    FillRound(hdc, picker_, 14, kPanel, kBorder);
    BuildSvPixels();
    AppearanceCacheState& pcache = AppearanceCache();
    if (pcache.svDib.w != svW_ || pcache.svDib.h != svH_ || !pcache.svDib.bitmap) {
      pcache.svDib.Create(hdc, svW_, svH_);
    }
    if (pcache.svDib.bits &&
        (pcache.svDibHue != svHue_ || pcache.svDibBg != kPanel ||
         pcache.svDibW != svW_ || pcache.svDibH != svH_)) {
      const size_t count = static_cast<size_t>(svW_) * svH_;
      memcpy(pcache.svDib.bits, svPixels_.data(), count * sizeof(uint32_t));
      ApplyRoundedBg(pcache.svDib.bits, svW_, svH_, 10.0f, kPanel);
      pcache.svDibHue = svHue_;
      pcache.svDibBg = kPanel;
      pcache.svDibW = svW_;
      pcache.svDibH = svH_;
    }
    const int curHueW = std::max(1, Width(hue_));
    const int curHueH = std::max(1, Height(hue_));
    if (huePixels_.empty() || hueH_ != curHueH || hueW_ != curHueW) {
      hueW_ = curHueW;
      hueH_ = curHueH;
      huePixels_.resize(static_cast<size_t>(hueW_) * hueH_);
      for (int y = 0; y < hueH_; ++y) {
        const COLORREF c = HsvToRgb(359.99 * y / std::max(1, hueH_ - 1), 1.0, 1.0);
        const uint32_t px = 0xFF000000u | (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
        for (int x = 0; x < hueW_; ++x) huePixels_[static_cast<size_t>(y) * hueW_ + x] = px;
      }
      pcache.hueDibW = 0;
    }
    if (!pcache.hueDib.bitmap || pcache.hueDibBg != kPanel ||
        pcache.hueDibW != hueW_ || pcache.hueDibH != hueH_) {
      if (pcache.hueDib.Create(hdc, hueW_, hueH_)) {
        memcpy(pcache.hueDib.bits, huePixels_.data(), static_cast<size_t>(hueW_) * hueH_ * sizeof(uint32_t));
        ApplyRoundedBg(pcache.hueDib.bits, hueW_, hueH_, 10.0f, kPanel);
        pcache.hueDibBg = kPanel;
        pcache.hueDibW = hueW_;
        pcache.hueDibH = hueH_;
      }
    }
    const int tintW = std::max(1, Width(tint_));
    const int tintH = std::max(1, Height(tint_));
    const bool isLight = Theme::IsLight();
    if (!pcache.tintDib.bitmap || pcache.tintDibAccent != accent ||
        pcache.tintDibBg != kPanel || pcache.tintDibLight != isLight ||
        pcache.tintDibW != tintW || pcache.tintDibH != tintH) {
      if (pcache.tintDib.Create(hdc, tintW, tintH)) {
        for (int y = 0; y < tintH; ++y) {
          const int strength = std::clamp(
              static_cast<int>(std::lround(100.0 - 99.0 * y / std::max(1, tintH - 1))), 1, 100);
          const COLORREF c = Theme::TintedForStrength(accent, RGB(18, 18, 20), 22, strength);
          const uint32_t px = 0xFF000000u | (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
          uint32_t* row = pcache.tintDib.bits + static_cast<size_t>(y) * tintW;
          for (int x = 0; x < tintW; ++x) row[x] = px;
        }
        ApplyRoundedBg(pcache.tintDib.bits, tintW, tintH, 10.0f, kPanel);
        pcache.tintDibAccent = accent;
        pcache.tintDibBg = kPanel;
        pcache.tintDibLight = isLight;
        pcache.tintDibW = tintW;
        pcache.tintDibH = tintH;
      }
    }
    {
      HDC scratch = CreateCompatibleDC(hdc);
      pcache.svDib.BlitWithDc(hdc, scratch, sv_.left, sv_.top);
      pcache.hueDib.BlitWithDc(hdc, scratch, hue_.left, hue_.top);
      pcache.tintDib.BlitWithDc(hdc, scratch, tint_.left, tint_.top);
      DeleteDC(scratch);
    }
    {
      Gdiplus::Graphics g(hdc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      {
        Gdiplus::GraphicsPath clip;
        RoundedPathF(&clip, Gdiplus::RectF(sv_.left + 0.5f, sv_.top + 0.5f, svW_ - 1.0f, svH_ - 1.0f), 9.5f);
        Gdiplus::Pen edge(Rgb(kBorderStrong), 1.0f);
        g.DrawPath(&edge, &clip);
      }
      {
        Gdiplus::GraphicsPath clip;
        RoundedPathF(&clip, Gdiplus::RectF(hue_.left + 0.5f, hue_.top + 0.5f, hueW_ - 1.0f, hueH_ - 1.0f), 9.5f);
        Gdiplus::Pen edge(Rgb(kBorderStrong), 1.0f);
        g.DrawPath(&edge, &clip);
      }
      {
        Gdiplus::GraphicsPath clip;
        RoundedPathF(&clip, Gdiplus::RectF(tint_.left + 0.5f, tint_.top + 0.5f, tintW - 1.0f, tintH - 1.0f), 9.5f);
        Gdiplus::Pen edge(Rgb(kBorderStrong), 1.0f);
        g.DrawPath(&edge, &clip);
      }
      const float mx = static_cast<float>(sv_.left + s_ * (Width(sv_) - 1));
      const float my = static_cast<float>(sv_.top + (1.0 - v_) * (Height(sv_) - 1));
      Gdiplus::Pen dark(Gdiplus::Color(200, 0, 0, 0), 4.0f);
      Gdiplus::Pen white(Gdiplus::Color(255, 255, 255, 255), 2.0f);
      g.DrawEllipse(&dark, mx - 8, my - 8, 16.0f, 16.0f);
      g.DrawEllipse(&white, mx - 8, my - 8, 16.0f, 16.0f);
      const float hy = static_cast<float>(hue_.top + h_ / 359.99 * (Height(hue_) - 1));
      g.DrawRectangle(&dark, static_cast<float>(hue_.left - 2), hy - 4.0f, static_cast<float>(Width(hue_) + 3), 8.0f);
      g.DrawRectangle(&white, static_cast<float>(hue_.left - 2), hy - 4.0f, static_cast<float>(Width(hue_) + 3), 8.0f);
      const float tintFrac = 1.0f - (static_cast<float>(Theme::tintStrength - 1) / 99.0f);
      const float ty = static_cast<float>(tint_.top + tintFrac * (tintH - 1));
      g.DrawRectangle(&dark, static_cast<float>(tint_.left - 2), ty - 4.0f, static_cast<float>(tintW + 3), 8.0f);
      g.DrawRectangle(&white, static_cast<float>(tint_.left - 2), ty - 4.0f, static_cast<float>(tintW + 3), 8.0f);
    }
    wchar_t tintText[16];
    swprintf_s(tintText, L"%d%%", Theme::tintStrength);
    DrawLabel(hdc, L"Tint", tintLabel_, f.font_small_12px, kMuted, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    DrawLabel(hdc, tintText, tintPct_, f.font_small_12px, kText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    FillRound(hdc, chip_, 16, accent, kBorderStrong);
    wchar_t hex[32], rgb[48];
    swprintf_s(hex, L"#%02X%02X%02X", GetRValue(accent), GetGValue(accent), GetBValue(accent));
    swprintf_s(rgb, L"RGB  %d, %d, %d", GetRValue(accent), GetGValue(accent), GetBValue(accent));
    DrawLabel(hdc, hex, RECT{hexRect_.left, hexRect_.top, hexRect_.right, hexRect_.top + 30}, f.brand, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    DrawLabel(hdc, rgb, RECT{hexRect_.left, hexRect_.top + 32, hexRect_.right, hexRect_.top + 56}, f.label, kMuted, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    DrawLabel(hdc, L"Drag in the square and strip to pick any colour.",
              RECT{chip_.left, chip_.bottom + 16, picker_.right - 20, chip_.bottom + 64}, f.label, kMuted, DT_WORDBREAK | DT_LEFT | DT_TOP);
    FillRound(hdc, resetRect_, 10, hoverId_ == kHitResetAccent ? kSoftStrong : kPanel3, kBorderStrong);
    DrawLabel(hdc, L"Reset to default", resetRect_, f.ui, kText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Pinned colours.
    DrawLabel(hdc, L"Pinned colours", pinnedLabel_, f.brand, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    for (size_t i = 0; i < card_.size(); ++i) {
      const RECT& r = card_[i];
      if (r.bottom + 30 < clip_.top || r.top > clip_.bottom) continue;
      const bool selected = accent == kPinned[i].color;
      PaintMiniBrowser(hdc, r, kPinned[i].color, selected, hoverId_ == kHitCard + static_cast<int>(i));
      DrawLabel(hdc, kPinned[i].name, RECT{r.left, r.bottom + 6, r.right, r.bottom + 26}, f.ui, selected ? kText : kMuted,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }
  }
  RestoreDC(hdc, saved);

  RECT thumb{};
  if (Thumb(&thumb)) {
    FillRound(hdc, thumb, 8, drag_ == Drag::kScroll ? accent : kSoftStrong);
  }
}

}  // namespace vibrium
