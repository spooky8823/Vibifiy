// Bookmarks: one list per isolation context, the "edit bookmark" box and the
// bookmarks bar. Header-only, Win32 only.
#ifndef VIBRIUM_BOOKMARKS_H_
#define VIBRIUM_BOOKMARKS_H_

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "picture_cache.h"

#include "theme.h"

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

// One list, shown in every isolation. A bookmark is only a link: the page
// opens in whichever isolation is chosen at the time.
class BookmarkStore {
 public:
  static BookmarkStore& Get() {
    static BookmarkStore store;
    return store;
  }

  void Initialize(const std::filesystem::path& folder) {
    folder_ = folder;
    list_.clear();
    Read(File(), false);
    // Lists an earlier build kept per isolation are merged into the one list.
    std::vector<std::filesystem::path> old;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder_, ec), end;
         !ec && it != end; it.increment(ec)) {
      if (it->path().extension() == L".tsv" &&
          it->path().filename() != L"default.tsv") {
        old.push_back(it->path());
      }
    }
    if (old.empty()) return;
    for (const auto& file : old) Read(file, true);
    if (!Save()) return;
    for (const auto& file : old) std::filesystem::remove(file, ec);
  }

  const std::vector<Bookmark>& List() const { return list_; }

  const Bookmark* Find(const std::wstring& url) const {
    for (const Bookmark& b : list_) {
      if (b.url == url) return &b;
    }
    return nullptr;
  }

  // Replaces the bookmark for `oldUrl` in place, or adds one at the end.
  void Put(const std::wstring& oldUrl, Bookmark bookmark) {
    bookmark.url = bookmark_internal::Clean(bookmark.url);
    bookmark.title = bookmark_internal::Clean(bookmark.title);
    auto at = std::find_if(list_.begin(), list_.end(),
        [&](const Bookmark& b) { return b.url == oldUrl; });
    size_t index = at - list_.begin();
    if (at == list_.end()) list_.push_back(bookmark);
    else *at = bookmark;
    // An edit may now match another entry: keep only this one.
    for (size_t i = list_.size(); i-- > 0;) {
      if (i != index && list_[i].url == bookmark.url) {
        list_.erase(list_.begin() + i);
        if (i < index) --index;
      }
    }
    Save();
  }

  void Erase(const std::wstring& url) {
    list_.erase(std::remove_if(list_.begin(), list_.end(),
        [&](const Bookmark& b) { return b.url == url; }), list_.end());
    Save();
  }

 private:
  std::filesystem::path File() const { return folder_ / "default.tsv"; }

  void Read(const std::filesystem::path& file, bool skipKnown) {
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      const size_t tab = line.find('\t');
      if (tab == std::string::npos || tab == 0) continue;
      Bookmark b{bookmark_internal::FromUtf8(line.substr(0, tab)),
                 bookmark_internal::FromUtf8(line.substr(tab + 1))};
      if (!skipKnown || !Find(b.url)) list_.push_back(b);
    }
  }

  bool Save() {
    if (folder_.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(folder_, ec);
    std::filesystem::path temp = File();
    temp += L".tmp";
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      for (const Bookmark& b : list_) {
        out << bookmark_internal::ToUtf8(b.url) << '\t'
            << bookmark_internal::ToUtf8(b.title) << '\n';
      }
      if (!out) return false;  // keep the old file
    }
    return MoveFileExW(temp.c_str(), File().c_str(),
                       MOVEFILE_REPLACE_EXISTING) != 0;
  }

  std::filesystem::path folder_;
  std::vector<Bookmark> list_;
};

// ---- look shared by the popup, the manager and the bar ----

