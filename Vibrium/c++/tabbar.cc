#include "tabbar.h"
#include "icon_util.h"
#include "theme.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <memory>
#include <algorithm>
using std::min;
using std::max;
// GDI+ headers need IUnknown/IStream, which WIN32_LEAN_AND_MEAN strips out.
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>

#include "tabbar_geometry.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {
    constexpr wchar_t TABBAR_CLASS_NAME[] =
        L"VibriumTabBar";

    constexpr int TAB_GAP = 3;          // gap along the slanted edges
    constexpr int TAB_START = 14;
    constexpr int TAB_STRIP_EXTRA_HEIGHT = 9;
    constexpr int NEW_TAB_SIZE = 30;
    constexpr int NEW_TAB_MARGIN = 10;
    constexpr int CAPTION_BUTTON_WIDTH = 46;
    constexpr int CAPTION_BUTTON_COUNT = 3;
    constexpr int BASELINE = 2;
    constexpr int CAPTION_GAP = 8;        // space before the window controls
    constexpr int CLOSE_MIN_WIDTH = 100;  // narrower tabs hide the close button
    constexpr int CHEVRON_SIZE = 18;
    constexpr ULONGLONG MORPH_DURATION = 180;
    constexpr UINT_PTR HOVER_ANIMATION_TIMER = 2;
    constexpr ULONGLONG HOVER_DURATION = 260;
    // After closing tabs the others keep their width until no tab has been
    // closed or opened for this long, then widen smoothly.
    constexpr UINT_PTR WIDTH_HOLD_TIMER = 3;
    constexpr UINT_PTR WIDTH_RELEASE_TIMER = 4;
    constexpr UINT WIDTH_HOLD_MS = 5000;
    constexpr ULONGLONG WIDTH_RELEASE_DURATION = 180;
    constexpr UINT_PTR TAB_ANIMATION_TIMER = 1;
    constexpr ULONGLONG TAB_OPEN_DURATION = 190;
    constexpr ULONGLONG TAB_CLOSE_DURATION = 160;

    // Gdiplus is started once for the process and shut down at exit.
    void EnsureGdiplus() {
        struct Init {
            ULONG_PTR token = 0;
            Init() {
                Gdiplus::GdiplusStartupInput in;
                Gdiplus::GdiplusStartup(&token, &in, nullptr);
            }
            ~Init() { Gdiplus::GdiplusShutdown(token); }
        };
        static Init init;
    }

    Gdiplus::Color ToColor(COLORREF c, BYTE alpha = 255) {
        return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
    }

    // Brighter "glow" variant of the accent used for outlines (same rule as
    // the HTML mockup: keep hue, saturation >= 70%, lightness 52..68%).
    COLORREF GlowColor(COLORREF c) {
        const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0,
                     b = GetBValue(c) / 255.0;
        const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
        double l = (mx + mn) / 2, h = 0, s = 0;
        const double d = mx - mn;
        if (d > 0) {
            s = d / (1 - std::abs(2 * l - 1));
            if (mx == r) h = std::fmod((g - b) / d, 6.0);
            else if (mx == g) h = (b - r) / d + 2;
            else h = (r - g) / d + 4;
            h = std::fmod(h * 60 + 360, 360.0);
        }
        s = std::max(s, 0.70);
        l = std::min(std::max(l + 0.16, 0.52), 0.68);
        const double cc = (1 - std::abs(2 * l - 1)) * s;
        const double x = cc * (1 - std::abs(std::fmod(h / 60, 2.0) - 1));
        const double m = l - cc / 2;
        double rr = 0, gg = 0, bb = 0;
        if (h < 60) { rr = cc; gg = x; }
        else if (h < 120) { rr = x; gg = cc; }
        else if (h < 180) { gg = cc; bb = x; }
        else if (h < 240) { gg = x; bb = cc; }
        else if (h < 300) { rr = x; bb = cc; }
        else { rr = cc; bb = x; }
        return RGB(static_cast<int>((rr + m) * 255 + 0.5),
                   static_cast<int>((gg + m) * 255 + 0.5),
                   static_cast<int>((bb + m) * 255 + 0.5));
    }

    COLORREF BlendColor(COLORREF base, COLORREF accent, int accentPercent) {
        const int basePercent = 100 - accentPercent;
        return RGB(
            (GetRValue(base) * basePercent + GetRValue(accent) * accentPercent) / 100,
            (GetGValue(base) * basePercent + GetGValue(accent) * accentPercent) / 100,
            (GetBValue(base) * basePercent + GetBValue(accent) * accentPercent) / 100);
    }
}

COLORREF TabBar::accentColor_ = RGB(0, 120, 215);

namespace {

// Buttons shown at the right end of a split tab's section under the mouse.
RECT SegmentCloseRect(const RECT& segment, int barHeight) {
    constexpr int kSize = 18;
    const int top = (barHeight - kSize) / 2;
    return RECT{segment.right - 6 - kSize, top, segment.right - 6, top + kSize};
}

RECT SegmentMenuRect(const RECT& segment, int barHeight) {
    const RECT close = SegmentCloseRect(segment, barHeight);
    return RECT{close.left - 2 - (close.right - close.left), close.top,
                close.left - 2, close.bottom};
}

// Draws a one-line title. One that does not fit is not cut off with "...":
// it fades into the tab's own colour, like Chrome.
void DrawFadedTitle(HDC hdc, const std::wstring& text, RECT rect,
                    COLORREF background) {
    const UINT flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
    DrawTextW(hdc, text.c_str(), -1, &rect, flags);

    SIZE size{};
    GetTextExtentPoint32W(hdc, text.c_str(),
                          static_cast<int>(text.size()), &size);
    const int room = rect.right - rect.left;
    if (size.cx <= room) return;

    const int fade = std::min(30, room);
    const int middle = (rect.top + rect.bottom) / 2;
    Gdiplus::Rect area(rect.right - fade, middle - 13, fade, 26);
    Gdiplus::Graphics g(hdc);
    Gdiplus::LinearGradientBrush brush(
        area, ToColor(background, 0), ToColor(background, 255),
        Gdiplus::LinearGradientModeHorizontal);
    brush.SetWrapMode(Gdiplus::WrapModeTileFlipX);  // no seam at the edges
    g.FillRectangle(&brush, area);
}

}  // namespace

void TabBar::FreeSegments(Tab& tab) {
    for (Segment& segment : tab.segments) {
        if (segment.icon) DeleteObject(segment.icon);
    }
    tab.segments.clear();
}

TabBar::~TabBar() {
    for (auto& tab : tabs_) {
        FreeSegments(tab);
        if (tab.iconBitmap) {
            DeleteObject(tab.iconBitmap);
            tab.iconBitmap = nullptr;
        }
    }
}

void TabBar::SetAccentColor(COLORREF color) {
    accentColor_ = color;
}

bool TabBar::Create(
    HWND parent,
    HINSTANCE instance,
    int x,
    int y,
    int width,
    int height) {

    parent_ = parent;
    instance_ = instance;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance_;
    wc.lpszClassName = TABBAR_CLASS_NAME;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;

    if (!RegisterClassExW(&wc) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    // An owned, non-activating popup lets the tabs sit over the native
    // Windows caption without replacing the caption or its system buttons.
    EnsureGdiplus();
    hwnd_ = CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        TABBAR_CLASS_NAME,
        L"",
        WS_POPUP,
        0,
        0,
        width,
        height,
        parent_,
        nullptr,
        instance_,
        this);

    if (!hwnd_) {
        return false;
    }

    Resize(x, y, width, height);
    return true;
}

