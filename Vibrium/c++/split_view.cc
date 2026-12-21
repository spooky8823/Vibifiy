#include "split_view.h"

#include <algorithm>
#include <string>

#include "native_page.h"
#include "split_layout.h"
#include "theme.h"

namespace vibrium {

namespace {

constexpr wchar_t kPickerClass[] = L"VibriumSplitPicker";
constexpr UINT_PTR kWatchTimer = 1;
constexpr UINT kWatchTimerMs = 250;

constexpr int kPad = 16;
constexpr int kTitleHeight = 40;
constexpr int kLabelHeight = 22;
constexpr int kSectionGap = 6;
constexpr int kThumbWidth = 56;
constexpr int kThumbHeight = 40;
constexpr int kThumbGap = 10;
constexpr int kColumns = 6;
constexpr int kRadius = 16;
constexpr int kThumbRadius = 10;
constexpr COLORREF kPanelBg = RGB(0, 0, 0);

inline int MouseX(LPARAM lp) { return static_cast<int>(static_cast<short>(LOWORD(lp))); }
inline int MouseY(LPARAM lp) { return static_cast<int>(static_cast<short>(HIWORD(lp))); }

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
            flags | DT_NOPREFIX);
  SelectObject(hdc, old);
}

// One layout thumbnail: the panes drawn as small rounded blocks.
void DrawThumb(HDC hdc, const RECT& rect, const split::Preset& preset,
               bool hot, bool current, COLORREF accent) {
  const COLORREF fill = hot ? RGB(52, 52, 58) : pageui::kPanel2;
  const COLORREF border = current ? accent : (hot ? RGB(90, 90, 98) : pageui::kPanel2);
  RoundBox(hdc, rect, kThumbRadius, fill, border, current ? 2 : 1);

  const COLORREF block = (current || hot) ? accent : pageui::kMuted;
  const split::PixelRect inner{rect.left + 7, rect.top + 7, rect.right - 7,
                               rect.bottom - 7};
  for (int i = 0; i < preset.panes; ++i) {
    const split::PixelRect r = split::PaneRect(preset, i, inner, 3);
    const RECT pane{r.left, r.top, r.right, r.bottom};
    RoundBox(hdc, pane, 4, block, block, 1);
  }
}

}  // namespace

SplitPicker::~SplitPicker() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (fontTitle_) DeleteObject(fontTitle_);
  if (fontSmall_) DeleteObject(fontSmall_);
}

bool SplitPicker::Create(HWND owner, HINSTANCE instance) {
  owner_ = owner;
  instance_ = instance;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance_;
  wc.lpszClassName = kPickerClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }

  // Owned popup: stays above the owner's browser child windows and hides with
  // the owner. Not activating, so the browser window keeps its active look.
  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kPickerClass,
                          L"", WS_POPUP, 0, 0, 100, 100, owner_, nullptr,
                          instance_, this);
  if (!hwnd_) return false;

  fontTitle_ = MakeFont(15, FW_SEMIBOLD);
  fontSmall_ = MakeFont(12, FW_NORMAL);
  BuildLayout();
  return true;
}

void SplitPicker::SetCurrentPreset(int presetId) {
  if (currentId_ == presetId) return;
  currentId_ = presetId;
  if (hwnd_ && visible_) InvalidateRect(hwnd_, nullptr, FALSE);
}

// Sections by pane count (1..4 panes), each a label and rows of thumbnails.
void SplitPicker::BuildLayout() {
  thumbs_.clear();
  labels_.clear();

  const int contentWidth = kColumns * kThumbWidth + (kColumns - 1) * kThumbGap;
  width_ = kPad * 2 + contentWidth;

  int y = kTitleHeight;
  for (int panes = 1; panes <= split::kMaxPanes; ++panes) {
    labels_.push_back({RECT{kPad + 2, y, width_ - kPad, y + kLabelHeight}, panes});
    y += kLabelHeight;

    int column = 0;
    for (int i = 0; i < split::kPresetCount; ++i) {
      const split::Preset& preset = split::kPresets[i];
      if (preset.panes != panes) continue;
      if (column == kColumns) {
        column = 0;
        y += kThumbHeight + kThumbGap;
      }
      const int x = kPad + column * (kThumbWidth + kThumbGap);
      thumbs_.push_back({RECT{x, y, x + kThumbWidth, y + kThumbHeight}, preset.id});
      ++column;
    }
    y += kThumbHeight + kSectionGap;
  }
  height_ = y + kPad - kSectionGap;
}

