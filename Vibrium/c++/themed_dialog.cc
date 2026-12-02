#include "themed_dialog.h"

#include <dwmapi.h>

#include <algorithm>

#include "settings/settings_common.h"
#include "theme.h"

namespace vibrium {
namespace {

using namespace settings;

constexpr wchar_t kClassName[] = L"VibriumThemedDialog";
constexpr int kClientWidth = 500;
constexpr int kMargin = 26;
constexpr int kRowHeight = 36;
constexpr int kRowGap = 4;
constexpr int kMaxVisibleChoices = 6;
constexpr int kHitOk = 1;
constexpr int kHitCancel = 2;
constexpr int kHitCheck = 100;   // + index
constexpr int kHitChoice = 200;  // + visible row

struct State {
  DialogSpec* spec = nullptr;
  COLORREF accent = RGB(0, 120, 215);
  bool done = false;
  bool accepted = false;

  HFONT font = nullptr;
  HFONT bold = nullptr;
  HFONT smallFont = nullptr;

  int hover = 0;
  int pressed = 0;
  bool tracking = false;
  int choiceScroll = 0;

  // Layout, client coordinates.
  int clientHeight = 0;
  RECT message{};
  RECT hint{};
  RECT choiceHeading{};
  RECT checkHeading{};
  std::vector<RECT> choiceRows;  // visible rows only
  std::vector<RECT> checkRows;
  RECT ok{};
  RECT cancel{};
};

int WrappedHeight(HDC dc, HFONT font, const std::wstring& text, int width) {
  if (text.empty()) return 0;
  HGDIOBJ old = SelectObject(dc, font);
  RECT measure{0, 0, width, 0};
  DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &measure,
            DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
  SelectObject(dc, old);
  return measure.bottom - measure.top;
}

bool AnyChecked(const DialogSpec& spec) {
  return std::any_of(spec.checks.begin(), spec.checks.end(),
                     [](const DialogCheck& c) { return c.checked; });
}

bool OkEnabled(const State& s) {
  return !s.spec->requireCheck || AnyChecked(*s.spec);
}

// Fills in every rectangle and the client height.
void Layout(HDC dc, State* s) {
  const DialogSpec& spec = *s->spec;
  const int width = kClientWidth - 2 * kMargin;
  int y = kMargin;

  s->message = RECT{kMargin, y, kMargin + width,
                    y + WrappedHeight(dc, s->font, spec.message, width)};
  y = s->message.bottom;
  s->hint = RECT{};
  if (!spec.hint.empty()) {
    y += 8;
    s->hint = RECT{kMargin, y, kMargin + width,
                   y + WrappedHeight(dc, s->smallFont, spec.hint, width)};
    y = s->hint.bottom;
  }

  s->choiceRows.clear();
  s->choiceHeading = RECT{};
  if (!spec.choices.empty()) {
    y += 18;
    s->choiceHeading = RECT{kMargin, y, kMargin + width, y + 20};
    y += 26;
    const int visible =
        std::min(static_cast<int>(spec.choices.size()), kMaxVisibleChoices);
    for (int i = 0; i < visible; ++i) {
      s->choiceRows.push_back(
          RECT{kMargin, y, kMargin + width, y + kRowHeight});
      y += kRowHeight + kRowGap;
    }
    y -= kRowGap;
  }

  s->checkRows.clear();
  s->checkHeading = RECT{};
  if (!spec.checks.empty()) {
    y += 18;
    if (!spec.checkHeading.empty()) {
      s->checkHeading = RECT{kMargin, y, kMargin + width, y + 20};
      y += 26;
    }
    for (const DialogCheck& check : spec.checks) {
      const int h = check.detail.empty() ? kRowHeight : kRowHeight + 18;
      s->checkRows.push_back(RECT{kMargin, y, kMargin + width, y + h});
      y += h + kRowGap;
    }
    y -= kRowGap;
  }

  y += 26;
  const int buttonWidth = 112;
  const int buttonHeight = 38;
  s->ok = RECT{kClientWidth - kMargin - buttonWidth, y,
               kClientWidth - kMargin, y + buttonHeight};
  s->cancel = RECT{s->ok.left - 10 - buttonWidth, y, s->ok.left - 10,
                   y + buttonHeight};
  s->clientHeight = y + buttonHeight + kMargin;
}

int HitTest(const State& s, int x, int y) {
  if (InRect(s.ok, x, y)) return kHitOk;
  if (InRect(s.cancel, x, y)) return kHitCancel;
  for (size_t i = 0; i < s.checkRows.size(); ++i) {
    if (InRect(s.checkRows[i], x, y) && s.spec->checks[i].enabled) {
      return kHitCheck + static_cast<int>(i);
    }
  }
  for (size_t i = 0; i < s.choiceRows.size(); ++i) {
    if (InRect(s.choiceRows[i], x, y)) return kHitChoice + static_cast<int>(i);
  }
  return 0;
}

void Finish(State* s, bool accepted) {
  s->accepted = accepted;
  s->done = true;
}

void DrawCheckBox(HDC dc, int left, int midY, bool checked, bool enabled,
                  COLORREF accent) {
  const RECT box{left, midY - 9, left + 18, midY + 9};
  if (checked) {
    const COLORREF fill = enabled ? accent : kSoftStrong;
    FillRound(dc, box, 6, fill, fill);
    LOGBRUSH brush{};
    brush.lbStyle = BS_SOLID;
    brush.lbColor = RGB(255, 255, 255);
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND |
                                PS_JOIN_ROUND,
                            2, &brush, 0, nullptr);
    HGDIOBJ old = SelectObject(dc, pen);
    const POINT tick[] = {{left + 4, midY}, {left + 8, midY + 4},
                          {left + 14, midY - 4}};
    Polyline(dc, tick, 3);
    SelectObject(dc, old);
    DeleteObject(pen);
  } else {
    FillRound(dc, box, 6, kPanel2, enabled ? kBorderStrong : kBorder);
  }
}

void DrawRadio(HDC dc, int left, int midY, bool selected, COLORREF accent) {
  const RECT ring{left, midY - 9, left + 18, midY + 9};
  FillRound(dc, ring, 18, kPanel2, selected ? accent : kBorderStrong, 2);
  if (selected) {
    FillRound(dc, RECT{left + 5, midY - 4, left + 13, midY + 4}, 8, accent);
  }
}

void Paint(HDC dc, State* s, const RECT& client) {
  const DialogSpec& spec = *s->spec;
  HBRUSH background = CreateSolidBrush(kBg);
  FillRect(dc, &client, background);
  DeleteObject(background);

  DrawLabel(dc, spec.message, s->message, s->font, kText,
            DT_WORDBREAK | DT_LEFT | DT_TOP);
  if (!spec.hint.empty()) {
    DrawLabel(dc, spec.hint, s->hint, s->smallFont, kMuted,
              DT_WORDBREAK | DT_LEFT | DT_TOP);
  }

  if (!spec.choices.empty()) {
    if (!spec.choiceHeading.empty()) {
      DrawLabel(dc, spec.choiceHeading, s->choiceHeading, s->bold, kMuted,
                DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    }
    for (size_t i = 0; i < s->choiceRows.size(); ++i) {
      const int index = s->choiceScroll + static_cast<int>(i);
      if (index >= static_cast<int>(spec.choices.size())) break;
      const RECT& row = s->choiceRows[i];
      const bool hover = s->hover == kHitChoice + static_cast<int>(i);
      const bool selected = index == spec.choice;
      FillRound(dc, row, 12, hover ? kPanel3 : kPanel,
                selected ? s->accent : kBorder);
      const int midY = (row.top + row.bottom) / 2;
      DrawRadio(dc, row.left + 14, midY, selected, s->accent);
      DrawLabel(dc, spec.choices[static_cast<size_t>(index)],
                RECT{row.left + 44, row.top, row.right - 14, row.bottom},
                s->font, kText,
                DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
    }
    if (static_cast<int>(spec.choices.size()) > kMaxVisibleChoices) {
      const RECT& last = s->choiceRows.back();
      const std::wstring more =
          std::to_wstring(s->choiceScroll + 1) + L"-" +
          std::to_wstring(std::min<int>(
              s->choiceScroll + kMaxVisibleChoices,
              static_cast<int>(spec.choices.size()))) +
          L" of " + std::to_wstring(spec.choices.size()) +
          L" (scroll for more)";
      DrawLabel(dc, more,
                RECT{last.left, last.bottom + 2, last.right, last.bottom + 18},
                s->smallFont, kMuted, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
    }
  }

  if (!spec.checks.empty()) {
    if (!spec.checkHeading.empty()) {
      DrawLabel(dc, spec.checkHeading, s->checkHeading, s->bold, kMuted,
                DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    }
    for (size_t i = 0; i < spec.checks.size(); ++i) {
      const DialogCheck& check = spec.checks[i];
      const RECT& row = s->checkRows[i];
      const bool hover =
          check.enabled && s->hover == kHitCheck + static_cast<int>(i);
      FillRound(dc, row, 12, hover ? kPanel3 : kPanel,
                check.checked && check.enabled ? s->accent : kBorder);
      const bool twoLines = !check.detail.empty();
      const int midY = (row.top + row.bottom) / 2;
      DrawCheckBox(dc, row.left + 14, midY, check.checked, check.enabled,
                   s->accent);
      const COLORREF text = check.enabled ? kText : kMuted;
      if (twoLines) {
        DrawLabel(dc, check.label,
                  RECT{row.left + 44, row.top + 6, row.right - 14, row.top + 28},
                  s->font, text,
                  DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        DrawLabel(dc, check.detail,
                  RECT{row.left + 44, row.top + 28, row.right - 14,
                       row.bottom - 6},
                  s->smallFont, kMuted,
                  DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
      } else {
        DrawLabel(dc, check.label,
                  RECT{row.left + 44, row.top, row.right - 14, row.bottom},
                  s->font, text,
                  DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
      }
    }
  }

  DrawPill(dc, s->cancel, L"Cancel", s->font, false, s->hover == kHitCancel);
  const bool okEnabled = OkEnabled(*s);
  const bool okHover = okEnabled && s->hover == kHitOk;
  if (spec.dangerous && okEnabled) {
    const COLORREF fill =
        okHover ? Theme::Mix(kBad, RGB(255, 255, 255), 14) : kBad;
    FillRound(dc, s->ok, 14, fill, fill);
    DrawLabel(dc, spec.okLabel, s->ok, s->font, RGB(30, 12, 16),
              DT_SINGLELINE | DT_VCENTER | DT_CENTER);
  } else {
    DrawPill(dc, s->ok, spec.okLabel, s->font, true, okHover, okEnabled);
  }
}

void Activate(State* s, int hit) {
  DialogSpec& spec = *s->spec;
  if (hit == kHitOk) {
    if (OkEnabled(*s)) Finish(s, true);
  } else if (hit == kHitCancel) {
    Finish(s, false);
  } else if (hit >= kHitCheck && hit < kHitChoice) {
    DialogCheck& check = spec.checks[static_cast<size_t>(hit - kHitCheck)];
    if (check.enabled) check.checked = !check.checked;
  } else if (hit >= kHitChoice) {
    const int index = s->choiceScroll + (hit - kHitChoice);
    if (index >= 0 && index < static_cast<int>(spec.choices.size())) {
      spec.choice = index;
    }
  }
}

void KeepChoiceVisible(State* s) {
  const int total = static_cast<int>(s->spec->choices.size());
  const int maxScroll = std::max(0, total - kMaxVisibleChoices);
  if (s->spec->choice < s->choiceScroll) s->choiceScroll = s->spec->choice;
  if (s->spec->choice >= s->choiceScroll + kMaxVisibleChoices) {
    s->choiceScroll = s->spec->choice - kMaxVisibleChoices + 1;
  }
  s->choiceScroll = std::clamp(s->choiceScroll, 0, maxScroll);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                            LPARAM lParam) {
  State* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_NCCREATE: {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(create->lpCreateParams));
      break;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(hwnd, &ps);
      if (s) {
        RECT client{};
        GetClientRect(hwnd, &client);
        HDC buffer = CreateCompatibleDC(dc);
        HBITMAP bitmap =
            CreateCompatibleBitmap(dc, client.right, client.bottom);
        HGDIOBJ old = SelectObject(buffer, bitmap);
        Paint(buffer, s, client);
        BitBlt(dc, 0, 0, client.right, client.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, old);
        DeleteObject(bitmap);
        DeleteDC(buffer);
      }
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (!s) break;
      if (!s->tracking) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        s->tracking = true;
      }
      const int hit = HitTest(*s, MouseX(lParam), MouseY(lParam));
      if (hit != s->hover) {
        s->hover = hit;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      if (s) {
        s->tracking = false;
        s->hover = 0;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_SETCURSOR:
      if (s && LOWORD(lParam) == HTCLIENT && s->hover != 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;
    case WM_LBUTTONDOWN:
      if (s) {
        s->pressed = HitTest(*s, MouseX(lParam), MouseY(lParam));
        SetCapture(hwnd);
      }
      return 0;
    case WM_LBUTTONUP:
      if (s) {
        if (GetCapture() == hwnd) ReleaseCapture();
        const int hit = HitTest(*s, MouseX(lParam), MouseY(lParam));
        const int pressed = s->pressed;
        s->pressed = 0;
        if (pressed != 0 && pressed == hit) Activate(s, hit);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEWHEEL:
      if (s && static_cast<int>(s->spec->choices.size()) > kMaxVisibleChoices) {
        const int notches = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
        s->choiceScroll -= notches;
        s->choiceScroll = std::clamp(
            s->choiceScroll, 0,
            static_cast<int>(s->spec->choices.size()) - kMaxVisibleChoices);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_KEYDOWN:
      if (!s) break;
      if (wParam == VK_ESCAPE) {
        Finish(s, false);
      } else if (wParam == VK_RETURN) {
        if (OkEnabled(*s)) Finish(s, true);
      } else if ((wParam == VK_UP || wParam == VK_DOWN) &&
                 !s->spec->choices.empty()) {
        const int total = static_cast<int>(s->spec->choices.size());
        s->spec->choice = std::clamp(
            s->spec->choice + (wParam == VK_UP ? -1 : 1), 0, total - 1);
        KeepChoiceVisible(s);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_CLOSE:
      if (s) Finish(s, false);
      return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool RegisterClassOnce() {
  static bool registered = false;
  if (registered) return true;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kClassName;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }
  registered = true;
  return true;
}

}  // namespace

bool ShowThemedDialog(HWND owner, COLORREF accent, DialogSpec* spec) {
  if (!spec || !RegisterClassOnce()) return false;
  spec->choice = spec->choices.empty()
                     ? 0
                     : std::clamp(spec->choice, 0,
                                  static_cast<int>(spec->choices.size()) - 1);

  State state;
  state.spec = spec;
  state.accent = accent;
  state.font = MakeFont(15, FW_NORMAL, L"Segoe UI");
  state.bold = MakeFont(13, FW_SEMIBOLD, L"Segoe UI");
  state.smallFont = MakeFont(13, FW_NORMAL, L"Segoe UI");
  KeepChoiceVisible(&state);

  HDC measure = GetDC(nullptr);
  Layout(measure, &state);
  ReleaseDC(nullptr, measure);

  const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
  RECT frame{0, 0, kClientWidth, state.clientHeight};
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

  HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName,
                              spec->title.c_str(), style, x, y, width, height,
                              owner, nullptr, GetModuleHandleW(nullptr),
                              &state);
  if (!hwnd) {
    for (HFONT font : {state.font, state.bold, state.smallFont}) {
      DeleteObject(font);
    }
    return false;
  }
  const BOOL dark = TRUE;
  DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark,
                        sizeof(dark));

  if (owner) EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  SetFocus(hwnd);

  MSG msg;
  while (!state.done) {
    const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
    if (got <= 0) {
      if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));
      break;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  if (owner) EnableWindow(owner, TRUE);
  DestroyWindow(hwnd);
  if (owner) SetForegroundWindow(owner);
  for (HFONT font : {state.font, state.bold, state.smallFont}) {
    DeleteObject(font);
  }
  return state.accepted;
}

}  // namespace vibrium
