// What Settings > Appearance shows of the new-tab page: its wallpaper, a mock
// search bar and shortcut row, plus the one new-tab option kept in the shared
// newtab.json ("shortcut icons on/off"). No CEF: the file is read directly.
#ifndef VIBRIUM_NEWTAB_PREVIEW_H_
#define VIBRIUM_NEWTAB_PREVIEW_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace vibrium {

struct NewTabLook {
  enum class Wallpaper { kAccentWave, kGradient, kImage };
  Wallpaper wallpaper = Wallpaper::kAccentWave;
  int gradient = 1;           // 1..6, the built-in gradients of newtab.js
  bool dark = false;          // the page's dark/light switch
  bool shortcutIcons = true;  // false: shortcuts are plain text chips
  std::vector<std::wstring> shortcuts;  // names, first few
};

// Reads <profile>\newtab\newtab.json (missing or unreadable = defaults). A
// custom wallpaper is decoded into the picture cache under "newtab:wallpaper".
NewTabLook ReadNewTabLook(const std::filesystem::path& profileRoot);

// Stores the shortcut-icons choice in newtab.json so new-tab pages opened later
// start with it. False if the file could not be written. (Open pages are told
// separately, see SettingsPage::NotifyShortcutIcons.)
bool WriteShortcutIcons(const std::filesystem::path& profileRoot, bool on);

// Paints the preview into `r` (rounded corners).
void DrawNewTabPreview(HDC hdc, const RECT& r, const NewTabLook& look,
                       COLORREF accent, HFONT labelFont);

}  // namespace vibrium

#endif  // VIBRIUM_NEWTAB_PREVIEW_H_