#include "split_corner.h"
#include "smooth_gdi.h"

#include <algorithm>

#include "icon_util.h"
#include "native_page.h"
#include "theme.h"

namespace vibrium {

namespace {

constexpr wchar_t kCornerClass[] = L"VibriumSplitCorner";
constexpr UINT_PTR kFadeTimer = 1;
constexpr UINT kFadeTimerMs = 16;
constexpr int kFadeInStep = 40;
constexpr int kFadeOutStep = 24;
constexpr ULONGLONG kHideDelayMs = 350;

constexpr int kButton = 24;
constexpr int kStackPad = 3;
constexpr int kStackWidth = kButton + 2 * kStackPad;  // 30
constexpr int kMenuWidth = 204;
constexpr int kMenuRow = 32;
constexpr int kMenuPad = 6;
constexpr int kMenuGap = 4;
constexpr COLORREF kPanelBg = RGB(18, 18, 22);
constexpr COLORREF kMenuBg = RGB(28, 28, 32);
constexpr COLORREF kButtonHot = RGB(66, 66, 72);

const wchar_t* const kLabels[3] = {L"Close", L"Remove from split view",
                                   L"Change page"};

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
  vibrium::SmoothRoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
  SelectObject(hdc, oldBrush);
  SelectObject(hdc, oldPen);
  DeleteObject(brush);
  DeleteObject(pen);
}

inline int MouseX(LPARAM lp) { return static_cast<int>(static_cast<short>(LOWORD(lp))); }
inline int MouseY(LPARAM lp) { return static_cast<int>(static_cast<short>(HIWORD(lp))); }

}  // namespace

SplitCorner::~SplitCorner() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (font_) DeleteObject(font_);
}

SIZE SplitCorner::StackSize(bool emptyPane) {
  const int height =
      emptyPane ? kButton + 2 * kStackPad
                : 2 * kButton + 3 * kStackPad + 1;
  return SIZE{kStackWidth, height};
}

bool SplitCorner::Create(HWND owner, HINSTANCE instance) {
  owner_ = owner;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.lpszClassName = kCornerClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }

  // Layered, so the whole window can fade; not activating, so the page keeps
  // the keyboard focus.
  hwnd_ = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kCornerClass, L"",
      WS_POPUP, 0, 0, kStackWidth, kStackWidth, owner_, nullptr, instance, this);
  if (!hwnd_) return false;
  SetLayeredWindowAttributes(hwnd_, 0, 0, LWA_ALPHA);
  font_ = MakeFont(13, FW_NORMAL);
  return true;
}

void SplitCorner::ApplyAlpha() {
  if (hwnd_) {
    SetLayeredWindowAttributes(hwnd_, 0, static_cast<BYTE>(alpha_), LWA_ALPHA);
  }
}

// Sizes and shapes the window: just the button stack, or the stack with the
// menu hanging below it to the left. Everything outside the shape lets clicks
// through to the page.
void SplitCorner::Relayout() {
  const SIZE stackSize = StackSize(emptyPane_);
  const int menuHeight = 3 * kMenuRow + 2 * kMenuPad;

  int width = stackSize.cx;
  int height = stackSize.cy;
  if (menuOpen_) {
    width = std::max<int>(width, kMenuWidth);
    height = stackSize.cy + kMenuGap + menuHeight;
  }

  // The stack stays where it is (top right); the window grows left and down.
  const int right = stackScreen_.right;
  const int top = stackScreen_.top;
  int left = right - width;

  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  POINT anchor{right, top};
  if (GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST),
                      &monitor)) {
    if (left < monitor.rcWork.left) left = monitor.rcWork.left;
  }

  SetWindowPos(hwnd_, HWND_TOP, left, top, width, height, SWP_NOACTIVATE);

  stack_ = RECT{width - stackSize.cx, 0, width, stackSize.cy};
  menuButton_ = RECT{stack_.left + kStackPad, stack_.top + kStackPad,
                     stack_.left + kStackPad + kButton,
                     stack_.top + kStackPad + kButton};
  closeButton_ = emptyPane_
      ? menuButton_
      : RECT{menuButton_.left, menuButton_.bottom + kStackPad + 1,
             menuButton_.right, menuButton_.bottom + kStackPad + 1 + kButton};
  if (emptyPane_) menuButton_ = RECT{0, 0, 0, 0};

  menuPanel_ = RECT{0, 0, 0, 0};
  if (menuOpen_) {
    menuPanel_ = RECT{width - kMenuWidth, stack_.bottom + kMenuGap, width,
                      stack_.bottom + kMenuGap + menuHeight};
    for (int i = 0; i < 3; ++i) {
      items_[i] = RECT{menuPanel_.left + 4,
                       menuPanel_.top + kMenuPad + i * kMenuRow,
                       menuPanel_.right - 4,
                       menuPanel_.top + kMenuPad + (i + 1) * kMenuRow};
    }
  }

  // Window shape = the stack pill plus the menu panel.
  HRGN region = CreateRoundRectRgn(stack_.left, stack_.top, stack_.right + 1,
                                   stack_.bottom + 1, kStackWidth, kStackWidth);
  if (menuOpen_) {
    HRGN menuRegion = CreateRoundRectRgn(menuPanel_.left, menuPanel_.top,
                                         menuPanel_.right + 1,
                                         menuPanel_.bottom + 1, 16, 16);
    CombineRgn(region, region, menuRegion, RGN_OR);
    DeleteObject(menuRegion);
  }
  if (vibrium::DwmRound(hwnd_, vibrium::Theme::Accent())) {
    if (region) DeleteObject(region);
  } else if (region && !SetWindowRgn(hwnd_, region, TRUE)) {
    DeleteObject(region);
  }
}

