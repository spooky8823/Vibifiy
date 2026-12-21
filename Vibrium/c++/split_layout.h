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

namespace detail {

// Pixel rectangle of `c` on a grid of `denom` x `denom` cells inside `area`.
inline PixelRect CellRect(const Cell& c, int denom, const PixelRect& area,
                          int gap) {
  if (gap < 0) gap = 0;
  const int width = area.right - area.left;
  const int height = area.bottom - area.top;

  PixelRect r{
      area.left + (c.x * width) / denom,
      area.top + (c.y * height) / denom,
      area.left + ((c.x + c.w) * width) / denom,
      area.top + ((c.y + c.h) * height) / denom,
  };

  // Split the gap between the two neighbours so the visible gap is exactly
  // `gap` pixels wide.
  if (c.x > 0) r.left += gap / 2;
  if (c.x + c.w < denom) r.right -= gap - gap / 2;
  if (c.y > 0) r.top += gap / 2;
  if (c.y + c.h < denom) r.bottom -= gap - gap / 2;

  if (r.right < r.left) r.right = r.left;
  if (r.bottom < r.top) r.bottom = r.top;
  return r;
}

}  // namespace detail

// Pixel rectangle of pane `pane` of `preset` inside `area`. `gap` pixels
// separate neighbouring panes; panes on the outer edge stay flush with `area`.
inline PixelRect PaneRect(const Preset& preset, int pane, const PixelRect& area,
                          int gap) {
  if (pane < 0 || pane >= preset.panes) return PixelRect{0, 0, 0, 0};
  return detail::CellRect(preset.cells[pane], kGrid, area, gap);
}

// ---------------------------------------------------------------------------
// Live layouts (resizable)
//
// A split tab starts from a preset but the user can drag the dividers, so the
// tab keeps its own copy of the cells on a finer grid (kScale x kScale).
// ---------------------------------------------------------------------------

constexpr int kScale = 1200;        // 100 fine units per preset grid cell
constexpr int kMinPaneScale = 150;  // a pane is never thinner than 12.5%

struct Layout {
  int panes = 1;
  Cell cells[kMaxPanes] = {{0, 0, kScale, kScale}, {0, 0, 0, 0}, {0, 0, 0, 0},
                           {0, 0, 0, 0}};
};

inline Layout LayoutFromPreset(const Preset& preset) {
  Layout layout;
  layout.panes = preset.panes;
  const int k = kScale / kGrid;
  for (int i = 0; i < kMaxPanes; ++i) {
    if (i < preset.panes) {
      const Cell& c = preset.cells[i];
      layout.cells[i] = {c.x * k, c.y * k, c.w * k, c.h * k};
    } else {
      layout.cells[i] = {0, 0, 0, 0};
    }
  }
  return layout;
}

inline PixelRect PaneRect(const Layout& layout, int pane, const PixelRect& area,
                          int gap) {
  if (pane < 0 || pane >= layout.panes) return PixelRect{0, 0, 0, 0};
  return detail::CellRect(layout.cells[pane], kScale, area, gap);
}

// A draggable line between panes. A divider can touch several panes on each
// side (the middle line of a 2 x 2 grid touches all four).
struct Divider {
  bool vertical = true;  // true: a vertical line, dragged left and right
  int pos = 0;           // where the line is, in kScale units
  int from = 0;          // the stretch of the line, in kScale units
  int to = 0;
};

namespace detail {

inline int Overlap(int a0, int a1, int b0, int b1) {
  const int lo = a0 > b0 ? a0 : b0;
  const int hi = a1 < b1 ? a1 : b1;
  return hi - lo;
}

}  // namespace detail

