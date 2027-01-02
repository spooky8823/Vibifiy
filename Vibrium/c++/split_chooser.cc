#include "split_chooser.h"
#include "smooth_gdi.h"

#include <windowsx.h>

#include <algorithm>
#include <string>

#include "icon_util.h"
#include "native_page.h"
#include "theme.h"

namespace vibrium {

namespace {

constexpr wchar_t kChooserClass[] = L"VibriumSplitChooser";
constexpr int kEditId = 1;

constexpr int kPad = 22;
constexpr int kTitleTop = 18;
constexpr int kTitleHeight = 28;
constexpr int kUrlTop = 62;
constexpr int kUrlHeight = 42;
constexpr int kLabelHeight = 24;
constexpr int kChipHeight = 30;
constexpr int kChipGap = 8;
constexpr int kRowHeight = 46;
constexpr int kRowGap = 4;
constexpr int kScrollStep = 48;
constexpr int kRegionEllipse = 12;  // matches the page panes' rounded corners

inline COLORREF Background() { return Theme::Tinted(RGB(18, 18, 20), 18); }
inline COLORREF PillColor() { return Theme::Tinted(RGB(35, 35, 39), 30); }
inline COLORREF PillBorder() { return Theme::Tinted(RGB(68, 68, 74), 48); }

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

void Disc(HDC hdc, int cx, int cy, int radius, COLORREF color) {
  HBRUSH brush = CreateSolidBrush(color);
  HPEN pen = CreatePen(PS_SOLID, 1, color);
  HGDIOBJ oldBrush = SelectObject(hdc, brush);
  HGDIOBJ oldPen = SelectObject(hdc, pen);
  vibrium::SmoothEllipse(hdc, cx - radius, cy - radius, cx + radius, cy + radius);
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

std::wstring Trimmed(const std::wstring& value) {
  const size_t first = value.find_first_not_of(L" \t\r\n");
  if (first == std::wstring::npos) return L"";
  const size_t last = value.find_last_not_of(L" \t\r\n");
  return value.substr(first, last - first + 1);
}

}  // namespace

SplitChooser::~SplitChooser() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (editBrush_) DeleteObject(editBrush_);
  if (fontTitle_) DeleteObject(fontTitle_);
  if (fontBody_) DeleteObject(fontBody_);
  if (fontBold_) DeleteObject(fontBold_);
  if (fontSmall_) DeleteObject(fontSmall_);
}

bool SplitChooser::Create(HWND parent, HINSTANCE instance) {
  instance_ = instance;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance_;
  wc.lpszClassName = kChooserClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }

  hwnd_ = CreateWindowExW(0, kChooserClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0,
                          0, 100, 100, parent, nullptr, instance_, this);
  if (!hwnd_) return false;

  fontTitle_ = MakeFont(17, FW_SEMIBOLD);
  fontBody_ = MakeFont(14, FW_NORMAL);
  fontBold_ = MakeFont(14, FW_SEMIBOLD);
  fontSmall_ = MakeFont(12, FW_NORMAL);
  editBrush_ = CreateSolidBrush(PillColor());

  edit_ = CreateWindowExW(0, L"EDIT", L"",
                          WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                          0, 0, 100, 22, hwnd_,
                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditId)),
                          instance_, nullptr);
  if (!edit_) return false;
  SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(fontBody_), TRUE);
  SendMessageW(edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
               MAKELPARAM(0, 0));
  SetWindowLongPtrW(edit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  originalEditProc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
      edit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
  return true;
}

void SplitChooser::Place(const RECT& rect) {
  if (!hwnd_) return;
  const int width = std::max<int>(0, rect.right - rect.left);
  const int height = std::max<int>(0, rect.bottom - rect.top);
  const bool wasShown = IsShown();
  SetWindowPos(hwnd_, HWND_TOP, rect.left, rect.top, width, height,
               SWP_NOACTIVATE | SWP_SHOWWINDOW);

  HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, kRegionEllipse,
                                   kRegionEllipse);
  if (region && !SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);

  dirty_ = true;
  BuildItems();
  if (!wasShown) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SplitChooser::Hide() {
  if (hwnd_ && IsWindowVisible(hwnd_)) ShowWindow(hwnd_, SW_HIDE);
}