void SplitPicker::Place(POINT topRightScreen) {
  int x = topRightScreen.x - width_;
  int y = topRightScreen.y;

  // Keep the whole panel on the monitor.
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  HMONITOR handle = MonitorFromPoint(topRightScreen, MONITOR_DEFAULTTONEAREST);
  if (GetMonitorInfoW(handle, &monitor)) {
    x = std::min<int>(x, monitor.rcWork.right - width_);
    x = std::max<int>(x, monitor.rcWork.left);
    y = std::min<int>(y, monitor.rcWork.bottom - height_);
    y = std::max<int>(y, monitor.rcWork.top);
  }

  SetWindowPos(hwnd_, HWND_TOP, x, y, width_, height_, SWP_NOACTIVATE);
  HRGN region = CreateRoundRectRgn(0, 0, width_ + 1, height_ + 1, kRadius, kRadius);
  if (region && !SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);
}

void SplitPicker::Toggle(POINT topRightScreen) {
  if (!hwnd_) return;
  if (visible_) {
    Hide();
    return;
  }
  Place(topRightScreen);
  visible_ = true;
  hoverId_ = -1;
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  InvalidateRect(hwnd_, nullptr, FALSE);

  // Capture the mouse so a click anywhere outside the panel closes it. The
  // browser pages are separate windows, so there is no activation change to
  // watch for.
  SetCapture(hwnd_);
  SetTimer(hwnd_, kWatchTimer, kWatchTimerMs, nullptr);
}

void SplitPicker::Hide() {
  if (!hwnd_ || !visible_) return;
  visible_ = false;
  hoverId_ = -1;
  KillTimer(hwnd_, kWatchTimer);
  if (GetCapture() == hwnd_) ReleaseCapture();
  ShowWindow(hwnd_, SW_HIDE);
}

int SplitPicker::HitTest(int x, int y) const {
  const POINT point{x, y};
  for (const Thumb& thumb : thumbs_) {
    if (PtInRect(&thumb.rect, point)) return thumb.presetId;
  }
  return -1;
}

void SplitPicker::Paint(HDC hdc, const RECT& client) {
  const COLORREF accent = Theme::Accent();

  HBRUSH background = CreateSolidBrush(kPanelBg);
  FillRect(hdc, &client, background);
  DeleteObject(background);

  const RECT outline{1, 1, client.right - 1, client.bottom - 1};
  RoundBox(hdc, outline, kRadius, kPanelBg, accent, 2);

  PaintText(hdc, L"Split screen",
           RECT{kPad + 2, 6, client.right - kPad, kTitleHeight}, fontTitle_,
           pageui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

  for (const Label& label : labels_) {
    const std::wstring text = label.panes == 1
        ? std::wstring(L"Off")
        : std::to_wstring(label.panes) + L" panes";
    PaintText(hdc, text, label.rect, fontSmall_, pageui::kMuted,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  }

  for (const Thumb& thumb : thumbs_) {
    const split::Preset* preset = split::FindPreset(thumb.presetId);
    if (!preset) continue;
    DrawThumb(hdc, thumb.rect, *preset, hoverId_ == thumb.presetId,
              currentId_ == thumb.presetId, accent);
  }
}

LRESULT CALLBACK SplitPicker::WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                         LPARAM lParam) {
  SplitPicker* self =
      reinterpret_cast<SplitPicker*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    self = static_cast<SplitPicker*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT SplitPicker::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;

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

    case WM_MOUSEMOVE: {
      const int id = HitTest(MouseX(lParam), MouseY(lParam));
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&track)) tracking_ = true;
      }
      if (id != hoverId_) {
        hoverId_ = id;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      tracking_ = false;
      if (hoverId_ != -1) {
        hoverId_ = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN: {
      // The mouse is captured, so this also arrives for clicks outside the
      // panel: those just close it.
      const int x = MouseX(lParam);
      const int y = MouseY(lParam);
      RECT client{};
      GetClientRect(hwnd_, &client);
      const POINT point{x, y};
      if (!PtInRect(&client, point)) {
        Hide();
        return 0;
      }
      if (message != WM_LBUTTONDOWN) return 0;
      const int id = HitTest(x, y);
      if (id >= 0) {
        const auto callback = onChoose_;
        Hide();
        if (callback) callback(id);
      }
      return 0;
    }

    case WM_CAPTURECHANGED:
      // Something else took the mouse (a menu, another window): close.
      if (visible_ && reinterpret_cast<HWND>(lParam) != hwnd_) Hide();
      return 0;

    case WM_TIMER:
      if (wParam == kWatchTimer) {
        // Close when the browser window is minimised or no longer in front.
        if (!owner_ || IsIconic(owner_) || !IsWindowVisible(owner_) ||
            GetForegroundWindow() != owner_) {
          Hide();
        }
        return 0;
      }
      break;

    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}

}  // namespace vibrium