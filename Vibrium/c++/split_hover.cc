#include "split_hover.h"
#include "smooth_gdi.h"

#include <windowsx.h>

#include <algorithm>

#include "icon_util.h"
#include "native_page.h"
#include "theme.h"

namespace vibrium {

namespace {

constexpr wchar_t kCardClass[] = L"VibriumSplitHoverCard";
constexpr int kCardWidth = 440;
constexpr int kCardHeight = 292;
constexpr int kHeaderHeight = 28;  // icon, title and buttons above a snapshot
constexpr int kCardPad = 12;
constexpr int kCardRadius = 16;
constexpr int kPaneGap = 6;
constexpr int kPaneRadius = 10;
constexpr int kButtonSize = 20;
constexpr int kButtonMargin = 5;
constexpr int kMenuWidth = 252;
constexpr int kMenuRowHeight = 32;
constexpr int kMenuPad = 6;
constexpr int kPageWidth = 320;
constexpr int kPageThumbHeight = 170;
constexpr int kPageLine = 18;
constexpr COLORREF kMenuBg = RGB(28, 28, 32);
constexpr COLORREF kButtonHot = RGB(66, 66, 72);

constexpr int kMenuRows = 4;
const wchar_t* const kMenuLabels[kMenuRows] = {
    L"Close", L"Remove from split view", L"Change page",
    L"Remove everything from split view"};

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

void PaintText(HDC hdc, const std::wstring& text, RECT rect, HFONT font,
               COLORREF color, UINT flags) {
  HGDIOBJ old = SelectObject(hdc, font);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, color);
  DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &rect,
            flags | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(hdc, old);
}

// Draws `thumb` so that it fills `target` (scaled to cover it, anchored at the
// top, the way a browser shows the top of a page).
void DrawSnapshot(HDC hdc, HBITMAP thumb, const RECT& target) {
  BITMAP info{};
  if (!thumb || GetObjectW(thumb, sizeof(info), &info) != sizeof(info) ||
      info.bmWidth <= 0 || info.bmHeight <= 0) {
    return;
  }
  const int dstW = target.right - target.left;
  const int dstH = target.bottom - target.top;
  if (dstW <= 0 || dstH <= 0) return;

  // Source rectangle with the target's aspect ratio.
  int srcW = info.bmWidth;
  int srcH = static_cast<int>(static_cast<long long>(srcW) * dstH / dstW);
  if (srcH > info.bmHeight) {
    srcH = info.bmHeight;
    srcW = static_cast<int>(static_cast<long long>(srcH) * dstW / dstH);
  }
  const int srcX = (info.bmWidth - srcW) / 2;

  HDC mem = CreateCompatibleDC(hdc);
  if (!mem) return;
  HGDIOBJ old = SelectObject(mem, thumb);
  const int oldMode = SetStretchBltMode(hdc, HALFTONE);
  SetBrushOrgEx(hdc, 0, 0, nullptr);
  StretchBlt(hdc, target.left, target.top, dstW, dstH, mem, srcX, 0, srcW,
             srcH, SRCCOPY);
  SetStretchBltMode(hdc, oldMode);
  SelectObject(mem, old);
  DeleteDC(mem);
}

void Outline(HDC hdc, const RECT& rect, int radius, COLORREF color, int width) {
  HPEN pen = CreatePen(PS_SOLID, width, color);
  HGDIOBJ oldPen = SelectObject(hdc, pen);
  HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  vibrium::SmoothRoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
  SelectObject(hdc, oldBrush);
  SelectObject(hdc, oldPen);
  DeleteObject(pen);
}

}  // namespace

SplitHoverCard::~SplitHoverCard() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (fontBold_) DeleteObject(fontBold_);
  if (fontSmall_) DeleteObject(fontSmall_);
  if (fontMenu_) DeleteObject(fontMenu_);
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

  // Not activating, so clicking a button never takes the focus from the page.
  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kCardClass, L"",
                          WS_POPUP, 0, 0, kCardWidth, kCardHeight, owner_,
                          nullptr, instance, this);
  if (!hwnd_) return false;

  fontBold_ = MakeFont(12, FW_SEMIBOLD);
  fontSmall_ = MakeFont(11, FW_NORMAL);
  fontMenu_ = MakeFont(13, FW_NORMAL);
  return true;
}

bool SplitHoverCard::ContainsCursor() const {
  if (!hwnd_ || !visible_) return false;
  POINT cursor{};
  GetCursorPos(&cursor);
  RECT rect{};
  GetWindowRect(hwnd_, &rect);
  return PtInRect(&rect, cursor) != FALSE;
}

void SplitHoverCard::Show(POINT topLeftScreen, const split::Layout& layout,
                          std::vector<PaneInfo> panes) {
  if (!hwnd_) return;
  layout_ = layout;
  panes_ = std::move(panes);
  menuPane_ = -1;
  hot_ = -1;
  pageMode_ = false;

  BuildHits();
  Place(topLeftScreen, kCardWidth, kCardHeight);
}

