// Hover state for owner-drawn Win32 buttons, which get none on their own.
// Call TrackHover() once per button, then IsHot() while drawing it.
#ifndef VIBRIUM_HOVER_BUTTON_H_
#define VIBRIUM_HOVER_BUTTON_H_

#include <windows.h>

namespace vibrium {
namespace hover_button {

constexpr wchar_t kProc[] = L"VibriumHoverProc";
constexpr wchar_t kHot[] = L"VibriumHot";

inline LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam,
                             LPARAM lParam) {
  const auto original = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kProc));
  if (message == WM_MOUSEMOVE && !GetPropW(hwnd, kHot)) {
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
    TrackMouseEvent(&track);
    SetPropW(hwnd, kHot, reinterpret_cast<HANDLE>(1));
    InvalidateRect(hwnd, nullptr, FALSE);
  } else if (message == WM_MOUSELEAVE) {
    RemovePropW(hwnd, kHot);
    InvalidateRect(hwnd, nullptr, FALSE);
  } else if (message == WM_SETCURSOR) {
    SetCursor(LoadCursorW(nullptr, IDC_HAND));
    return TRUE;
  } else if (message == WM_NCDESTROY) {
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
                      reinterpret_cast<LONG_PTR>(original));
    RemovePropW(hwnd, kHot);
    RemovePropW(hwnd, kProc);
  }
  return CallWindowProcW(original, hwnd, message, wParam, lParam);
}

}  // namespace hover_button

inline void TrackHover(HWND button) {
  if (!button) return;
  const LONG_PTR original = SetWindowLongPtrW(
      button, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hover_button::Proc));
  SetPropW(button, hover_button::kProc, reinterpret_cast<HANDLE>(original));
}

inline bool IsHot(HWND button) {
  return GetPropW(button, hover_button::kHot) != nullptr;
}

// A slightly lighter shade for the hovered state.
inline COLORREF Lift(COLORREF c) {
  auto up = [](int v) { return v + (255 - v) * 14 / 100; };
  return RGB(up(GetRValue(c)), up(GetGValue(c)), up(GetBValue(c)));
}

}  // namespace vibrium

#endif  // VIBRIUM_HOVER_BUTTON_H_