namespace bookmark_internal {

// Set from the browser's theme before anything is shown.
inline COLORREF& Accent() {
  static COLORREF accent = RGB(124, 58, 237);
  return accent;
}

// A dark background tinted with the accent; `percent` of accent.
inline COLORREF Tint(int percent) {
  const COLORREF a = Accent();
  if (Theme::IsLight()) return Theme::TintedFor(a, RGB(18, 18, 20), percent);
  auto mix = [percent](int c) { return (c * percent + 18 * (100 - percent)) / 100; };
  return RGB(mix(GetRValue(a)), mix(GetGValue(a)), mix(GetBValue(a)));
}

// Text colours that follow dark / light mode.
struct ThemeInk {
  COLORREF dark, light;
  operator COLORREF() const { return Theme::IsLight() ? light : dark; }
};
constexpr ThemeInk kWhite{RGB(245, 245, 247), RGB(28, 26, 38)};
constexpr ThemeInk kDim{RGB(165, 160, 185), RGB(98, 94, 116)};
constexpr COLORREF kOnAccent = RGB(245, 245, 247);
constexpr int kList = 200;

inline HFONT Font(int size, int weight = FW_NORMAL) {
  return CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

inline void Rounded(HDC dc, const RECT& r, COLORREF fill, int radius) {
  HBRUSH brush = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, 1, fill);
  HGDIOBJ oldBrush = SelectObject(dc, brush);
  HGDIOBJ oldPen = SelectObject(dc, pen);
  RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
  SelectObject(dc, oldBrush);
  SelectObject(dc, oldPen);
  DeleteObject(brush);
  DeleteObject(pen);
}

inline void Text(HDC dc, const std::wstring& text, RECT r, COLORREF color,
                 UINT flags = 0) {
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, color);
  DrawTextW(dc, text.c_str(), -1, &r,
            DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | flags);
}

// The site's icon, or its first letter until one has been fetched.
inline void SiteIcon(HDC dc, const Bookmark& b, int cx, int cy) {
  if (FaviconCache::Get().DrawPlain(dc, FaviconHost(b.url), cx, cy, 16)) return;
  const RECT disc{cx - 8, cy - 8, cx + 8, cy + 8};
  Rounded(dc, disc, Accent(), 16);
  const std::wstring& name = b.title.empty() ? b.url : b.title;
  Text(dc, name.substr(0, 1), disc, kOnAccent, DT_CENTER);
}

struct Window {
  bool dismissable = false;  // a click anywhere else cancels
  bool dismissed = false;
  HWND hwnd = nullptr;
  HFONT font = Font(15);
  HFONT small_font = Font(13);
  HBRUSH back = CreateSolidBrush(Tint(14));
  HBRUSH field = CreateSolidBrush(Tint(26));
  int command = 0;

  ~Window() {
    DeleteObject(font);
    DeleteObject(small_font);
    DeleteObject(back);
    DeleteObject(field);
  }

  HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int x, int y,
           int w, int h, int id) {
    HWND c = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, x, y,
        w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
  }
  void Button(const wchar_t* text, int x, int y, int w, int id) {
    Add(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, x, y, w, 32, id);
  }
};

inline const std::vector<Bookmark>& ListItems() {
  return BookmarkStore::Get().List();
}

