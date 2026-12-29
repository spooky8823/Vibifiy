// A small modal "type a name" box in the browser's dark style, used to name or
// rename an isolated container and to add a website to one. Header-only,
// Win32 only. Runs a nested message loop like MessageBox does, so CEF keeps
// working while it is open.
#ifndef VIBRIUM_NAME_PROMPT_H_
#define VIBRIUM_NAME_PROMPT_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "hover_button.h"
#include <dwmapi.h>

#include <string>

namespace vibrium {
namespace name_prompt_internal {

constexpr wchar_t kClassName[] = L"VibriumNamePrompt";
constexpr int kEditId = 100;
constexpr COLORREF kBackground = RGB(28, 28, 32);
constexpr COLORREF kEditBackground = RGB(44, 44, 50);
constexpr COLORREF kText = RGB(245, 245, 247);
constexpr COLORREF kMutedButton = RGB(58, 58, 66);
constexpr int kMaxLength = 40;

struct State {
  std::wstring heading;
  std::wstring text;       // in: initial text, out: what was typed
  COLORREF accent = RGB(220, 20, 20);
  HWND edit = nullptr;
  HFONT font = nullptr;
  HBRUSH backgroundBrush = nullptr;
  HBRUSH editBrush = nullptr;
  int maxLength = kMaxLength;
  bool done = false;
  bool accepted = false;
};

inline LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                   LPARAM lParam) {
  State* state =
      reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_NCCREATE: {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(create->lpCreateParams));
      break;
    }
    case WM_ERASEBKGND: {
      if (!state) break;
      RECT rect{};
      GetClientRect(hwnd, &rect);
      FillRect(reinterpret_cast<HDC>(wParam), &rect, state->backgroundBrush);
      return 1;
    }
    case WM_CTLCOLOREDIT: {
      if (!state) break;
      HDC dc = reinterpret_cast<HDC>(wParam);
      SetTextColor(dc, kText);
      SetBkColor(dc, kEditBackground);
      return reinterpret_cast<LRESULT>(state->editBrush);
    }
    case WM_CTLCOLORSTATIC: {
      if (!state) break;
      HDC dc = reinterpret_cast<HDC>(wParam);
      SetTextColor(dc, kText);
      SetBkColor(dc, kBackground);
      return reinterpret_cast<LRESULT>(state->backgroundBrush);
    }
    case WM_DRAWITEM: {
      auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
      if (!state || !item || item->CtlType != ODT_BUTTON) break;
      const bool primary = item->CtlID == IDOK;
      const bool pressed = (item->itemState & ODS_SELECTED) != 0;
      COLORREF fill = primary ? state->accent : kMutedButton;
      if (IsHot(item->hwndItem)) fill = Lift(fill);
      if (pressed) {
        fill = RGB(GetRValue(fill) * 3 / 4, GetGValue(fill) * 3 / 4,
                   GetBValue(fill) * 3 / 4);
      }
      HBRUSH brush = CreateSolidBrush(fill);
      FillRect(item->hDC, &item->rcItem, brush);
      DeleteObject(brush);
      wchar_t label[32] = L"";
      GetWindowTextW(item->hwndItem, label, 32);
      SetBkMode(item->hDC, TRANSPARENT);
      SetTextColor(item->hDC, kText);
      HGDIOBJ oldFont = SelectObject(item->hDC, state->font);
      DrawTextW(item->hDC, label, -1, &item->rcItem,
                DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
      SelectObject(item->hDC, oldFont);
      if (item->itemState & ODS_FOCUS) {
        RECT focus = item->rcItem;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(item->hDC, &focus);
      }
      return TRUE;
    }
    case WM_COMMAND: {
      if (!state) break;
      if (LOWORD(wParam) == IDOK) {
        const int capacity = state->maxLength + 8;
        std::wstring typed(static_cast<size_t>(capacity), L'\0');
        const int length = GetWindowTextW(state->edit, typed.data(), capacity);
        typed.resize(static_cast<size_t>(length > 0 ? length : 0));
        bool blank = true;
        for (wchar_t ch : typed) {
          if (!iswspace(ch)) blank = false;
        }
        if (blank) {  // a name is required: keep the box open
          SetFocus(state->edit);
          return 0;
        }
        state->text = typed;
        state->accepted = true;
        state->done = true;
        return 0;
      }
      if (LOWORD(wParam) == IDCANCEL) {
        state->done = true;
        return 0;
      }
      break;
    }
    case WM_CLOSE:
      if (state) state->done = true;
      return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

inline bool RegisterClassOnce() {
  static bool registered = false;
  if (registered) return true;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kClassName;
  registered = RegisterClassExW(&wc) != 0 ||
               GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
  return registered;
}

}  // namespace name_prompt_internal

// Asks for a name. `initial` pre-fills the box (used for renaming). Returns
// true and sets *result when the user confirms a non-blank name.
// `maxLength` limits what can be typed (names stay short; website addresses
// need more room) and `okLabel` replaces the "Save" button text.
inline bool PromptForName(HWND owner, const wchar_t* title,
                          const wchar_t* heading, const std::wstring& initial,
                          COLORREF accent, std::wstring* result,
                          int maxLength = name_prompt_internal::kMaxLength,
                          const wchar_t* okLabel = L"Save") {
  using namespace name_prompt_internal;
  if (!result || !RegisterClassOnce()) return false;

  State state;
  state.heading = heading ? heading : L"";
  state.text = initial;
  state.accent = accent;
  state.maxLength = maxLength > 0 ? maxLength : kMaxLength;
  state.backgroundBrush = CreateSolidBrush(kBackground);
  state.editBrush = CreateSolidBrush(kEditBackground);
  state.font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

  constexpr int kClientWidth = 380;
  constexpr int kClientHeight = 150;
  const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
  RECT frame{0, 0, kClientWidth, kClientHeight};
  AdjustWindowRectEx(&frame, style, FALSE, WS_EX_DLGMODALFRAME);
  const int width = frame.right - frame.left;
  const int height = frame.bottom - frame.top;

  RECT ownerRect{};
  if (!owner || !GetWindowRect(owner, &ownerRect)) {
    ownerRect = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN),
                     GetSystemMetrics(SM_CYSCREEN)};
  }
  const int x = ownerRect.left + (ownerRect.right - ownerRect.left - width) / 2;
  const int y = ownerRect.top + (ownerRect.bottom - ownerRect.top - height) / 2;

  HWND hwnd = CreateWindowExW(
      WS_EX_DLGMODALFRAME, kClassName, title ? title : L"", style, x, y, width,
      height, owner, nullptr, GetModuleHandleW(nullptr), &state);
  if (!hwnd) {
    DeleteObject(state.backgroundBrush);
    DeleteObject(state.editBrush);
    DeleteObject(state.font);
    return false;
  }

  const BOOL dark = TRUE;
  DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark,
                        sizeof(dark));

  HWND label = CreateWindowExW(
      0, L"STATIC", state.heading.c_str(), WS_CHILD | WS_VISIBLE, 20, 18,
      kClientWidth - 40, 22, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
  state.edit = CreateWindowExW(
      0, L"EDIT", state.text.c_str(),
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 20, 48,
      kClientWidth - 40, 30, hwnd, reinterpret_cast<HMENU>(
                                       static_cast<INT_PTR>(kEditId)),
      GetModuleHandleW(nullptr), nullptr);
  HWND cancel = CreateWindowExW(
      0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      kClientWidth - 20 - 90 - 10 - 90, 98, 90, 32, hwnd,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)),
      GetModuleHandleW(nullptr), nullptr);
  HWND ok = CreateWindowExW(
      0, L"BUTTON", okLabel ? okLabel : L"Save",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      kClientWidth - 20 - 90, 98, 90, 32, hwnd,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
      GetModuleHandleW(nullptr), nullptr);
  TrackHover(cancel);
  TrackHover(ok);
  for (HWND control : {label, state.edit, cancel, ok}) {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(state.font),
                 TRUE);
  }
  SendMessageW(state.edit, EM_SETLIMITTEXT,
               static_cast<WPARAM>(state.maxLength), 0);
  SendMessageW(state.edit, EM_SETSEL, 0, -1);

  EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  SetFocus(state.edit);

  MSG msg;
  while (!state.done) {
    const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
    if (got <= 0) {
      if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));
      break;
    }
    if (msg.message == WM_KEYDOWN &&
        (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd)) &&
        (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
      SendMessageW(hwnd, WM_COMMAND,
                   msg.wParam == VK_RETURN ? IDOK : IDCANCEL, 0);
      continue;
    }
    if (!IsDialogMessageW(hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  EnableWindow(owner, TRUE);
  DestroyWindow(hwnd);
  if (owner) SetForegroundWindow(owner);

  const bool accepted = state.accepted;
  if (accepted) *result = state.text;
  DeleteObject(state.backgroundBrush);
  DeleteObject(state.editBrush);
  DeleteObject(state.font);
  return accepted;
}

}  // namespace vibrium

#endif  // VIBRIUM_NAME_PROMPT_H_