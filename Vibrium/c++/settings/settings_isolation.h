// "Isolation" page (see settings_isolation.cc): the user's isolated containers.
//
// A container is a box with its own cookies and site data that holds any number
// of websites. Each container is a card: Rename, Clear cookies, Delete (pick
// what), Remove (everything). Each website in it can be opened, have its cookies
// cleared, be moved to another (or a new) container with a choice of what moves,
// be deleted from (pick what) or be removed completely.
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
  enum class Type {
    kNewContainer,
    kRename,
    kClearAll,
    kDeleteAll,
    kRemoveAll,
    kAddSite,
    kOpenSite,
    kClearSite,
    kMoveSite,
    kDeleteSite,
    kRemoveSite,
  };
  struct Action {
    Type type = Type::kNewContainer;
    std::string id;     // container
    std::wstring host;  // website (empty for container-wide actions)
  };
  struct Button {
    RECT rect{};
    std::wstring label;
    int hit = 0;  // 0 = not clickable right now (scrolled out of view)
    bool danger = false;
    bool primary = false;
  };
  struct SiteRow {
    RECT row{};
    RECT text{};
    std::wstring host;
    int openHit = 0;
    std::vector<Button> buttons;
  };
  struct Card {
    RECT rect{};
    RECT name{};
    RECT sub{};
    RECT dot{};
    COLORREF color = 0;
    std::wstring nameText;
    std::wstring subText;
    std::vector<Button> buttons;
    std::vector<SiteRow> sites;
    Button add;
  };

  static constexpr int kTop = 100;      // where the scrolling area starts
  static constexpr int kHitBase = 1000;

  void Rebuild();
  void Compute();
  std::wstring Signature() const;
  int AddHit(const RECT& rect, Type type, const std::string& id,
             const std::wstring& host);
  void ScrollBy(int delta);
  bool Thumb(RECT* out) const;

  // The things the buttons do.
  void NewContainer();
  void Rename(const std::string& id);
  void AddSite(const std::string& id);
  void ClearCookies(const std::string& id, const std::wstring& host);
  void DeleteData(const std::string& id, const std::wstring& host);
  void RemoveContainer(const std::string& id);
  void RemoveSite(const std::string& id, const std::wstring& host);
  void MoveSite(const std::string& id, const std::wstring& host);
  void OpenSite(const std::string& id, const std::wstring& host);
  void Changed();

  std::vector<Action> actions_;
  std::vector<Card> cards_;
  Button newButton_;
  RECT emptyRect_{};
  bool empty_ = false;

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