inline LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                   LPARAM lParam) {
  auto* w = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (w) {
    HDC dc = reinterpret_cast<HDC>(wParam);
    switch (message) {
      case WM_ERASEBKGND: {
        RECT r{};
        GetClientRect(hwnd, &r);
        FillRect(dc, &r, w->back);
        return 1;
      }
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORSTATIC:
      case WM_CTLCOLORLISTBOX: {
        const bool raised = message != WM_CTLCOLORSTATIC;
        SetTextColor(dc, kWhite);
        SetBkColor(dc, Tint(raised ? 26 : 14));
        return reinterpret_cast<LRESULT>(raised ? w->field : w->back);
      }
      case WM_MEASUREITEM:
        reinterpret_cast<MEASUREITEMSTRUCT*>(lParam)->itemHeight = 46;
        return TRUE;
      case WM_DRAWITEM: {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        RECT r = item->rcItem;
        if (item->CtlID == kList) {
          const bool picked = (item->itemState & ODS_SELECTED) != 0;
          FillRect(item->hDC, &r, w->field);
          const auto& list = ListItems();
          if (item->itemID >= list.size()) return TRUE;
          const Bookmark& b = list[item->itemID];
          InflateRect(&r, -4, -2);
          if (picked) Rounded(item->hDC, r, Tint(55), 10);
          SiteIcon(item->hDC, b, r.left + 18, (r.top + r.bottom) / 2);
          r.left += 36;
          r.right -= 12;
          HGDIOBJ old = SelectObject(item->hDC, w->font);
          Text(item->hDC, b.title.empty() ? b.url : b.title,
               RECT{r.left, r.top + 2, r.right, r.top + 23}, kWhite);
          SelectObject(item->hDC, w->small_font);
          Text(item->hDC, b.url,
               RECT{r.left, r.top + 21, r.right, r.bottom - 1}, kDim);
          SelectObject(item->hDC, old);
        } else {
          FillRect(item->hDC, &r, w->back);
          COLORREF fill = item->CtlID == IDOK ? Accent() : Tint(32);
          if (item->itemState & ODS_SELECTED) fill = Tint(55);
          Rounded(item->hDC, r, fill, 12);
          wchar_t label[32] = L"";
          GetWindowTextW(item->hwndItem, label, 32);
          HGDIOBJ old = SelectObject(item->hDC, w->font);
          Text(item->hDC, label, r,
               item->CtlID == IDOK ? kOnAccent : COLORREF(kWhite), DT_CENTER);
          SelectObject(item->hDC, old);
        }
        return TRUE;
      }
      case WM_COMMAND:
        if (LOWORD(wParam) == kList) {
          if (HIWORD(wParam) == LBN_DBLCLK) w->command = IDOK;
        } else if (HIWORD(wParam) == BN_CLICKED) {
          w->command = LOWORD(wParam);
        }
        return 0;
      case WM_NCHITTEST: {
        const LRESULT hit = DefWindowProcW(hwnd, message, wParam, lParam);
        return hit == HTCLIENT ? HTCAPTION : hit;  // drag by the background
      }
      case WM_ACTIVATE:
        if (w->dismissable && LOWORD(wParam) == WA_INACTIVE && !w->command) {
          w->command = IDCANCEL;
          w->dismissed = true;
          PostMessageW(hwnd, WM_NULL, 0, 0);  // wake the waiting loop
        }
        return 0;
      case WM_CLOSE:
        w->command = IDCANCEL;
        return 0;
    }
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

// A borderless, rounded window in the browser's colours.
inline bool Open(Window& w, HWND owner, int x, int y, int width, int height) {
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"VibriumBookmarkWindow";
    registered = RegisterClassExW(&wc) != 0;
  }
  // Keep the whole window on the monitor it opens on.
  MONITORINFO monitor{sizeof(monitor)};
  if (GetMonitorInfoW(MonitorFromPoint(POINT{x, y}, MONITOR_DEFAULTTONEAREST),
                      &monitor)) {
    x = std::max<int>(monitor.rcWork.left,
                      std::min<int>(x, monitor.rcWork.right - width));
    y = std::max<int>(monitor.rcWork.top,
                      std::min<int>(y, monitor.rcWork.bottom - height));
  }
  w.hwnd = CreateWindowExW(
      WS_EX_TOOLWINDOW | (w.dismissable ? WS_EX_LAYERED : 0),
      L"VibriumBookmarkWindow", L"",
      WS_POPUP, x, y, width, height, owner, nullptr, GetModuleHandleW(nullptr),
      nullptr);
  if (!w.hwnd) return false;
  SetWindowLongPtrW(w.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&w));
  const DWORD round = 2;  // DWMWA_WINDOW_CORNER_PREFERENCE: rounded
  DwmSetWindowAttribute(w.hwnd, 33, &round, sizeof(round));
  return true;
}

