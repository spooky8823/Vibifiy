#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "tabbar_geometry.h"

#include <functional>
#include <string>
#include <vector>

class TabBar {
public:
    using TabCallback = std::function<void(int)>;

    // A split-screen tab lists every page it holds inside the tab, separated
    // by thin bars. One entry per pane.
    struct SegmentInfo {
        std::wstring title;
        HBITMAP icon = nullptr;  // not owned; the tab bar keeps its own copy
        bool empty = false;      // the pane has no page yet
        bool focused = false;    // the pane the user is working in
    };
    enum class SegmentAction {
        kFocus,  // the section was clicked (the tab has been selected)
        kClose,  // its x button
        kMenu,   // its three-dot button
        kToggleCollapse,  // the tab's < or > button (segment is -1)
        kGroupMenu,       // a collapsed tab's three-dot button (segment -1)
    };
    using SegmentCallback =
        std::function<void(int tab, int segment, SegmentAction action)>;

    TabBar() = default;
    ~TabBar();

    TabBar(const TabBar&) = delete;
    TabBar& operator=(const TabBar&) = delete;

    bool Create(
        HWND parent,
        HINSTANCE instance,
        int x,
        int y,
        int width,
        int height);

    void Resize(int x, int y, int width, int height);

    int AddTab(const std::wstring& title);
    void RemoveTab(int index);
    void SetActiveTab(int index);

    int GetActiveTab() const;
    int GetTabCount() const;

    void SetOnTabSelected(TabCallback callback);
    void SetOnTabClosed(TabCallback callback);
    void SetOnNewTab(std::function<void()> callback);
    // Called with the index of the tab under the mouse, and with -1 when the
    // mouse leaves the tab strip or moves onto empty space.
    void SetOnTabHover(std::function<void(int)> callback);
    // The tab's rectangle in screen coordinates.
    RECT GetTabScreenRect(int index) const;

    // Shows the pages of a split-screen tab inside the tab (fewer than two
    // entries turns the tab back into a normal one).
    void SetTabSegments(int index, const std::vector<SegmentInfo>& segments);
    // A split tab can be collapsed to the size of one tab, under one name.
    void SetTabGroup(int index, bool collapsed, const std::wstring& name);
    // Where a collapsed tab's menu opens, in screen coordinates.
    RECT GetGroupMenuScreenRect(int index) const;
    // Is the mouse really on this tab right now?
    bool CursorOnTab(int index) const;
    // Forgets the hovered tab, so that hovering it again is reported again.
    void ResetHover();
    void SetOnSegmentAction(SegmentCallback callback);
    // One section of a split tab, in screen coordinates.
    RECT GetSegmentScreenRect(int tab, int segment) const;
    void SetTabTitle(int index, const std::wstring& title);
    void SetTabIconText(int index, const std::wstring& text);
    void SetTabIconBitmap(int index, HBITMAP bitmap);
    // Small coloured dot on the tab's icon: marks a tab running in an isolated container.
    void SetTabBadge(int index, COLORREF color);
    void ClearTabBadge(int index);

    HWND GetHandle() const;
    static void SetAccentColor(COLORREF color);

private:
    struct Segment {
        std::wstring title;
        HBITMAP icon = nullptr;  // owned copy
        bool empty = false;
        bool focused = false;
    };

    struct Tab {
        std::wstring title;
        std::wstring iconText = L"•";
        HBITMAP iconBitmap = nullptr;
        bool hasBadge = false;
        COLORREF badgeColor = 0;
        ULONGLONG animationStart = 0;
        bool opening = false;
        bool closing = false;
        std::vector<Segment> segments;  // two or more: a split-screen tab
        bool collapsed = false;
        std::wstring groupName;
        bool morphing = false;  // collapsing or expanding
        float morphFrom = 1.0f;
        ULONGLONG morphStart = 0;
    };

    HWND hwnd_ = nullptr;
    HWND parent_ = nullptr;
    HINSTANCE instance_ = nullptr;

    std::vector<Tab> tabs_;
    int activeTab_ = -1;
    int closingTab_ = -1;

