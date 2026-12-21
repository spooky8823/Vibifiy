// Copyright 2026 The Vibrium Authors
// SPDX-License-Identifier: MPL-2.0
//
// Tests for the split-screen layout presets (c++/split_layout.h): every preset
// must tile the page area exactly (no gaps, no overlaps), pane 0 must be the
// top-left cell, and the pixel maths must keep a uniform gap between panes.

#include <iostream>
#include <set>

#include "split_layout.h"

namespace {

using vibrium::split::Cell;
using vibrium::split::kGrid;
using vibrium::split::kMaxPanes;
using vibrium::split::kPresetCount;
using vibrium::split::kPresets;
using vibrium::split::PaneRect;
using vibrium::split::PixelRect;
using vibrium::split::Preset;

int failures = 0;

void Expect(bool condition, const char* description) {
  if (condition) {
    std::cout << "[PASS] " << description << '\n';
  } else {
    std::cerr << "[FAIL] " << description << '\n';
    ++failures;
  }
}

void TestPresetTable() {
  std::set<int> ids;
  bool idsUnique = true;
  bool countsValid = true;
  bool tiled = true;
  bool pane0TopLeft = true;
  bool cellsInside = true;

  for (int i = 0; i < kPresetCount; ++i) {
    const Preset& p = kPresets[i];
    idsUnique = idsUnique && ids.insert(p.id).second;
    countsValid = countsValid && p.panes >= 1 && p.panes <= kMaxPanes;
    pane0TopLeft = pane0TopLeft && p.cells[0].x == 0 && p.cells[0].y == 0;

    int covered[kGrid][kGrid] = {};
    for (int n = 0; n < p.panes; ++n) {
      const Cell& c = p.cells[n];
      if (c.x < 0 || c.y < 0 || c.w <= 0 || c.h <= 0 ||
          c.x + c.w > kGrid || c.y + c.h > kGrid) {
        cellsInside = false;
        continue;
      }
      for (int y = c.y; y < c.y + c.h; ++y)
        for (int x = c.x; x < c.x + c.w; ++x) ++covered[y][x];

    }
    for (int y = 0; y < kGrid; ++y)
      for (int x = 0; x < kGrid; ++x)
        if (covered[y][x] != 1) tiled = false;
  }

  Expect(idsUnique, "preset ids are unique");
  Expect(countsValid, "every preset has 1..4 panes");
  Expect(cellsInside, "every cell lies inside the 12x12 grid");
  Expect(tiled, "every preset tiles the area exactly once");
  Expect(pane0TopLeft, "pane 0 is always the top-left cell");
  Expect(vibrium::split::FindPreset(0) != nullptr &&
             vibrium::split::FindPreset(0)->panes == 1,
         "preset 0 is the single-pane (off) layout");
  Expect(vibrium::split::FindPreset(9999) == nullptr,
         "unknown preset id returns null");
}

void TestCoverage() {
  // The layouts the feature was designed around.
  int byCount[kMaxPanes + 1] = {};
  for (int i = 0; i < kPresetCount; ++i) ++byCount[kPresets[i].panes];
  Expect(byCount[2] >= 2, "has at least side-by-side and stacked for 2 panes");
  Expect(byCount[3] >= 4, "has several 3-pane layouts");
  Expect(byCount[4] >= 5, "has several 4-pane layouts");

  const Preset* leftFull = vibrium::split::FindPreset(3);
  Expect(leftFull && leftFull->cells[0].h == 12 && leftFull->cells[0].w == 6 &&
             leftFull->cells[1].h == 6 && leftFull->cells[2].h == 6,
         "preset 3: left full height, right split in half horizontally");
  const Preset* grid = vibrium::split::FindPreset(9);
  Expect(grid && grid->panes == 4 && grid->cells[3].x == 6 &&
             grid->cells[3].y == 6,
         "preset 9: four equal quarters");

  for (int n = 2; n <= 4; ++n) {
    const Preset* d =
        vibrium::split::FindPreset(vibrium::split::DefaultPresetForCount(n));
    Expect(d && d->panes == n, "default preset has the requested pane count");
  }
  Expect(vibrium::split::DefaultPresetForCount(1) == vibrium::split::kPresetOff,
         "one pane means split screen is off");
}

void TestPixelRects() {
  const PixelRect area{2, 100, 1002, 700};  // 1000 x 600

  // Single pane fills the area exactly.
  const Preset* off = vibrium::split::FindPreset(0);
  PixelRect whole = PaneRect(*off, 0, area, 8);
  Expect(whole.left == 2 && whole.top == 100 && whole.right == 1002 &&
             whole.bottom == 700,
         "single pane fills the page area, gap ignored on outer edges");

  // Side by side: visible gap is exactly `gap` wide, outer edges flush.
  const Preset* cols = vibrium::split::FindPreset(1);
  PixelRect a = PaneRect(*cols, 0, area, 8);
  PixelRect b = PaneRect(*cols, 1, area, 8);
  Expect(a.left == area.left && b.right == area.right,
         "outer edges stay flush with the area");
  Expect(b.left - a.right == 8, "gap between two columns is exactly 8px");
  Expect(a.top == area.top && a.bottom == area.bottom,
         "full-height panes keep full height");

  // Odd gap still exact.
  PixelRect a7 = PaneRect(*cols, 0, area, 7);
  PixelRect b7 = PaneRect(*cols, 1, area, 7);
  Expect(b7.left - a7.right == 7, "odd gap (7px) is exact too");

  // Thirds on a width that is not divisible by 3: no overlap, no hole beyond
  // the gaps.
  const PixelRect odd{0, 0, 1001, 500};
  const Preset* thirds = vibrium::split::FindPreset(7);
  PixelRect t0 = PaneRect(*thirds, 0, odd, 6);
  PixelRect t1 = PaneRect(*thirds, 1, odd, 6);
  PixelRect t2 = PaneRect(*thirds, 2, odd, 6);
  Expect(t1.left - t0.right == 6 && t2.left - t1.right == 6,
         "three columns on an odd width keep exact gaps");
  Expect(t0.left == 0 && t2.right == 1001, "three columns span the full width");

  // 2 x 2 grid: panes never overlap each other.
  const Preset* quad = vibrium::split::FindPreset(9);
  bool overlap = false;
  for (int i = 0; i < 4; ++i) {
    for (int j = i + 1; j < 4; ++j) {
      const PixelRect p = PaneRect(*quad, i, area, 8);
      const PixelRect q = PaneRect(*quad, j, area, 8);
      if (p.left < q.right && q.left < p.right && p.top < q.bottom &&
          q.top < p.bottom) {
        overlap = true;
      }
    }
  }
  Expect(!overlap, "2x2 panes do not overlap");

  // Tiny areas never produce negative sizes.
  const PixelRect tiny{0, 0, 5, 5};
  bool nonNegative = true;
  for (int i = 0; i < kPresetCount; ++i) {
    for (int n = 0; n < kPresets[i].panes; ++n) {
      const PixelRect r = PaneRect(kPresets[i], n, tiny, 12);
      if (r.right < r.left || r.bottom < r.top) nonNegative = false;
    }
  }
  Expect(nonNegative, "tiny areas never give a negative pane size");

  // Out of range pane gives an empty rect.
  const PixelRect none = PaneRect(*cols, 5, area, 8);
  Expect(none.right == 0 && none.bottom == 0, "out of range pane is empty");
}


// Total area of all panes of a live layout, in kScale units. It must always
// equal the whole area: dragging never leaves a hole or an overlap.
long long CoveredArea(const vibrium::split::Layout& layout) {
  long long total = 0;
  for (int i = 0; i < layout.panes; ++i) {
    total += static_cast<long long>(layout.cells[i].w) * layout.cells[i].h;
  }
  return total;
}

void TestDividers() {
  using vibrium::split::Divider;
  using vibrium::split::FindDividers;
  using vibrium::split::HitDivider;
  using vibrium::split::Layout;
  using vibrium::split::LayoutFromPreset;
  using vibrium::split::MoveDivider;
  using vibrium::split::kMinPaneScale;
  using vibrium::split::kScale;

  Divider lines[8];

  // Two columns: one vertical divider across the whole height.
  Layout cols = LayoutFromPreset(*vibrium::split::FindPreset(1));
  int n = FindDividers(cols, lines, 8);
  Expect(n == 1 && lines[0].vertical && lines[0].pos == kScale / 2 &&
             lines[0].from == 0 && lines[0].to == kScale,
         "two columns have one full-height vertical divider");

  // 2 x 2 grid: the two halves of each line merge into one divider.
  Layout grid = LayoutFromPreset(*vibrium::split::FindPreset(9));
  n = FindDividers(grid, lines, 8);
  Expect(n == 2, "a 2x2 grid has exactly two dividers");
  bool fullLines = true;
  for (int i = 0; i < n; ++i) {
    fullLines = fullLines && lines[i].from == 0 && lines[i].to == kScale;
  }
  Expect(fullLines, "both 2x2 dividers span the whole area");

  // Dragging the 2x2 vertical line moves all four panes' shared edge.
  Divider vertical{};
  for (int i = 0; i < n; ++i) if (lines[i].vertical) vertical = lines[i];
  const int moved = MoveDivider(grid, vertical, 400);
  Expect(moved == 400 && grid.cells[0].w == 400 && grid.cells[2].w == 400 &&
             grid.cells[1].x == 400 && grid.cells[3].x == 400 &&
             grid.cells[1].w == kScale - 400 && grid.cells[3].w == kScale - 400,
         "dragging the 2x2 vertical line resizes all four panes together");
  Expect(CoveredArea(grid) == static_cast<long long>(kScale) * kScale,
         "the 2x2 layout still fills the whole area after a drag");

  // Left big + three stacked on the right: the vertical line is full height,
  // but the two horizontal lines only exist on the right.
  Layout stack = LayoutFromPreset(*vibrium::split::FindPreset(12));
  n = FindDividers(stack, lines, 8);
  int vertCount = 0, horizCount = 0;
  bool horizontalsOnRight = true;
  for (int i = 0; i < n; ++i) {
    if (lines[i].vertical) {
      ++vertCount;
    } else {
      ++horizCount;
      horizontalsOnRight = horizontalsOnRight && lines[i].from == kScale / 2 &&
                           lines[i].to == kScale;
    }
  }
  Expect(vertCount == 1 && horizCount == 2 && horizontalsOnRight,
         "big-left + 3 stacked: one full divider and two on the right only");

  // Dragging one of those horizontal lines leaves the left pane alone.
  Divider upper{};
  for (int i = 0; i < n; ++i) {
    if (!lines[i].vertical && (upper.pos == 0 || lines[i].pos < upper.pos)) {
      upper = lines[i];
    }
  }
  const Layout before = stack;
  MoveDivider(stack, upper, upper.pos + 100);
  Expect(stack.cells[0].w == before.cells[0].w &&
             stack.cells[0].h == before.cells[0].h,
         "moving a divider on one side leaves the other side's pane alone");
  Expect(stack.cells[1].h == before.cells[1].h + 100 &&
             stack.cells[2].h == before.cells[2].h - 100,
         "the panes either side of that divider trade height");
  Expect(CoveredArea(stack) == static_cast<long long>(kScale) * kScale,
         "the stacked layout still fills the area after a drag");

  // Clamping: a pane can not be dragged thinner than the minimum.
  Layout two = LayoutFromPreset(*vibrium::split::FindPreset(1));
  n = FindDividers(two, lines, 8);
  Expect(MoveDivider(two, lines[0], 0) == kMinPaneScale,
         "dragging to the far left stops at the minimum pane width");
  two = LayoutFromPreset(*vibrium::split::FindPreset(1));
  Expect(MoveDivider(two, lines[0], kScale + 500) == kScale - kMinPaneScale,
         "dragging past the far right stops at the minimum pane width");

  // Many random drags never break the tiling, for every preset.
  bool alwaysTiled = true;
  unsigned seed = 12345;
  for (int p = 0; p < vibrium::split::kPresetCount; ++p) {
    Layout layout = LayoutFromPreset(vibrium::split::kPresets[p]);
    for (int step = 0; step < 200; ++step) {
      Divider found[8];
      const int count = FindDividers(layout, found, 8);
      if (count == 0) break;
      seed = seed * 1103515245u + 12345u;
      const Divider pick = found[(seed >> 16) % count];
      seed = seed * 1103515245u + 12345u;
      MoveDivider(layout, pick, static_cast<int>((seed >> 16) % kScale));
      if (CoveredArea(layout) != static_cast<long long>(kScale) * kScale) {
        alwaysTiled = false;
      }
      for (int i = 0; i < layout.panes; ++i) {
        const auto& c = layout.cells[i];
        if (c.w < kMinPaneScale || c.h < kMinPaneScale || c.x < 0 ||
            c.y < 0 || c.x + c.w > kScale || c.y + c.h > kScale) {
          alwaysTiled = false;
        }
      }
    }
  }
  Expect(alwaysTiled,
         "200 random drags on every preset keep panes in bounds and tiled");

  // Hit testing: the gap between two columns is grabbable, the page is not.
  const PixelRect area{0, 0, 1000, 600};
  Layout hit = LayoutFromPreset(*vibrium::split::FindPreset(1));
  n = FindDividers(hit, lines, 8);
  Expect(HitDivider(hit, lines, n, area, 10, 500, 300) == 0,
         "the middle of the gap hits the divider");
  Expect(HitDivider(hit, lines, n, area, 10, 505, 300) == 0,
         "the edge of the gap hits the divider");
  Expect(HitDivider(hit, lines, n, area, 10, 400, 300) == -1,
         "inside a pane is not a divider");
  Expect(HitDivider(hit, lines, n, area, 10, 500, 700) == -1,
         "below the area is not a divider");

  // The pixel gap follows the dragged position.
  MoveDivider(hit, lines[0], 300);
  const PixelRect left = PaneRect(hit, 0, area, 10);
  const PixelRect right = PaneRect(hit, 1, area, 10);
  Expect(right.left - left.right == 10 && left.right < 300 && right.left > 240,
         "the dragged line sits in the middle of the gap");
}

}  // namespace

int main() {
  TestPresetTable();
  TestCoverage();
  TestPixelRects();
  TestDividers();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "All split layout tests passed\n";
  return 0;
}