void TabBar::Resize(
    int x,
    int y,
    int width,
    int height) {

    if (!hwnd_) {
        return;
    }

    if (!parent_ || !hwnd_) {
        return;
    }

    RECT windowRect{};
    GetWindowRect(parent_, &windowRect);

    POINT clientOrigin{0, 0};
    ClientToScreen(parent_, &clientOrigin);

    // A minimized window reports a parked rectangle (about -32000,-32000).
    // Never move the overlay there; it is laid out again on restore.
    if (IsIconic(parent_)) {
        return;
    }

    // A maximized window's invisible resize frame can extend above and
    // beyond the monitor, so the visible caption starts at the top of the
    // monitor's work area. That is NOT screen y=0: on a secondary monitor
    // (placed above, below or offset from the primary one) y=0 belongs to
    // another display, which left the tab strip stranded on the main screen
    // while the address bar and page were laid out below the real window.
    const bool zoomed = IsZoomed(parent_) != FALSE;
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    const bool haveMonitor = zoomed &&
        GetMonitorInfoW(
            MonitorFromWindow(parent_, MONITOR_DEFAULTTONEAREST),
            &monitorInfo);

    const int captionTop = haveMonitor
        ? monitorInfo.rcWork.top
        : windowRect.top;
    const int measuredCaptionHeight = clientOrigin.y - captionTop;
    const int nativeCaptionHeight =
        measuredCaptionHeight > 1 ? measuredCaptionHeight : 1;

    // The overlay covers the full caption row, including the native
    // caption-button area. We draw wider, vertically centered controls there
    // so they align with the tabs instead of sitting in the short DWM caption.
    // GetWindowRect includes the invisible resize border (and, when maximized,
    // hangs past the monitor). Use the visible frame so the bar never sticks
    // out of the window and the caption buttons are not clipped.
    RECT frame = windowRect;
    if (FAILED(DwmGetWindowAttribute(parent_, DWMWA_EXTENDED_FRAME_BOUNDS,
            &frame, sizeof(frame)))) {
        frame = windowRect;
    }
    if (haveMonitor) {
        // Clamp to the work area of the monitor the window is actually on.
        frame.left = std::max(frame.left, monitorInfo.rcWork.left);
        frame.right = std::min(frame.right, monitorInfo.rcWork.right);
    }
    const int overlayLeft = frame.left;
    const int overlayWidth = frame.right - frame.left;
    const int tabRowHeight = 46;
    const int overlayHeight = std::max(
        nativeCaptionHeight + TAB_STRIP_EXTRA_HEIGHT,
        tabRowHeight);

    SetWindowPos(
        hwnd_,
        HWND_TOP,
        overlayLeft,
        captionTop,
        overlayWidth,
        overlayHeight,
        SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    InvalidateRect(hwnd_, nullptr, TRUE);
    (void)x;
    (void)y;
    (void)height;
}

int TabBar::AddTab(const std::wstring& title) {
    Tab added;
    added.title = title;
    tabs_.push_back(std::move(added));
    tabs_.back().opening = true;
    tabs_.back().animationStart = GetTickCount64();
    if (hwnd_) SetTimer(hwnd_, TAB_ANIMATION_TIMER, 16, nullptr);
    // Opening counts as activity: start the five seconds again.
    if (heldWidth_ > 0) HoldWidth(heldWidth_);

    const int index = static_cast<int>(tabs_.size()) - 1;

    if (activeTab_ == -1) {
        activeTab_ = index;
    }

    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }

    return index;
}

void TabBar::RemoveTab(int index) {
    if (index < 0 ||
        index >= static_cast<int>(tabs_.size())) {
        return;
    }

    // Note how wide an ordinary tab is now, to keep it that way.
    int held = heldWidth_;
    if (held == 0) {
        const int now = CurrentTabWidth();
        if (now > 0 && now < TAB_MAX_WIDTH) held = now;  // only a full strip
    }

    hoverTab_ = -1;
    hoverSeg_ = -1;
    hotButton_ = kNoButton;
    if (closingTab_ == index) closingTab_ = -1;
    else if (closingTab_ > index) --closingTab_;
    FreeSegments(tabs_[index]);
    if (tabs_[index].iconBitmap) {
        DeleteObject(tabs_[index].iconBitmap);
    }
    tabs_.erase(tabs_.begin() + index);
    if (tabs_.empty()) {
        heldWidth_ = 0;
    } else if (held > 0) {
        HoldWidth(held);
    }

    if (tabs_.empty()) {
        activeTab_ = -1;
    } else if (activeTab_ > index) {
        --activeTab_;
    } else if (activeTab_ == index) {
        activeTab_ = std::min(
            index,
            static_cast<int>(tabs_.size()) - 1);
    }

    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void TabBar::SetActiveTab(int index) {
    if (index < 0 ||
        index >= static_cast<int>(tabs_.size())) {
        return;
    }

    activeTab_ = index;

    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

int TabBar::GetActiveTab() const {
    return activeTab_;
}

int TabBar::GetTabCount() const {
    return static_cast<int>(tabs_.size());
}

void TabBar::SetOnTabSelected(TabCallback callback) {
    onTabSelected_ = std::move(callback);
}

void TabBar::SetOnTabClosed(TabCallback callback) {
    onTabClosed_ = std::move(callback);
}

void TabBar::SetOnNewTab(std::function<void()> callback) {
    onNewTab_ = std::move(callback);
}

void TabBar::SetOnTabHover(std::function<void(int)> callback) {
    onTabHover_ = std::move(callback);
}

RECT TabBar::GetTabScreenRect(int index) const {
    RECT rect = GetTabRect(index);
    if (!hwnd_) return rect;
    POINT topLeft{rect.left, rect.top};
    POINT bottomRight{rect.right, rect.bottom};
    ClientToScreen(hwnd_, &topLeft);
    ClientToScreen(hwnd_, &bottomRight);
    return RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
}

HWND TabBar::GetHandle() const {
    return hwnd_;
}

void TabBar::SetTabTitle(
    int index,
    const std::wstring& title) {

    if (index < 0 ||
        index >= static_cast<int>(tabs_.size())) {
        return;
    }

    tabs_[index].title =
        title.empty() ? L"New Tab" : title;
    if (tabs_[index].iconText == L"•" && !title.empty()) {
        tabs_[index].iconText = title.substr(0, 1);
    }

    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void TabBar::SetTabIconText(
    int index,
    const std::wstring& text) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) {
        return;
    }
    tabs_[index].iconText = text.empty() ? L"•" : text.substr(0, 2);
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void TabBar::SetTabBadge(int index, COLORREF color) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) {
        return;
    }
    tabs_[index].hasBadge = true;
    tabs_[index].badgeColor = color;
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void TabBar::ClearTabBadge(int index) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) {
        return;
    }
    tabs_[index].hasBadge = false;
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void TabBar::SetTabIconBitmap(int index, HBITMAP bitmap) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) {
        if (bitmap) DeleteObject(bitmap);
        return;
    }

    if (tabs_[index].iconBitmap) {
        DeleteObject(tabs_[index].iconBitmap);
    }
    tabs_[index].iconBitmap = bitmap;

    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

int TabBar::GetBarHeight() const {
    RECT client{};
    if (hwnd_) GetClientRect(hwnd_, &client);
    return client.bottom > 0 ? client.bottom : 40;
}

float TabBar::TabWeight(int index) const {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return 1.0f;
    const size_t pages = tabs_[index].segments.size();
    if (pages < 2) return 1.0f;
    const Tab& tab = tabs_[index];
    const float target = tab.collapsed
        ? 1.0f : 1.0f + SPLIT_TAB_EXTRA * static_cast<float>(pages - 1);
    if (!tab.morphing) return target;
    return tab.morphFrom + (target - tab.morphFrom) * MorphProgress(index);
}

void TabBar::ComputePositions(std::vector<int>& lefts, std::vector<int>& widths,
                              int& plusLeft) const {
    RECT client{};
    if (hwnd_) GetClientRect(hwnd_, &client);
    const int count = static_cast<int>(tabs_.size());
    std::vector<float> weights(count);
    for (int i = 0; i < count; ++i) weights[i] = TabWeight(i);
    lefts.assign(count, 0);
    widths.assign(count, 0);
    plusLeft = vibrium::tabgeo::ComputePositions(
        client.right, GetBarHeight(), weights.data(), count,
        TAB_START, TAB_GAP, NEW_TAB_SIZE, NEW_TAB_MARGIN,
        CAPTION_BUTTON_WIDTH * CAPTION_BUTTON_COUNT, CAPTION_GAP,
        heldWidth_ > 0 ? heldWidth_ : TAB_MAX_WIDTH,
        lefts.data(), widths.data());
}

