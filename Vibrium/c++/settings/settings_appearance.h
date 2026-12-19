// "Appearance" page: accent colour palette, reset, the custom colour wheel and the
// "tint the interface" switch.
#ifndef VIBRIUM_SETTINGS_APPEARANCE_H_
#define VIBRIUM_SETTINGS_APPEARANCE_H_

#include <filesystem>

#include "newtab_preview.h"
#include "settings/settings_section.h"

namespace vibrium {

class AppearanceSection final : public SettingsSection {
 public:
  const wchar_t* Name() const override { return L"Appearance"; }
  void OnShow(bool page_opened) override;
  void Layout(const RECT& area) override;
  void Paint(HDC hdc) override;

 protected:
  void OnClick(int id) override;

 private:
  static constexpr int kHitNav = 520;      // + 0 Colours, 1 Shortcuts
  static constexpr int kHitIconsOn = 530;  // with icons
  static constexpr int kHitIconsOff = 531;

  void Arrange();
  void SetShortcutIcons(bool on);
  static std::filesystem::path ProfileRoot();

  NewTabLook look_;
  int tab_ = 0;
  RECT title_{};
  RECT subtitle_{};
  RECT preview_{};
  RECT nav_[2]{};
  RECT palette_[6]{};
  RECT resetAccentRect_{};
  RECT customAccentRect_{};
  RECT tintRow_{};
  RECT tintToggle_{};
  RECT choice_[2]{};
};

}  // namespace vibrium

#endif  // VIBRIUM_SETTINGS_APPEARANCE_H_