// Waits for a button, Enter (IDOK) or Esc (IDCANCEL).
inline int Wait(Window& w) {
  w.command = 0;
  MSG msg;
  while (!w.command) {
    const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
    if (got <= 0) {
      if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));
      return IDCANCEL;
    }
    if (msg.message == WM_KEYDOWN && IsChild(w.hwnd, msg.hwnd) &&
        (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
      return msg.wParam == VK_RETURN ? IDOK : IDCANCEL;
    }
    if (!IsDialogMessageW(w.hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  return w.command;
}

// Fades a layered window in or out over about an eighth of a second.
inline void Fade(HWND hwnd, bool in) {
  constexpr int kSteps = 8;
  for (int i = 1; i <= kSteps; ++i) {
    const int step = in ? i : kSteps - i;
    SetLayeredWindowAttributes(hwnd, 0,
                               static_cast<BYTE>(255 * step / kSteps), LWA_ALPHA);
    UpdateWindow(hwnd);
    Sleep(15);
  }
}

inline void Show(Window& w, HWND owner, HWND focus) {
  // A dismissable box leaves the browser clickable, so a click closes it.
  if (!w.dismissable) EnableWindow(owner, FALSE);
  if (w.dismissable) SetLayeredWindowAttributes(w.hwnd, 0, 0, LWA_ALPHA);
  ShowWindow(w.hwnd, SW_SHOW);
  SetForegroundWindow(w.hwnd);
  SetFocus(focus);
  if (w.dismissable) Fade(w.hwnd, true);
}

inline void Close(Window& w, HWND owner) {
  if (w.dismissable) Fade(w.hwnd, false);
  EnableWindow(owner, TRUE);
  DestroyWindow(w.hwnd);
  // Clicked away: whatever was clicked keeps the focus.
  if (!w.dismissed) SetForegroundWindow(owner);
}

inline std::wstring TextOf(HWND control) {
  std::wstring text(GetWindowTextLengthW(control) + 1, L'\0');
  text.resize(GetWindowTextW(control, text.data(), (int)text.size()));
  return text;
}

}  // namespace bookmark_internal

// ---- the box with the name and link ----

enum class BookmarkEdit { kCancel, kDone, kRemove, kManage };

// Opens under `anchor` (screen point) with both fields filled in.
inline BookmarkEdit PromptForBookmark(HWND owner, POINT anchor, bool existing,
                                      Bookmark* bookmark,
                                      bool offerManager = true) {
  using namespace bookmark_internal;
  // The click that dismissed the box may be on the icon that opens it.
  static ULONGLONG dismissedAt = 0;
  if (GetTickCount64() - dismissedAt < 250) return BookmarkEdit::kCancel;
  Window w;
  w.dismissable = true;
  if (!Open(w, owner, anchor.x, anchor.y, 360, 200)) return BookmarkEdit::kCancel;
  const DWORD field = WS_TABSTOP | ES_AUTOHSCROLL;
  w.Add(L"STATIC", existing ? L"Edit bookmark" : L"Add bookmark", 0,
        18, 14, 180, 22, -1);
  if (offerManager) w.Button(L"All bookmarks", 222, 8, 120, IDYES);
  w.Add(L"STATIC", L"Name", 0, 18, 58, 48, 22, -1);
  HWND name = w.Add(L"EDIT", bookmark->title.c_str(), field, 72, 58, 270, 22, 101);
  w.Add(L"STATIC", L"Link", 0, 18, 100, 48, 22, -1);
  HWND link = w.Add(L"EDIT", bookmark->url.c_str(), field, 72, 100, 270, 22, 102);
  if (existing) w.Button(L"Remove", 18, 150, 90, IDNO);
  w.Button(L"Cancel", 150, 150, 90, IDCANCEL);
  w.Button(L"Save", 252, 150, 90, IDOK);

  Show(w, owner, name);
  SendMessageW(name, EM_SETSEL, 0, -1);
  int command = 0;
  do {
    command = Wait(w);
  } while (command == IDOK && TextOf(link).empty());

  BookmarkEdit result = BookmarkEdit::kCancel;
  if (command == IDOK) {
    bookmark->title = TextOf(name);
    bookmark->url = TextOf(link);
    result = BookmarkEdit::kDone;
  } else if (command == IDNO) {
    result = BookmarkEdit::kRemove;
  } else if (command == IDYES) {
    result = BookmarkEdit::kManage;
  }
  Close(w, owner);
  if (w.dismissed) dismissedAt = GetTickCount64();
  return result;
}

// ---- the manager: every bookmark, with open, edit and delete ----

// Returns the link to open, or an empty string.
inline std::wstring ShowBookmarkManager(HWND owner) {
  using namespace bookmark_internal;
  RECT frame{};
  GetWindowRect(owner, &frame);
  Window w;
  if (!Open(w, owner, (frame.left + frame.right - 620) / 2,
            (frame.top + frame.bottom - 480) / 2, 620, 480)) {
    return {};
  }
  w.Add(L"STATIC", L"Bookmarks", 0, 20, 18, 300, 24, -1);
  HWND list = w.Add(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY |
      LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT, 20, 54, 580, 360, kList);
  w.Button(L"Delete", 20, 430, 90, IDNO);
  w.Button(L"Edit", 120, 430, 90, IDRETRY);
  w.Button(L"Close", 400, 430, 90, IDCANCEL);
  w.Button(L"Open", 510, 430, 90, IDOK);
  auto fill = [&](int pick) {
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    const int count = static_cast<int>(ListItems().size());
    for (int i = 0; i < count; ++i) SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"");
    if (count) SendMessageW(list, LB_SETCURSEL, std::min(pick, count - 1), 0);
  };
  fill(0);
  Show(w, owner, list);

  std::wstring open;
  while (true) {
    const int command = Wait(w);
    if (command == IDCANCEL) break;
    const int i = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
    if (i < 0 || i >= static_cast<int>(ListItems().size())) continue;
    Bookmark item = ListItems()[i];
    const std::wstring oldUrl = item.url;
    if (command == IDOK) {
      open = oldUrl;
      break;
    }
    if (command == IDNO) {
      BookmarkStore::Get().Erase(oldUrl);
    } else {
      RECT at{};
      GetWindowRect(w.hwnd, &at);
      const BookmarkEdit answer = PromptForBookmark(
          w.hwnd, POINT{at.left + 130, at.top + 120}, true, &item, false);
      if (answer == BookmarkEdit::kDone) BookmarkStore::Get().Put(oldUrl, item);
      if (answer == BookmarkEdit::kRemove) BookmarkStore::Get().Erase(oldUrl);
    }
    fill(i);
    SetFocus(list);
  }
  Close(w, owner);
  return open;
}

