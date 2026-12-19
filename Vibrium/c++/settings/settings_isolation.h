// "Isolation" page (see settings_isolation.cc): the user's isolated containers.
//
// Three views, all drawn as grids of square tiles with icon-only buttons
// (hover an icon for its name):
//   containers  one square card per container; click one to open it
//   container   "Isolation:<name>": one square tile per website, container
//               actions (rename, clear cookies, delete, remove) as icons
//   cookies     the cookies one website holds in the container, each with a
//               delete icon
#ifndef VIBRIUM_SETTINGS_ISOLATION_H_
#define VIBRIUM_SETTINGS_ISOLATION_H_

#include <string>
#include <vector>

#include "isolated_containers.h"
#include "settings/settings_section.h"

namespace vibrium {

class IsolationSection final : public SettingsSection {
 public:
  const wchar_t* Name() const override { return L"Isolation"; }

  void OnShow(bool page_opened) override;
  void OnTick() override;
  void Layout(const RECT& area) override;
  void Paint(HDC hdc) override;

  void MouseMove(int x, int y) override;
  bool MouseDown(int x, int y) override;
  void MouseUp(int x, int y) override;
  void CaptureLost() override { dragging_ = false; }
  void MouseWheel(int notches) override;
  bool KeyDown(WPARAM virtualKey) override;

 protected:
  void OnClick(int hitId) override;

 private:
  enum class View { kContainers, kContainer, kCookies };
  enum class Type {
    kOpenContainer,
    kEditContainer,
    kChangePicture,
    kBack,
    kNewContainer,
    kRename,
    kClearAll,
    kDeleteAll,
    kRemoveAll,
    kAddSite,
    kOpenSite,
    kViewCookies,
    kClearSite,
    kMoveSite,
    kDeleteSite,
    kRemoveSite,
    kDeleteCookie,
  };
  // Icons come from <exe>\icons; the three without a file there (plus, trash,
  // cross) fall back to GDI drawings if the file is missing.
  enum class Icon {
    kBack, kRename, kCookies, kClear, kMove, kTrash, kRemove, kPlus, kProfile,
  };
  struct Action {
    Type type = Type::kNewContainer;
    std::string id;     // container
    std::wstring host;  // website (empty for container-wide actions)
    int index = -1;     // cookie index for kDeleteCookie
    std::wstring tip;   // tooltip of icon buttons
  };
  struct IconButton {
    RECT rect{};
    Icon icon = Icon::kBack;
    int hit = 0;  // 0 = not clickable right now (scrolled out of view)
    bool danger = false;
  };
  enum class ItemKind {
    kContainerTile, kNewContainerTile, kSiteTile, kAddSiteTile, kCookieRow,
    kMessage,
  };
  struct Item {
    ItemKind kind = ItemKind::kMessage;
    RECT rect{};
    int hit = 0;  // the whole tile / row
    COLORREF color = 0;
    std::string id;  // container tiles
    std::wstring title;
    std::wstring sub;
    std::vector<IconButton> icons;
  };
  struct CookieRow {
    std::wstring name;
    std::wstring domain;
    std::wstring path;
    bool secure = false;
    bool httpOnly = false;
    bool session = true;
  };

  static constexpr int kTop = 100;      // where the scrolling area starts
  static constexpr int kHitBase = 1000;

  void Rebuild();
  void Compute();
  std::wstring Signature() const;
  int AddHit(const RECT& rect, Type type, const std::string& id,
             const std::wstring& host, const std::wstring& tip = L"",
             int index = -1);
  IconButton MakeIcon(const RECT& rect, Icon icon, Type type,
                      const std::string& id, const std::wstring& host,
                      const std::wstring& tip, bool danger = false,
                      int index = -1);
  void ScrollBy(int delta);
  bool Thumb(RECT* out) const;

  // Navigation.
  void ShowContainers();
  void ShowContainer(const std::string& id);
  void ShowCookies(const std::string& id, const std::wstring& host);
  void GoBack();
  void LoadCookies();
  void DeleteCookie(int index);

  // The things the buttons do.
  void NewContainer();
  void Rename(const std::string& id);
  void EditContainer(const std::string& id);
  void ChoosePicture(const std::string& id);
  void RemovePicture(const std::string& id);
  void AddSite(const std::string& id);
  void ClearCookies(const std::string& id, const std::wstring& host);
  void DeleteData(const std::string& id, const std::wstring& host);
  void RemoveContainer(const std::string& id);
  void RemoveSite(const std::string& id, const std::wstring& host);
  void MoveSite(const std::string& id, const std::wstring& host);
  void OpenSite(const std::string& id, const std::wstring& host);
  void Changed();

  std::vector<Action> actions_;
  std::vector<Item> items_;
  IconButton backButton_;

  View view_ = View::kContainers;
  std::string openId_;        // container shown in kContainer / kCookies
  std::wstring openHost_;     // website shown in kCookies
  std::wstring titleText_;
  std::wstring subtitleText_;
  std::vector<CookieRow> cookies_;
  bool cookiesLoading_ = false;
  bool cookiesFailed_ = false;
  int cookieGeneration_ = 0;  // drops answers of a view that was left

  RECT clip_{};          // the scrolling area, client coordinates
  int scrollY_ = 0;
  int contentHeight_ = 0;
  bool dragging_ = false;
  int dragStartY_ = 0;
  int dragStartScroll_ = 0;
  std::wstring signature_;
};

}  // namespace vibrium

#endif  // VIBRIUM_SETTINGS_ISOLATION_H_