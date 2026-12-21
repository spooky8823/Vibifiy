#include "split_hover.h"

#include <algorithm>

#include "icon_util.h"
#include "native_page.h"
#include "theme.h"

namespace vibrium {

namespace {

constexpr wchar_t kCardClass[] = L"VibriumSplitHoverCard";
constexpr int kCardWidth = 320;
constexpr int kCardHeight = 204;
constexpr int kCardPad = 12;
constexpr int kCardRadius = 16;
constexpr int kPaneGap = 6;
constexpr int kPaneRadius = 10;
constexpr COLORREF kCardBg = RGB(0, 0, 0);

HFONT MakeFont(int pixels, int weight) {
  return CreateFontW(-pixels, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

void RoundBox(HDC hdc, const RECT& rect, int radius, COLORREF fill,
              COLORREF border, int penWidth) {
  HBRUSH brush = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, penWidth, border);
  HGDIOBJ oldBrush = SelectObject(hdc, brush);
  HGDIOBJ oldPen = SelectObject(hdc, pen);
  RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
  SelectObject(hdc, oldBrush);
  SelectObject(hdc, oldPen);
  DeleteObject(brush);
  DeleteObject(pen);
}

void PaintText(HDC hdc, const std::wstring& text, RECT rect, HFONT font,
               COLORREF color, UINT flags) {
  HGDIOBJ old = SelectObject(hdc, font);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, color);
  DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &rect,
            flags | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(hdc, old);
}

}  // namespace

SplitHoverCard::~SplitHoverCard() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (fontBold_) DeleteObject(fontBold_);
  if (fontSmall_) DeleteObject(fontSmall_);
}

bool SplitHoverCard::Create(HWND owner, HINSTANCE instance) {
  owner_ = owner;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.lpszClassName = kCardClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }

  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kCardClass, L"",
                          WS_POPUP, 0, 0, kCardWidth, kCardHeight, owner_,
                          nullptr, instance, this);
  if (!hwnd_) return false;

  fontBold_ = MakeFont(12, FW_SEMIBOLD);
  fontSmall_ = MakeFont(11, FW_NORMAL);
  return true;
}

