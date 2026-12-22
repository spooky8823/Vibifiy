// What an empty split pane shows: a URL box, the isolation to open it in, and
// the tabs that are open. It is a child window laid over the pane, so a split
// tab never has to open a new tab just to get a page into a pane.

#ifndef VIBRIUM_SPLIT_CHOOSER_H_
#define VIBRIUM_SPLIT_CHOOSER_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace vibrium {

class SplitChooser {
 public:
  struct Isolation {
    std::string id;  // empty = the Normal profile
    std::wstring name;
    COLORREF color = 0;
  };
  struct OpenTab {
    int tabId = 0;
    std::wstring title;
    std::wstring host;
    HBITMAP icon = nullptr;  // not owned; may be null
  };

  using OpenUrlCallback = std::function<void(
      int pane, const std::wstring& input, const std::string& isolationId)>;
  using PickTabCallback = std::function<void(int pane, int tabId)>;
  using FocusCallback = std::function<void(int pane)>;
  using BackCallback = std::function<void(int pane)>;

  explicit SplitChooser(int pane) : pane_(pane) {}
  ~SplitChooser();
  SplitChooser(const SplitChooser&) = delete;
  SplitChooser& operator=(const SplitChooser&) = delete;

  bool Create(HWND parent, HINSTANCE instance);
  HWND handle() const { return hwnd_; }
  int pane() const { return pane_; }

  // Puts the chooser over `rect` (client coordinates of the parent) and
  // shows it.
  void Place(const RECT& rect);
  void Hide();
  bool IsShown() const;

  // Refreshes the lists. The user's isolation choice is kept while it still
  // exists; otherwise `defaultIsolationId` is selected.
  void SetData(std::vector<Isolation> isolations, std::vector<OpenTab> tabs,
               const std::string& defaultIsolationId);

  // "Change page" mode: a back arrow at the top left returns to the page the
  // pane was showing.
  void SetBackVisible(bool visible);

  void FocusUrl();
  void RefreshColours();

  void SetOnOpenUrl(OpenUrlCallback callback) { onOpenUrl_ = std::move(callback); }
  void SetOnPickTab(PickTabCallback callback) { onPickTab_ = std::move(callback); }
  void SetOnFocus(FocusCallback callback) { onFocus_ = std::move(callback); }
  void SetOnBack(BackCallback callback) { onBack_ = std::move(callback); }

 private:
  enum class Kind { kChip, kTab, kGo, kBack };
  struct Item {
    RECT rect;  // in content coordinates (before scrolling); kGo: client
    Kind kind;
    int index;
  };

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wParam,
                                   LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

  void BuildItems();
  void Paint(HDC hdc, const RECT& client);
  int HitItem(int x, int y) const;  // index into items_, -1 = none
  void Submit();
  void ScrollBy(int delta);
  int ViewportTop() const { return urlBottom_ + 14; }
  int MaxScroll() const;
  void Notify();

  int pane_;
  HWND hwnd_ = nullptr;
  HWND edit_ = nullptr;
  HINSTANCE instance_ = nullptr;
  WNDPROC originalEditProc_ = nullptr;
  HBRUSH editBrush_ = nullptr;
  HFONT fontTitle_ = nullptr;
  HFONT fontBody_ = nullptr;
  HFONT fontBold_ = nullptr;
  HFONT fontSmall_ = nullptr;

  std::vector<Isolation> isolations_;
  std::vector<OpenTab> tabs_;
  std::string selectedIsolation_;
  bool chosen_ = false;  // the user clicked an isolation themselves

  std::vector<Item> items_;
  RECT urlPill_{};
  RECT goButton_{};
  int urlBottom_ = 0;
  int contentHeight_ = 0;
  int scroll_ = 0;
  int hot_ = -1;
  bool tracking_ = false;
  bool dirty_ = true;
  bool backVisible_ = false;
  RECT backButton_{};

  OpenUrlCallback onOpenUrl_;
  PickTabCallback onPickTab_;
  FocusCallback onFocus_;
  BackCallback onBack_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_CHOOSER_H_