// Finds every divider of `layout` (neighbouring pieces of the same line are
// merged). Returns how many were written to `out`.
inline int FindDividers(const Layout& layout, Divider* out, int maxOut) {
  int count = 0;
  for (int i = 0; i < layout.panes; ++i) {
    for (int j = 0; j < layout.panes; ++j) {
      if (i == j) continue;
      const Cell& a = layout.cells[i];
      const Cell& b = layout.cells[j];

      for (int axis = 0; axis < 2; ++axis) {
        const bool vertical = axis == 0;
        const bool touching = vertical ? (a.x + a.w == b.x) : (a.y + a.h == b.y);
        if (!touching) continue;
        const int lo = vertical ? (a.y > b.y ? a.y : b.y)
                                : (a.x > b.x ? a.x : b.x);
        const int hi = vertical
            ? ((a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h))
            : ((a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w));
        if (hi <= lo) continue;
        const int pos = vertical ? b.x : b.y;

        // Merge into a divider on the same line whose stretch touches ours.
        bool merged = false;
        for (int d = 0; d < count; ++d) {
          if (out[d].vertical == vertical && out[d].pos == pos &&
              lo <= out[d].to && hi >= out[d].from) {
            if (lo < out[d].from) out[d].from = lo;
            if (hi > out[d].to) out[d].to = hi;
            merged = true;
            break;
          }
        }
        if (!merged && count < maxOut) {
          out[count++] = Divider{vertical, pos, lo, hi};
        }
      }
    }
  }

  // Pieces added late can bridge two dividers found earlier: merge again.
  bool changed = true;
  while (changed) {
    changed = false;
    for (int d = 0; d < count && !changed; ++d) {
      for (int e = d + 1; e < count && !changed; ++e) {
        if (out[d].vertical == out[e].vertical && out[d].pos == out[e].pos &&
            out[e].from <= out[d].to && out[e].to >= out[d].from) {
          if (out[e].from < out[d].from) out[d].from = out[e].from;
          if (out[e].to > out[d].to) out[d].to = out[e].to;
          out[e] = out[count - 1];
          --count;
          changed = true;
        }
      }
    }
  }
  return count;
}

// Moves `divider` to `newPos` (clamped so no pane gets thinner than
// kMinPaneScale) and returns where it ended up. Every pane touching the line
// on one side grows while the panes on the other side shrink, so the layout
// still fills the area exactly.
inline int MoveDivider(Layout& layout, const Divider& divider, int newPos) {
  int lo = 0;
  int hi = kScale;
  for (int i = 0; i < layout.panes; ++i) {
    const Cell& c = layout.cells[i];
    const int start = divider.vertical ? c.y : c.x;
    const int size = divider.vertical ? c.h : c.w;
    if (detail::Overlap(start, start + size, divider.from, divider.to) <= 0) {
      continue;
    }
    const int edgeStart = divider.vertical ? c.x : c.y;
    const int edgeSize = divider.vertical ? c.w : c.h;
    if (edgeStart + edgeSize == divider.pos) {
      if (edgeStart + kMinPaneScale > lo) lo = edgeStart + kMinPaneScale;
    }
    if (edgeStart == divider.pos) {
      if (edgeStart + edgeSize - kMinPaneScale < hi) {
        hi = edgeStart + edgeSize - kMinPaneScale;
      }
    }
  }
  if (lo > hi) return divider.pos;
  if (newPos < lo) newPos = lo;
  if (newPos > hi) newPos = hi;

  for (int i = 0; i < layout.panes; ++i) {
    Cell& c = layout.cells[i];
    const int start = divider.vertical ? c.y : c.x;
    const int size = divider.vertical ? c.h : c.w;
    if (detail::Overlap(start, start + size, divider.from, divider.to) <= 0) {
      continue;
    }
    int& edgeStart = divider.vertical ? c.x : c.y;
    int& edgeSize = divider.vertical ? c.w : c.h;
    if (edgeStart + edgeSize == divider.pos) {
      edgeSize = newPos - edgeStart;           // pane before the line
    } else if (edgeStart == divider.pos) {
      edgeSize = edgeStart + edgeSize - newPos;  // pane after the line
      edgeStart = newPos;
    }
  }
  return newPos;
}

// The divider under the pixel (x, y), if any. The grab area is the gap
// between the panes (plus a pixel either side). Returns its index in
// `dividers`, or -1.
inline int HitDivider(const Layout& layout, const Divider* dividers, int count,
                      const PixelRect& area, int gap, int x, int y) {
  const int width = area.right - area.left;
  const int height = area.bottom - area.top;
  const int slop = (gap < 0 ? 0 : gap) / 2 + 1;
  for (int d = 0; d < count; ++d) {
    const Divider& line = dividers[d];
    if (line.vertical) {
      const int px = area.left + (line.pos * width) / kScale;
      const int top = area.top + (line.from * height) / kScale;
      const int bottom = area.top + (line.to * height) / kScale;
      if (x >= px - slop && x <= px + slop && y >= top && y <= bottom) return d;
    } else {
      const int py = area.top + (line.pos * height) / kScale;
      const int left = area.left + (line.from * width) / kScale;
      const int right = area.left + (line.to * width) / kScale;
      if (y >= py - slop && y <= py + slop && x >= left && x <= right) return d;
    }
  }
  (void)layout;
  return -1;
}

}  // namespace split
}  // namespace vibrium

#endif  // VIBRIUM_SPLIT_LAYOUT_H_