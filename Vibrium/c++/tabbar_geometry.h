#pragma once
// Platform-neutral tab geometry for the Vibrium tab strip.
// Tabs are slanted trapezoids that alternate orientation: even tabs are wide
// at the bottom, odd tabs are wide at the top, so each tab fills the triangular
// gap left by its neighbour.
#include <algorithm>
#include <cmath>

namespace vibrium::tabgeo {

struct Pt { float x; float y; };

struct TabShape {
    Pt poly[4];      // fill polygon, clockwise
    float left;      // bounding box
    float right;
    bool flipped;
};

constexpr float kSlantTan = 0.6745f;  // tan(34 degrees)

inline int Slant(int barHeight) {
    return static_cast<int>(barHeight * kSlantTan + 0.5f);
}
inline bool IsFlipped(int index) { return (index & 1) != 0; }

// Horizontal distance between the left edges of two neighbouring tabs.
inline int Pitch(int width, int slant, int gap) { return width - slant + gap; }

inline int TabLeft(int index, int start, int width, int slant, int gap) {
    return start + index * Pitch(width, slant, gap);
}

// Widest tab width (clamped) so that `count` tabs fit in `available` pixels.
inline int FitWidth(int available, int count, int slant, int gap,
                    int minWidth, int maxWidth) {
    if (count < 1) return minWidth;
    int w = (available + (count - 1) * (slant - gap)) / count;
    return w < minWidth ? minWidth : (w > maxWidth ? maxWidth : w);
}

inline TabShape MakeShape(int left, int width, int h, int s, bool flipped) {
    const float L = static_cast<float>(left), R = static_cast<float>(left + width);
    const float H = static_cast<float>(h), S = static_cast<float>(s);
    TabShape t{};
    t.left = L; t.right = R; t.flipped = flipped;
    if (!flipped) {  // wide at the bottom
        t.poly[0] = {L, H}; t.poly[1] = {L + S, 0}; t.poly[2] = {R - S, 0}; t.poly[3] = {R, H};
    } else {         // wide at the top
        t.poly[0] = {L + S, H}; t.poly[1] = {L, 0}; t.poly[2] = {R, 0}; t.poly[3] = {R - S, H};
    }
    return t;
}

// How far the slanted side is pulled in from the bounding box at height y.
inline float EdgeOffset(const TabShape& t, float y, int h, int s) {
    const float f = y / static_cast<float>(h);
    return static_cast<float>(s) * (t.flipped ? f : 1.0f - f);
}

inline bool Contains(const TabShape& t, float x, float y, int h, int s) {
    if (y < 0 || y >= static_cast<float>(h)) return false;
    const float off = EdgeOffset(t, y, h, s);
    return x >= t.left + off && x <= t.right - off;
}

// Horizontal layout of the whole strip: tab width, spacing, and where the "+"
// button sits. The "+" follows the last tab (like Chrome) until the tabs have
// used all the room, then stays pinned just left of the window controls while
// the tabs shrink (and finally overlap) so nothing runs under the controls.
struct Layout {
    int width;     // width of each tab's bounding box
    int pitch;     // distance between left edges of neighbouring tabs
    int plusLeft;  // left edge of the "+" button
};

inline Layout ComputeLayout(int clientWidth, int barHeight, int count,
                            int start, int gap, int plusSize, int plusMargin,
                            int captionWidth, int captionGap, int maxWidth) {
    const int s = Slant(barHeight);
    const int pinnedPlusLeft = clientWidth - captionWidth - captionGap - plusSize;
    const int avail = pinnedPlusLeft - plusMargin - start;
    Layout l{2 * s + 8, 0, start};
    if (count < 1) return l;
    l.width = FitWidth(avail, count, s, gap, 2 * s + 8, maxWidth);
    l.pitch = Pitch(l.width, s, gap);
    if (count > 1 && l.width + (count - 1) * l.pitch > avail) {
        l.pitch = (avail - l.width) / (count - 1);   // overlap evenly
        if (l.pitch < 1) l.pitch = 1;
    }
    // Once the tabs have started shrinking the strip is full: pin the "+" to
    // one exact spot (rounding would otherwise move it a few pixels per tab).
    const int natural = start + (count - 1) * l.pitch + l.width + plusMargin;
    l.plusLeft = (l.width < maxWidth || natural > pinnedPlusLeft)
                     ? pinnedPlusLeft : natural;
    return l;
}


// Horizontal layout of the strip when tabs have different widths. A tab's
// width is `weights[i]` times a shared base width: a normal tab has weight 1, a
// split-screen tab (which lists all its pages inside it) a bit more. The base
// width is the widest that lets every tab fit, clamped like ComputeLayout; if
// even the narrowest does not fit, the tabs overlap evenly.
//
// Writes each tab's left edge and width to `lefts` / `widths` (both `count`
// long) and returns where the "+" button goes. With every weight 1 this gives
// the same positions as ComputeLayout.
inline int ComputePositions(int clientWidth, int barHeight,
                            const float* weights, int count, int start, int gap,
                            int plusSize, int plusMargin, int captionWidth,
                            int captionGap, int maxWidth, int* lefts,
                            int* widths) {
    const int s = Slant(barHeight);
    const int pinnedPlusLeft = clientWidth - captionWidth - captionGap - plusSize;
    const int avail = pinnedPlusLeft - plusMargin - start;
    const int minWidth = 2 * s + 8;
    if (count < 1) return start;

    float sum = 0.0f;
    for (int i = 0; i < count; ++i) sum += weights[i] < 1.0f ? 1.0f : weights[i];

    int base = static_cast<int>(
        static_cast<float>(avail + (count - 1) * (s - gap)) / sum);
    base = std::clamp(base, minWidth, maxWidth);

    int pitchTotal = 0;
    for (int i = 0; i < count; ++i) {
        const float weight = weights[i] < 1.0f ? 1.0f : weights[i];
        widths[i] = std::max(minWidth,
                             static_cast<int>(static_cast<float>(base) * weight + 0.5f));
    }
    for (int i = 0; i + 1 < count; ++i) pitchTotal += std::max(1, widths[i] - s + gap);

    // Too many tabs: overlap them evenly (like ComputeLayout does).
    const int availForPitches = avail - widths[count - 1];
    lefts[0] = start;
    for (int i = 0; i + 1 < count; ++i) {
        int pitch = std::max(1, widths[i] - s + gap);
        if (pitchTotal > availForPitches) {
            pitch = availForPitches > 0
                ? static_cast<int>(static_cast<long long>(pitch) * availForPitches / pitchTotal)
                : 1;
            if (pitch < 1) pitch = 1;
        }
        lefts[i + 1] = lefts[i] + pitch;
    }

    // Full strip: spread the pixels lost to rounding over the tabs (at most
    // one or so each), so the last tab always ends right beside the "+".
    const int lastRight = lefts[count - 1] + widths[count - 1];
    if (base < maxWidth) {
        const int spare = pinnedPlusLeft - plusMargin - lastRight;
        if (spare > 0) {
            for (int i = 0; i < count; ++i) {
                const int before = spare * i / count;
                lefts[i] += before;
                widths[i] += spare * (i + 1) / count - before;
            }
        }
        return pinnedPlusLeft;
    }
    const int natural = lastRight + plusMargin;
    return natural < pinnedPlusLeft ? natural : pinnedPlusLeft;
}

}  // namespace vibrium::tabgeo