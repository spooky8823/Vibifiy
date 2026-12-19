#include "settings/settings_appearance.h"

#include <algorithm>
using std::min;
using std::max;
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cmath>
#include <cwchar>

#include "icon_util.h"
#include "tabbar.h"
#include "theme.h"

namespace vibrium {

using namespace settings;

namespace {

constexpr int kHitPalette = 500;  // + palette index
constexpr int kHitResetAccent = 506;
constexpr int kHitTintUi = 508;

constexpr COLORREF kPaletteColors[6] = {
    RGB(0, 120, 215), RGB(0, 153, 102), RGB(16, 124, 16),
    RGB(232, 90, 35), RGB(190, 70, 160), RGB(100, 100, 110)};

constexpr double kPillMs = 340.0;
constexpr double kFadeMs = 280.0;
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
  look_ = ReadNewTabLook(ProfileRoot());
  pillPlaced_ = false;  // the pill appears under the current tab without sliding
  SyncPickerFromAccent();
  Arrange();
}

void AppearanceSection::OnHide() {
  if (fading_) {  // finish instantly so the saved accent is what was chosen
    fading_ = false;
    if (fadeIsReset_) Theme::ResetAccent(); else Theme::SetAccent(fadeTo_);
    PushNow();
  }
  if (drag_ != Drag::kNone) CaptureLost();
  host_->SetFrameTimer(false);
}

void AppearanceSection::Layout(const RECT& area) {
  width_ = area.right;
  height_ = area.bottom;
  Arrange();
}

// ---- Layout --------------------------------------------------------------------

void AppearanceSection::Arrange() {
  if (width_ <= 0 || !host_) return;
  hits_.Clear();
  const PageFrame frame = MakePageFrame(width_);
  const SettingsFonts& f = fonts();
  title_ = frame.title;
  subtitle_ = frame.subtitle;
  const int mid = frame.cx + frame.cw / 2;

  // Navigation pill, centred.
  HDC dc = GetDC(host_->window());
  const wchar_t* navNames[2] = {L"Colours", L"New Tab"};
  const wchar_t* optNames[2] = {L"New Tab Page with Icons", L"New Tab Page without Icons"};
  int navW[2], optW[2];
  for (int i = 0; i < 2; ++i) {
    navW[i] = TextWidth(dc, f.ui, navNames[i]) + 50;
    optW[i] = TextWidth(dc, f.ui, optNames[i]);
  }
  ReleaseDC(host_->window(), dc);
  const int inner = navW[0] + navW[1] + 6;
  const int navTop = subtitle_.bottom + 22;
  navBox_ = RECT{mid - (inner + 12) / 2, navTop, mid + (inner + 12) / 2, navTop + 48};
  int x = navBox_.left + 6;
  for (int i = 0; i < 2; ++i) {
    navButton_[i] = RECT{x, navBox_.top + 6, x + navW[i], navBox_.bottom - 6};
    hits_.Add(navButton_[i], kHitNav + i);
    x += navW[i] + 6;
  }
  pillToX_ = navButton_[tab_].left;
  pillToW_ = navButton_[tab_].right - navButton_[tab_].left;
  if (!pillPlaced_) {
    pillX_ = pillToX_;
    pillW_ = pillToW_;
    pillPlaced_ = true;
    pillMoving_ = false;
  }

  const int below = navBox_.bottom + 22;
  if (tab_ == 1) {
    const int total = optW[0] + optW[1] + 34;
    int ox = mid - total / 2;
    for (int i = 0; i < 2; ++i) {
      option_[i] = RECT{ox, below, ox + optW[i], below + 32};
      hits_.Add(RECT{option_[i].left - 6, option_[i].top, option_[i].right + 6, option_[i].bottom},
                kHitOption + i);
      ox += optW[i] + 34;
    }
    const int previewTop = below + 32 + 16;
    const int pw = std::min(frame.cw, 900);
    const int availableH = height_ - previewTop - 28;
    const int ph = std::min(540, std::max(240, availableH));
    preview_ = RECT{mid - pw / 2, previewTop, mid + pw / 2, previewTop + ph};
  } else {
    const int colW = std::min(frame.cw, 860);
    const int left = mid - colW / 2;
    const int swatch = 56;
    const int gap = 16;
    for (int i = 0; i < 6; ++i) {
      const int sx = left + i * (swatch + gap);
      palette_[i] = RECT{sx, below, sx + swatch, below + swatch};
      hits_.Add(palette_[i], kHitPalette + i);
    }
    // Picker card.
    const int cardTop = below + swatch + 40;
    svW_ = std::min(360, std::max(220, colW - 330));
    svH_ = 200;
    picker_ = RECT{left, cardTop, left + colW, cardTop + svH_ + 40};
    sv_ = RECT{picker_.left + 20, picker_.top + 20, picker_.left + 20 + svW_, picker_.top + 20 + svH_};
    hue_ = RECT{sv_.right + 16, sv_.top, sv_.right + 16 + 28, sv_.bottom};
    hits_.Add(sv_, kHitSv);
    hits_.Add(hue_, kHitHue);
    const int sideLeft = hue_.right + 28;
    chip_ = RECT{sideLeft, sv_.top, sideLeft + 72, sv_.top + 72};
    hexRect_ = RECT{chip_.right + 16, sv_.top + 6, picker_.right - 20, sv_.top + 66};
    resetRect_ = RECT{sideLeft, sv_.bottom - 40, std::min<int>(sideLeft + 190, static_cast<int>(picker_.right) - 20), sv_.bottom};
    hits_.Add(resetRect_, kHitResetAccent);
    const int rowW = std::min(colW, 560);
    tintRow_ = RECT{left, picker_.bottom + 18, left + rowW, picker_.bottom + 18 + 72};
    tintToggle_ = RECT{tintRow_.right - 22 - 48, tintRow_.top + 23, tintRow_.right - 22, tintRow_.top + 49};
    hits_.Add(tintRow_, kHitTintUi);
  }
}

// ---- Behaviour ------------------------------------------------------------------

void AppearanceSection::SelectTab(int tab) {
  if (tab == tab_) return;
  tab_ = tab;
  Arrange();  // sets pillToX_/pillToW_
  pillFromX_ = pillX_;
  pillFromW_ = pillW_;
  pillStart_ = GetTickCount64();
  pillMoving_ = true;
  host_->SetFrameTimer(true);
  RepaintContent();
}

void AppearanceSection::SetShortcutIcons(bool on) {
  look_.shortcutIcons = on;
  WriteShortcutIcons(ProfileRoot(), on);  // for pages opened later
  host_->NotifyShortcutIcons(on);         // for pages that are open now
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
  if (!pillMoving_ && !fading_ && !pendingPush_) host_->SetFrameTimer(false);
}

void AppearanceSection::OnFrame() {
  const ULONGLONG now = GetTickCount64();
  bool repaint = false;
  if (pillMoving_) {
    const double t = static_cast<double>(now - pillStart_) / kPillMs;
    const double e = EaseOut(t);
    pillX_ = pillFromX_ + (pillToX_ - pillFromX_) * e;
    pillW_ = pillFromW_ + (pillToW_ - pillFromW_) * e;
    if (t >= 1.0) pillMoving_ = false;
    repaint = true;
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
    repaint = true;
  }
  if (pendingPush_ && now - lastPush_ >= kPushMs) PushNow();
  if (repaint) RepaintContent();
  StopFrameTimerIfIdle();
}

void AppearanceSection::UpdateFromMouse(int x, int y) {
  if (drag_ == Drag::kSv) {
    s_ = std::clamp(static_cast<double>(x - sv_.left) / std::max(1, Width(sv_) - 1), 0.0, 1.0);
    v_ = 1.0 - std::clamp(static_cast<double>(y - sv_.top) / std::max(1, Height(sv_) - 1), 0.0, 1.0);
  } else if (drag_ == Drag::kHue) {
    h_ = std::clamp(static_cast<double>(y - hue_.top) / std::max(1, Height(hue_) - 1), 0.0, 1.0) * 359.99;
  } else {
    return;
  }
  ApplyLive(PickerColour());
  PushThrottled();
}

bool AppearanceSection::MouseDown(int x, int y) {
  if (tab_ == 0 && (InRect(sv_, x, y) || InRect(hue_, x, y))) {
    fading_ = false;  // the user took over
    drag_ = InRect(sv_, x, y) ? Drag::kSv : Drag::kHue;
    UpdateFromMouse(x, y);
    return true;  // capture the mouse: the drag continues outside the control
  }
  return SettingsSection::MouseDown(x, y);
}

void AppearanceSection::MouseMove(int x, int y) {
  if (drag_ != Drag::kNone) {
    UpdateFromMouse(x, y);
    return;
  }
  SettingsSection::MouseMove(x, y);
}

void AppearanceSection::MouseUp(int x, int y) {
  if (drag_ != Drag::kNone) {
    UpdateFromMouse(x, y);
    CaptureLost();
    return;
  }
  SettingsSection::MouseUp(x, y);
}

void AppearanceSection::CaptureLost() {
  if (drag_ == Drag::kNone) return;
  drag_ = Drag::kNone;
  Theme::SetAccent(PickerColour());  // save the colour that was picked
  TabBar::SetAccentColor(Theme::Accent());
  PushNow();
  RepaintContent();
}

void AppearanceSection::OnClick(int id) {
  if (id >= kHitNav && id < kHitNav + 2) {
    SelectTab(id - kHitNav);
    return;
  }
  if (id == kHitOption || id == kHitOption + 1) {
    SetShortcutIcons(id == kHitOption);
    return;
  }
  if (id == kHitTintUi) {
    Theme::SetTintUi(!Theme::TintUi());
    host_->NotifyAccentChanged(Theme::Accent());  // main window re-reads its colours
    host_->RepaintEverything();
    return;
  }
  if (id >= kHitPalette && id < kHitPalette + 6) {
    FadeAccentTo(kPaletteColors[id - kHitPalette], false);
    return;
  }
  if (id == kHitResetAccent) {
    FadeAccentTo(Theme::ProfileDefaultAccent(), true);
    return;
  }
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

void AppearanceSection::Paint(HDC hdc) {
  const SettingsFonts& f = fonts();
  const COLORREF accent = Theme::Accent();
  EnsureGdiplus();
  DrawLabel(hdc, L"Appearance", title_, f.title, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
  DrawLabel(hdc, L"Make Vibrium look like yours. The preview is your new-tab page.", subtitle_, f.ui, kMuted,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);

  // Pill navigation with its sliding highlight.
  {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath box;
    RoundedPath(&box, navBox_, (navBox_.bottom - navBox_.top) / 2);
    Gdiplus::SolidBrush fill(Rgb(Theme::Mix(kBg, accent, 10)));
    g.FillPath(&fill, &box);
    Gdiplus::Pen pen(Rgb(Theme::Mix(kBg, accent, 25)), 1.0f);
    g.DrawPath(&pen, &box);
    const RECT pill{static_cast<LONG>(std::lround(pillX_)), navBox_.top + 6,
                    static_cast<LONG>(std::lround(pillX_ + pillW_)), navBox_.bottom - 6};
    Gdiplus::GraphicsPath pillPath;
    RoundedPath(&pillPath, pill, (pill.bottom - pill.top) / 2);
    Gdiplus::SolidBrush glow(Rgb(accent, 70));
    g.FillPath(&glow, &pillPath);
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

  if (tab_ == 1) {
    const wchar_t* optNames[2] = {L"New Tab Page with Icons", L"New Tab Page without Icons"};
    for (int i = 0; i < 2; ++i) {
      const bool active = look_.shortcutIcons == (i == 0);
      const bool hover = hoverId_ == kHitOption + i;
      DrawLabel(hdc, optNames[i], option_[i], f.ui, (active || hover) ? RGB(255, 255, 255) : kMuted,
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);
      if (active || hover) {
        const RECT line{option_[i].left, option_[i].bottom - 2, option_[i].right, option_[i].bottom};
        HBRUSH b = CreateSolidBrush(active ? accent : Theme::Mix(kBg, accent, 60));
        FillRect(hdc, &line, b);
        DeleteObject(b);
      }
    }
    DrawNewTabPreview(hdc, preview_, look_, accent, f.label);
    return;
  }

  // ---- Colours ----
  const wchar_t* names[6] = {L"Blue", L"Teal", L"Green", L"Orange", L"Pink", L"Graphite"};
  for (int i = 0; i < 6; ++i) {
    const bool selected = accent == kPaletteColors[i];
    const bool hover = hoverId_ == kHitPalette + i;
    RECT r = palette_[i];
    if (hover && !selected) OffsetRect(&r, 0, -2);
    FillRound(hdc, r, 12, kPaletteColors[i], selected ? RGB(255, 255, 255) : kBorderStrong, selected ? 3 : 1);
    RECT label{palette_[i].left - 8, palette_[i].bottom + 6, palette_[i].right + 8, palette_[i].bottom + 28};
    DrawLabel(hdc, names[i], label, f.ui, kText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
  }

  // Picker card.
  FillRound(hdc, picker_, 14, kPanel, kBorder);
  BuildSvPixels();
  if (huePixels_.empty() || hueH_ != Height(hue_) || hueW_ != Width(hue_)) {
    hueW_ = std::max(1, Width(hue_));
    hueH_ = std::max(1, Height(hue_));
    huePixels_.resize(static_cast<size_t>(hueW_) * hueH_);
    for (int y = 0; y < hueH_; ++y) {
      const COLORREF c = HsvToRgb(359.99 * y / std::max(1, hueH_ - 1), 1.0, 1.0);
      const uint32_t px = 0xFF000000u | (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
      for (int x = 0; x < hueW_; ++x) huePixels_[static_cast<size_t>(y) * hueW_ + x] = px;
    }
  }
  {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    {
      Gdiplus::Bitmap bmp(svW_, svH_, svW_ * 4, PixelFormat32bppRGB, reinterpret_cast<BYTE*>(svPixels_.data()));
      Gdiplus::GraphicsPath clip;
      RoundedPath(&clip, sv_, 10);
      g.SetClip(&clip);
      g.DrawImage(&bmp, Gdiplus::Rect(sv_.left, sv_.top, svW_, svH_));
      g.ResetClip();
      Gdiplus::Pen edge(Rgb(kBorderStrong), 1.0f);
      g.DrawPath(&edge, &clip);
    }
    {
      Gdiplus::Bitmap bmp(hueW_, hueH_, hueW_ * 4, PixelFormat32bppRGB, reinterpret_cast<BYTE*>(huePixels_.data()));
      Gdiplus::GraphicsPath clip;
      RoundedPath(&clip, hue_, 10);
      g.SetClip(&clip);
      g.DrawImage(&bmp, Gdiplus::Rect(hue_.left, hue_.top, hueW_, hueH_));
      g.ResetClip();
      Gdiplus::Pen edge(Rgb(kBorderStrong), 1.0f);
      g.DrawPath(&edge, &clip);
    }
    // Markers.
    const float mx = static_cast<float>(sv_.left + s_ * (sv_.right - sv_.left - 1));
    const float my = static_cast<float>(sv_.top + (1.0 - v_) * (sv_.bottom - sv_.top - 1));
    Gdiplus::Pen dark(Gdiplus::Color(200, 0, 0, 0), 4.0f);
    Gdiplus::Pen white(Gdiplus::Color(255, 255, 255, 255), 2.0f);
    g.DrawEllipse(&dark, mx - 8, my - 8, 16.0f, 16.0f);
    g.DrawEllipse(&white, mx - 8, my - 8, 16.0f, 16.0f);
    const float hy = static_cast<float>(hue_.top + h_ / 359.99 * (hue_.bottom - hue_.top - 1));
    Gdiplus::Pen hdark(Gdiplus::Color(200, 0, 0, 0), 4.0f);
    g.DrawRectangle(&hdark, static_cast<float>(hue_.left - 2), hy - 4.0f, static_cast<float>(hue_.right - hue_.left + 3), 8.0f);
    g.DrawRectangle(&white, static_cast<float>(hue_.left - 2), hy - 4.0f, static_cast<float>(hue_.right - hue_.left + 3), 8.0f);
  }
  // Current colour and its values.
  FillRound(hdc, chip_, 16, accent, kBorderStrong);
  wchar_t hex[32], rgb[48];
  swprintf_s(hex, L"#%02X%02X%02X", GetRValue(accent), GetGValue(accent), GetBValue(accent));
  swprintf_s(rgb, L"RGB  %d, %d, %d", GetRValue(accent), GetGValue(accent), GetBValue(accent));
  DrawLabel(hdc, hex, RECT{hexRect_.left, hexRect_.top, hexRect_.right, hexRect_.top + 30}, f.brand, kText,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT);
  DrawLabel(hdc, rgb, RECT{hexRect_.left, hexRect_.top + 32, hexRect_.right, hexRect_.top + 56}, f.label, kMuted,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT);
  DrawLabel(hdc, L"Drag in the square and strip to pick any colour.",
            RECT{chip_.left, chip_.bottom + 16, picker_.right - 20, chip_.bottom + 64}, f.label, kMuted,
            DT_WORDBREAK | DT_LEFT | DT_TOP);
  FillRound(hdc, resetRect_, 10, hoverId_ == kHitResetAccent ? kSoftStrong : kPanel3, kBorderStrong);
  DrawLabel(hdc, L"Reset to default", resetRect_, f.ui, kText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

  // Tint row.
  FillRound(hdc, tintRow_, 14, kPanel, kBorder);
  DrawLabel(hdc, L"Tint the interface with the accent colour",
            RECT{tintRow_.left + 22, tintRow_.top + 12, tintToggle_.left - 16, tintRow_.top + 36},
            f.ui, kText, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
  DrawLabel(hdc, L"Toolbar, address bar, settings and dialogs use a dark shade of your accent instead of black.",
            RECT{tintRow_.left + 22, tintRow_.top + 38, tintToggle_.left - 16, tintRow_.top + 60},
            f.label, kMuted, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
  DrawToggle(hdc, tintToggle_, Theme::TintUi(), hoverId_ == kHitTintUi);
}

}  // namespace vibrium