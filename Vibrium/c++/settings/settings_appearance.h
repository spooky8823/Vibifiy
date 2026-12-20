// "Appearance" page. Colours: dark / light / system mode, a colour picker that
// follows the mouse while you drag, and 20 pinned colours shown as miniature
// browsers. New Tab: a faithful miniature of the new-tab page with or without
// shortcut icons, and the wallpaper picker (built-in and uploaded pictures).
#ifndef VIBRIUM_SETTINGS_APPEARANCE_H_
#define VIBRIUM_SETTINGS_APPEARANCE_H_

#include <cstdint>
#include <filesystem>
#include <string>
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
  void MouseWheel(int notches) override;
  void CaptureLost() override;
  bool KeyDown(WPARAM virtualKey) override;

 protected:
  void OnClick(int id) override;

 private:
  static constexpr int kHitNav = 520;        // + 0 Colours, 1 New Tab
  static constexpr int kHitMode = 525;       // + 0 Dark, 1 Light, 2 System
  static constexpr int kHitOption = 530;     // + 0 with icons, 1 without
  static constexpr int kHitSv = 540;         // picker: saturation / value
  static constexpr int kHitHue = 541;        // picker: hue
  static constexpr int kHitTint = 542;       // picker: tint strength (1..100%)
  static constexpr int kHitBgTab = 550;      // + 0 built-in, 1 uploaded
  static constexpr int kHitBgDefault = 560;  // + index of DefaultBackgrounds()
  static constexpr int kHitUpload = 575;
  static constexpr int kHitCard = 600;       // + pinned colour index
  static constexpr int kHitBgSaved = 700;    // + index in look_.saved
  static constexpr int kHitBgDelete = 800;   // + index in look_.saved

  enum class Drag { kNone, kSv, kHue, kTint, kScroll };

  void Arrange();
  int AddHit(const RECT& rect, int id);
  void SetShortcutIcons(bool on);
  void SelectTab(int tab);
  void SetMode(int mode);
  void FadeAccentTo(COLORREF target, bool reset);
  void ApplyLive(COLORREF color);
  void PushThrottled();
  void PushNow();
  void SyncPickerFromAccent();
  void UpdateFromMouse(int x, int y);
  void StopFrameTimerIfIdle();
  void BuildSvPixels();
  COLORREF PickerColour() const;
  void ScrollBy(int delta);
  bool Thumb(RECT* out) const;
  void ReloadLook();
  void ChooseDefaultBackground(int index);
  void ChooseSavedBackground(int index);
  void UploadBackground();
  void DeleteSavedBackground(int index);
  void PaintMiniBrowser(HDC hdc, const RECT& r, COLORREF accent, bool selected, bool hover);
  static std::filesystem::path ProfileRoot();

  NewTabLook look_;
  int tab_ = 0;     // opens on Colours
  int bgTab_ = 0;   // built-in / uploaded wallpapers

  RECT title_{}, subtitle_{};
  RECT navBox_{}, navButton_[2]{};
  RECT clip_{};  // the scrolling area under the navigation
  int scrollY_ = 0;
  int contentHeight_ = 0;
  double scrollPos_ = 0.0;
  int scrollTargetY_ = 0;
  bool scrollAnimating_ = false;
  ULONGLONG scrollLastTick_ = 0;

  // Colours tab.
  RECT modeLabel_{}, modeButton_[3]{};
  RECT picker_{}, sv_{}, hue_{}, tint_{}, tintLabel_{}, tintPct_{}, chip_{}, hexRect_{}, resetRect_{};
  RECT pinnedLabel_{};
  std::vector<RECT> card_;
  // New Tab tab.
  RECT option_[2]{};
  RECT preview_{};
  RECT bgLabel_{}, bgTabRect_[2]{};
  std::vector<RECT> bgThumb_;
  std::vector<RECT> bgDelete_;
  RECT uploadRect_{}, emptyNote_{};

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

  // Cached text widths so scrolling does not measure fonts on every notch.
  int navW_[2]{};
  int optW_[2]{};
  int bgW_[2]{};
  bool metricsMeasured_ = false;

  // Picker and scrollbar dragging.
  double h_ = 0, s_ = 1, v_ = 1;
  Drag drag_ = Drag::kNone;
  int dragStartY_ = 0, dragStartScroll_ = 0;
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
