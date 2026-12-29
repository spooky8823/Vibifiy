// Loads the PNGs shipped in <exe folder>\icons and draws them recoloured.
// The icons are black shapes (some with a white cut-out), so the shape comes
// from the alpha channel and darkness and is filled with the tint colour.
#ifndef VIBRIUM_ICON_UTIL_H_
#define VIBRIUM_ICON_UTIL_H_

#include <windows.h>

#include <vector>

namespace vibrium {

// Starts GDI+ once for the process (safe to call repeatedly).
void EnsureGdiplus();

// Draws icons\<name> tinted with `tint`, centred on (cx, cy) and scaled to
// `size` x `size`. Returns false if the file could not be loaded, so the
// caller can draw a fallback.
bool DrawTintedIcon(HDC hdc, const wchar_t* name, COLORREF tint, int cx,
                    int cy, int size);

// Copies a bitmap's 32-bit pixels, alpha included, as top-down rows.
bool ReadBitmapPixels(HBITMAP bitmap, std::vector<BYTE>* pixels, int* width,
                      int* height);

// Draws a favicon (the 32-bit bitmap CEF hands over) scaled to `size` x
// `size` with its top-left corner at (x, y). Keeps transparency. Does nothing
// for a null bitmap.
void DrawFavicon(HDC hdc, HBITMAP bitmap, int x, int y, int size);

// Soft white disc used as the hover highlight behind round icon buttons.
// `alpha` is 0-255.
void DrawHoverCircle(HDC hdc, int cx, int cy, int diameter, int alpha);

}  // namespace vibrium

#endif  // VIBRIUM_ICON_UTIL_H_