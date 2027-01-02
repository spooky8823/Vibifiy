// The panel under the toolbar's red ad-block button: blocked counts for the
// page's site and for everything, a switch for the ad blocker and a switch for
// this site. Clicking outside closes it. Header-only.
#ifndef VIBRIUM_ADBLOCK_POPUP_H_
#define VIBRIUM_ADBLOCK_POPUP_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
using std::max;
using std::min;
#include <unknwn.h>
#include <objidl.h>
#include <timeapi.h>
#include <gdiplus.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "icon_util.h"
#include "theme.h"

#pragma comment(lib, "winmm.lib")  // timeBeginPeriod

namespace vibrium {

class AdblockPopup {
 public:
  struct Data {
    std::wstring site;        // empty = not a web page
    uint64_t siteSession = 0;
    uint64_t siteLifetime = 0;
    uint64_t allLifetime = 0;
    bool listsLoaded = true;
    bool enabled = true;      // the ad blocker as a whole
    bool siteEnabled = true;  // blocking on this site

    bool operator==(const Data& o) const {
      return site == o.site && siteSession == o.siteSession &&
             siteLifetime == o.siteLifetime && allLifetime == o.allLifetime &&
             listsLoaded == o.listsLoaded && enabled == o.enabled &&
             siteEnabled == o.siteEnabled;
    }
  };
  using SwitchCallback = std::function<void(bool on)>;

  AdblockPopup() = default;
  AdblockPopup(const AdblockPopup&) = delete;
  AdblockPopup& operator=(const AdblockPopup&) = delete;
  ~AdblockPopup() {
    StopAnimation();
    if (hwnd_) DestroyWindow(hwnd_);
  }

