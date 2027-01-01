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
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "theme.h"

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
    if (hwnd_) DestroyWindow(hwnd_);
    if (font_) DeleteObject(font_);
    if (bold_) DeleteObject(bold_);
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
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            wc.lpszClassName, L"", WS_POPUP, 0, 0, kWidth,
                            kHeight, owner, nullptr, instance, this);
    font_ = MakeFont(FW_NORMAL);
    bold_ = MakeFont(FW_BOLD);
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
    HRGN region = CreateRoundRectRgn(0, 0, kWidth + 1, kHeight + 1, 16, 16);
    if (region && !SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);
    visible_ = true;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    SetCapture(hwnd_);
  }

  // Live numbers while the panel is open.
  void Update(const Data& data) {
    if (!visible_ || data == data_) return;
    data_ = data;
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  void Hide() {
    if (!hwnd_ || !visible_) return;
    visible_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    ShowWindow(hwnd_, SW_HIDE);
  }

 private:
  static constexpr int kWidth = 300;
  static constexpr int kHeight = 250;
  static constexpr int kPad = 16;
  static constexpr int kSwitchTop = 154;  // first switch row
  static constexpr int kRowHeight = 40;

  static HFONT MakeFont(int weight) {
    return CreateFontW(-14, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  }

  bool SiteSwitchUsable() const {
    return data_.listsLoaded && data_.enabled && !data_.site.empty();
  }

  void Text(HDC dc, const std::wstring& s, int top, HFONT font, COLORREF color,
            UINT align) {
    RECT r{kPad, top, kWidth - kPad, top + 24};
    SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), -1, &r,
              align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
  }

  void Switch(HDC dc, int rowTop, bool on, bool usable) {
    const int left = kWidth - kPad - 40;
    const int top = rowTop + 10;
    const COLORREF track = !usable ? RGB(110, 110, 116)
                           : on    ? Theme::Accent()
                                   : RGB(130, 130, 138);
    HBRUSH fill = CreateSolidBrush(track);
    HGDIOBJ oldBrush = SelectObject(dc, fill);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, left, top, left + 40, top + 20, 20, 20);
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    const int knob = on ? left + 22 : left + 3;
    Ellipse(dc, knob, top + 3, knob + 15, top + 18);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(fill);
  }

  void Paint(HDC dc) {
    const bool light = Theme::IsLight();
    const COLORREF text = Theme::TextColor();
    const COLORREF muted = Theme::MutedColor();
    RECT client{0, 0, kWidth, kHeight};
    HBRUSH bg = CreateSolidBrush(light ? RGB(255, 255, 255) : RGB(28, 28, 32));
    FillRect(dc, &client, bg);
    DeleteObject(bg);
    HPEN border = CreatePen(PS_SOLID, 1, Theme::Accent());
    HGDIOBJ oldPen = SelectObject(dc, border);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, 0, 0, kWidth, kHeight, 16, 16);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(border);

    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, font_);
    Text(dc, data_.site.empty() ? L"Not a website" : data_.site, 12, bold_, text,
         DT_LEFT);
    Text(dc,
         !data_.listsLoaded ? L"Filter lists not loaded"
         : !data_.enabled   ? L"Ad blocker is off"
         : !data_.siteEnabled ? L"Off for this site"
                              : L"Blocking ads",
         34, font_, muted, DT_LEFT);

    const struct {
      const wchar_t* label;
      uint64_t value;
    } rows[] = {{L"This site, this session", data_.siteSession},
                {L"This site, all time", data_.siteLifetime},
                {L"All sites, all time", data_.allLifetime}};
    int y = 68;
    for (const auto& row : rows) {
      Text(dc, row.label, y, font_, muted, DT_LEFT);
      Text(dc, std::to_wstring(row.value), y, bold_, text, DT_RIGHT);
      y += 26;
    }

    Text(dc, L"Ad blocker", kSwitchTop + 8, font_, text, DT_LEFT);
    Switch(dc, kSwitchTop, data_.enabled, data_.listsLoaded);
    Text(dc, L"Block on this site", kSwitchTop + kRowHeight + 8, font_,
         SiteSwitchUsable() ? text : muted, DT_LEFT);
    Switch(dc, kSwitchTop + kRowHeight,
           !data_.site.empty() && data_.enabled && data_.siteEnabled,
           SiteSwitchUsable());
    SelectObject(dc, oldFont);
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
      case WM_ERASEBKGND:
        return 1;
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
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, kWidth, kHeight);
        if (mem && bmp) {
          HGDIOBJ old = SelectObject(mem, bmp);
          self->Paint(mem);
          BitBlt(hdc, 0, 0, kWidth, kHeight, mem, 0, 0, SRCCOPY);
          SelectObject(mem, old);
        }
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
      }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }

  HWND hwnd_ = nullptr;
  HFONT font_ = nullptr;
  HFONT bold_ = nullptr;
  bool visible_ = false;
  Data data_;
  SwitchCallback onEnabled_;
  SwitchCallback onSite_;
};

}  // namespace vibrium

#endif  // VIBRIUM_ADBLOCK_POPUP_H_