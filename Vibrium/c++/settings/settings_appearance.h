// "Appearance" page: a pill navigation bar (Colours / New Tab), a large preview
// of the new-tab page, an always-visible colour picker that updates while you
// drag, and animated colour fades.
#ifndef VIBRIUM_SETTINGS_APPEARANCE_H_
#define VIBRIUM_SETTINGS_APPEARANCE_H_

#include <cstdint>
#include <filesystem>
#include <vector>

#include "newtab_preview.h"
#include "settings/settings_section.h"

namespace vibrium {

class AppearanceSection final : public SettingsSection {
 public:
  const wchar_t* Name() const override { return L"Appearance"; }
  void OnShow(bool page_opened) override;
  void OnHide() override;
  void Layout(const RECT& area) override;
  void Paint(HDC hdc) override;
  void OnFrame() override;
  bool MouseDown(int x, int y) override;
  void MouseMove(int x, int y) override;
  void MouseUp(int x, int y) override;
  void CaptureLost() override;

 protected:
  void OnClick(int id) override;

 private:
  static constexpr int kHitNav = 520;      // + 0 Colours, 1 New Tab
  static constexpr int kHitOption = 530;   // + 0 with icons, 1 without icons
  static constexpr int kHitSv = 540;       // picker: saturation / value square
  static constexpr int kHitHue = 541;      // picker: hue strip

  enum class Drag { kNone, kSv, kHue };

  void Arrange();
  void SetShortcutIcons(bool on);
  void SelectTab(int tab);
  // Fades the accent to `target` (reset = back to the profile default).
  void FadeAccentTo(COLORREF target, bool reset);
  // Sets the accent now without saving it; Push* tells the rest of the window.
  void ApplyLive(COLORREF color);
  void PushThrottled();
  void PushNow();
  void SyncPickerFromAccent();
  void UpdateFromMouse(int x, int y);
  void StopFrameTimerIfIdle();
  void BuildSvPixels();
  COLORREF PickerColour() const;
  static std::filesystem::path ProfileRoot();

  NewTabLook look_;
  int tab_ = 1;  // opens on New Tab

  RECT title_{}, subtitle_{};
  RECT navBox_{}, navButton_[2]{};
  RECT option_[2]{};
  RECT preview_{};
  RECT palette_[6]{};
  RECT picker_{}, sv_{}, hue_{}, chip_{}, hexRect_{}, resetRect_{};
  RECT tintRow_{}, tintToggle_{};

  // Sliding pill behind the navigation buttons.
  double pillX_ = 0, pillW_ = 0;
  double pillFromX_ = 0, pillFromW_ = 0, pillToX_ = 0, pillToW_ = 0;
  ULONGLONG pillStart_ = 0;
  bool pillMoving_ = false;
  bool pillPlaced_ = false;

  // Accent fade.
  COLORREF fadeFrom_ = 0, fadeTo_ = 0;
  ULONGLONG fadeStart_ = 0;
  bool fading_ = false;
  bool fadeIsReset_ = false;

  // Picker.
  double h_ = 0, s_ = 1, v_ = 1;
  Drag drag_ = Drag::kNone;
  ULONGLONG lastPush_ = 0;
  bool pendingPush_ = false;
  std::vector<uint32_t> svPixels_;
  double svHue_ = -1;
  int svW_ = 0, svH_ = 0;
  std::vector<uint32_t> huePixels_;
  int hueW_ = 0, hueH_ = 0;
};

}  // namespace vibrium

#endif  // VIBRIUM_SETTINGS_APPEARANCE_H_