void SplitHoverCard::Show(POINT topLeftScreen, const split::Layout& layout,
                          std::vector<PaneInfo> panes) {
  if (!hwnd_) return;
  layout_ = layout;
  panes_ = std::move(panes);

  int x = topLeftScreen.x;
  int y = topLeftScreen.y;
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  HMONITOR handle = MonitorFromPoint(topLeftScreen, MONITOR_DEFAULTTONEAREST);
  if (GetMonitorInfoW(handle, &monitor)) {
    x = std::min<int>(x, monitor.rcWork.right - kCardWidth);
    x = std::max<int>(x, monitor.rcWork.left);
    y = std::min<int>(y, monitor.rcWork.bottom - kCardHeight);
  }

  SetWindowPos(hwnd_, HWND_TOP, x, y, kCardWidth, kCardHeight, SWP_NOACTIVATE);
  HRGN region = CreateRoundRectRgn(0, 0, kCardWidth + 1, kCardHeight + 1,
                                   kCardRadius, kCardRadius);
  if (region && !SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);

  visible_ = true;
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void SplitHoverCard::Hide() {
  if (!hwnd_ || !visible_) return;
  visible_ = false;
  ShowWindow(hwnd_, SW_HIDE);
}

void SplitHoverCard::Paint(HDC hdc, const RECT& client) {
  const COLORREF accent = Theme::Accent();

  HBRUSH background = CreateSolidBrush(kCardBg);
  FillRect(hdc, &client, background);
  DeleteObject(background);
  RoundBox(hdc, RECT{1, 1, client.right - 1, client.bottom - 1}, kCardRadius,
           kCardBg, accent, 2);

  const split::PixelRect inner{kCardPad, kCardPad, client.right - kCardPad,
                               client.bottom - kCardPad};
  for (int i = 0; i < layout_.panes && i < static_cast<int>(panes_.size()); ++i) {
    const split::PixelRect r = split::PaneRect(layout_, i, inner, kPaneGap);
    const RECT pane{r.left, r.top, r.right, r.bottom};
    const PaneInfo& info = panes_[i];
    RoundBox(hdc, pane, kPaneRadius, pageui::kPanel2,
             info.focused ? accent : pageui::kPanel2, info.focused ? 2 : 1);

    const int width = pane.right - pane.left;
    const int height = pane.bottom - pane.top;
    if (width < 28 || height < 28) continue;

    if (info.empty) {
      PaintText(hdc, L"Empty",
                RECT{pane.left + 6, pane.top, pane.right - 6, pane.bottom},
                fontSmall_, pageui::kMuted,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      continue;
    }

    if (info.icon) {
      DrawFavicon(hdc, info.icon, pane.left + 8, pane.top + 8, 16);
    } else {
      HBRUSH dot = CreateSolidBrush(accent);
      HPEN pen = CreatePen(PS_SOLID, 1, accent);
      HGDIOBJ oldBrush = SelectObject(hdc, dot);
      HGDIOBJ oldPen = SelectObject(hdc, pen);
      Ellipse(hdc, pane.left + 9, pane.top + 9, pane.left + 23, pane.top + 23);
      SelectObject(hdc, oldBrush);
      SelectObject(hdc, oldPen);
      DeleteObject(dot);
      DeleteObject(pen);
    }

    // The title sits beside the icon in a wide pane, below it in a narrow one.
    const bool beside = width >= 120;
    RECT titleRect = beside
        ? RECT{pane.left + 30, pane.top + 6, pane.right - 8, pane.top + 26}
        : RECT{pane.left + 8, pane.top + 28, pane.right - 8,
               std::min<int>(pane.bottom - 6, pane.top + 28 + 30)};
    PaintText(hdc, info.title.empty() ? std::wstring(L"New Tab") : info.title,
              titleRect, fontBold_, pageui::kText,
              beside ? (DT_LEFT | DT_VCENTER | DT_SINGLELINE)
                     : (DT_LEFT | DT_WORDBREAK));

    const int hostTop = beside ? pane.top + 30 : titleRect.bottom + 2;
    if (!info.host.empty() && hostTop + 14 <= pane.bottom - 4) {
      PaintText(hdc, info.host,
                RECT{pane.left + 8, hostTop, pane.right - 8, hostTop + 16},
                fontSmall_, pageui::kMuted, DT_LEFT | DT_SINGLELINE);
    }
  }
}

LRESULT CALLBACK SplitHoverCard::WindowProc(HWND hwnd, UINT message,
                                            WPARAM wParam, LPARAM lParam) {
  SplitHoverCard* self =
      reinterpret_cast<SplitHoverCard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    self = static_cast<SplitHoverCard*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT SplitHoverCard::HandleMessage(UINT message, WPARAM wParam,
                                      LPARAM lParam) {
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;

    // Purely informative: let the mouse fall through to what is underneath.
    case WM_NCHITTEST:
      return HTTRANSPARENT;

    case WM_ERASEBKGND:
      return 1;

    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd_, &ps);
      RECT client{};
      GetClientRect(hwnd_, &client);
      const int width = client.right - client.left;
      const int height = client.bottom - client.top;
      if (width > 0 && height > 0) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
        if (mem && bitmap) {
          HGDIOBJ oldBitmap = SelectObject(mem, bitmap);
          SetBkMode(mem, TRANSPARENT);
          Paint(mem, client);
          BitBlt(hdc, 0, 0, width, height, mem, 0, 0, SRCCOPY);
          SelectObject(mem, oldBitmap);
        }
        if (bitmap) DeleteObject(bitmap);
        if (mem) DeleteDC(mem);
      }
      EndPaint(hwnd_, &ps);
      return 0;
    }

    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}

}  // namespace vibrium