void SplitHoverCard::ShowPage(POINT topLeftScreen, PaneInfo page) {
  if (!hwnd_) return;
  if (page.title.empty()) page.title = L"New Tab";
  pageMode_ = true;
  menuPane_ = -1;
  hot_ = -1;
  hits_.clear();
  paneRects_.clear();

  // The whole title, wrapped over as many lines as it needs (up to five).
  RECT measure{0, 0, kPageWidth - 2 * kCardPad, 0};
  HDC hdc = GetDC(hwnd_);
  HGDIOBJ old = SelectObject(hdc, fontMenu_);
  DrawTextW(hdc, page.title.c_str(), -1, &measure,
            DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
  SelectObject(hdc, old);
  ReleaseDC(hwnd_, hdc);
  titleHeight_ = std::clamp<int>(measure.bottom, kPageLine, 5 * kPageLine);

  int height = 2 * kCardPad + titleHeight_;
  if (!page.host.empty()) height += kPageLine;
  if (page.thumb) height += kPageThumbHeight + 8;

  panes_.clear();
  panes_.push_back(std::move(page));
  Place(topLeftScreen, kPageWidth, height);
}

void SplitHoverCard::Place(POINT topLeftScreen, int width, int height) {
  int x = topLeftScreen.x;
  int y = topLeftScreen.y;
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  HMONITOR handle = MonitorFromPoint(topLeftScreen, MONITOR_DEFAULTTONEAREST);
  if (GetMonitorInfoW(handle, &monitor)) {
    x = std::min<int>(x, monitor.rcWork.right - width);
    x = std::max<int>(x, monitor.rcWork.left);
    y = std::min<int>(y, monitor.rcWork.bottom - height);
  }

  SetWindowPos(hwnd_, HWND_TOP, x, y, width, height, SWP_NOACTIVATE);
  HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                   kCardRadius, kCardRadius);
  if (vibrium::DwmRound(hwnd_, vibrium::Theme::Accent())) {
    if (region) DeleteObject(region);
  } else if (region && !SetWindowRgn(hwnd_, region, TRUE)) {
    DeleteObject(region);
  }

  visible_ = true;
  vibrium::FadeIn(hwnd_);
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void SplitHoverCard::Hide() {
  menuPane_ = -1;
  hot_ = -1;
  if (!hwnd_ || !visible_) return;
  visible_ = false;
  ShowWindow(hwnd_, SW_HIDE);
}

// Works out where the panes and their buttons are, and the open menu's rows.
void SplitHoverCard::BuildHits() {
  hits_.clear();
  paneRects_.clear();

  const split::PixelRect inner{kCardPad, kCardPad, kCardWidth - kCardPad,
                               kCardHeight - kCardPad};
  const int count = std::min<int>(layout_.panes, static_cast<int>(panes_.size()));
  for (int i = 0; i < count; ++i) {
    const split::PixelRect r = split::PaneRect(layout_, i, inner, kPaneGap);
    const RECT pane{r.left, r.top, r.right, r.bottom};
    paneRects_.push_back(pane);

    const int width = pane.right - pane.left;
    const int height = pane.bottom - pane.top;
    if (width < 52 || height < 34) continue;  // too small for buttons

    const RECT close{pane.right - kButtonMargin - kButtonSize,
                     pane.top + kButtonMargin, pane.right - kButtonMargin,
                     pane.top + kButtonMargin + kButtonSize};
    hits_.push_back({close, Kind::kClose, i, 0});
    if (!panes_[i].empty) {
      const RECT menu{close.left - 3 - kButtonSize, close.top, close.left - 3,
                      close.bottom};
      hits_.push_back({menu, Kind::kMenu, i, 0});
    }
  }

  // The open menu goes last so it wins the hit test.
  if (menuPane_ >= 0) {
    RECT anchor{};
    for (const Hit& hit : hits_) {
      if (hit.kind == Kind::kMenu && hit.pane == menuPane_) anchor = hit.rect;
    }
    const int height = kMenuRows * kMenuRowHeight + 2 * kMenuPad;
    int left = anchor.right - kMenuWidth;
    int top = anchor.bottom + 4;
    left = std::max(6, std::min<int>(left, kCardWidth - kMenuWidth - 6));
    if (top + height > kCardHeight - 6) top = anchor.top - 4 - height;
    top = std::max(6, top);
    menuRect_ = RECT{left, top, left + kMenuWidth, top + height};
    for (int row = 0; row < kMenuRows; ++row) {
      const RECT item{left + 4, top + kMenuPad + row * kMenuRowHeight,
                      left + kMenuWidth - 4,
                      top + kMenuPad + (row + 1) * kMenuRowHeight};
      hits_.push_back({item, Kind::kMenuItem, menuPane_, row});
    }
  }
}

int SplitHoverCard::HitAt(int x, int y) const {
  const POINT point{x, y};
  for (int i = static_cast<int>(hits_.size()) - 1; i >= 0; --i) {
    if (PtInRect(&hits_[i].rect, point)) return i;
  }
  return -1;
}

void SplitHoverCard::Fire(int pane, PaneAction action) {
  const auto callback = onAction_;
  Hide();
  if (callback) callback(pane, action);
}

void SplitHoverCard::Paint(HDC hdc, const RECT& client) {
  const COLORREF accent = Theme::Accent();

  HBRUSH background = CreateSolidBrush(pageui::kPanel);
  FillRect(hdc, &client, background);
  DeleteObject(background);
  RoundBox(hdc, RECT{1, 1, client.right - 1, client.bottom - 1}, kCardRadius,
           pageui::kPanel, accent, 2);
  if (pageMode_) {
    PaintPage(hdc, client);
    return;
  }

  for (int i = 0; i < static_cast<int>(paneRects_.size()); ++i) {
    const RECT& pane = paneRects_[i];
    const PaneInfo& info = panes_[i];
    RoundBox(hdc, pane, kPaneRadius, pageui::kPanel2,
             info.focused ? accent : pageui::kPanel2, info.focused ? 2 : 1);

    const int width = pane.right - pane.left;
    const int height = pane.bottom - pane.top;
    if (width < 28 || height < 28) continue;

    // Room taken by the buttons in the top right corner.
    const bool hasButtons = width >= 52 && height >= 34;
    const int buttonsWidth =
        hasButtons ? (info.empty ? 1 : 2) * kButtonSize + (info.empty ? 0 : 3) +
                         kButtonMargin + 4
                   : 0;

    if (info.empty) {
      PaintText(hdc, L"Empty",
                RECT{pane.left + 6, pane.top, pane.right - 6, pane.bottom},
                fontSmall_, pageui::kMuted,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      continue;
    }

    // With a snapshot: a slim header (icon, title, buttons) over the page.
    if (info.thumb && height > kHeaderHeight + 12) {
      HRGN clip = CreateRoundRectRgn(pane.left, pane.top, pane.right + 1,
                                     pane.bottom + 1, kPaneRadius, kPaneRadius);
      SelectClipRgn(hdc, clip);
      const RECT body{pane.left, pane.top + kHeaderHeight, pane.right,
                      pane.bottom};
      DrawSnapshot(hdc, info.thumb, body);
      const RECT header{pane.left, pane.top, pane.right,
                        pane.top + kHeaderHeight};
      HBRUSH headerBrush = CreateSolidBrush(RGB(14, 14, 18));
      FillRect(hdc, &header, headerBrush);
      DeleteObject(headerBrush);
      SelectClipRgn(hdc, nullptr);
      DeleteObject(clip);
      Outline(hdc, pane, kPaneRadius, info.focused ? accent : pageui::kPanel2,
              info.focused ? 2 : 1);

      if (info.icon) {
        DrawFavicon(hdc, info.icon, pane.left + 8, pane.top + 7, 14);
      } else {
        HBRUSH dot = CreateSolidBrush(accent);
        HPEN pen = CreatePen(PS_SOLID, 1, accent);
        HGDIOBJ oldBrush = SelectObject(hdc, dot);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        vibrium::SmoothEllipse(hdc, pane.left + 9, pane.top + 8, pane.left + 21, pane.top + 20);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(dot);
        DeleteObject(pen);
      }
      const int titleRight = pane.right - buttonsWidth;
      if (titleRight - (pane.left + 28) >= 30) {
        PaintText(hdc, info.title.empty() ? std::wstring(L"New Tab") : info.title,
                  RECT{pane.left + 28, pane.top, titleRight,
                       pane.top + kHeaderHeight},
                  fontBold_, pageui::kText,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      }
      continue;
    }

    if (info.icon) {
      DrawFavicon(hdc, info.icon, pane.left + 7, pane.top + 8, 14);
    } else {
      HBRUSH dot = CreateSolidBrush(accent);
      HPEN pen = CreatePen(PS_SOLID, 1, accent);
      HGDIOBJ oldBrush = SelectObject(hdc, dot);
      HGDIOBJ oldPen = SelectObject(hdc, pen);
      vibrium::SmoothEllipse(hdc, pane.left + 8, pane.top + 9, pane.left + 20, pane.top + 21);
      SelectObject(hdc, oldBrush);
      SelectObject(hdc, oldPen);
      DeleteObject(dot);
      DeleteObject(pen);
    }

    // The title sits beside the icon in a wide pane, below it in a narrow one.
    const bool beside = width >= 150;
    RECT titleRect = beside
        ? RECT{pane.left + 26, pane.top + 6,
               std::max<int>(pane.left + 40, pane.right - buttonsWidth),
               pane.top + 26}
        : RECT{pane.left + 8, pane.top + 30, pane.right - 8,
               std::min<int>(pane.bottom - 6, pane.top + 30 + 30)};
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

  // Buttons.
  for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
    const Hit& hit = hits_[i];
    if (hit.kind == Kind::kMenuItem) continue;
    const bool hot = i == hot_ || (hit.kind == Kind::kMenu && menuPane_ == hit.pane);
    const RECT& r = hit.rect;
    const int cx = (r.left + r.right) / 2;
    const int cy = (r.top + r.bottom) / 2;
    if (hot) RoundBox(hdc, r, kButtonSize, kButtonHot, kButtonHot, 1);

    if (hit.kind == Kind::kClose) {
      HPEN pen = CreatePen(PS_SOLID, 2, hot ? pageui::kText : pageui::kMuted);
      HGDIOBJ oldPen = SelectObject(hdc, pen);
      MoveToEx(hdc, cx - 4, cy - 4, nullptr);
      vibrium::SmoothLineTo(hdc, cx + 5, cy + 5);
      MoveToEx(hdc, cx + 4, cy - 4, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 5, cy + 5);
      SelectObject(hdc, oldPen);
      DeleteObject(pen);
    } else {
      const COLORREF color = hot ? pageui::kText : pageui::kMuted;
      if (!DrawTintedIcon(hdc, L"3dots.png", color, cx, cy, 14)) {
        HBRUSH brush = CreateSolidBrush(color);
        HGDIOBJ oldBrush = SelectObject(hdc, brush);
        HPEN pen = CreatePen(PS_SOLID, 1, color);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        for (int dy = -5; dy <= 5; dy += 5) vibrium::SmoothEllipse(hdc, cx - 1, cy + dy - 1, cx + 2, cy + dy + 2);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);
      }
    }
  }

  // The open three-dot menu, on top of everything.
  if (menuPane_ >= 0) {
    RoundBox(hdc, menuRect_, 14, kMenuBg, accent, 1);
    for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
      const Hit& hit = hits_[i];
      if (hit.kind != Kind::kMenuItem) continue;
      if (i == hot_) {
        RoundBox(hdc, hit.rect, 10, pageui::kPanel2, pageui::kPanel2, 1);
      }
      PaintText(hdc, kMenuLabels[hit.index],
                RECT{hit.rect.left + 12, hit.rect.top, hit.rect.right - 8,
                     hit.rect.bottom},
                fontMenu_, pageui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
  }
}

void SplitHoverCard::PaintPage(HDC hdc, const RECT& client) {
  if (panes_.empty()) return;
  const PaneInfo& page = panes_[0];
  const int left = kCardPad;
  const int right = client.right - kCardPad;
  int top = kCardPad;

  PaintText(hdc, page.title, RECT{left, top, right, top + titleHeight_},
            fontMenu_, pageui::kText, DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL);
  top += titleHeight_;

  if (!page.host.empty()) {
    PaintText(hdc, page.host, RECT{left, top, right, top + kPageLine},
              fontSmall_, pageui::kMuted,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    top += kPageLine;
  }

  if (page.thumb) {
    const RECT body{left, top + 8, right, top + 8 + kPageThumbHeight};
    HRGN clip = CreateRoundRectRgn(body.left, body.top, body.right + 1,
                                   body.bottom + 1, kPaneRadius, kPaneRadius);
    SelectClipRgn(hdc, clip);
    DrawSnapshot(hdc, page.thumb, body);
    SelectClipRgn(hdc, nullptr);
    DeleteObject(clip);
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

    case WM_ERASEBKGND:
      return 1;

    case WM_MOUSEMOVE: {
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&track)) tracking_ = true;
      }
      const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      if (hit != hot_) {
        hot_ = hit;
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

    case WM_LBUTTONDOWN: {
      const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      const Hit target = hit >= 0 ? hits_[hit] : Hit{};

      if (menuPane_ >= 0) {
        if (hit >= 0 && target.kind == Kind::kMenuItem) {
          static const PaneAction actions[kMenuRows] = {
              PaneAction::kClose, PaneAction::kRemove, PaneAction::kChange,
              PaneAction::kRemoveAll};
          Fire(target.pane, actions[target.index]);
          return 0;
        }
        // Anything else just closes the menu (so the dots button toggles it).
        menuPane_ = -1;
        BuildHits();
        hot_ = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
      }

      if (hit < 0) return 0;
      if (target.kind == Kind::kClose) {
        Fire(target.pane, PaneAction::kClose);
      } else if (target.kind == Kind::kMenu) {
        menuPane_ = target.pane;
        BuildHits();
        hot_ = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }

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