bool SplitChooser::IsShown() const {
  return hwnd_ && IsWindowVisible(hwnd_) != FALSE;
}

void SplitChooser::SetData(std::vector<Isolation> isolations,
                           std::vector<OpenTab> tabs,
                           const std::string& defaultIsolationId) {
  isolations_ = std::move(isolations);
  tabs_ = std::move(tabs);

  bool stillThere = false;
  for (const Isolation& isolation : isolations_) {
    if (isolation.id == selectedIsolation_) stillThere = true;
  }
  if (!chosen_ || !stillThere) {
    selectedIsolation_ = defaultIsolationId;
    chosen_ = false;
  }
  dirty_ = true;
  if (hwnd_ && IsShown()) {
    BuildItems();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
}

void SplitChooser::SetBackVisible(bool visible) {
  if (backVisible_ == visible) return;
  backVisible_ = visible;
  dirty_ = true;
  if (hwnd_ && IsShown()) {
    BuildItems();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
}

void SplitChooser::FocusUrl() {
  if (edit_) SetFocus(edit_);
}

void SplitChooser::RefreshColours() {
  if (editBrush_) DeleteObject(editBrush_);
  editBrush_ = CreateSolidBrush(PillColor());
  if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

void SplitChooser::Notify() {
  if (onFocus_) onFocus_(pane_);
}

int SplitChooser::MaxScroll() const {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int viewport = client.bottom - ViewportTop();
  return std::max(0, contentHeight_ - viewport);
}

// Lays out everything below the URL box: the isolation chips, then the tab
// rows. Rectangles are in content coordinates; Paint and HitItem apply the
// scroll offset.
void SplitChooser::BuildItems() {
  if (!hwnd_ || !dirty_) return;
  dirty_ = false;
  items_.clear();

  RECT client{};
  GetClientRect(hwnd_, &client);
  const int width = client.right;

  urlPill_ = RECT{kPad, kUrlTop, std::max<int>(kPad + 80, width - kPad),
                  kUrlTop + kUrlHeight};
  urlBottom_ = urlPill_.bottom;
  goButton_ = RECT{urlPill_.right - 36, urlPill_.top + 6, urlPill_.right - 8,
                   urlPill_.bottom - 6};
  items_.push_back({goButton_, Kind::kGo, 0});
  if (backVisible_) {
    backButton_ = RECT{kPad - 6, kTitleTop - 2, kPad + 26, kTitleTop + 30};
    items_.push_back({backButton_, Kind::kBack, 0});
  }

  // The edit control sits inside the pill, left of the go button.
  const int editHeight = 22;
  SetWindowPos(edit_, nullptr, urlPill_.left + 16,
               urlPill_.top + (kUrlHeight - editHeight) / 2,
               std::max<int>(20, goButton_.left - 8 - (urlPill_.left + 16)),
               editHeight, SWP_NOZORDER | SWP_NOACTIVATE);

  HDC dc = GetDC(hwnd_);
  HGDIOBJ oldFont = SelectObject(dc, fontBold_);

  int y = 0;  // content coordinates, 0 = ViewportTop()
  y += kLabelHeight;  // "Isolation" label

  // Chips wrap onto new rows.
  int x = kPad;
  const int maxRight = std::max<int>(kPad + 60, width - kPad);
  for (int i = 0; i < static_cast<int>(isolations_.size()); ++i) {
    SIZE size{};
    GetTextExtentPoint32W(dc, isolations_[i].name.c_str(),
                          static_cast<int>(isolations_[i].name.size()), &size);
    int chipWidth = std::min<int>(size.cx + 44, maxRight - kPad);
    if (x + chipWidth > maxRight && x > kPad) {
      x = kPad;
      y += kChipHeight + kChipGap;
    }
    items_.push_back({RECT{x, y, x + chipWidth, y + kChipHeight}, Kind::kChip, i});
    x += chipWidth + kChipGap;
  }
  y += kChipHeight + 16;

  y += kLabelHeight;  // "Open tabs" label
  for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
    items_.push_back({RECT{kPad, y, maxRight, y + kRowHeight}, Kind::kTab, i});
    y += kRowHeight + kRowGap;
  }
  if (tabs_.empty()) y += kRowHeight;  // room for "No tabs open"
  y += 16;

  SelectObject(dc, oldFont);
  ReleaseDC(hwnd_, dc);

  contentHeight_ = y;
  scroll_ = std::min(scroll_, MaxScroll());
  if (scroll_ < 0) scroll_ = 0;
}

int SplitChooser::HitItem(int x, int y) const {
  const POINT point{x, y};
  for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
    const Item& item = items_[i];
    if (item.kind == Kind::kGo || item.kind == Kind::kBack) {
      if (PtInRect(&item.rect, point)) return i;
      continue;
    }
    if (y < ViewportTop()) continue;  // scrolled under the URL box
    RECT shifted = item.rect;
    OffsetRect(&shifted, 0, ViewportTop() - scroll_);
    if (PtInRect(&shifted, point)) return i;
  }
  return -1;
}

void SplitChooser::ScrollBy(int delta) {
  const int next = std::clamp(scroll_ + delta, 0, MaxScroll());
  if (next == scroll_) return;
  scroll_ = next;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void SplitChooser::Submit() {
  wchar_t buffer[2048]{};
  GetWindowTextW(edit_, buffer, static_cast<int>(std::size(buffer)));
  const std::wstring text = Trimmed(buffer);
  if (text.empty()) return;
  if (onOpenUrl_) onOpenUrl_(pane_, text, selectedIsolation_);
}

void SplitChooser::Paint(HDC hdc, const RECT& client) {
  const COLORREF accent = Theme::Accent();

  HBRUSH background = CreateSolidBrush(Background());
  FillRect(hdc, &client, background);
  DeleteObject(background);

  // Heading and the URL box stay put while the lists scroll.
  {
    const int titleLeft = backVisible_ ? kPad + 34 : kPad;
    PaintText(hdc, backVisible_ ? L"Change page" : L"Open a page in this panel",
              RECT{titleLeft, kTitleTop, client.right - kPad,
                   kTitleTop + kTitleHeight},
              fontTitle_, pageui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  }
  if (backVisible_) {
    const bool backHot = hot_ >= 0 && hot_ < static_cast<int>(items_.size()) &&
                         items_[hot_].kind == Kind::kBack;
    const int cx = (backButton_.left + backButton_.right) / 2;
    const int cy = (backButton_.top + backButton_.bottom) / 2;
    if (backHot) {
      RoundBox(hdc, backButton_, backButton_.bottom - backButton_.top,
               pageui::kPanel2, pageui::kPanel2, 1);
    }
    if (!DrawTintedIcon(hdc, L"backward.png", pageui::kText, cx, cy, 20)) {
      HPEN pen = CreatePen(PS_SOLID, 2, pageui::kText);
      HGDIOBJ oldPen = SelectObject(hdc, pen);
      MoveToEx(hdc, cx + 5, cy, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 5, cy);
      MoveToEx(hdc, cx - 1, cy - 4, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 5, cy);
      vibrium::SmoothLineTo(hdc, cx - 1, cy + 5);
      SelectObject(hdc, oldPen);
      DeleteObject(pen);
    }
  }

  RoundBox(hdc, urlPill_, urlPill_.bottom - urlPill_.top, PillColor(),
           PillBorder(), 1);
  const bool goHot = hot_ >= 0 && hot_ < static_cast<int>(items_.size()) &&
                     items_[hot_].kind == Kind::kGo;
  RoundBox(hdc, goButton_, goButton_.bottom - goButton_.top,
           goHot ? accent : Theme::Tinted(RGB(52, 52, 58), 40),
           goHot ? accent : Theme::Tinted(RGB(52, 52, 58), 40), 1);
  {
    // An arrow pointing right.
    const int cx = (goButton_.left + goButton_.right) / 2;
    const int cy = (goButton_.top + goButton_.bottom) / 2;
    HPEN pen = CreatePen(PS_SOLID, 2, goHot ? RGB(255, 255, 255) : accent);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    MoveToEx(hdc, cx - 5, cy, nullptr);
    vibrium::SmoothLineTo(hdc, cx + 5, cy);
    MoveToEx(hdc, cx + 1, cy - 4, nullptr);
    vibrium::SmoothLineTo(hdc, cx + 5, cy);
    vibrium::SmoothLineTo(hdc, cx + 1, cy + 5);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
  }

  // Everything below is clipped to the scrolling viewport.
  const int top = ViewportTop();
  const int saved = SaveDC(hdc);
  IntersectClipRect(hdc, 0, top, client.right, client.bottom);
  const int shift = top - scroll_;

  PaintText(hdc, L"Isolation",
            RECT{kPad + 2, shift, client.right - kPad, shift + kLabelHeight},
            fontSmall_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

  int tabsLabelY = 0;
  for (const Item& item : items_) {
    if (item.kind == Kind::kChip) tabsLabelY = std::max<int>(tabsLabelY, item.rect.bottom);
  }
  if (isolations_.empty()) tabsLabelY = kLabelHeight;
  tabsLabelY += 16;
  PaintText(hdc, L"Open tabs",
            RECT{kPad + 2, shift + tabsLabelY, client.right - kPad,
                 shift + tabsLabelY + kLabelHeight},
            fontSmall_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const Item& item = items_[i];
    if (item.kind == Kind::kGo || item.kind == Kind::kBack) continue;
    RECT r = item.rect;
    OffsetRect(&r, 0, shift);
    if (r.bottom < top || r.top > client.bottom) continue;
    const bool hot = (i == hot_);

    if (item.kind == Kind::kChip) {
      const Isolation& isolation = isolations_[item.index];
      const bool selected = isolation.id == selectedIsolation_;
      RoundBox(hdc, r, r.bottom - r.top,
               hot ? RGB(52, 52, 58) : pageui::kPanel2,
               selected ? accent : (hot ? RGB(90, 90, 98) : pageui::kPanel2),
               selected ? 2 : 1);
      Disc(hdc, r.left + 17, (r.top + r.bottom) / 2, 5, isolation.color);
      PaintText(hdc, isolation.name,
                RECT{r.left + 30, r.top, r.right - 10, r.bottom}, fontBold_,
                selected ? pageui::kText : pageui::kMuted,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
      const OpenTab& tab = tabs_[item.index];
      if (hot) RoundBox(hdc, r, 14, pageui::kPanel2, pageui::kPanel2, 1);
      if (tab.icon) {
        DrawFavicon(hdc, tab.icon, r.left + 12, (r.top + r.bottom) / 2 - 9, 18);
      } else {
        Disc(hdc, r.left + 21, (r.top + r.bottom) / 2, 7, accent);
      }
      PaintText(hdc, tab.title.empty() ? std::wstring(L"New Tab") : tab.title,
                RECT{r.left + 42, r.top + 6, r.right - 12, r.top + 25},
                fontBold_, pageui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      PaintText(hdc, tab.host,
                RECT{r.left + 42, r.top + 25, r.right - 12, r.bottom - 4},
                fontSmall_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
  }

  if (tabs_.empty()) {
    int lastBottom = shift + tabsLabelY + kLabelHeight;
    PaintText(hdc, L"No tabs open",
              RECT{kPad + 2, lastBottom, client.right - kPad,
                   lastBottom + kRowHeight},
              fontBody_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  }
  RestoreDC(hdc, saved);

  // Slim scrollbar when the lists are longer than the pane.
  const int maxScroll = MaxScroll();
  if (maxScroll > 0) {
    const int viewport = client.bottom - top;
    const int thumb = std::max(24, viewport * viewport / contentHeight_);
    const int travel = viewport - thumb;
    const int thumbTop = top + (travel * scroll_) / maxScroll;
    RECT bar{client.right - 7, thumbTop, client.right - 3, thumbTop + thumb};
    RoundBox(hdc, bar, 4, RGB(90, 90, 98), RGB(90, 90, 98), 1);
  }
}

LRESULT CALLBACK SplitChooser::WindowProc(HWND hwnd, UINT message,
                                          WPARAM wParam, LPARAM lParam) {
  SplitChooser* self =
      reinterpret_cast<SplitChooser*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    self = static_cast<SplitChooser*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT CALLBACK SplitChooser::EditProc(HWND hwnd, UINT message, WPARAM wParam,
                                        LPARAM lParam) {
  auto* self =
      reinterpret_cast<SplitChooser*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) {
    if (message == WM_KEYDOWN && wParam == VK_RETURN) {
      self->Submit();
      return 0;
    }
    if (message == WM_CHAR && wParam == VK_RETURN) return 0;  // no beep
    if (message == WM_KEYDOWN && wParam == 'A' &&
        (GetKeyState(VK_CONTROL) & 0x8000)) {
      SendMessageW(hwnd, EM_SETSEL, 0, -1);
      return 0;
    }
    if (message == WM_SETFOCUS) self->Notify();
    if (self->originalEditProc_) {
      return CallWindowProcW(self->originalEditProc_, hwnd, message, wParam,
                             lParam);
    }
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT SplitChooser::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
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
        BuildItems();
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

    case WM_SIZE:
      dirty_ = true;
      BuildItems();
      InvalidateRect(hwnd_, nullptr, FALSE);
      return 0;

    case WM_CTLCOLOREDIT: {
      HDC editDc = reinterpret_cast<HDC>(wParam);
      SetTextColor(editDc, pageui::kText);
      SetBkColor(editDc, PillColor());
      return reinterpret_cast<LRESULT>(editBrush_);
    }

    case WM_MOUSEMOVE: {
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&track)) tracking_ = true;
      }
      const int hit = HitItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      if (hit != hot_) {
        hot_ = hit;
        SetCursor(LoadCursorW(nullptr, hit >= 0 ? IDC_HAND : IDC_ARROW));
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

    case WM_MOUSEWHEEL: {
      const int notches = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
      ScrollBy(-notches * kScrollStep);
      return 0;
    }

    case WM_LBUTTONDOWN: {
      Notify();
      SetFocus(hwnd_);  // take the focus off the URL box when clicking away
      const int x = GET_X_LPARAM(lParam);
      const int y = GET_Y_LPARAM(lParam);
      const int hit = HitItem(x, y);
      if (hit >= 0) {
        const Item item = items_[hit];
        if (item.kind == Kind::kBack) {
          if (onBack_) onBack_(pane_);  // may hide this window
        } else if (item.kind == Kind::kGo) {
          Submit();
        } else if (item.kind == Kind::kChip) {
          selectedIsolation_ = isolations_[item.index].id;
          chosen_ = true;
          InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (item.kind == Kind::kTab) {
          const int tabId = tabs_[item.index].tabId;
          if (onPickTab_) onPickTab_(pane_, tabId);  // may destroy the lists
        }
        return 0;
      }
      const POINT point{x, y};
      if (PtInRect(&urlPill_, point)) FocusUrl();
      return 0;
    }

    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}

}  // namespace vibrium