// ---- the bar under the address bar ----

class BookmarkBar {
 public:
  static constexpr int kHeight = 30;
  using OpenCallback = std::function<void(const std::wstring&)>;
  using EditCallback = std::function<void(const Bookmark&, POINT)>;
  using ManageCallback = std::function<void()>;

  bool Create(HWND parent, OpenCallback open, EditCallback edit,
              ManageCallback manage) {
    manage_ = std::move(manage);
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
    const bool same = std::equal(items.begin(), items.end(), items_.begin(),
        items_.end(), [](const Bookmark& a, const Bookmark& b) {
          return a.url == b.url && a.title == b.title;
        });
    if (!same) {
      items_ = items;
      hot_ = -1;
      level_.clear();
      std::vector<std::wstring> hosts;
      for (const Bookmark& b : items_) hosts.push_back(FaviconHost(b.url));
      FaviconCache::Get().Request(hosts);
      // Missing icons arrive in the background: repaint once they should be in.
      if (hwnd_) SetTimer(hwnd_, kIconTimer, 2500, nullptr);
    }
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
  }

 private:
  static constexpr int kChip = 150;
  static constexpr int kMore = 30;
  static constexpr int kStart = 40;  // room for the manager button
  static constexpr UINT_PTR kHoverTimer = 1;
  static constexpr UINT_PTR kIconTimer = 2;

