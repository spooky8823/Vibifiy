// Bookmarks: one list per isolation context, the "edit bookmark" box and the
// bookmarks bar. Header-only, Win32 only.
#ifndef VIBRIUM_BOOKMARKS_H_
#define VIBRIUM_BOOKMARKS_H_

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "name_prompt.h"

namespace vibrium {

struct Bookmark {
  std::wstring url;
  std::wstring title;
};

namespace bookmark_internal {

inline std::string ToUtf8(const std::wstring& text) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(),
                                    nullptr, 0, nullptr, nullptr);
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n,
                      nullptr, nullptr);
  return out;
}

inline std::wstring FromUtf8(const std::string& text) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(),
                                    nullptr, 0);
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n);
  return out;
}

// Tabs and line breaks separate the fields of the file.
inline std::wstring Clean(std::wstring text) {
  for (wchar_t& c : text) {
    if (c == L'\t' || c == L'\r' || c == L'\n') c = L' ';
  }
  return text;
}

}  // namespace bookmark_internal

// Each context ("" = the profile's own, otherwise a container id) has its own
// file, so one never sees another's bookmarks.
class BookmarkStore {
 public:
  static BookmarkStore& Get() {
    static BookmarkStore store;
    return store;
  }

  void Initialize(const std::filesystem::path& folder) {
    folder_ = folder;
    lists_.clear();
  }

  const std::vector<Bookmark>& List(const std::string& context) {
    auto found = lists_.find(context);
    if (found != lists_.end()) return found->second;
    std::vector<Bookmark>& list = lists_[context];
    std::ifstream in(File(context), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      const size_t tab = line.find('\t');
      if (tab == std::string::npos || tab == 0) continue;
      list.push_back({bookmark_internal::FromUtf8(line.substr(0, tab)),
                      bookmark_internal::FromUtf8(line.substr(tab + 1))});
    }
    return list;
  }

  const Bookmark* Find(const std::string& context, const std::wstring& url) {
    for (const Bookmark& b : List(context)) {
      if (b.url == url) return &b;
    }
    return nullptr;
  }

  // Replaces the bookmark for `oldUrl` in place, or adds one at the end.
  void Put(const std::string& context, const std::wstring& oldUrl,
           Bookmark bookmark) {
    List(context);
    std::vector<Bookmark>& list = lists_[context];
    bookmark.url = bookmark_internal::Clean(bookmark.url);
    bookmark.title = bookmark_internal::Clean(bookmark.title);
    auto at = std::find_if(list.begin(), list.end(),
        [&](const Bookmark& b) { return b.url == oldUrl; });
    size_t index = at - list.begin();
    if (at == list.end()) list.push_back(bookmark);
    else *at = bookmark;
    // An edit may now match another entry: keep only this one.
    for (size_t i = list.size(); i-- > 0;) {
      if (i != index && list[i].url == bookmark.url) {
        list.erase(list.begin() + i);
        if (i < index) --index;
      }
    }
    Save(context);
  }

  void Erase(const std::string& context, const std::wstring& url) {
    List(context);
    std::vector<Bookmark>& list = lists_[context];
    list.erase(std::remove_if(list.begin(), list.end(),
        [&](const Bookmark& b) { return b.url == url; }), list.end());
    Save(context);
  }

 private:
  std::filesystem::path File(const std::string& context) const {
    return folder_ / ((context.empty() ? std::string("default") : context) +
                      ".tsv");
  }

  void Save(const std::string& context) {
    if (folder_.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(folder_, ec);
    std::filesystem::path temp = File(context);
    temp += L".tmp";
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      for (const Bookmark& b : lists_[context]) {
        out << bookmark_internal::ToUtf8(b.url) << '\t'
            << bookmark_internal::ToUtf8(b.title) << '\n';
      }
      if (!out) return;  // keep the old file
    }
    MoveFileExW(temp.c_str(), File(context).c_str(), MOVEFILE_REPLACE_EXISTING);
  }

  std::filesystem::path folder_;
  std::map<std::string, std::vector<Bookmark>> lists_;
};

// ---- the box with the name and link ----

enum class BookmarkEdit { kCancel, kDone, kRemove };

