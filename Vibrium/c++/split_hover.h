// The card shown when the mouse rests on a split tab in the tab strip: the
// tab's panes drawn the way they are split, each with its icon and the page
// that is loaded in it. Every pane has a close (x) button and a three-dot menu
// (Close, Remove from split view, Change page).

#ifndef VIBRIUM_SPLIT_HOVER_H_
#define VIBRIUM_SPLIT_HOVER_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "split_layout.h"

namespace vibrium {

class SplitHoverCard {
 public:
  enum class PaneAction {
    kClose,   // close the page (like closing a tab)
    kRemove,  // take the page out of the split; it becomes its own tab
    kChange,  // load another site in this pane
    kRemoveAll,  // end the split: every page becomes its own tab
    kRename,     // rename a collapsed split tab
  };
  using ActionCallback = std::function<void(int pane, PaneAction action)>;

  struct PaneInfo {
    std::wstring title;
    std::wstring host;
    HBITMAP icon = nullptr;   // not owned; may be null
    HBITMAP thumb = nullptr;  // snapshot of the page, not owned; may be null
    bool empty = false;      // the pane still shows the chooser
    bool focused = false;
  };

  SplitHoverCard() = default;
  ~SplitHoverCard();
  SplitHoverCard(const SplitHoverCard&) = delete;
  SplitHoverCard& operator=(const SplitHoverCard&) = delete;

  bool Create(HWND owner, HINSTANCE instance);

  // Shows the card with its top-left corner at `topLeftScreen`.
  void Show(POINT topLeftScreen, const split::Layout& layout,
            std::vector<PaneInfo> panes);
  // The card of an ordinary tab: full title, site and page snapshot.
  void ShowPage(POINT topLeftScreen, PaneInfo page);
  bool IsPage() const { return pageMode_; }
  void Hide();
  bool IsShown() const { return visible_; }

  // The three-dot menu is open: the card must stay up.
  bool IsBusy() const { return menuPane_ >= 0; }
  // The mouse is over the card (screen coordinates), so it can be left alone
  // while the user moves from the tab onto it.
  bool ContainsCursor() const;

  // Called after the card has closed itself because a button was used.
  void SetOnAction(ActionCallback callback) { onAction_ = std::move(callback); }

 private:
  enum class Kind { kClose, kMenu, kMenuItem };
  struct Hit {
    RECT rect;
    Kind kind;
    int pane;   // for kMenuItem: the pane the menu belongs to
    int index;  // for kMenuItem: 0 Close, 1 Remove, 2 Change
  };

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void BuildHits();
  int HitAt(int x, int y) const;  // index into hits_, -1 = none
  void Fire(int pane, PaneAction action);
  void Paint(HDC hdc, const RECT& client);
  void PaintPage(HDC hdc, const RECT& client);
  void Place(POINT topLeftScreen, int width, int height);

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  bool visible_ = false;
  bool tracking_ = false;
  bool pageMode_ = false;
  int titleHeight_ = 0;
  int menuPane_ = -1;  // pane whose three-dot menu is open
  int hot_ = -1;
  split::Layout layout_;
  std::vector<PaneInfo> panes_;
  std::vector<Hit> hits_;
  std::vector<RECT> paneRects_;
  RECT menuRect_{};
  HFONT fontBold_ = nullptr;
  HFONT fontSmall_ = nullptr;
  HFONT fontMenu_ = nullptr;
  ActionCallback onAction_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_HOVER_H_