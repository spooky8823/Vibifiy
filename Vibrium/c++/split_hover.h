// The small card shown when the mouse rests on a split tab in the tab strip:
// the tab's panes drawn the way they are split, each with its icon and the
// page that is loaded in it.

#ifndef VIBRIUM_SPLIT_HOVER_H_
#define VIBRIUM_SPLIT_HOVER_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <string>
#include <vector>

#include "split_layout.h"

namespace vibrium {

class SplitHoverCard {
 public:
  struct PaneInfo {
    std::wstring title;
    std::wstring host;
    HBITMAP icon = nullptr;  // not owned; may be null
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
  void Hide();
  bool IsShown() const { return visible_; }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void Paint(HDC hdc, const RECT& client);

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  bool visible_ = false;
  split::Layout layout_;
  std::vector<PaneInfo> panes_;
  HFONT fontBold_ = nullptr;
  HFONT fontSmall_ = nullptr;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_HOVER_H_