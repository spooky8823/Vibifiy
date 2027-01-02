#include "split_menu.h"
#include "smooth_gdi.h"

#include <windowsx.h>

#include <algorithm>

#include "native_page.h"
#include "theme.h"

namespace vibrium {

namespace {

constexpr wchar_t kMenuClass[] = L"VibriumSplitPaneMenu";
constexpr int kWidth = 262;
constexpr int kRow = 34;
constexpr int kPad = 6;
constexpr int kRadius = 16;

}  // namespace

SplitPaneMenu::~SplitPaneMenu() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (font_) DeleteObject(font_);
}

bool SplitPaneMenu::Create(HWND owner, HINSTANCE instance) {
  owner_ = owner;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.lpszClassName = kMenuClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }

  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kMenuClass, L"",
                          WS_POPUP, 0, 0, kWidth, 2 * kPad + kRow, owner_, nullptr,
                          instance, this);
  if (!hwnd_) return false;

  font_ = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  return true;
}

int SplitPaneMenu::Height() const {
  return static_cast<int>(items_.size()) * kRow + 2 * kPad;
}

void SplitPaneMenu::Show(POINT topRightScreen, std::vector<Item> items) {
  if (!hwnd_) return;
  items_ = std::move(items);
  const int height = Height();
  int x = topRightScreen.x - kWidth;
  int y = topRightScreen.y;
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  if (GetMonitorInfoW(MonitorFromPoint(topRightScreen, MONITOR_DEFAULTTONEAREST),
                      &monitor)) {
    x = std::max<int>(monitor.rcWork.left,
                      std::min<int>(x, monitor.rcWork.right - kWidth));
    y = std::min<int>(y, monitor.rcWork.bottom - height);
  }
  SetWindowPos(hwnd_, HWND_TOP, x, y, kWidth, height, SWP_NOACTIVATE);
  HRGN region = CreateRoundRectRgn(0, 0, kWidth + 1, height + 1, kRadius, kRadius);
  if (vibrium::DwmRound(hwnd_, vibrium::Theme::Accent())) {
    if (region) DeleteObject(region);
  } else if (region && !SetWindowRgn(hwnd_, region, TRUE)) {
    DeleteObject(region);
  }

  hot_ = -1;
  visible_ = true;
  vibrium::FadeIn(hwnd_);
  InvalidateRect(hwnd_, nullptr, FALSE);
  // Capture the mouse so a click anywhere outside closes the menu.
  SetCapture(hwnd_);
}

void SplitPaneMenu::Hide() {
  if (!hwnd_ || !visible_) return;
  visible_ = false;
  hot_ = -1;
  if (GetCapture() == hwnd_) ReleaseCapture();
  ShowWindow(hwnd_, SW_HIDE);
}

int SplitPaneMenu::RowAt(int x, int y) const {
  if (x < 0 || x >= kWidth) return -1;
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const int top = kPad + i * kRow;
    if (y >= top && y < top + kRow) return i;
  }
  return -1;
}

void SplitPaneMenu::Paint(HDC hdc, const RECT& client) {
  const COLORREF accent = Theme::Accent();
  HBRUSH background = CreateSolidBrush(pageui::kPanel);
  FillRect(hdc, &client, background);
  DeleteObject(background);

  HPEN border = CreatePen(PS_SOLID, 1, accent);
  HGDIOBJ oldPen = SelectObject(hdc, border);
  HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  vibrium::SmoothRoundRect(hdc, 0, 0, client.right, client.bottom, kRadius, kRadius);
  SelectObject(hdc, oldBrush);
  SelectObject(hdc, oldPen);
  DeleteObject(border);

  HGDIOBJ oldFont = SelectObject(hdc, font_);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, pageui::kText);
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const RECT row{5, kPad + i * kRow, kWidth - 5, kPad + (i + 1) * kRow};
    if (i == hot_) {
      HBRUSH fill = CreateSolidBrush(pageui::kPanel2);
      HPEN pen = CreatePen(PS_SOLID, 1, pageui::kPanel2);
      HGDIOBJ b = SelectObject(hdc, fill);
      HGDIOBJ p = SelectObject(hdc, pen);
      vibrium::SmoothRoundRect(hdc, row.left, row.top, row.right, row.bottom, 10, 10);
      SelectObject(hdc, b);
      SelectObject(hdc, p);
      DeleteObject(fill);
      DeleteObject(pen);
    }
    RECT text{row.left + 12, row.top, row.right - 8, row.bottom};
    DrawTextW(hdc, items_[i].label, -1, &text,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  }
  SelectObject(hdc, oldFont);
}

LRESULT CALLBACK SplitPaneMenu::WindowProc(HWND hwnd, UINT message,
                                           WPARAM wParam, LPARAM lParam) {
  SplitPaneMenu* self =
      reinterpret_cast<SplitPaneMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    self = static_cast<SplitPaneMenu*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT SplitPaneMenu::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;

    case WM_ERASEBKGND:
      return 1;

    case WM_MOUSEMOVE: {
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&track)) tracking_ = true;
      }
      const int row = RowAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      if (row != hot_) {
        hot_ = row;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      tracking_ = false;
      if (hot_ != -1) {
        hot_ = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;

    case WM_SETCURSOR:
      if (LOWORD(lParam) == HTCLIENT && hot_ >= 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN: {
      const int row = RowAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      // Any click outside a row just closes the menu.
      if (row < 0 || message != WM_LBUTTONDOWN) {
        Hide();
        return 0;
      }
      const SplitHoverCard::PaneAction action = items_[row].action;
      const auto callback = onChoose_;
      Hide();
      if (callback) callback(action);
      return 0;
    }

    case WM_CAPTURECHANGED:
      if (visible_ && reinterpret_cast<HWND>(lParam) != hwnd_) Hide();
      return 0;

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