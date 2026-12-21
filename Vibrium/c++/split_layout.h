// Split-screen layouts: which panes exist and where they go.
//
// Pure geometry, no Win32 or CEF, so it can be unit tested on any platform
// (tests/native/split_layout_tests.cc).
//
// Every preset divides the page area into a 12 x 12 grid. 12 is divisible by
// 2, 3 and 4, so halves, thirds and quarters land on whole grid cells, and two
// neighbouring panes always share exactly the same edge (integer maths, no
// floating point rounding). Pane 0 is always the top-left cell, so the tab the
// user is already looking at can move into it when split screen starts.

#ifndef VIBRIUM_SPLIT_LAYOUT_H_
#define VIBRIUM_SPLIT_LAYOUT_H_

#include <cstddef>

namespace vibrium {
namespace split {

constexpr int kMaxPanes = 4;
constexpr int kGrid = 12;

// A pane's cell on the 12 x 12 grid.
struct Cell {
  int x, y, w, h;
};

struct PixelRect {
  int left, top, right, bottom;
};

struct Preset {
  int id;     // stable number, 0 = split screen off (one pane)
  int panes;  // 1..kMaxPanes
  Cell cells[kMaxPanes];
};

constexpr int kPresetOff = 0;

// Order here is the order the picker shows them in (grouped by pane count).
inline constexpr Preset kPresets[] = {
    // 1 pane: split screen off.
    {0, 1, {{0, 0, 12, 12}}},

    // 2 panes.
    {1, 2, {{0, 0, 6, 12}, {6, 0, 6, 12}}},   // side by side
    {2, 2, {{0, 0, 12, 6}, {0, 6, 12, 6}}},   // stacked

    // 3 panes.
    {3, 3, {{0, 0, 6, 12}, {6, 0, 6, 6}, {6, 6, 6, 6}}},  // big left, 2 right
    {4, 3, {{0, 0, 6, 6}, {0, 6, 6, 6}, {6, 0, 6, 12}}},  // 2 left, big right
    {5, 3, {{0, 0, 12, 6}, {0, 6, 6, 6}, {6, 6, 6, 6}}},  // big top, 2 below
    {6, 3, {{0, 0, 6, 6}, {6, 0, 6, 6}, {0, 6, 12, 6}}},  // 2 above, big bottom
    {7, 3, {{0, 0, 4, 12}, {4, 0, 4, 12}, {8, 0, 4, 12}}},  // three columns
    {8, 3, {{0, 0, 12, 4}, {0, 4, 12, 4}, {0, 8, 12, 4}}},  // three rows

    // 4 panes.
    {9, 4, {{0, 0, 6, 6}, {6, 0, 6, 6}, {0, 6, 6, 6}, {6, 6, 6, 6}}},  // 2 x 2
    {10, 4, {{0, 0, 3, 12}, {3, 0, 3, 12}, {6, 0, 3, 12}, {9, 0, 3, 12}}},
    {11, 4, {{0, 0, 12, 3}, {0, 3, 12, 3}, {0, 6, 12, 3}, {0, 9, 12, 3}}},
    {12, 4, {{0, 0, 6, 12}, {6, 0, 6, 4}, {6, 4, 6, 4}, {6, 8, 6, 4}}},
    {13, 4, {{0, 0, 6, 4}, {0, 4, 6, 4}, {0, 8, 6, 4}, {6, 0, 6, 12}}},
    {14, 4, {{0, 0, 12, 6}, {0, 6, 4, 6}, {4, 6, 4, 6}, {8, 6, 4, 6}}},
    {15, 4, {{0, 0, 4, 6}, {4, 0, 4, 6}, {8, 0, 4, 6}, {0, 6, 12, 6}}},
    {16, 4, {{0, 0, 6, 12}, {6, 0, 6, 6}, {6, 6, 3, 6}, {9, 6, 3, 6}}},
    {17, 4, {{0, 0, 6, 6}, {0, 6, 3, 6}, {3, 6, 3, 6}, {6, 0, 6, 12}}},
};

constexpr int kPresetCount =
    static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

inline const Preset* FindPreset(int id) {
  for (int i = 0; i < kPresetCount; ++i) {
    if (kPresets[i].id == id) return &kPresets[i];
  }
  return nullptr;
}

// The layout used when the number of panes changes without the user picking a
// new one (for example a tab in a pane is closed).
inline int DefaultPresetForCount(int panes) {
  switch (panes) {
    case 2: return 1;
    case 3: return 3;
    case 4: return 9;
    default: return kPresetOff;
  }
}

// Pixel rectangle of pane `pane` of `preset` inside `area`. `gap` pixels
// separate neighbouring panes; panes on the outer edge stay flush with `area`.
inline PixelRect PaneRect(const Preset& preset, int pane, const PixelRect& area,
                          int gap) {
  if (pane < 0 || pane >= preset.panes) return PixelRect{0, 0, 0, 0};
  if (gap < 0) gap = 0;

  const Cell& c = preset.cells[pane];
  const int width = area.right - area.left;
  const int height = area.bottom - area.top;

  PixelRect r{
      area.left + (c.x * width) / kGrid,
      area.top + (c.y * height) / kGrid,
      area.left + ((c.x + c.w) * width) / kGrid,
      area.top + ((c.y + c.h) * height) / kGrid,
  };

  // Split the gap between the two neighbours so the visible gap is exactly
  // `gap` pixels wide.
  if (c.x > 0) r.left += gap / 2;
  if (c.x + c.w < kGrid) r.right -= gap - gap / 2;
  if (c.y > 0) r.top += gap / 2;
  if (c.y + c.h < kGrid) r.bottom -= gap - gap / 2;

  if (r.right < r.left) r.right = r.left;
  if (r.bottom < r.top) r.bottom = r.top;
  return r;
}

}  // namespace split
}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_LAYOUT_H_