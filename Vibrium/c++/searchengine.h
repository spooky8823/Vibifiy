#pragma once

#include <windows.h>

#include <functional>
#include <vector>
#include <string>

class SearchEngine {
public:
    using NavigateCallback =
        std::function<void(const std::wstring&)>;
    using SettingsCallback = std::function<void()>;
    using NavigationCallback = std::function<void(int)>;

    bool Create(
        HWND parent,
        HINSTANCE instance,
        int x,
        int y,
        int width,
        int height);

    // Re-reads the toolbar colours (accent / "tint the interface" changed).
    void RefreshColours();
    void Resize(
        int x,
        int y,
        int width,
        int height);

    void SetText(const std::wstring& text);

    // Puts the caret in the address box (and selects its contents).
    void FocusAddress();
    std::wstring GetText() const;

    void SetOnNavigate(NavigateCallback callback);

    // Called when the settings (gear) button next to the address bar is
    // clicked.
    void SetOnSettings(SettingsCallback callback);
    // Entries of the three-dots menu.
    void SetOnHistory(SettingsCallback callback);
    void SetOnDownloads(SettingsCallback callback);
    void SetOnPasswords(SettingsCallback callback);

    // One row of the Isolation menu.
    struct IsolatedMenuEntry {
        enum class Kind {
            kNew,     // "New isolated container..." (plus)
            kOpen,    // open in a container (coloured dot) or the normal profile
            kManage,  // "Manage containers..." (opens Settings > Isolation)
            kInfo     // greyed hint, not clickable
        };
        Kind kind = Kind::kInfo;
        std::wstring label;
        COLORREF color = RGB(245, 245, 247);  // dot colour / glyph colour
        bool checked = false;  // draws a tick: the container in use right now
    };

    // The "Isolation" row of the three-dots menu expands to a submenu. `provider`
    // is asked for its rows every time the three-dots menu opens; `onChoice` is
    // called (after the menu closed) with the index of the row the user picked.
    using IsolatedMenuProvider = std::function<std::vector<IsolatedMenuEntry>()>;
    using IsolatedChoiceCallback = std::function<void(int index)>;
    void SetIsolatedMenu(IsolatedMenuProvider provider,
                         IsolatedChoiceCallback onChoice);

    // Shows an Isolation menu (same look as the three-dots menu) at
    // `screenAnchor`, or under the three-dots button when null. Returns the
    // index of the chosen entry, or -1 if the menu was dismissed.
    // `alignRight` makes the menu's right edge line up with `screenAnchor`.
    int ShowIsolatedMenu(const std::vector<IsolatedMenuEntry>& entries,
                         const POINT* screenAnchor, bool alignRight = false);

    // The container chip at the right end of the toolbar (left of the three
    // dots): a coloured dot and the name of the container in use, which opens
    // a dropdown when clicked. Until SetIsolationChip is called there is no chip.
    void SetIsolationChip(const std::wstring& label, COLORREF color);
    // `provider` supplies the dropdown's rows each time it opens; `onChoice`
    // gets the index of the picked row (after the dropdown closed).
    void SetChipMenu(IsolatedMenuProvider provider,
                     IsolatedChoiceCallback onChoice);
    void SetOnNavigation(NavigationCallback callback);

    // Download icon with a mini progress bar between the address pill and the
    // three-dots button. progress is 0-100, or -1 when the size is unknown.
    void SetDownloadIndicator(bool visible, int progress);
    void SetOnDownloadIndicator(SettingsCallback callback);

    // Split-screen button between the address pill and the three dots. The
    // callback opens the layout picker; SplitAnchorScreen() is where that
    // picker's top-right corner goes (screen coordinates). `active` draws the
    // icon in the accent colour while a split layout is on.
    void SetOnSplit(SettingsCallback callback);
    void SetSplitActive(bool active);
    // The bookmark icon inside the address pill. The callback gets the screen
    // point to open the edit box at.
    using SettingsAnchorCallback = std::function<void(POINT)>;
    void SetOnBookmark(SettingsAnchorCallback callback) {
        onBookmark_ = std::move(callback);
    }
    void SetBookmarkState(bool bookmarkable, bool bookmarked);
    int BookmarkCenterX() const;  // at the right end of the address pill
    POINT SplitAnchorScreen() const;

