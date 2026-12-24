// Copyright 2026 The Vibrium Authors
// SPDX-License-Identifier: MPL-2.0
//
// Tests for the tab strip layout with tabs of different widths
// (c++/tabbar_geometry.h): a split-screen tab is wider than a normal one.

#include <iostream>
#include <vector>

#include "tabbar_geometry.h"

namespace {

namespace geo = vibrium::tabgeo;

int failures = 0;

void Expect(bool condition, const char* description) {
  if (condition) {
    std::cout << "[PASS] " << description << '\n';
  } else {
    std::cerr << "[FAIL] " << description << '\n';
    ++failures;
  }
}

// The numbers the tab strip uses.
constexpr int kBarHeight = 46;
constexpr int kStart = 14;
constexpr int kGap = 3;
constexpr int kPlus = 30;
constexpr int kPlusMargin = 10;
constexpr int kCaption = 46 * 3;
constexpr int kCaptionGap = 8;
constexpr int kMaxWidth = 300;  // TabBar::TAB_MAX_WIDTH

struct Result {
  std::vector<int> lefts;
  std::vector<int> widths;
  int plusLeft;
};

Result Run(int clientWidth, const std::vector<float>& weights) {
  Result r;
  r.lefts.assign(weights.size(), 0);
  r.widths.assign(weights.size(), 0);
  r.plusLeft = geo::ComputePositions(
      clientWidth, kBarHeight, weights.data(), static_cast<int>(weights.size()),
      kStart, kGap, kPlus, kPlusMargin, kCaption, kCaptionGap, kMaxWidth,
      r.lefts.data(), r.widths.data());
  return r;
}

void TestMatchesUniformLayout() {
  // With every weight 1 the result must be the old uniform layout.
  bool same = true;
  for (int count = 1; count <= 40; ++count) {
    for (int width : {900, 1280, 1920}) {
      const geo::Layout old = geo::ComputeLayout(
          width, kBarHeight, count, kStart, kGap, kPlus, kPlusMargin, kCaption,
          kCaptionGap, kMaxWidth);
      const Result r = Run(width, std::vector<float>(count, 1.0f));
      for (int i = 0; i < count; ++i) {
        // A full strip spreads its rounding pixels over the tabs.
        const int extraWidth = r.widths[i] - old.width;
        const int shift = r.lefts[i] - (kStart + i * old.pitch);
        if (extraWidth < 0 || extraWidth > 2 || shift < 0 || shift > 2 * i) {
          same = false;
        }
      }
      if (r.plusLeft != old.plusLeft) same = false;
    }
  }
  Expect(same, "all weights 1 gives exactly the old uniform layout");
}

void TestWiderSplitTab() {
  const Result r = Run(1600, {1.0f, 1.6f, 1.0f});
  Expect(r.widths[1] > r.widths[0], "the split tab is wider than a normal tab");
  Expect(r.widths[0] == r.widths[2], "normal tabs keep the same width");
  const float ratio = static_cast<float>(r.widths[1]) / r.widths[0];
  Expect(ratio > 1.55f && ratio < 1.65f, "width follows the weight (about 1.6x)");
  Expect(r.lefts[1] > r.lefts[0] && r.lefts[2] > r.lefts[1],
         "tabs are in order, left to right");
}

void TestFitsAndPlus() {
  // Room to spare: nothing overlaps and the plus button follows the last tab.
  const Result r = Run(1920, {1.0f, 1.6f, 1.0f});
  const int s = geo::Slant(kBarHeight);
  bool noOverlap = true;
  for (size_t i = 0; i + 1 < r.lefts.size(); ++i) {
    if (r.lefts[i + 1] != r.lefts[i] + r.widths[i] - s + kGap) noOverlap = false;
  }
  Expect(noOverlap, "tabs sit one pitch apart when there is room");
  const int lastRight = r.lefts[2] + r.widths[2];
  Expect(r.plusLeft == lastRight + kPlusMargin,
         "the plus button follows the last tab");

  // Not enough room: still in order, still left of the window controls.
  const int pinned = 1000 - kCaption - kCaptionGap - kPlus;
  const Result tight = Run(1000, std::vector<float>(14, 1.0f));
  bool ordered = true;
  for (size_t i = 0; i + 1 < tight.lefts.size(); ++i) {
    if (tight.lefts[i + 1] <= tight.lefts[i]) ordered = false;
  }
  Expect(ordered, "crowded tabs overlap but stay in order");
  Expect(tight.plusLeft <= pinned, "the plus button never runs under the controls");

  const Result mixed = Run(1000, {1.0f, 2.2f, 1.0f, 1.6f, 1.0f, 1.0f, 1.0f, 1.0f,
                                  1.0f, 1.0f, 1.0f, 1.0f});
  const int last = static_cast<int>(mixed.lefts.size()) - 1;
  Expect(mixed.lefts[last] + mixed.widths[last] <= pinned - kPlusMargin + 1,
         "crowded tabs of mixed widths still fit before the plus button");
}

void TestEdgeCases() {
  const Result one = Run(1280, {2.8f});
  Expect(one.lefts[0] == kStart, "a single tab starts at the left margin");
  Expect(one.widths[0] <= static_cast<int>(kMaxWidth * 2.8f + 1),
         "a split tab is capped at the maximum width times its weight");
  const Result none = Run(1280, {});
  Expect(none.plusLeft == kStart, "no tabs: the plus button sits at the start");

  const Result clamp = Run(1280, {0.2f, 1.0f});  // nonsense weights are raised to 1
  Expect(clamp.widths[0] == clamp.widths[1], "weights below 1 count as 1");
}

}  // namespace

int main() {
  TestMatchesUniformLayout();
  TestWiderSplitTab();
  TestFitsAndPlus();
  TestEdgeCases();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "All tab geometry tests passed\n";
  return 0;
}