namespace bookmark_internal {

struct PromptState {
  HBRUSH back = nullptr;
  HBRUSH field = nullptr;
  int command = 0;
};

inline LRESULT CALLBACK PromptProc(HWND hwnd, UINT message, WPARAM wParam,
                                   LPARAM lParam) {
  using namespace name_prompt_internal;
  auto* state =
      reinterpret_cast<PromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (state) {
    HDC dc = reinterpret_cast<HDC>(wParam);
    switch (message) {
      case WM_ERASEBKGND: {
        RECT r{};
        GetClientRect(hwnd, &r);
        FillRect(dc, &r, state->back);
        return 1;
      }
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORSTATIC: {
        const bool edit = message == WM_CTLCOLOREDIT;
        SetTextColor(dc, kText);
        SetBkColor(dc, edit ? kEditBackground : kBackground);
        return reinterpret_cast<LRESULT>(edit ? state->field : state->back);
      }
      case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED) state->command = LOWORD(wParam);
        return 0;
      case WM_CLOSE:
        state->command = IDCANCEL;
        return 0;
    }
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

inline std::wstring TextOf(HWND control) {
  std::wstring text(GetWindowTextLengthW(control) + 1, L'\0');
  text.resize(GetWindowTextW(control, text.data(), (int)text.size()));
  return text;
}

}  // namespace bookmark_internal

// Opens under `anchor` (screen point) with both fields filled in. A nested
// message loop, like the name prompt.
inline BookmarkEdit PromptForBookmark(HWND owner, POINT anchor, bool existing,
                                      Bookmark* bookmark) {
  using namespace bookmark_internal;
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PromptProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VibriumBookmarkPrompt";
    registered = RegisterClassExW(&wc) != 0;
  }

