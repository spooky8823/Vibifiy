// Pictures for native pages: tab/site favicons cached on disk (refreshed once
// every 24 hours), container profile pictures, and PNGs from the icons folder.
// Win32 + GDI+ only. Everything here except the background favicon download
// runs on the UI thread.
#ifndef VIBRIUM_PICTURE_CACHE_H_
#define VIBRIUM_PICTURE_CACHE_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace vibrium {

// Draws the image in `file` (decoded once, kept in memory under `key`) into a
// size x size square centred on (cx, cy), cropped to a circle when `circle`.
// False if the file is missing or not an image.
bool DrawPicture(HDC hdc, const std::wstring& key,
                 const std::filesystem::path& file, int cx, int cy, int size,
                 bool circle);
// Decodes in-memory image bytes (any format GDI+ reads) under `key`.
// With maxWidth > 0 a wider image is scaled down (thumbnails) to save memory.
bool StorePictureBytes(const std::wstring& key, const void* data, size_t size,
                       int maxWidth = 0);
// Draws the picture stored under `key` (or loaded from `file`) inside `dest`,
// keeping its proportions (letterboxed). False if there is no such picture.
bool DrawPictureFit(HDC hdc, const std::wstring& key,
                    const std::filesystem::path& file, const RECT& dest);
// Same for icons\<name>, in its own colours.
bool DrawIconPicture(HDC hdc, const wchar_t* name, const RECT& dest);
// "https://www.Example.com/x" -> "example.com" ("" if not an http(s) address).
std::wstring FaviconHost(const std::wstring& url);
// Draws the picture stored under `key` to fill `dest` (cover-fit, centred,
// cropped to the rectangle). False if there is no such picture.
bool DrawPictureRect(HDC hdc, const std::wstring& key, const RECT& dest);
// Drops the decoded copy so the next draw reads the file again.
void ForgetPicture(const std::wstring& key);

// Loads icons\<name> as a top-down 32-bit premultiplied DIB (what the tab
// strip expects), scaled to size x size. The caller owns the HBITMAP.
HBITMAP LoadIconBitmap(const wchar_t* name, int size);

// Centre-crops the image `source` to a square, scales it to `size` and saves
// it as PNG at `target`. False if `source` is not a readable image.
bool SaveSquareAvatar(const std::filesystem::path& source,
                      const std::filesystem::path& target, int size);

// Website icons, kept in <profile>\cache\favicons\<host>.png.
//  * Store(): the browser hands over every tab icon it downloads; one that is
//    missing or older than 24 hours replaces the file.
//  * Request(): hosts without an icon, or with one older than 24 hours, are
//    fetched in the background from https://<host>/favicon.ico.
//  * Draw(): what the Isolation page paints; false until an icon exists.
class FaviconCache {
 public:
  static FaviconCache& Get();

  void Init(const std::filesystem::path& profileRoot);
  void Store(const std::wstring& pageUrl, HBITMAP bitmap);
  void Request(const std::vector<std::wstring>& hosts);
  bool Draw(HDC hdc, const std::wstring& host, int cx, int cy, int size);
  // Just the icon (no backdrop disc), centred, size x size.
  bool DrawPlain(HDC hdc, const std::wstring& host, int cx, int cy, int size);
  // True once after icons arrived in the background (pages repaint then).
  bool TakeUpdated();

 private:
  FaviconCache() = default;
  struct State;
  State& state();
};

}  // namespace vibrium

#endif  // VIBRIUM_PICTURE_CACHE_H_
