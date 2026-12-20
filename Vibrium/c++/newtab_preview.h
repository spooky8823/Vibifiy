// What Settings > Appearance shows of the new-tab page: a faithful miniature of
// it (greeting, search engine, search bar, your real shortcuts with their
// favicons, gauges, buttons), the wallpaper picker, and the new-tab options
// kept in the shared newtab.json. No CEF: the file is read and written directly.
#ifndef VIBRIUM_NEWTAB_PREVIEW_H_
#define VIBRIUM_NEWTAB_PREVIEW_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace vibrium {

struct NewTabLook {
  enum class Wallpaper { kAccentWave, kGradient, kImage };
  struct Shortcut {
    std::wstring name;
    std::wstring host;  // favicon key ("" for folders)
    bool folder = false;
  };
  struct Saved {  // an uploaded wallpaper
    std::string id;
    std::wstring name;
    std::wstring key;  // thumbnail in the picture cache
  };

  Wallpaper wallpaper = Wallpaper::kAccentWave;
  int gradient = 1;           // 1..6 for kGradient
  bool dark = false;          // the page's dark/light switch
  bool shortcutIcons = true;  // false: shortcuts are plain text chips
  std::wstring searchEngine = L"google";
  std::vector<Shortcut> shortcuts;
  std::string defaultId = "accent-wave";  // chosen built-in background
  std::string activeCustomId;             // chosen uploaded background, if any
  std::vector<Saved> saved;
};

// Reads <profile>\newtab\newtab.json (missing or unreadable = defaults). The
// chosen wallpaper and the saved ones are decoded into the picture cache.
NewTabLook ReadNewTabLook(const std::filesystem::path& profileRoot);

// Stores the shortcut-icons choice so new-tab pages opened later start with it.
bool WriteShortcutIcons(const std::filesystem::path& profileRoot, bool on);

// Wallpaper changes, written into newtab.json (open pages are reloaded by the
// caller). On failure `error` says why.
bool UseDefaultBackground(const std::filesystem::path& root, const std::string& id, std::wstring* error);
bool UseSavedBackground(const std::filesystem::path& root, const std::string& id, std::wstring* error);
bool AddSavedBackground(const std::filesystem::path& root, const std::filesystem::path& image, std::wstring* error);
bool RemoveSavedBackground(const std::filesystem::path& root, const std::string& id, std::wstring* error);

// The built-in backgrounds, as (id, name).
const std::vector<std::pair<std::string, std::wstring>>& DefaultBackgrounds();
// Paints a built-in background into `r` (rounded corners).
void DrawDefaultBackground(HDC hdc, const RECT& r, const std::string& id,
                           COLORREF accent, int radius);

// Paints the miniature new-tab page into `r` (rounded corners).
void DrawNewTabPreview(HDC hdc, const RECT& r, const NewTabLook& look,
                       COLORREF accent);

// Clears cached bitmaps for the new-tab preview and built-in backgrounds.
void InvalidateNewTabPreviewCache();

}  // namespace vibrium

#endif  // VIBRIUM_NEWTAB_PREVIEW_H_