void SplitCorner::ShowFor(int pane, bool emptyPane, const RECT& stackScreenRect) {
  if (!hwnd_) return;
  hideAt_ = 0;
  target_ = 255;

  const bool changed = !shown_ || pane != pane_ || emptyPane != emptyPane_ ||
                       !EqualRect(&stackScreenRect, &stackScreen_);
  if (changed) {
    if (menuOpen_) OpenMenu(false);
    pane_ = pane;
    emptyPane_ = emptyPane;
    stackScreen_ = stackScreenRect;
    hot_ = Hot::kNone;
    Relayout();
  }
  const bool wasShown = shown_;
  if (!shown_) {
    shown_ = true;
    vibrium::FadeIn(hwnd_);
  }
  // MainWindow calls this every few milliseconds while the mouse rests on the
  // controls: only repaint or restart the fade when something changed.
  if (changed || !wasShown) InvalidateRect(hwnd_, nullptr, FALSE);
  if (changed || !wasShown || alpha_ != target_) {
    SetTimer(hwnd_, kFadeTimer, kFadeTimerMs, nullptr);
  }
}

void SplitCorner::RequestHide() {
  if (!shown_ || menuOpen_) return;
  if (hideAt_ == 0) hideAt_ = GetTickCount64() + kHideDelayMs;
}

