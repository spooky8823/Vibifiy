// The floating "Split screen" picker: a small panel with a thumbnail of every
// layout (see split_layout.h). Opened from the split button next to the
// three-dots menu; picking a thumbnail reports that layout's preset id.

#ifndef VIBRIUM_SPLIT_VIEW_H_
#define VIBRIUM_SPLIT_VIEW_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <functional>
#include <vector>

#include "split_saved.h"

namespace vibrium {

class SplitPicker {
 public:
  SplitPicker() = default;
  ~SplitPicker();
  SplitPicker(const SplitPicker&) = delete;
  SplitPicker& operator=(const SplitPicker&) = delete;

  bool Create(HWND owner, HINSTANCE instance);

  // Opens the picker with its top-right corner at `topRightScreen` (screen
  // coordinates), or closes it if it is already open.
  void Toggle(POINT topRightScreen);
  void Hide();
  bool IsOpen() const { return visible_; }

  // Layout that is on right now; its thumbnail gets the accent outline.
  void SetCurrentPreset(int presetId);

  // "Saved Split Views": whether there is a split to save, and what to do.
  void SetCanSave(bool canSave) { canSave_ = canSave; }
  void SetOnSave(std::function<void()> callback) { onSave_ = std::move(callback); }
  void SetOnLoad(std::function<void(const SavedSplit&)> callback) {
    onLoad_ = std::move(callback);
  }

  // Called with the chosen preset id (0 = turn split screen off) after the
  // picker has closed.
  void SetOnChoose(std::function<void(int)> callback) {
    onChoose_ = std::move(callback);
  }

 private:
  struct Thumb {
    RECT rect;
    int presetId;
  };
  struct Label {
    RECT rect;
    int panes;
  };

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void BuildLayout();
  void Place(POINT topRightScreen);
  void Paint(HDC hdc, const RECT& client);
  int HitTest(int x, int y) const;  // preset id under the point, -1 = none

  void PaintSaved(HDC hdc);

  std::vector<RECT> saved_;
  RECT saveRect_{};
  RECT savedLabel_{};
  POINT anchor_{};
  bool canSave_ = false;
  std::function<void()> onSave_;
  std::function<void(const SavedSplit&)> onLoad_;

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  HINSTANCE instance_ = nullptr;
  bool visible_ = false;
  bool tracking_ = false;
  int hoverId_ = -1;
  int currentId_ = 0;
  int width_ = 0;
  int height_ = 0;
  std::vector<Thumb> thumbs_;
  std::vector<Label> labels_;
  HFONT fontTitle_ = nullptr;
  HFONT fontSmall_ = nullptr;
  std::function<void(int)> onChoose_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_VIEW_H_