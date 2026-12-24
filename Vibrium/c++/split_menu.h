// The small menu a split tab's three-dot button opens: Close, Remove from
// split view, Change page. A floating panel under the button; clicking
// anywhere outside it closes it.

#ifndef VIBRIUM_SPLIT_MENU_H_
#define VIBRIUM_SPLIT_MENU_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <functional>
#include <utility>
#include <vector>

#include "split_hover.h"

namespace vibrium {

class SplitPaneMenu {
 public:
  using ChooseCallback = std::function<void(SplitHoverCard::PaneAction action)>;

  SplitPaneMenu() = default;
  ~SplitPaneMenu();
  SplitPaneMenu(const SplitPaneMenu&) = delete;
  SplitPaneMenu& operator=(const SplitPaneMenu&) = delete;

  bool Create(HWND owner, HINSTANCE instance);

  struct Item {
    const wchar_t* label;
    SplitHoverCard::PaneAction action;
  };

  // Opens the menu with its top-right corner at `topRightScreen`.
  void Show(POINT topRightScreen, std::vector<Item> items);
  void Hide();
  bool IsOpen() const { return visible_; }

  // Called after the menu has closed.
  void SetOnChoose(ChooseCallback callback) { onChoose_ = std::move(callback); }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void Paint(HDC hdc, const RECT& client);
  int RowAt(int x, int y) const;  // index into items_, -1 = none
  int Height() const;

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  bool visible_ = false;
  bool tracking_ = false;
  int hot_ = -1;
  std::vector<Item> items_;
  HFONT font_ = nullptr;
  ChooseCallback onChoose_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_MENU_H_