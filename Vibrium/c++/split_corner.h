// The controls in the top-right corner of a split pane: a three-dot menu with
// a close (x) button under it. They are invisible (and let clicks through to
// the page) until the mouse touches them, then they fade in. The three-dot
// menu has the same choices as the tab's hover card: Close, Remove from split
// view, Change page.
//
// MainWindow decides when to show them (it watches where the mouse is); this
// class is the small floating window that draws and handles them.

#ifndef VIBRIUM_SPLIT_CORNER_H_
#define VIBRIUM_SPLIT_CORNER_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <functional>

#include "split_hover.h"

namespace vibrium {

class SplitCorner {
 public:
  using ActionCallback =
      std::function<void(int pane, SplitHoverCard::PaneAction action)>;

  SplitCorner() = default;
  ~SplitCorner();
  SplitCorner(const SplitCorner&) = delete;
  SplitCorner& operator=(const SplitCorner&) = delete;

  bool Create(HWND owner, HINSTANCE instance);

  // Size of the button stack: a pane with a page has the menu and close
  // buttons; an empty pane only has close (it just removes the pane).
  static SIZE StackSize(bool emptyPane);

  // Fades the controls in over `stackScreenRect` (screen coordinates) for
  // pane `pane`.
  void ShowFor(int pane, bool emptyPane, const RECT& stackScreenRect);
  // Fades out after a short delay, unless the menu is open.
  void RequestHide();
  void HideNow();

  bool IsShown() const { return shown_; }
  bool IsBusy() const { return menuOpen_; }
  HWND handle() const { return hwnd_; }

  void SetOnAction(ActionCallback callback) { onAction_ = std::move(callback); }

 private:
  enum class Hot { kNone, kMenu, kClose, kItem0, kItem1, kItem2 };

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void Relayout();  // window size, shape and the rectangles below
  void Paint(HDC hdc, const RECT& client);
  Hot HitTest(int x, int y) const;
  void OpenMenu(bool open);
  void Fire(SplitHoverCard::PaneAction action);
  void ApplyAlpha();
  void Tick();

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  bool shown_ = false;
  bool emptyPane_ = false;
  bool menuOpen_ = false;
  bool tracking_ = false;
  int pane_ = -1;
  int alpha_ = 0;
  int target_ = 0;
  ULONGLONG hideAt_ = 0;
  Hot hot_ = Hot::kNone;
  RECT stackScreen_{};

  // In client coordinates of the window.
  RECT menuButton_{};
  RECT closeButton_{};
  RECT stack_{};
  RECT menuPanel_{};
  RECT items_[3]{};

  HFONT font_ = nullptr;
  ActionCallback onAction_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_CORNER_H_