  // Moves every pill's hover strength a step towards where it should be.
  void Animate() {
    bool moving = false;
    for (auto& [key, level] : level_) {
      const float target = key == hot_ ? 1.0f : 0.0f;
      level = target > level ? std::min(target, level + 0.14f)
                             : std::max(target, level - 0.10f);
      if (level != target) moving = true;
    }
    if (!moving) KillTimer(hwnd_, kHoverTimer);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  void SetHot(int hot) {
    if (hot == hot_) return;
    hot_ = hot;
    if (hot != -1) level_.emplace(hot, 0.0f);
    SetTimer(hwnd_, kHoverTimer, 16, nullptr);
  }

  // A pill that brightens and gets an accent rim as the mouse arrives.
  void Pill(HDC hdc, RECT r, int key, int rest) const {
    const auto found = level_.find(key);
    const float p = found == level_.end() ? 0.0f : found->second;
    const int height = r.bottom - r.top;
    if (p > 0.0f) {
      RECT rim = r;
      InflateRect(&rim, 1, 1);
      bookmark_internal::Rounded(hdc, rim,
          bookmark_internal::Tint(rest + static_cast<int>((90 - rest) * p)),
          height + 2);
    }
    bookmark_internal::Rounded(hdc, r,
        bookmark_internal::Tint(rest + static_cast<int>((48 - rest) * p)),
        height);
  }

  // How many chips fit; the rest go behind the ">>" button.
  int Visible() const {
    RECT r{};
    GetClientRect(hwnd_, &r);
    const int count = static_cast<int>(items_.size());
    const int all = (r.right - kStart - 6) / kChip;
    return count <= all ? count : std::max(0, (int)(r.right - kStart - 6 - kMore) / kChip);
  }

  int Hit(int x) const {  // item, -2 = ">>", -3 = manager, -1 = nothing
    if (x >= 6 && x < kStart - 4) return -3;
    const int shown = Visible();
    const int i = (x - kStart) / kChip;
    if (x >= kStart && i < shown) return i;
    const int more = kStart + shown * kChip;
    return shown < (int)items_.size() && x >= more && x < more + kMore ? -2 : -1;
  }

  void Paint(HDC hdc) {
    RECT r{};
    GetClientRect(hwnd_, &r);
    HBRUSH back = CreateSolidBrush(bookmark_internal::Tint(20));
    FillRect(hdc, &r, back);
    DeleteObject(back);
    HGDIOBJ old = SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT));
    HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, bookmark_internal::kWhite);
        // Three lines: opens the bookmark manager.
    Pill(hdc, RECT{6, 4, kStart - 4, r.bottom - 4}, -3, 20);
    HBRUSH line = CreateSolidBrush(bookmark_internal::kWhite);
    for (int y = -5; y <= 5; y += 5) {
      const RECT bar{14, r.bottom / 2 + y, 28, r.bottom / 2 + y + 2};
      FillRect(hdc, &bar, line);
    }
    DeleteObject(line);
    const int shown = Visible();
    const int cells = shown + (shown < (int)items_.size() ? 1 : 0);
    for (int i = 0; i < cells; ++i) {
      const bool more = i == shown;
      const int left = kStart + i * kChip;
      RECT cell{left, 4, left + (more ? kMore : kChip - 6), r.bottom - 4};
      Pill(hdc, cell, more ? -2 : i, 28);
      if (!more) {
        bookmark_internal::SiteIcon(hdc, items_[i], cell.left + 16,
                                    r.bottom / 2);
        cell.left += 20;
      }
      InflateRect(&cell, -8, 0);
      const std::wstring text = more ? std::wstring(L"\u00BB")
          : (items_[i].title.empty() ? items_[i].url : items_[i].title);
      DrawTextW(hdc, text.c_str(), -1, &cell, DT_SINGLELINE | DT_VCENTER |
          DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(hdc, old);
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
    POINT at{kStart + first * kChip, kHeight};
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
        // Drawn off screen first, so the animation does not flicker.
        RECT area{};
        GetClientRect(hwnd, &area);
        HDC memory = CreateCompatibleDC(hdc);
        HBITMAP buffer = CreateCompatibleBitmap(hdc, area.right, area.bottom);
        HGDIOBJ before = SelectObject(memory, buffer);
        self->Paint(memory);
        BitBlt(hdc, 0, 0, area.right, area.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, before);
        DeleteObject(buffer);
        DeleteDC(memory);
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        self->SetHot(self->Hit(x));
        return 0;
      }
      case WM_MOUSELEAVE:
        self->SetHot(-1);
        return 0;
      case WM_TIMER:
        if (wParam == kHoverTimer) {
          self->Animate();
        } else {
          KillTimer(hwnd, kIconTimer);
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      case WM_ERASEBKGND:
        return 1;  // Paint() covers everything
      case WM_LBUTTONUP: {
        const int i = self->Hit(x);
        if (i == -2) self->ShowMore();
        if (i == -3) self->manage_();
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
  std::map<int, float> level_;  // hover strength per pill
  OpenCallback open_;
  EditCallback edit_;
  ManageCallback manage_;
};

}  // namespace vibrium

#endif  // VIBRIUM_BOOKMARKS_H_