  PromptState state;
  state.back = CreateSolidBrush(name_prompt_internal::kBackground);
  state.field = CreateSolidBrush(name_prompt_internal::kEditBackground);
  HFONT font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"VibriumBookmarkPrompt", L"",
      WS_POPUP | WS_BORDER, anchor.x, anchor.y, 340, 176, owner, nullptr,
      GetModuleHandleW(nullptr), nullptr);
  BookmarkEdit result = BookmarkEdit::kCancel;
  if (hwnd) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    auto add = [&](const wchar_t* type, const wchar_t* text, DWORD style,
                   int x, int y, int w, int h, int id) {
      HWND c = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
          x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
          GetModuleHandleW(nullptr), nullptr);
      SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
      return c;
    };
    const DWORD field = WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
    add(L"STATIC", existing ? L"Edit bookmark" : L"Add bookmark", 0,
        16, 12, 300, 20, -1);
    add(L"STATIC", L"Name", 0, 16, 48, 48, 20, -1);
    HWND name = add(L"EDIT", bookmark->title.c_str(), field, 70, 44, 250, 26, 101);
    add(L"STATIC", L"Link", 0, 16, 84, 48, 20, -1);
    HWND link = add(L"EDIT", bookmark->url.c_str(), field, 70, 80, 250, 26, 102);
    if (existing) add(L"BUTTON", L"Remove", WS_TABSTOP, 16, 128, 84, 30, IDNO);
    add(L"BUTTON", L"Cancel", WS_TABSTOP, 142, 128, 84, 30, IDCANCEL);
    add(L"BUTTON", L"Done", WS_TABSTOP | BS_DEFPUSHBUTTON, 236, 128, 84, 30, IDOK);

    ShowWindow(hwnd, SW_SHOW);
    EnableWindow(owner, FALSE);
    SetForegroundWindow(hwnd);
    SetFocus(name);
    SendMessageW(name, EM_SETSEL, 0, -1);

    MSG msg;
    while (true) {
      if (state.command == IDOK && TextOf(link).empty()) state.command = 0;
      if (state.command == IDOK || state.command == IDNO ||
          state.command == IDCANCEL) {
        break;
      }
      const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
      if (got <= 0) {
        if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));
        break;
      }
      if (msg.message == WM_KEYDOWN && IsChild(hwnd, msg.hwnd) &&
          (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
        state.command = msg.wParam == VK_RETURN ? IDOK : IDCANCEL;
        continue;
      }
      if (!IsDialogMessageW(hwnd, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
    if (state.command == IDOK) {
      bookmark->title = TextOf(name);
      bookmark->url = TextOf(link);
      result = BookmarkEdit::kDone;
    } else if (state.command == IDNO) {
      result = BookmarkEdit::kRemove;
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(hwnd);
    SetForegroundWindow(owner);
  }
  DeleteObject(font);
  DeleteObject(state.back);
  DeleteObject(state.field);
  return result;
}

// ---- the bar under the address bar ----

class BookmarkBar {
 public:
  static constexpr int kHeight = 30;
  using OpenCallback = std::function<void(const std::wstring&)>;
  using EditCallback = std::function<void(const Bookmark&, POINT)>;

  bool Create(HWND parent, OpenCallback open, EditCallback edit) {
    open_ = std::move(open);
    edit_ = std::move(edit);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"VibriumBookmarkBar";
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"",
        WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, wc.hInstance,
        this);
    return hwnd_ != nullptr;
  }

  HWND Handle() const { return hwnd_; }
  bool Empty() const { return items_.empty(); }

  void SetItems(const std::vector<Bookmark>& items) {
    items_ = items;
    hot_ = -1;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
  }

 private:
  static constexpr int kChip = 150;
  static constexpr int kMore = 30;

  // How many chips fit; the rest go behind the ">>" button.
  int Visible() const {
    RECT r{};
    GetClientRect(hwnd_, &r);
    const int count = static_cast<int>(items_.size());
    const int all = (r.right - 12) / kChip;
    return count <= all ? count : std::max(0, (int)(r.right - 12 - kMore) / kChip);
  }

  int Hit(int x) const {  // item index, -2 = ">>", -1 = nothing
    const int shown = Visible();
    const int i = (x - 6) / kChip;
    if (x >= 6 && i < shown) return i;
    const int more = 6 + shown * kChip;
    return shown < (int)items_.size() && x >= more && x < more + kMore ? -2 : -1;
  }

  void Paint(HDC hdc) {
    RECT r{};
    GetClientRect(hwnd_, &r);
    HBRUSH back = CreateSolidBrush(name_prompt_internal::kBackground);
    FillRect(hdc, &r, back);
    DeleteObject(back);
    HGDIOBJ old = SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT));
    HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, name_prompt_internal::kText);
    HBRUSH hover = CreateSolidBrush(name_prompt_internal::kMutedButton);
    const int shown = Visible();
    const int cells = shown + (shown < (int)items_.size() ? 1 : 0);
    for (int i = 0; i < cells; ++i) {
      const bool more = i == shown;
      const int left = 6 + i * kChip;
      RECT cell{left, 3, left + (more ? kMore : kChip - 4), r.bottom - 3};
      if (hot_ == (more ? -2 : i)) FillRect(hdc, &cell, hover);
      InflateRect(&cell, -8, 0);
      const std::wstring text = more ? std::wstring(L"\u00BB")
          : (items_[i].title.empty() ? items_[i].url : items_[i].title);
      DrawTextW(hdc, text.c_str(), -1, &cell, DT_SINGLELINE | DT_VCENTER |
          DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(hdc, old);
    DeleteObject(hover);
    DeleteObject(font);
  }

  void ShowMore() {
    const int first = Visible();
    HMENU menu = CreatePopupMenu();
    for (int i = first; i < (int)items_.size(); ++i) {
      const std::wstring& t =
          items_[i].title.empty() ? items_[i].url : items_[i].title;
      AppendMenuW(menu, MF_STRING, i + 1, t.substr(0, 80).c_str());
    }
    POINT at{6 + first * kChip, kHeight};
    ClientToScreen(hwnd_, &at);
    const int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY,
                                      at.x, at.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
    if (picked > 0 && picked <= (int)items_.size()) {
      const std::wstring url = items_[picked - 1].url;
      open_(url);
    }
  }

  static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam,
                               LPARAM lParam) {
    if (message == WM_NCCREATE) {
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(
          reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    }
    auto* self =
        reinterpret_cast<BookmarkBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->hwnd_) {
      return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    const int x = GET_X_LPARAM(lParam);
    switch (message) {
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        self->Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        const int hot = self->Hit(x);
        if (hot != self->hot_) {
          self->hot_ = hot;
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      }
      case WM_MOUSELEAVE:
        self->hot_ = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      case WM_LBUTTONUP: {
        const int i = self->Hit(x);
        if (i == -2) self->ShowMore();
        if (i >= 0) {
          const std::wstring url = self->items_[i].url;  // the list may change
          self->open_(url);
        }
        return 0;
      }
      case WM_RBUTTONUP: {
        const int i = self->Hit(x);
        if (i >= 0) {
          const Bookmark item = self->items_[i];
          POINT at{x, kHeight};
          ClientToScreen(hwnd, &at);
          self->edit_(item, at);
        }
        return 0;
      }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }

  HWND hwnd_ = nullptr;
  std::vector<Bookmark> items_;
  int hot_ = -1;
  OpenCallback open_;
  EditCallback edit_;
};

}  // namespace vibrium

#endif  // VIBRIUM_BOOKMARKS_H_