// Width of a tab of weight 1 in the layout on screen.
int TabBar::CurrentTabWidth() const {
    std::vector<int> lefts, widths;
    int plusLeft = 0;
    ComputePositions(lefts, widths, plusLeft);
    int smallest = 0;
    for (int i = 0; i < static_cast<int>(widths.size()); ++i) {
        const int one = static_cast<int>(widths[i] / TabWeight(i));
        if (smallest == 0 || one < smallest) smallest = one;
    }
    return smallest;
}

// Caps tabs at `width` and (re)starts the wait before they may widen.
void TabBar::HoldWidth(int width) {
    heldWidth_ = width;
    if (!hwnd_) return;
    KillTimer(hwnd_, WIDTH_RELEASE_TIMER);
    SetTimer(hwnd_, WIDTH_HOLD_TIMER, WIDTH_HOLD_MS, nullptr);
}

vibrium::tabgeo::Layout TabBar::GetLayout() const {
    std::vector<int> lefts, widths;
    int plusLeft = 0;
    ComputePositions(lefts, widths, plusLeft);
    vibrium::tabgeo::Layout layout{};
    layout.width = widths.empty() ? 0 : widths[0];
    layout.pitch = lefts.size() > 1 ? lefts[1] - lefts[0] : 0;
    layout.plusLeft = plusLeft;
    return layout;
}

float TabBar::GetTabAnimationScale(int index) const {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return 1.0f;
    const Tab& tab = tabs_[index];
    if (!tab.opening && !tab.closing) return 1.0f;
    const ULONGLONG elapsed = GetTickCount64() - tab.animationStart;
    const ULONGLONG duration = tab.closing ? TAB_CLOSE_DURATION : TAB_OPEN_DURATION;
    const float t = std::min(1.0f, static_cast<float>(elapsed) / static_cast<float>(duration));
    const float eased = 1.0f - (1.0f - t) * (1.0f - t);
    return tab.closing ? 1.0f - eased : 0.12f + 0.88f * eased;
}

RECT TabBar::GetTabRect(int index) const {
    std::vector<int> lefts, widths;
    int plusLeft = 0;
    ComputePositions(lefts, widths, plusLeft);

    RECT rect{};
    if (index < 0 || index >= static_cast<int>(lefts.size())) return rect;
    rect.left = lefts[index];
    // As a tab grows or shrinks, later tabs follow its animated width.
    for (int i = 0; i < index; ++i) {
        rect.left += static_cast<int>(
            widths[i] * (GetTabAnimationScale(i) - 1.0f));
    }
    rect.top = 0;
    rect.right = rect.left + static_cast<int>(
        widths[index] * GetTabAnimationScale(index));
    rect.bottom = GetBarHeight();
    return rect;
}

RECT TabBar::GetNewTabRect() const {
    const int h = GetBarHeight();
    std::vector<int> lefts, widths;
    int plusLeft = 0;
    ComputePositions(lefts, widths, plusLeft);
    RECT r{};
    r.left = plusLeft;
    r.right = r.left + NEW_TAB_SIZE;
    r.top = (h - NEW_TAB_SIZE - 6) / 2;   // floats slightly above centre
    r.bottom = r.top + NEW_TAB_SIZE;
    return r;
}

// A split tab's content area (inside the slanted sides) is divided equally
// between its pages.
RECT TabBar::GetSegmentRect(int tab, int segment) const {
    RECT result{};
    if (tab < 0 || tab >= static_cast<int>(tabs_.size())) return result;
    const int count = static_cast<int>(tabs_[tab].segments.size());
    if (segment < 0 || segment >= count) return result;

    const RECT rect = GetTabRect(tab);
    const int h = GetBarHeight();
    const int pad = vibrium::tabgeo::Slant(h) + 8;
    const int left = rect.left + pad;
    const int right = rect.right - pad - CHEVRON_SIZE;  // room for "<"
    const int each = (right - left) / count;
    result.left = left + segment * each;
    result.right = segment == count - 1 ? right : result.left + each;
    result.top = 0;
    result.bottom = h;
    return result;
}

int TabBar::SegmentAt(int tab, int x, int y) const {
    if (tab < 0 || tab >= static_cast<int>(tabs_.size())) return -1;
    const POINT point{x, y};
    const int count = static_cast<int>(tabs_[tab].segments.size());
    for (int k = 0; k < count; ++k) {
        const RECT r = GetSegmentRect(tab, k);
        if (PtInRect(&r, point)) return k;
    }
    // Between the slanted edge and the first/last section: nearest one.
    if (count > 0) {
        const RECT first = GetSegmentRect(tab, 0);
        const RECT last = GetSegmentRect(tab, count - 1);
        if (x < first.left) return 0;
        if (x >= last.right) return count - 1;
    }
    return -1;
}