void SplitCorner::HideNow() {
  if (!hwnd_) return;
  if (menuOpen_) OpenMenu(false);
  hideAt_ = 0;
  target_ = 0;
  alpha_ = 0;
  hot_ = Hot::kNone;
  KillTimer(hwnd_, kFadeTimer);
  ApplyAlpha();
  if (shown_) {
    shown_ = false;
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void SplitCorner::OpenMenu(bool open) {
  if (open == menuOpen_) return;
  menuOpen_ = open;
  if (open) {
    hideAt_ = 0;
    Relayout();
    // Capture the mouse so a click anywhere outside the menu closes it.
    SetCapture(hwnd_);
  } else {
    if (GetCapture() == hwnd_) ReleaseCapture();
    Relayout();
  }
  InvalidateRect(hwnd_, nullptr, TRUE);
}

void SplitCorner::Fire(SplitHoverCard::PaneAction action) {
  const auto callback = onAction_;
  const int pane = pane_;
  HideNow();
  if (callback) callback(pane, action);
}

SplitCorner::Hot SplitCorner::HitTest(int x, int y) const {
  const POINT p{x, y};
  if (menuOpen_) {
    for (int i = 0; i < 3; ++i) {
      if (PtInRect(&items_[i], p)) return static_cast<Hot>(static_cast<int>(Hot::kItem0) + i);
    }
  }
  if (!emptyPane_ && PtInRect(&menuButton_, p)) return Hot::kMenu;
  if (PtInRect(&closeButton_, p)) return Hot::kClose;
  return Hot::kNone;
}

void SplitCorner::Tick() {
  const ULONGLONG now = GetTickCount64();
  if (hideAt_ != 0 && now >= hideAt_ && !menuOpen_) {
    target_ = 0;
    hideAt_ = 0;
  }
  if (alpha_ < target_) {
    alpha_ = std::min(target_, alpha_ + kFadeInStep);
    ApplyAlpha();
  } else if (alpha_ > target_) {
    alpha_ = std::max(target_, alpha_ - kFadeOutStep);
    ApplyAlpha();
    if (alpha_ == 0) {
      KillTimer(hwnd_, kFadeTimer);
      shown_ = false;
      ShowWindow(hwnd_, SW_HIDE);
    }
  }
}

void SplitCorner::Paint(HDC hdc, const RECT& client) {
  const COLORREF accent = Theme::Accent();

  HBRUSH clear = CreateSolidBrush(kPanelBg);
  FillRect(hdc, &client, clear);
  DeleteObject(clear);

  RoundBox(hdc, stack_, kStackWidth, kPanelBg, accent, 1);

  auto drawButton = [&](const RECT& r, bool hot, bool isClose) {
    const int cx = (r.left + r.right) / 2;
    const int cy = (r.top + r.bottom) / 2;
    if (hot) RoundBox(hdc, r, kButton, kButtonHot, kButtonHot, 1);
    const COLORREF color = hot ? pageui::kText : pageui::kMuted;
    if (isClose) {
      HPEN pen = CreatePen(PS_SOLID, 2, color);
      HGDIOBJ oldPen = SelectObject(hdc, pen);
      MoveToEx(hdc, cx - 4, cy - 4, nullptr);
      vibrium::SmoothLineTo(hdc, cx + 5, cy + 5);
      MoveToEx(hdc, cx + 4, cy - 4, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 5, cy + 5);
      SelectObject(hdc, oldPen);
      DeleteObject(pen);
    } else if (!DrawTintedIcon(hdc, L"3dots.png", color, cx, cy, 14)) {
      HBRUSH brush = CreateSolidBrush(color);
      HGDIOBJ oldBrush = SelectObject(hdc, brush);
      HPEN pen = CreatePen(PS_SOLID, 1, color);
      HGDIOBJ oldPen = SelectObject(hdc, pen);
      for (int dy = -5; dy <= 5; dy += 5) {
        vibrium::SmoothEllipse(hdc, cx - 1, cy + dy - 1, cx + 2, cy + dy + 2);
      }
      SelectObject(hdc, oldPen);
      SelectObject(hdc, oldBrush);
      DeleteObject(pen);
      DeleteObject(brush);
    }
  };
  if (!emptyPane_) {
    drawButton(menuButton_, hot_ == Hot::kMenu || menuOpen_, false);
  }
  drawButton(closeButton_, hot_ == Hot::kClose, true);

  if (menuOpen_) {
    RoundBox(hdc, menuPanel_, 16, kMenuBg, accent, 1);
    HGDIOBJ oldFont = SelectObject(hdc, font_);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, pageui::kText);
    for (int i = 0; i < 3; ++i) {
      const bool hot = static_cast<int>(hot_) == static_cast<int>(Hot::kItem0) + i;
      if (hot) RoundBox(hdc, items_[i], 10, pageui::kPanel2, pageui::kPanel2, 1);
      RECT text{items_[i].left + 12, items_[i].top, items_[i].right - 8,
                items_[i].bottom};
      DrawTextW(hdc, kLabels[i], -1, &text,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(hdc, oldFont);
  }
}

LRESULT CALLBACK SplitCorner::WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                         LPARAM lParam) {
  SplitCorner* self =
      reinterpret_cast<SplitCorner*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    self = static_cast<SplitCorner*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT SplitCorner::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;

    case WM_ERASEBKGND:
      return 1;

    case WM_TIMER:
      if (wParam == kFadeTimer) {
        Tick();
        return 0;
      }
      break;

    case WM_MOUSEMOVE: {
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&track)) tracking_ = true;
      }
      // Being on the controls keeps them up.
      hideAt_ = 0;
      if (target_ == 0 && shown_) target_ = 255;
      const Hot hit = HitTest(MouseX(lParam), MouseY(lParam));
      if (hit != hot_) {
        hot_ = hit;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      tracking_ = false;
      if (hot_ != Hot::kNone) {
        hot_ = Hot::kNone;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;

    case WM_SETCURSOR:
      if (LOWORD(lParam) == HTCLIENT && hot_ != Hot::kNone) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;

    case WM_LBUTTONDOWN: {
      const int x = MouseX(lParam);
      const int y = MouseY(lParam);
      const Hot hit = HitTest(x, y);

      if (menuOpen_) {
        if (hit >= Hot::kItem0) {
          static const SplitHoverCard::PaneAction actions[3] = {
              SplitHoverCard::PaneAction::kClose,
              SplitHoverCard::PaneAction::kRemove,
              SplitHoverCard::PaneAction::kChange};
          Fire(actions[static_cast<int>(hit) - static_cast<int>(Hot::kItem0)]);
          return 0;
        }
        if (hit == Hot::kClose) {
          Fire(SplitHoverCard::PaneAction::kClose);
          return 0;
        }
        // The dots button, or a click anywhere else: close the menu.
        OpenMenu(false);
        return 0;
      }

      if (hit == Hot::kClose) {
        Fire(SplitHoverCard::PaneAction::kClose);
      } else if (hit == Hot::kMenu) {
        OpenMenu(true);
      }
      return 0;
    }

    case WM_CAPTURECHANGED:
      // Something else took the mouse: the menu closes.
      if (menuOpen_ && reinterpret_cast<HWND>(lParam) != hwnd_) {
        menuOpen_ = false;
        Relayout();
        InvalidateRect(hwnd_, nullptr, TRUE);
      }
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