  bool Create(HWND owner, HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"VibriumAdblockPopup";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
      return false;
    }
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                            wc.lpszClassName, L"", WS_POPUP, 0, 0, kWidth,
                            kHeight, owner, nullptr, instance, this);
    EnsureGdiplus();
    return hwnd_ != nullptr;
  }

  void SetOnEnabled(SwitchCallback cb) { onEnabled_ = std::move(cb); }
  void SetOnSiteEnabled(SwitchCallback cb) { onSite_ = std::move(cb); }
  bool IsOpen() const { return visible_; }

  void Show(POINT topRight, const Data& data) {
    if (!hwnd_) return;
    data_ = data;
    int x = topRight.x - kWidth;
    int y = topRight.y;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromPoint(topRight, MONITOR_DEFAULTTONEAREST),
                        &monitor)) {
      x = std::max<int>(monitor.rcWork.left,
                        std::min<int>(x, monitor.rcWork.right - kWidth));
      y = std::min<int>(y, monitor.rcWork.bottom - kHeight);
    }
    SetWindowPos(hwnd_, HWND_TOP, x, y, kWidth, kHeight, SWP_NOACTIVATE);
    // Open with the switches already in place; only changes animate.
    globalPos_ = GlobalTarget();
    sitePos_ = SiteTarget();
    visible_ = true;
    Render();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetCapture(hwnd_);
  }

  // Live numbers while the panel is open.
  void Update(const Data& data) {
    if (!visible_ || data == data_) return;
    data_ = data;
    Render();
    if (globalPos_ != GlobalTarget() || sitePos_ != SiteTarget()) {
      StartAnimation();
    }
  }

  void Hide() {
    if (!hwnd_ || !visible_) return;
    visible_ = false;
    StopAnimation();
    if (GetCapture() == hwnd_) ReleaseCapture();
    ShowWindow(hwnd_, SW_HIDE);
  }

 private:
  static constexpr int kWidth = 300;
  static constexpr int kHeight = 250;
  static constexpr int kPad = 16;
  static constexpr int kSwitchTop = 154;  // first switch row
  static constexpr int kRowHeight = 40;
  static constexpr UINT_PTR kAnimTimer = 1;
  static constexpr float kAnimMs = 260.0f;  // one full slide

  bool SiteSwitchUsable() const {
    return data_.listsLoaded && data_.enabled && !data_.site.empty();
  }

  float GlobalTarget() const { return data_.enabled ? 1.0f : 0.0f; }
  float SiteTarget() const {
    return !data_.site.empty() && data_.enabled && data_.siteEnabled ? 1.0f
                                                                    : 0.0f;
  }

  // Windows timers tick every 15.6 ms by default, which looks jerky; ask for
  // 1 ms only while a switch is moving.
  void StartAnimation() {
    if (animating_) return;
    animating_ = true;
    timeBeginPeriod(1);
    lastTick_ = std::chrono::steady_clock::now();
    SetTimer(hwnd_, kAnimTimer, USER_TIMER_MINIMUM, nullptr);
  }

  void StopAnimation() {
    if (!animating_) return;
    animating_ = false;
    KillTimer(hwnd_, kAnimTimer);
    timeEndPeriod(1);
  }

  // Time based, so the speed does not depend on how often the timer fires.
  void Step() {
    const auto now = std::chrono::steady_clock::now();
    const float delta =
        std::chrono::duration<float, std::milli>(now - lastTick_).count() /
        kAnimMs;
    lastTick_ = now;
    auto approach = [delta](float& pos, float target) {
      pos = pos < target ? min(target, pos + delta) : max(target, pos - delta);
    };
    approach(globalPos_, GlobalTarget());
    approach(sitePos_, SiteTarget());
    if (globalPos_ == GlobalTarget() && sitePos_ == SiteTarget()) {
      StopAnimation();
    }
    Render();
  }

  static Gdiplus::Color Argb(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
  }

  static void AddRoundRect(Gdiplus::GraphicsPath& path, float x, float y,
                           float w, float h, float radius) {
    const float d = radius * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
  }

  void Text(Gdiplus::Graphics& g, const std::wstring& s, int top, bool bold,
            COLORREF color, bool right = false) {
    Gdiplus::Font font(L"Segoe UI", 14.0f,
                       bold ? Gdiplus::FontStyleBold
                            : Gdiplus::FontStyleRegular,
                       Gdiplus::UnitPixel);
    Gdiplus::StringFormat format;
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    if (right) format.SetAlignment(Gdiplus::StringAlignmentFar);
    Gdiplus::SolidBrush brush(Argb(color));
    const Gdiplus::RectF box(static_cast<float>(kPad), static_cast<float>(top),
                             static_cast<float>(kWidth - 2 * kPad), 24.0f);
    g.DrawString(s.c_str(), -1, &font, box, &format, &brush);
  }

  // `pos` runs from 0 (off) to 1 (on); the knob and colour follow it.
  void Switch(Gdiplus::Graphics& g, int rowTop, float pos, bool usable) {
    const float t =  // smootherstep: gentle start and stop
        pos * pos * pos * (pos * (pos * 6.0f - 15.0f) + 10.0f);
    const COLORREF off = RGB(130, 130, 138);
    const COLORREF on = Theme::Accent();
    auto mix = [t](int a, int b) {
      return static_cast<int>(std::lround(a + (b - a) * t));
    };
    const COLORREF track =
        RGB(mix(GetRValue(off), GetRValue(on)),
            mix(GetGValue(off), GetGValue(on)),
            mix(GetBValue(off), GetBValue(on)));
    const BYTE alpha = usable ? 255 : 110;
    // Drawn at 4x and scaled down, for softer edges than direct drawing.
    constexpr int kScale = 4;
    Gdiplus::Bitmap big(42 * kScale, 24 * kScale, PixelFormat32bppPARGB);
    Gdiplus::Graphics s(&big);
    s.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    s.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    s.ScaleTransform(kScale, kScale);
    Gdiplus::GraphicsPath path;
    AddRoundRect(path, 1, 1, 40, 22, 11);
    Gdiplus::SolidBrush trackBrush(Argb(track, alpha));
    s.FillPath(&trackBrush, &path);
    Gdiplus::SolidBrush knob(Argb(RGB(255, 255, 255), usable ? 255 : 170));
    s.FillEllipse(&knob, 4.0f + 18.0f * t, 4.0f, 16.0f, 16.0f);
    const auto oldMode = g.GetInterpolationMode();
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.DrawImage(&big, Gdiplus::RectF(static_cast<float>(kWidth - kPad - 41),
                                     static_cast<float>(rowTop + 9), 42, 24));
    g.SetInterpolationMode(oldMode);
  }

  void Draw(Gdiplus::Graphics& g) {
    const COLORREF text = Theme::TextColor();
    const COLORREF muted = Theme::MutedColor();

    Gdiplus::GraphicsPath panel;
    AddRoundRect(panel, 0.5f, 0.5f, kWidth - 1.0f, kHeight - 1.0f, 12.0f);
    // Same shade as the address bar, so it follows the theme colour.
    Gdiplus::SolidBrush bg(Argb(Theme::Tinted(RGB(35, 35, 39), 30)));
    g.FillPath(&bg, &panel);
    Gdiplus::Pen border(Argb(Theme::Accent()), 1.0f);
    g.DrawPath(&border, &panel);

    Text(g, data_.site.empty() ? L"Not a website" : data_.site, 12, true, text);
    Text(g,
         !data_.listsLoaded ? L"Filter lists not loaded"
         : !data_.enabled   ? L"Ad blocker is off"
         : !data_.siteEnabled ? L"Off for this site"
                              : L"Blocking ads",
         34, false, muted);

    const struct {
      const wchar_t* label;
      uint64_t value;
    } rows[] = {{L"This site, this session", data_.siteSession},
                {L"This site, all time", data_.siteLifetime},
                {L"All sites, all time", data_.allLifetime}};
    int y = 68;
    for (const auto& row : rows) {
      Text(g, row.label, y, false, muted);
      Text(g, std::to_wstring(row.value), y, true, text, true);
      y += 26;
    }

    Text(g, L"Ad blocker", kSwitchTop + 8, false, text);
    Switch(g, kSwitchTop, globalPos_, data_.listsLoaded);
    Text(g, L"Block on this site", kSwitchTop + kRowHeight + 8, false,
         SiteSwitchUsable() ? text : muted);
    Switch(g, kSwitchTop + kRowHeight, sitePos_, SiteSwitchUsable());
  }

  // A layered window with per-pixel alpha, so the rounded corners are smooth
  // (a window region would cut them pixel by pixel).
  void Render() {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = kWidth;
    info.bmiHeader.biHeight = -kHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp =
        CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (mem && bmp) {
      HGDIOBJ old = SelectObject(mem, bmp);
      {
        Gdiplus::Bitmap surface(kWidth, kHeight, kWidth * 4,
                                PixelFormat32bppPARGB,
                                static_cast<BYTE*>(bits));
        Gdiplus::Graphics g(&surface);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        Draw(g);
      }
      SIZE size{kWidth, kHeight};
      POINT origin{0, 0};
      BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
      UpdateLayeredWindow(hwnd_, screen, nullptr, &size, mem, &origin, 0,
                          &blend, ULW_ALPHA);
      SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, screen);
  }

  void Click(int x, int y) {
    if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) {
      Hide();
      return;
    }
    if (y >= kSwitchTop && y < kSwitchTop + kRowHeight) {
      const auto cb = onEnabled_;
      if (data_.listsLoaded && cb) cb(!data_.enabled);
    } else if (y >= kSwitchTop + kRowHeight &&
               y < kSwitchTop + 2 * kRowHeight) {
      const auto cb = onSite_;
      if (SiteSwitchUsable() && cb) cb(!data_.siteEnabled);
    }
  }

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam) {
    auto* self = reinterpret_cast<AdblockPopup*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      self = static_cast<AdblockPopup*>(
          reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message) {
      case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
      case WM_LBUTTONDOWN:
        self->Click(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
      case WM_CAPTURECHANGED:
        if (self->visible_ && reinterpret_cast<HWND>(lParam) != hwnd) {
          self->Hide();
        }
        return 0;
      case WM_SETCURSOR: {
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        const bool onSwitch = p.x >= 0 && p.x < kWidth && p.y >= kSwitchTop &&
                              p.y < kSwitchTop + 2 * kRowHeight;
        SetCursor(LoadCursorW(nullptr, onSwitch ? IDC_HAND : IDC_ARROW));
        return TRUE;
      }
      case WM_TIMER:
        if (wParam == kAnimTimer) self->Step();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }

  HWND hwnd_ = nullptr;
  float globalPos_ = 0.0f;  // switch positions, 0 = off, 1 = on
  float sitePos_ = 0.0f;
  std::chrono::steady_clock::time_point lastTick_{};
  bool animating_ = false;
  bool visible_ = false;
  Data data_;
  SwitchCallback onEnabled_;
  SwitchCallback onSite_;
};

}  // namespace vibrium

#endif  // VIBRIUM_ADBLOCK_POPUP_H_