void TabBar::SetTabSegments(int index, const std::vector<SegmentInfo>& infos) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    Tab& tab = tabs_[index];

    if (infos.size() < 2) {
        if (!tab.segments.empty()) {
            FreeSegments(tab);
            hoverSeg_ = -1;
            if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
        }
        return;
    }

    // The tab bar keeps its own copy of each icon: the owner may replace or
    // delete its bitmap at any time.
    std::vector<Segment> next(infos.size());
    for (size_t k = 0; k < infos.size(); ++k) {
        next[k].title = infos[k].title;
        next[k].empty = infos[k].empty;
        next[k].focused = infos[k].focused;
        if (infos[k].icon) {
            next[k].icon = reinterpret_cast<HBITMAP>(CopyImage(
                infos[k].icon, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
        }
    }
    FreeSegments(tab);
    tab.segments = std::move(next);
    if (hoverSeg_ >= static_cast<int>(tab.segments.size())) hoverSeg_ = -1;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

bool TabBar::IsSplit(int index) const {
    return index >= 0 && index < static_cast<int>(tabs_.size()) &&
           tabs_[index].segments.size() >= 2;
}

bool TabBar::IsCollapsed(int index) const {
    return IsSplit(index) && tabs_[index].collapsed;
}

void TabBar::SetTabGroup(int index, bool collapsed, const std::wstring& name) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    Tab& tab = tabs_[index];
    if (tab.collapsed == collapsed && tab.groupName == name) return;
    if (tab.collapsed != collapsed && IsSplit(index)) {
        // Start from the width on screen now, even halfway through a morph.
        tab.morphFrom = TabWeight(index);
        tab.morphStart = GetTickCount64();
        tab.morphing = true;
        if (hwnd_) SetTimer(hwnd_, TAB_ANIMATION_TIMER, 16, nullptr);
    }
    tab.collapsed = collapsed;
    tab.groupName = name;
    hoverSeg_ = -1;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

RECT TabBar::ChevronRect(int index) const {
    const RECT tab = GetTabRect(index);
    const int H = GetBarHeight();
    const int pad = vibrium::tabgeo::Slant(H) + 8;
    int left = tab.right - pad - CHEVRON_SIZE + 2;
    // A collapsed tab squeezed by many others keeps just the button, centred.
    if (IsCollapsed(index) && tab.right - tab.left < CLOSE_MIN_WIDTH) {
        left = (tab.left + tab.right - CHEVRON_SIZE) / 2;
    }
    const int top = (H - CHEVRON_SIZE) / 2;
    return RECT{left, top, left + CHEVRON_SIZE, top + CHEVRON_SIZE};
}

// Icon, name and three-dot button of a collapsed tab, centred in the tab as
// one group (and kept clear of the > button).
TabBar::Group TabBar::CollapsedGroup(int index) const {
    Group group{};
    const RECT tab = GetTabRect(index);
    const int width = tab.right - tab.left;
    if (!hwnd_ || !IsCollapsed(index) || width < CLOSE_MIN_WIDTH) return group;

    HDC hdc = GetDC(hwnd_);
    HFONT font = CreateFontW(18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ old = SelectObject(hdc, font);
    SIZE size{};
    const std::wstring& name = tabs_[index].groupName;
    GetTextExtentPoint32W(hdc, name.c_str(), static_cast<int>(name.size()), &size);
    SelectObject(hdc, old);
    DeleteObject(font);
    ReleaseDC(hwnd_, hdc);

    const RECT chevron = ChevronRect(index);
    const int pad = vibrium::tabgeo::Slant(GetBarHeight()) + 8;
    const int minLeft = tab.left + pad;
    const int maxRight = chevron.left - 4;
    const bool hasMenu = width >= TAB_MIN_WIDTH + 20;
    const int extra = 24 + (hasMenu ? CHEVRON_SIZE + 4 : 0);  // icon, dots
    const int text = std::max(0, std::min(static_cast<int>(size.cx),
                                          maxRight - minLeft - extra));
    const int total = extra + text;
    int left = (tab.left + tab.right - total) / 2;
    left = std::max(minLeft, std::min(left, maxRight - total));

    group.iconX = left;
    group.name = RECT{left + 24, 0, left + 24 + text, GetBarHeight()};
    if (hasMenu) {
        group.menu = RECT{group.name.right + 4, chevron.top,
                          group.name.right + 4 + CHEVRON_SIZE, chevron.bottom};
    }
    return group;
}

RECT TabBar::GetGroupMenuScreenRect(int index) const {
    RECT rect = CollapsedGroup(index).menu;
    if (!hwnd_) return rect;
    MapWindowPoints(hwnd_, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    return rect;
}

bool TabBar::CursorOnTab(int index) const {
    POINT cursor{};
    if (!hwnd_ || index < 0 || index >= static_cast<int>(tabs_.size()) ||
        !GetCursorPos(&cursor) || WindowFromPoint(cursor) != hwnd_) {
        return false;
    }
    ScreenToClient(hwnd_, &cursor);
    return TabContains(index, cursor.x, cursor.y);
}

// Which round button (a tab's or section's x, or the "+") the mouse is on.
// Moving to another one restarts the hover animation.
void TabBar::SetHotButton(int button) {
    if (button == hotButton_) return;
    hotButton_ = button;
    hotStart_ = GetTickCount64();
    if (!hwnd_) return;
    if (button != kNoButton) {
        SetTimer(hwnd_, HOVER_ANIMATION_TIMER, 16, nullptr);
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
}

int TabBar::ButtonAt(int tab, int segment, int x, int y) const {
    const POINT at{x, y};
    const RECT plus = GetNewTabRect();
    if (PtInRect(&plus, at)) return kPlusButton;
    if (tab < 0) return kNoButton;

    const int H = GetBarHeight();
    if (IsSplit(tab)) {
        if (tabs_[tab].collapsed || segment < 0) return kNoButton;
        const RECT close =
            SegmentCloseRect(GetSegmentRect(tab, segment), H);
        return PtInRect(&close, at) ? CloseButton(tab, segment) : kNoButton;
    }
    // The same place HandleClick treats as the tab's x.
    const RECT rect = GetTabRect(tab);
    const bool roomy = (rect.right - rect.left) >= CLOSE_MIN_WIDTH;
    if (!roomy && tab != activeTab_) return kNoButton;
    const int closeX = roomy
        ? rect.right - (vibrium::tabgeo::Slant(H) + 8) - 9
        : (rect.left + rect.right) / 2;
    return (x >= closeX - 10 && x <= closeX + 10 &&
            y >= H / 2 - 10 && y <= H / 2 + 10)
        ? CloseButton(tab, 0) : kNoButton;
}

// 0 -> 1 after the mouse arrives on a button, easing out.
float TabBar::HoverProgress() const {
    const float t = std::min(1.0f,
        static_cast<float>(GetTickCount64() - hotStart_) / HOVER_DURATION);
    return 1.0f - (1.0f - t) * (1.0f - t);
}

// A circle that swells and fades in behind an x.
void TabBar::PaintCloseHover(HDC hdc, int button, int cx, int cy) const {
    if (hotButton_ != button) return;
    const float p = HoverProgress();
    vibrium::DrawHoverCircle(hdc, cx, cy, 10 + static_cast<int>(10 * p),
                             static_cast<int>(65 * p));
}

// The "+" fills with a wave spreading from its centre.
void TabBar::PaintPlusHover(HDC hdc, const RECT& plus) const {
    if (hotButton_ != kPlusButton) return;
    // The "+" moves when tabs open: draw only if the mouse is still on it.
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(hwnd_, &cursor);
    if (!PtInRect(&plus, cursor)) return;
    const float p = HoverProgress();
    const float w = static_cast<float>(plus.right - plus.left);
    const float h = static_cast<float>(plus.bottom - plus.top);
    const float cx = plus.left + w / 2;
    const float cy = plus.top + h / 2;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    // Keep the wave inside the button's rounded corners.
    const float d = 14.0f;
    Gdiplus::GraphicsPath shape;
    shape.AddArc(static_cast<float>(plus.left), static_cast<float>(plus.top), d, d, 180, 90);
    shape.AddArc(plus.right - d, static_cast<float>(plus.top), d, d, 270, 90);
    shape.AddArc(plus.right - d, plus.bottom - d, d, d, 0, 90);
    shape.AddArc(static_cast<float>(plus.left), plus.bottom - d, d, d, 90, 90);
    shape.CloseFigure();
    g.SetClip(&shape);

    const float r = p * w * 0.75f;  // ends just past the corners
    Gdiplus::SolidBrush fill(
        Gdiplus::Color(static_cast<BYTE>(55 * p), 255, 255, 255));
    g.FillEllipse(&fill, cx - r, cy - r, 2 * r, 2 * r);
    Gdiplus::Pen crest(
        Gdiplus::Color(static_cast<BYTE>(130 * (1.0f - p)), 255, 255, 255), 2.0f);
    g.DrawEllipse(&crest, cx - r, cy - r, 2 * r, 2 * r);
}

void TabBar::SetHoverCaption(int button) {
    if (button == hoverCaption_) return;
    hoverCaption_ = button;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

void TabBar::ResetHover() {
    SetHotButton(kNoButton);
    hoverTab_ = -1;
    hoverSeg_ = -1;
    hoverChevron_ = -1;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

void TabBar::PaintChevron(HDC hdc, int tab, COLORREF color) const {
    const RECT r = ChevronRect(tab);
    const int cx = (r.left + r.right) / 2;
    const int cy = (r.top + r.bottom) / 2;

    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(hwnd_, &cursor);
    if (hoverChevron_ == tab && PtInRect(&r, cursor)) {
        vibrium::DrawHoverCircle(hdc, cx, cy, CHEVRON_SIZE + 8, 55);
    }
    vibrium::DrawTintedIcon(hdc,
        tabs_[tab].collapsed ? L"expand.png" : L"collapse.png",
        color, cx, cy, CHEVRON_SIZE);
}

void TabBar::PaintCollapsed(HDC hdc, int tab, COLORREF fill,
                            COLORREF foreground, COLORREF glyph) {
    const int H = GetBarHeight();
    PaintChevron(hdc, tab, glyph);
    const Group group = CollapsedGroup(tab);
    if (group.name.right <= 0) return;

    vibrium::DrawTintedIcon(hdc, L"split_screen.png", glyph,
                            group.iconX + 8, H / 2, 16);
    if (group.name.right > group.name.left) {
        SetTextColor(hdc, foreground);
        DrawFadedTitle(hdc, tabs_[tab].groupName, group.name, fill);
    }
    if (group.menu.right <= group.menu.left) return;

    const int mx = (group.menu.left + group.menu.right) / 2;
    if (!vibrium::DrawTintedIcon(hdc, L"3dots.png", glyph, mx, H / 2, 12)) {
        for (int dy = -4; dy <= 4; dy += 4) {
            const RECT dot{mx - 1, H / 2 + dy - 1, mx + 1, H / 2 + dy + 1};
            HBRUSH brush = CreateSolidBrush(glyph);
            FillRect(hdc, &dot, brush);
            DeleteObject(brush);
        }
    }
}

// 0 -> 1 while a split tab is collapsing or expanding.
float TabBar::MorphProgress(int index) const {
    const Tab& tab = tabs_[index];
    if (!tab.morphing) return 1.0f;
    const float t = std::min(1.0f,
        static_cast<float>(GetTickCount64() - tab.morphStart) / MORPH_DURATION);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

void TabBar::SetOnSegmentAction(SegmentCallback callback) {
    onSegment_ = std::move(callback);
}

RECT TabBar::GetSegmentScreenRect(int tab, int segment) const {
    RECT rect = GetSegmentRect(tab, segment);
    if (!hwnd_) return rect;
    POINT topLeft{rect.left, rect.top};
    POINT bottomRight{rect.right, rect.bottom};
    ClientToScreen(hwnd_, &topLeft);
    ClientToScreen(hwnd_, &bottomRight);
    return RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
}

bool TabBar::TabContains(int index, int x, int y) const {
    const int h = GetBarHeight();
    const int slant = vibrium::tabgeo::Slant(h);
    const RECT r = GetTabRect(index);
    const auto shape = vibrium::tabgeo::MakeShape(
        r.left, r.right - r.left, h, slant, vibrium::tabgeo::IsFlipped(index));
    return vibrium::tabgeo::Contains(shape,
        static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, h, slant);
}

LRESULT CALLBACK TabBar::WindowProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    TabBar* self = reinterpret_cast<TabBar*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (message == WM_NCCREATE) {
        auto* createData =
            reinterpret_cast<CREATESTRUCTW*>(lParam);

        self = static_cast<TabBar*>(
            createData->lpCreateParams);

        SetWindowLongPtrW(
            hwnd,
            GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(self));

        self->hwnd_ = hwnd;
    }

    if (self) {
        return self->HandleMessage(message, wParam, lParam);
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT TabBar::HandleMessage(
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd_, &ps);

        // Double-buffer so the antialiased shapes never flicker.
        RECT client{};
        GetClientRect(hwnd_, &client);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        Paint(mem);
        BitBlt(hdc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);

        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_TIMER:
        if (wParam == WIDTH_HOLD_TIMER) {
            KillTimer(hwnd_, WIDTH_HOLD_TIMER);
            if (heldWidth_ > 0) {
                // Find the width the tabs would have if nothing held them.
                const int from = heldWidth_;
                heldWidth_ = 0;
                releaseTo_ = CurrentTabWidth();
                releaseFrom_ = heldWidth_ = from;
                releaseStart_ = GetTickCount64();
                SetTimer(hwnd_, WIDTH_RELEASE_TIMER, 16, nullptr);
            }
            return 0;
        }
        if (wParam == WIDTH_RELEASE_TIMER) {
            const float t = std::min(1.0f,
                static_cast<float>(GetTickCount64() - releaseStart_) /
                    WIDTH_RELEASE_DURATION);
            const float eased = 1.0f - (1.0f - t) * (1.0f - t);
            heldWidth_ = releaseFrom_ +
                static_cast<int>((releaseTo_ - releaseFrom_) * eased);
            if (t >= 1.0f || releaseTo_ <= releaseFrom_) {
                heldWidth_ = 0;
                KillTimer(hwnd_, WIDTH_RELEASE_TIMER);
            }
            InvalidateRect(hwnd_, nullptr, TRUE);
            return 0;
        }
        if (wParam == HOVER_ANIMATION_TIMER) {
            InvalidateRect(hwnd_, nullptr, TRUE);
            if (hotButton_ == kNoButton ||
                GetTickCount64() - hotStart_ >= HOVER_DURATION) {
                KillTimer(hwnd_, HOVER_ANIMATION_TIMER);
            }
            return 0;
        }
        if (wParam == TAB_ANIMATION_TIMER) {
            const ULONGLONG now = GetTickCount64();
            int finishedClose = -1;
            bool animationsRemain = false;
            for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
                Tab& tab = tabs_[i];
                if (tab.morphing) {
                    if (now - tab.morphStart >= MORPH_DURATION) {
                        tab.morphing = false;
                    } else {
                        animationsRemain = true;
                    }
                }
                if (tab.opening) {
                    if (now - tab.animationStart >= TAB_OPEN_DURATION) {
                        tab.opening = false;
                    } else {
                        animationsRemain = true;
                    }
                }
                if (tab.closing) {
                    if (now - tab.animationStart >= TAB_CLOSE_DURATION) {
                        finishedClose = i;
                    } else {
                        animationsRemain = true;
                    }
                }
            }
            InvalidateRect(hwnd_, nullptr, TRUE);
            if (finishedClose >= 0) {
                closingTab_ = -1;
                tabs_[finishedClose].closing = false;
                if (onTabClosed_) onTabClosed_(finishedClose);
                animationsRemain = false;
                for (const Tab& tab : tabs_) {
                    if (tab.opening || tab.closing || tab.morphing) {
                        animationsRemain = true;
                        break;
                    }
                }
            }
            if (!animationsRemain) KillTimer(hwnd_, TAB_ANIMATION_TIMER);
            return 0;
        }
        break;

    case WM_MOUSEMOVE: {
        const int mx = GET_X_LPARAM(lParam);
        const int my = GET_Y_LPARAM(lParam);
        int hovered = -1;
        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            if (!tabs_[i].closing && TabContains(i, mx, my)) {
                hovered = i;
                break;
            }
        }
        if (!trackingMouse_) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
            if (TrackMouseEvent(&track)) trackingMouse_ = true;
        }
        const int hoveredSeg = hovered >= 0 &&
            IsSplit(hovered) && !tabs_[hovered].collapsed
                ? SegmentAt(hovered, mx, my) : -1;
        int chevron = -1;
        if (IsSplit(hovered)) {
            const RECT r = ChevronRect(hovered);
            if (PtInRect(&r, POINT{mx, my})) chevron = hovered;
        }
        SetHotButton(ButtonAt(hovered, hoveredSeg, mx, my));
        RECT bar{};
        GetClientRect(hwnd_, &bar);
        const int captionLeft =
            bar.right - CAPTION_BUTTON_WIDTH * CAPTION_BUTTON_COUNT;
        SetHoverCaption(mx >= captionLeft && mx < bar.right
            ? (mx - captionLeft) / CAPTION_BUTTON_WIDTH : -1);
        const bool segChanged =
            hoveredSeg != hoverSeg_ || chevron != hoverChevron_;
        hoverChevron_ = chevron;
        hoverSeg_ = hoveredSeg;
        if (hovered != hoverTab_) {
            hoverTab_ = hovered;
            if (onTabHover_) onTabHover_(hovered);
        }
        if (segChanged) InvalidateRect(hwnd_, nullptr, TRUE);
        break;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        SetHotButton(kNoButton);
        SetHoverCaption(-1);
        if (hoverSeg_ != -1 || hoverChevron_ != -1) {
            hoverSeg_ = -1;
            hoverChevron_ = -1;
            InvalidateRect(hwnd_, nullptr, TRUE);
        }
        if (hoverTab_ != -1) {
            hoverTab_ = -1;
            if (onTabHover_) onTabHover_(-1);
        }
        return 0;

    case WM_LBUTTONDOWN:
        HandleClick(
            GET_X_LPARAM(lParam),
            GET_Y_LPARAM(lParam));
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_SIZE:
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;

    case WM_NCDESTROY: {
        HWND oldWindow = hwnd_;

        SetWindowLongPtrW(oldWindow, GWLP_USERDATA, 0);
        hwnd_ = nullptr;

        return DefWindowProcW(
            oldWindow,
            message,
            wParam,
            lParam);
    }
    }

    return DefWindowProcW(hwnd_, message, wParam, lParam);
}

void TabBar::Paint(HDC hdc) {
    using namespace Gdiplus;
    namespace geo = vibrium::tabgeo;

    RECT client{};
    GetClientRect(hwnd_, &client);
    const int W = client.right;
    const int H = client.bottom;
    const int S = geo::Slant(H);
    const int count = static_cast<int>(tabs_.size());
    std::vector<int> tabLefts, tabWidths;
    int plusLeftUnused = 0;
    ComputePositions(tabLefts, tabWidths, plusLeftUnused);

    // Browser appearance is profile-controlled. Do not follow the Windows
    // system theme here; use the accent/theme selected by the user.
    const COLORREF accent = accentColor_;
    const bool light = vibrium::Theme::IsLight();
    const COLORREF base = light ? RGB(240, 240, 244) : RGB(0, 0, 0);
    const int strength = vibrium::Theme::tintStrength;
    const int barTint = std::clamp(8 + strength * 58 / 100, 8, 85);
    const int inactiveTint = light ? std::clamp(4 + strength * 44 / 100, 4, 72)
                                   : std::clamp(18 + strength * 60 / 100, 18, 85);
    const COLORREF barBg = BlendColor(base, accent, barTint);
    const COLORREF inactiveFill = BlendColor(base, accent, inactiveTint);
    const COLORREF glow = GlowColor(accent);
    const COLORREF inactiveEdge = BlendColor(inactiveFill, glow, 50);
    // The active tab shares the toolbar's colour so the two read as one surface.
    const COLORREF activeFill = vibrium::Theme::Tinted(RGB(18, 18, 20), 18);
    const COLORREF foreground = light ? RGB(28, 26, 38) : RGB(238, 238, 238);
    const COLORREF glyph = light ? RGB(48, 44, 62) : RGB(230, 230, 230);

    auto shapeOf = [&](int i) {
        const RECT r = GetTabRect(i);
        return geo::MakeShape(r.left, tabWidths[i], H, S, geo::IsFlipped(i));
    };

    // Outline along the top and the two slanted sides (no bottom edge),
    // inset so a thick pen stays inside the window and inside the tab.
    auto outline = [&](Graphics& g, const geo::TabShape& t, COLORREF c, float lw) {
        const float d = lw / 2.0f;
        const float k = d * 1.21f;   // 1 / cos(34 deg): horizontal inset
        auto xl = [&](float y) { return t.left + geo::EdgeOffset(t, y, H, S) + k; };
        auto xr = [&](float y) { return t.right - geo::EdgeOffset(t, y, H, S) - k; };
        PointF pts[4] = {
            {xl(static_cast<float>(H)), static_cast<float>(H)},
            {xl(d), d},
            {xr(d), d},
            {xr(static_cast<float>(H)), static_cast<float>(H)}};
        Pen pen(ToColor(c), lw);
        pen.SetLineJoin(LineJoinMiter);
        g.DrawLines(&pen, pts, 4);
    };

    auto fillShape = [&](Graphics& g, const geo::TabShape& t, COLORREF c) {
        PointF pts[4];
        for (int k = 0; k < 4; ++k) pts[k] = {t.poly[k].x, t.poly[k].y};
        SolidBrush brush(ToColor(c));
        g.FillPolygon(&brush, pts, 4);
    };

    RECT plus = GetNewTabRect();

    {
        Graphics g(hdc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);

        // 1. Darkened window bar (also behind the caption buttons).
        SolidBrush bar(ToColor(barBg));
        g.FillRectangle(&bar, 0, 0, W, H);

        // 2. Inactive tabs, thin outline.
        for (int i = 0; i < count; ++i) {
            if (i == activeTab_) continue;
            const auto t = shapeOf(i);
            fillShape(g, t, inactiveFill);
            outline(g, t, inactiveEdge, 1.0f);
        }

        // 3. Baseline across the whole bar, to both ends of the window.
        SolidBrush line(ToColor(glow));
        g.FillRectangle(&line, 0, H - BASELINE, W, BASELINE);

        // 4. Active tab on top: its fill covers the baseline beneath it so it
        //    merges with the page below; 2px accent outline around the rest.
        if (activeTab_ >= 0 && activeTab_ < count) {
            const auto t = shapeOf(activeTab_);
            fillShape(g, t, activeFill);
            outline(g, t, glow, 2.0f);
        }

        // 5. Floating rounded-square "+" button with a soft shadow.
        auto roundRect = [&](GraphicsPath& p, float x, float y, float w, float h, float r) {
            const float dd = r * 2;
            p.AddArc(x, y, dd, dd, 180, 90);
            p.AddArc(x + w - dd, y, dd, dd, 270, 90);
            p.AddArc(x + w - dd, y + h - dd, dd, dd, 0, 90);
            p.AddArc(x, y + h - dd, dd, dd, 90, 90);
            p.CloseFigure();
        };
        const float px = static_cast<float>(plus.left);
        const float py = static_cast<float>(plus.top);
        const float ps = static_cast<float>(NEW_TAB_SIZE);
        for (int i = 3; i >= 1; --i) {
            SolidBrush shadow(Color(static_cast<BYTE>(28 + i * 6), 0, 0, 0));
            GraphicsPath sp;
            roundRect(sp, px - i, py + 2 - i + 1, ps + 2 * i, ps + 2 * i, 9.0f + i);
            g.FillPath(&shadow, &sp);
        }
        GraphicsPath bp;
        roundRect(bp, px + 0.5f, py + 0.5f, ps - 1, ps - 1, 9.0f);
        SolidBrush plusFill(ToColor(activeFill));
        Pen plusPen(ToColor(glow), 1.0f);
        g.FillPath(&plusFill, &bp);
        g.DrawPath(&plusPen, &bp);
    }

    // Text, close glyphs and caption buttons use plain GDI on top.
    SetBkMode(hdc, TRANSPARENT);
    HFONT font = CreateFontW(
        18, 0, 0, 0, FW_SEMIBOLD,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
    HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, font));

    const int pad = S + 12;   // keeps content inside the slanted sides
    for (int i = 0; i < count; ++i) {
        // A split tab lists all its pages instead of one icon and title.
        if (IsSplit(i)) {
            const COLORREF fill = i == activeTab_ ? activeFill : inactiveFill;
            // While morphing, the new contents fade in and stay inside the
            // tab. (Five steps, so only a few tinted icons get cached.)
            const int shown = 20 * (1 + static_cast<int>(MorphProgress(i) * 4));
            const COLORREF text = BlendColor(fill, foreground, shown);
            const COLORREF icons = BlendColor(fill, glyph, shown);
            const RECT box = GetTabRect(i);
            const int saved = SaveDC(hdc);
            IntersectClipRect(hdc, box.left, box.top, box.right, box.bottom);
            SetTextColor(hdc, text);
            if (tabs_[i].collapsed) {
                PaintCollapsed(hdc, i, fill, text, icons);
            } else {
                PaintSegments(hdc, i, fill, text, icons, glow);
                PaintChevron(hdc, i, icons);
            }
            RestoreDC(hdc, saved);
            continue;
        }

        const RECT rect = GetTabRect(i);
        const bool roomy = (rect.right - rect.left) >= CLOSE_MIN_WIDTH;
        const bool showClose = roomy || i == activeTab_;
        // Narrow tabs (many tabs open) keep only a centred close button on
        // the active tab, like Chrome.
        const int closeX = roomy ? rect.right - pad - 9
                                 : (rect.left + rect.right) / 2;
        const int midY = H / 2;
        constexpr int iconSize = 18;
        const int iconX = rect.left + pad;
        const int iconY = (H - iconSize) / 2;

        // Draw the site's actual favicon when CEF has supplied one.
        // Otherwise use the tab's initial as a compact fallback.
        if (tabs_[i].iconBitmap) {
            // Bitmap(HBITMAP) throws the alpha channel away (transparent icons
            // get a black box), so wrap the DIB's own premultiplied pixels.
            DIBSECTION dib{};
            std::unique_ptr<Gdiplus::Bitmap> favicon;
            if (GetObjectW(tabs_[i].iconBitmap, sizeof(dib), &dib) == sizeof(dib) &&
                dib.dsBm.bmBits && dib.dsBm.bmBitsPixel == 32 &&
                dib.dsBmih.biHeight < 0) {
                favicon = std::make_unique<Gdiplus::Bitmap>(
                    dib.dsBm.bmWidth, dib.dsBm.bmHeight, dib.dsBm.bmWidthBytes,
                    PixelFormat32bppPARGB,
                    static_cast<BYTE*>(dib.dsBm.bmBits));
            } else {
                favicon = std::make_unique<Gdiplus::Bitmap>(
                    tabs_[i].iconBitmap, nullptr);
            }
            if (favicon->GetLastStatus() == Gdiplus::Ok) {
                Gdiplus::Graphics iconGraphics(hdc);
                iconGraphics.SetInterpolationMode(
                    Gdiplus::InterpolationModeHighQualityBicubic);
                iconGraphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                iconGraphics.DrawImage(
                    favicon.get(), iconX, iconY, iconSize, iconSize);
            }
        } else {
            Gdiplus::Graphics iconGraphics(hdc);
            iconGraphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::SolidBrush iconBrush(ToColor(glow));
            iconGraphics.FillEllipse(
                &iconBrush, iconX + 1, iconY + 1,
                iconSize - 2, iconSize - 2);

            HFONT fallbackFont = CreateFontW(
                10, 0, 0, 0, FW_BOLD,
                FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                L"Segoe UI");
            HGDIOBJ oldFallbackFont = SelectObject(hdc, fallbackFont);
            SetTextColor(hdc, foreground);
            RECT fallbackRect{
                iconX, iconY, iconX + iconSize, iconY + iconSize};
            DrawTextW(hdc, tabs_[i].iconText.c_str(), -1, &fallbackRect,
                DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            SelectObject(hdc, oldFallbackFont);
            DeleteObject(fallbackFont);
        }

        // Tabs in an isolated container get a small colour dot on the icon so two
        // accounts of the same site are easy to tell apart.
        if (tabs_[i].hasBadge) {
            Gdiplus::Graphics badgeGraphics(hdc);
            badgeGraphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            constexpr int dot = 9;
            const int dotX = iconX + iconSize - dot + 3;
            const int dotY = iconY + iconSize - dot + 3;
            Gdiplus::SolidBrush ring(Gdiplus::Color(255, 18, 18, 20));
            badgeGraphics.FillEllipse(&ring, dotX - 2, dotY - 2,
                                      dot + 4, dot + 4);
            Gdiplus::SolidBrush dotBrush(ToColor(tabs_[i].badgeColor));
            badgeGraphics.FillEllipse(&dotBrush, dotX, dotY, dot, dot);
        }

        SetTextColor(hdc, foreground);
        RECT titleRect{
            iconX + iconSize + 8, 0, closeX - 10, H};
        if (roomy && titleRect.right - titleRect.left >= 20) {
            DrawFadedTitle(hdc, tabs_[i].title, titleRect,
                i == activeTab_ ? activeFill : inactiveFill);
        }

        if (showClose) {
            PaintCloseHover(hdc, CloseButton(i, 0), closeX, midY);
            HPEN closePen = CreatePen(PS_SOLID, 1, glyph);
            HPEN oldClosePen = static_cast<HPEN>(SelectObject(hdc, closePen));
            MoveToEx(hdc, closeX - 4, midY - 4, nullptr);
            LineTo(hdc, closeX + 5, midY + 5);
            MoveToEx(hdc, closeX + 4, midY - 4, nullptr);
            LineTo(hdc, closeX - 5, midY + 5);
            SelectObject(hdc, oldClosePen);
            DeleteObject(closePen);
        }
    }

    // "+" glyph drawn as two strokes so it stays crisp and centred.
    PaintPlusHover(hdc, plus);
    {
        const int cx = (plus.left + plus.right) / 2;
        const int cy = (plus.top + plus.bottom) / 2;
        HPEN plusPen = CreatePen(PS_SOLID, 2, glyph);
        HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, plusPen));
        MoveToEx(hdc, cx - 6, cy, nullptr);
        LineTo(hdc, cx + 7, cy);
        MoveToEx(hdc, cx, cy - 6, nullptr);
        LineTo(hdc, cx, cy + 7);
        SelectObject(hdc, oldPen);
        DeleteObject(plusPen);
    }

    // Windows caption controls, vertically centred in the bar.
    const int captionStart = W - CAPTION_BUTTON_WIDTH * CAPTION_BUTTON_COUNT;
    const int centerY = H / 2;
    for (int button = 0; button < CAPTION_BUTTON_COUNT; ++button) {
        const int centerX = captionStart +
            button * CAPTION_BUTTON_WIDTH + CAPTION_BUTTON_WIDTH / 2;
        // Square fill under the pointed-at button: red for close.
        const bool hot = hoverCaption_ == button;
        const bool close = button == CAPTION_BUTTON_COUNT - 1;
        if (hot) {
            const RECT cell{centerX - CAPTION_BUTTON_WIDTH / 2, 0,
                            centerX + CAPTION_BUTTON_WIDTH / 2, H - 2};
            HBRUSH brush = CreateSolidBrush(close
                ? RGB(232, 17, 35)
                : BlendColor(GetPixel(hdc, cell.left + 1, cell.top + 1),
                             RGB(255, 255, 255), 16));
            FillRect(hdc, &cell, brush);
            DeleteObject(brush);
        }

        HPEN glyphPen = CreatePen(PS_SOLID, 1,
                                  hot && close ? RGB(255, 255, 255) : glyph);
        HGDIOBJ oldGlyphPen = SelectObject(hdc, glyphPen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));

        if (button == 0) {
            MoveToEx(hdc, centerX - 5, centerY + 1, nullptr);
            LineTo(hdc, centerX + 6, centerY + 1);
        } else if (button == 1) {
            if (IsZoomed(parent_)) {
                Rectangle(hdc, centerX - 3, centerY - 5, centerX + 6, centerY + 4);
                MoveToEx(hdc, centerX - 6, centerY - 2, nullptr);
                LineTo(hdc, centerX - 6, centerY + 7);
                LineTo(hdc, centerX + 3, centerY + 7);
            } else {
                Rectangle(hdc, centerX - 5, centerY - 5, centerX + 5, centerY + 5);
            }
        } else {
            MoveToEx(hdc, centerX - 5, centerY - 5, nullptr);
            LineTo(hdc, centerX + 6, centerY + 6);
            MoveToEx(hdc, centerX + 5, centerY - 5, nullptr);
            LineTo(hdc, centerX - 6, centerY + 6);
        }

        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldGlyphPen);
        DeleteObject(glyphPen);
    }

    SelectObject(hdc, oldFont);
    DeleteObject(font);
}

// Draws the pages of a split tab side by side, separated by thin bars. The
// section under the mouse shows its close and three-dot buttons.
void TabBar::PaintSegments(HDC hdc, int tab, COLORREF fill, COLORREF foreground,
                           COLORREF glyph, COLORREF glow) {
    const int H = GetBarHeight();
    const auto& segments = tabs_[tab].segments;
    const int count = static_cast<int>(segments.size());

    HFONT font = CreateFontW(
        17, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);

    const COLORREF muted = BlendColor(fill, foreground, 55);
    for (int k = 0; k < count; ++k) {
        const RECT seg = GetSegmentRect(tab, k);
        const Segment& page = segments[k];
        const bool hover = hoverTab_ == tab && hoverSeg_ == k;
        const bool focused = tab == activeTab_ && page.focused;

        const COLORREF behind = (hover || focused)
            ? BlendColor(fill, glow, hover ? 30 : 20) : fill;

        // Highlight for the section being used or pointed at.
        if (hover || focused) {
            const COLORREF pill = BlendColor(fill, glow, hover ? 30 : 20);
            HBRUSH brush = CreateSolidBrush(pill);
            HPEN pen = CreatePen(PS_SOLID, 1, pill);
            HGDIOBJ oldBrush = SelectObject(hdc, brush);
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            RoundRect(hdc, seg.left + 2, 6, seg.right - 2, H - 10, 10, 10);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(brush);
            DeleteObject(pen);
        }

        // The "|" between two pages.
        if (k > 0) {
            HPEN bar = CreatePen(PS_SOLID, 1, BlendColor(fill, glyph, 45));
            HGDIOBJ oldPen = SelectObject(hdc, bar);
            MoveToEx(hdc, seg.left, H / 2 - 10, nullptr);
            LineTo(hdc, seg.left, H / 2 + 11);
            SelectObject(hdc, oldPen);
            DeleteObject(bar);
        }

        // Icon.
        constexpr int iconSize = 16;
        const int iconX = seg.left + 9;
        const int iconY = (H - iconSize) / 2;
        if (page.empty) {
            HPEN ring = CreatePen(PS_SOLID, 1, muted);
            HGDIOBJ oldPen = SelectObject(hdc, ring);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Ellipse(hdc, iconX + 1, iconY + 1, iconX + iconSize - 1,
                    iconY + iconSize - 1);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(ring);
        } else if (page.icon) {
            vibrium::DrawFavicon(hdc, page.icon, iconX, iconY, iconSize);
        } else {
            HBRUSH dot = CreateSolidBrush(glow);
            HPEN pen = CreatePen(PS_SOLID, 1, glow);
            HGDIOBJ oldBrush = SelectObject(hdc, dot);
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            Ellipse(hdc, iconX + 2, iconY + 2, iconX + iconSize - 2,
                    iconY + iconSize - 2);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(dot);
            DeleteObject(pen);
        }

        const RECT closeRect = SegmentCloseRect(seg, H);
        const RECT menuRect = SegmentMenuRect(seg, H);

        // Title (shorter while the buttons are showing).
        const int titleRight = hover ? (page.empty ? closeRect.left : menuRect.left) - 4
                                     : seg.right - 8;
        RECT titleRect{iconX + iconSize + 7, 0, titleRight, H};
        if (titleRect.right - titleRect.left >= 20) {
            SetTextColor(hdc, page.empty ? muted : foreground);
            const std::wstring text = page.empty ? std::wstring(L"Empty")
                : (page.title.empty() ? std::wstring(L"New Tab") : page.title);
            DrawFadedTitle(hdc, text, titleRect, behind);
        }

        if (hover) {
            // Close (x).
            const int cx = (closeRect.left + closeRect.right) / 2;
            const int cy = (closeRect.top + closeRect.bottom) / 2;
            PaintCloseHover(hdc, CloseButton(tab, k), cx, cy);
            HPEN pen = CreatePen(PS_SOLID, 1, glyph);
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            MoveToEx(hdc, cx - 4, cy - 4, nullptr);
            LineTo(hdc, cx + 5, cy + 5);
            MoveToEx(hdc, cx + 4, cy - 4, nullptr);
            LineTo(hdc, cx - 5, cy + 5);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            // Three-dot menu (an empty section has nothing to offer).
            const int mx = (menuRect.left + menuRect.right) / 2;
            const int my = (menuRect.top + menuRect.bottom) / 2;
            if (page.empty) {
                // no menu
            } else if (!vibrium::DrawTintedIcon(hdc, L"3dots.png", glyph, mx, my, 12)) {
                HBRUSH brush = CreateSolidBrush(glyph);
                HPEN dotPen = CreatePen(PS_SOLID, 1, glyph);
                HGDIOBJ oldBrush = SelectObject(hdc, brush);
                HGDIOBJ oldDotPen = SelectObject(hdc, dotPen);
                for (int dy = -4; dy <= 4; dy += 4) {
                    Ellipse(hdc, mx - 1, my + dy - 1, mx + 2, my + dy + 2);
                }
                SelectObject(hdc, oldDotPen);
                SelectObject(hdc, oldBrush);
                DeleteObject(dotPen);
                DeleteObject(brush);
            }
        }
    }

    SelectObject(hdc, oldFont);
    DeleteObject(font);
}

void TabBar::HandleClick(int x, int y) {
    RECT client{};
    GetClientRect(hwnd_, &client);
    if (y < 0 || y >= client.bottom) {
        return;
    }

    const int captionStart = client.right -
        CAPTION_BUTTON_WIDTH * CAPTION_BUTTON_COUNT;
    if (x >= captionStart) {
        const int button = (x - captionStart) / CAPTION_BUTTON_WIDTH;
        SetHoverCaption(-1);  // the window may move from under the mouse
        if (button == 0) {
            SendMessageW(parent_, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        } else if (button == 1) {
            SendMessageW(parent_, WM_SYSCOMMAND,
                IsZoomed(parent_) ? SC_RESTORE : SC_MAXIMIZE, 0);
        } else if (button == 2) {
            SendMessageW(parent_, WM_SYSCOMMAND, SC_CLOSE, 0);
        }
        return;
    }

    const int slant = vibrium::tabgeo::Slant(client.bottom);
    const int pad = slant + 12;
    const int tabCount = static_cast<int>(tabs_.size());

    // Topmost first: the active tab is painted last, then later tabs sit
    // above earlier ones (matters once tabs overlap).
    std::vector<int> order;
    if (activeTab_ >= 0 && activeTab_ < tabCount) order.push_back(activeTab_);
    for (int i = tabCount - 1; i >= 0; --i) {
        if (i != activeTab_) order.push_back(i);
    }

    for (int i : order) {
        // Tabs are slanted, so hit-test the real polygon, not the box.
        if (!TabContains(i, x, y)) {
            continue;
        }

        // A split tab: its < / > button, then (collapsed) its menu or
        // (expanded) each page's own close and menu buttons.
        if (IsSplit(i)) {
            const POINT at{x, y};
            const RECT chevron = ChevronRect(i);
            if (PtInRect(&chevron, at)) {
                if (onSegment_) onSegment_(i, -1, SegmentAction::kToggleCollapse);
                return;
            }
            if (tabs_[i].collapsed) {
                const RECT menu = CollapsedGroup(i).menu;
                if (PtInRect(&menu, at)) {
                    if (onSegment_) onSegment_(i, -1, SegmentAction::kGroupMenu);
                    return;
                }
                activeTab_ = i;
                if (onTabSelected_) onTabSelected_(i);
                InvalidateRect(hwnd_, nullptr, TRUE);
                return;
            }
            const int segment = SegmentAt(i, x, y);
            if (segment >= 0) {
                const RECT seg = GetSegmentRect(i, segment);
                const RECT closeRect = SegmentCloseRect(seg, client.bottom);
                const RECT menuRect = SegmentMenuRect(seg, client.bottom);
                const POINT point{x, y};
                if (PtInRect(&closeRect, point)) {
                    if (onSegment_) onSegment_(i, segment, SegmentAction::kClose);
                    return;
                }
                if (!tabs_[i].segments[segment].empty &&
                    PtInRect(&menuRect, point)) {
                    if (onSegment_) onSegment_(i, segment, SegmentAction::kMenu);
                    return;
                }
            }
            activeTab_ = i;
            if (onTabSelected_) onTabSelected_(i);
            if (segment >= 0 && onSegment_) {
                onSegment_(i, segment, SegmentAction::kFocus);
            }
            InvalidateRect(hwnd_, nullptr, TRUE);
            return;
        }

        const RECT rect = GetTabRect(i);
        const bool roomy = (rect.right - rect.left) >= CLOSE_MIN_WIDTH;
        const bool showClose = roomy || i == activeTab_;
        const int closeX = roomy ? rect.right - pad - 9
                                 : (rect.left + rect.right) / 2;
        if (showClose && x >= closeX - 10 && x <= closeX + 10) {
            if (tabs_[i].closing || closingTab_ >= 0) return;
            tabs_[i].closing = true;
            tabs_[i].opening = false;
            tabs_[i].animationStart = GetTickCount64();
            closingTab_ = i;
            SetTimer(hwnd_, TAB_ANIMATION_TIMER, 16, nullptr);
            InvalidateRect(hwnd_, nullptr, TRUE);
            return;
        }

        activeTab_ = i;

        if (onTabSelected_) {
            onTabSelected_(i);
        }

        InvalidateRect(hwnd_, nullptr, TRUE);
        return;
    }

    const RECT plus = GetNewTabRect();
    if (x >= plus.left && x < plus.right && y >= plus.top && y < plus.bottom) {
        if (onNewTab_) {
            onNewTab_();
        }
        return;
    }

    // Empty tab-strip space acts as the draggable custom title bar.
    POINT screenPoint{x, y};
    ClientToScreen(hwnd_, &screenPoint);
    ReleaseCapture();
    SendMessageW(parent_, WM_NCLBUTTONDOWN, HTCAPTION,
        MAKELPARAM(screenPoint.x, screenPoint.y));
}