    bool IsSplit(int index) const;
    bool IsCollapsed(int index) const;
    RECT ChevronRect(int index) const;    // the < / > button of a split tab
    struct Group {  // contents of a collapsed tab; all zero when too narrow
        int iconX;
        RECT name;
        RECT menu;
    };
    Group CollapsedGroup(int index) const;
    float MorphProgress(int index) const;
    int hoverChevron_ = -1;

    // Round buttons with a hover animation: the "+", and every x.
    static constexpr int kNoButton = -1;
    static constexpr int kPlusButton = -2;
    static int CloseButton(int tab, int segment) { return tab * 16 + segment; }
    int ButtonAt(int tab, int segment, int x, int y) const;
    void SetHotButton(int button);
    float HoverProgress() const;
    void PaintCloseHover(HDC hdc, int button, int cx, int cy) const;
    void PaintPlusHover(HDC hdc, const RECT& plus) const;
    int CurrentTabWidth() const;
    void HoldWidth(int width);
    int heldWidth_ = 0;  // 0 = tabs are free to widen
    int releaseFrom_ = 0;
    int releaseTo_ = 0;
    ULONGLONG releaseStart_ = 0;
    int hotButton_ = kNoButton;
    void SetHoverCaption(int button);
    int hoverCaption_ = -1;  // 0 minimise, 1 maximise, 2 close
    ULONGLONG hotStart_ = 0;
    void PaintChevron(HDC hdc, int tab, COLORREF color) const;
    void PaintCollapsed(HDC hdc, int tab, COLORREF fill, COLORREF foreground,
                        COLORREF glyph);
    float GetTabAnimationScale(int index) const;

    TabCallback onTabSelected_;
    TabCallback onTabClosed_;
    std::function<void()> onNewTab_;
    std::function<void(int)> onTabHover_;
    SegmentCallback onSegment_;
    int hoverTab_ = -1;
    bool hoverMenu_ = false;  // on a split section's three dots
    int hoverSeg_ = -1;
    bool trackingMouse_ = false;

    static constexpr int TAB_MIN_WIDTH = 130;
    static constexpr int TAB_MAX_WIDTH = 300;
    static constexpr int NEW_TAB_WIDTH = 42;
    // A split tab is this much wider than a normal one for each extra page, so
    // every page of it gets close to a normal tab's width (2 pages: 1.9x,
    // 3 pages: 2.8x, 4 pages: 3.7x).
    static constexpr float SPLIT_TAB_EXTRA = 0.9f;

    static constexpr COLORREF COLOR_WINDOW_BG = RGB(30, 30, 32);
    static constexpr COLORREF COLOR_TAB = RGB(35, 35, 39);
    static constexpr COLORREF COLOR_ACTIVE = RGB(54, 54, 60);
    static constexpr COLORREF COLOR_HOVER = RGB(48, 48, 54);
    static COLORREF accentColor_;
    static constexpr COLORREF COLOR_TEXT = RGB(243, 238, 252);
    static constexpr COLORREF COLOR_MUTED = RGB(158, 158, 166);

    static LRESULT CALLBACK WindowProc(
        HWND hwnd,
        UINT message,
        WPARAM wParam,
        LPARAM lParam);

    LRESULT HandleMessage(
        UINT message,
        WPARAM wParam,
        LPARAM lParam);

    void Paint(HDC hdc);
    void HandleClick(int x, int y);

    float TabWeight(int index) const;      // width relative to a normal tab
    // Left edge and width of every tab, and where the "+" button goes.
    void ComputePositions(std::vector<int>& lefts, std::vector<int>& widths,
                          int& plusLeft) const;
    RECT GetTabRect(int index) const;      // bounding box of the slanted tab
    RECT GetSegmentRect(int tab, int segment) const;  // client coordinates
    int SegmentAt(int tab, int x, int y) const;       // -1 = none
    static void FreeSegments(Tab& tab);
    void PaintSegments(HDC hdc, int tab, COLORREF fill, COLORREF foreground,
                       COLORREF glyph, COLORREF glow);
    RECT GetNewTabRect() const;            // floating "+" button
    bool TabContains(int index, int x, int y) const;  // slanted hit-test
    int GetTabWidth() const;
    int GetBarHeight() const;
    vibrium::tabgeo::Layout GetLayout() const;   // tab spacing + "+" position
};