    // The ad-block button left of the split button: always red, with a badge
    // showing how many requests were blocked on the current website.
    void SetOnAdblock(SettingsCallback callback) {
        onAdblock_ = std::move(callback);
    }
    void SetAdblockCount(unsigned long long count);

    // Turns what the user typed into a page address: a web address is
    // completed (https:// added), anything else becomes a search. Empty input
    // gives an empty string.
    std::wstring ResolveInput(const std::wstring& text) const;

    void SetSearchProvider(const std::wstring& provider);

    void Navigate();

    HWND GetHandle() const;

private:
    static LRESULT CALLBACK WindowProc(
        HWND hwnd,
        UINT message,
        WPARAM wParam,
        LPARAM lParam);

    static LRESULT CALLBACK EditProc(
        HWND hwnd,
        UINT message,
        WPARAM wParam,
        LPARAM lParam);

    static std::wstring EncodeURL(const std::wstring& value);
    static bool LooksLikeURL(const std::wstring& value);
    static std::wstring NormalizeURL(const std::wstring& value);

    void Paint(HDC hdc);
    void LayoutControls();
    void ShowMoreMenu();
    RECT GearRect(const RECT& client) const;
    int RightReserve() const;
    bool PointInGear(int x, int y) const;

    // Container chip.
    RECT ChipRect(const RECT& client) const;
    int ChipSpace() const;  // chip width plus the gap before the next button
    bool PointInChip(int x, int y) const;
    void ShowChipMenu();
    std::wstring chipLabel_;
    COLORREF chipColor_ = RGB(150, 150, 158);
    int chipWidth_ = 0;       // 0 = no chip
    bool chipHot_ = false;
    bool chipOpen_ = false;
    IsolatedMenuProvider chipProvider_;
    IsolatedChoiceCallback onChipChoice_;

    HWND parent_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND addressEdit_ = nullptr;

    HINSTANCE instance_ = nullptr;
    WNDPROC originalEditProc_ = nullptr;

    HBRUSH editBrush_ = nullptr;
    HFONT font_ = nullptr;

    NavigateCallback onNavigate_;
    SettingsCallback onSettings_;
    SettingsCallback onHistory_;
    SettingsCallback onDownloads_;
    SettingsCallback onPasswords_;
    IsolatedMenuProvider isolatedProvider_;
    IsolatedChoiceCallback onIsolatedChoice_;
    NavigationCallback onNavigation_;

    std::wstring searchProvider_ =
        L"https://www.google.com/search?q=";

    int width_ = 0;
    int height_ = 0;

    // Connection state of the page whose URL is shown; drives the icon at
    // the left of the address pill.
    enum class Security { kNeutral, kSecure, kNotSecure };
    static Security ClassifyUrl(const std::wstring& url);
    void DrawSecurityIcon(HDC hdc, int cx, int cy) const;
    Security security_ = Security::kNeutral;

    bool editFocused_ = false;
    // Chrome-style circular hover highlight for the toolbar buttons.
    // Buttons 0-3 are back, home, reload, forward; 4 is the three-dots menu;
    // 5 is the download indicator (only present while it is visible); 6 is the
    // split-screen button.
    // 7 is the ad-block button.
    static constexpr int kButtonCount = 8;
    int HitButton(int x, int y) const;
    POINT ButtonCenter(int index, const RECT& client) const;
    void SetHot(int index);
    void StepHover();

    int hot_ = -1;            // button under the mouse (-1 = none)
    int pressed_ = -1;        // button with the mouse held down
    bool menuOpen_ = false;   // keeps the dots highlighted while the menu is up
    float hover_[kButtonCount] = {};  // 0..1 highlight amount per button
    bool trackingMouse_ = false;

    bool dlVisible_ = false;
    int dlProgress_ = -1;
    int dlPhase_ = 0;  // moves the bar when the size is unknown
    SettingsCallback onDownloadIndicator_;
    SettingsCallback onSplit_;
    bool splitActive_ = false;

    SettingsCallback onAdblock_;
    unsigned long long adblockCount_ = 0;

    SettingsAnchorCallback onBookmark_;
    bool bookmarkable_ = false;
    bool bookmarked_ = false;
};