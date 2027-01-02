#include "searchengine.h"
#include "smooth_gdi.h"
#include "theme.h"
#include "icon_util.h"

#include <algorithm>
using std::min;
using std::max;
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cwchar>
#include <iterator>
#include <map>
#include <memory>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kSearchEngineClass[] =
    L"VibriumSearchEngine";

constexpr int kAddressControlId = 1001;

// Toolbar colours: neutral dark, or a shade of the accent when Settings >
// Appearance > "Tint the interface" is on. Same shades as the settings page.
inline COLORREF Background() { return vibrium::Theme::Tinted(RGB(18, 18, 20), 18); }
inline COLORREF PillColor() { return vibrium::Theme::Tinted(RGB(35, 35, 39), 30); }
inline COLORREF PillBorder() { return vibrium::Theme::Tinted(RGB(68, 68, 74), 48); }
inline COLORREF TextColor() { return vibrium::Theme::IsLight() ? RGB(28, 26, 38) : RGB(245, 245, 247); }
inline COLORREF PlaceholderColor() { return vibrium::Theme::IsLight() ? RGB(110, 106, 126) : RGB(155, 155, 162); }

constexpr int kOuterPadding = 1;
constexpr int kNavigationWidth = 154;
// Security icon (lock / warning / info) sits inside the pill's left end and
// the URL text starts after it.
constexpr int kIconCenterX = kNavigationWidth + 21;
constexpr int kEditLeftInset = 38; // URL starts 38px inside the address pill
constexpr int kBookmarkRoom = 28;
constexpr int kEditLeft = kNavigationWidth + kEditLeftInset;
constexpr COLORREF kSecureColor = RGB(125, 205, 145);
constexpr COLORREF kNotSecureColor = RGB(245, 180, 60);
constexpr COLORREF kNeutralIconColor = RGB(170, 170, 178);
constexpr int kEditRightPadding = 1;

// Settings (gear) button, to the right of the address pill.
constexpr int kGearAreaWidth = 52;
constexpr int kGearSize = 32;
// Split-screen button, between the address pill and the three dots.
constexpr int kSplitAreaWidth = 36;
constexpr int kSplitIconSize = 22;
// Ad-block button, left of the split button. Red whatever the theme is.
constexpr int kAdblockAreaWidth = 38;
constexpr int kAdblockIconSize = 22;
constexpr COLORREF kAdblockRed = RGB(232, 54, 54);
inline COLORREF GearHoverFill() { return vibrium::Theme::Tinted(RGB(52, 52, 58), 40); }

constexpr int kNavIconSize = 22;     // back / home / forward PNGs
constexpr int kReloadIconSize = 16;  // refresh.png is 16x16: draw it 1:1
constexpr int kMoreIconSize = 22;    // three-dots PNG
// Container chip (dot + name + chevron) left of the three dots.
constexpr int kChipHeight = 30;
constexpr int kChipPad = 12;
constexpr int kChipDot = 11;
constexpr int kChipMaxText = 110;
constexpr int kChipGap = 6;
constexpr int kMenuWidth = 170;
constexpr int kMenuItemHeight = 36;
constexpr UINT kMenuSettingsId = 2001;
constexpr UINT kMenuHistoryId = 2002;
constexpr UINT kMenuDownloadsId = 2003;
constexpr UINT kMenuIsolatedId = 2004;
constexpr UINT kMenuPasswordsId = 2005;
// Rows of the Isolation menu are numbered from here.
constexpr UINT kIsolatedItemBase = 3000;
// itemData of the owner-drawn "Isolation" row that opens the submenu. A popup
// row's item id is its submenu handle (an arbitrary number), so this tag is
// what tells that row apart from the Isolation menu's own rows.
const wchar_t kIsolatedParentTag[] = L"isolation-submenu";
inline bool IsIsolatedParent(ULONG_PTR itemData) {
    return itemData == reinterpret_cast<ULONG_PTR>(kIsolatedParentTag);
}

// Hover circle behind each toolbar button (like Chrome's round highlight).
constexpr UINT_PTR kHoverTimer = 1;
constexpr UINT kHoverTimerMs = 15;
constexpr int kHoverDiameter = 32;
constexpr int kHoverHitRadius = 18;
constexpr int kHoverAlpha = 34;          // 0-255, white over the dark bar
constexpr int kHoverPressedAlpha = 62;
constexpr int kNavCenters[4] = {25, 61, 97, 133};

// Download indicator (icon + mini progress bar) right of the address pill.
constexpr int kIndicatorWidth = 40;
constexpr int kIndicatorBarWidth = 18;
constexpr UINT_PTR kIndicatorTimer = 2;
constexpr UINT kIndicatorTimerMs = 30;

// Draws icons\<name> tinted and centred on (cx, cy). Returns false if the
// file could not be loaded so the caller can draw a fallback.
bool DrawPngIcon(HDC hdc, const wchar_t* name, COLORREF tint,
                 int cx, int cy, int size) {
    return vibrium::DrawTintedIcon(hdc, name, tint, cx, cy, size);
}

std::wstring Trim(const std::wstring& value) {
    const size_t first =
        value.find_first_not_of(L" \t\r\n");

    if (first == std::wstring::npos) {
        return L"";
    }

    const size_t last =
        value.find_last_not_of(L" \t\r\n");

    return value.substr(first, last - first + 1);
}

bool StartsWith(
    const std::wstring& value,
    const std::wstring& prefix) {

    return value.size() >= prefix.size() &&
        value.compare(0, prefix.size(), prefix) == 0;
}

bool ContainsWhitespace(const std::wstring& value) {
    return value.find_first_of(L" \t\r\n") !=
        std::wstring::npos;
}

} // namespace

bool SearchEngine::Create(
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
    wc.lpszClassName = kSearchEngineClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;

    if (!RegisterClassExW(&wc) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    hwnd_ = CreateWindowExW(
        0,
        kSearchEngineClass,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
        x,
        y,
        width,
        height,
        parent_,
        nullptr,
        instance_,
        this);

    if (!hwnd_) {
        return false;
    }

    width_ = width;
    height_ = height;

    editBrush_ = CreateSolidBrush(PillColor());

    font_ = CreateFontW(
        18, 0, 0, 0,
        FW_SEMIBOLD,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");

    addressEdit_ = CreateWindowExW(
        0,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE |
        ES_AUTOHSCROLL |
        WS_TABSTOP,
        0,
        0,
        100,
        30,
        hwnd_,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(kAddressControlId)),
        instance_,
        nullptr);

    if (!addressEdit_) {
        return false;
    }

    SendMessageW(
        addressEdit_,
        WM_SETFONT,
        reinterpret_cast<WPARAM>(font_),
        TRUE);

    // Remove the EDIT control's default inner margins so the URL begins
    // exactly kEditLeftInset pixels inside the address pill's left edge.
    SendMessageW(
        addressEdit_,
        EM_SETMARGINS,
        EC_LEFTMARGIN | EC_RIGHTMARGIN,
        MAKELPARAM(0, 0));

    SetWindowLongPtrW(
        addressEdit_,
        GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(this));

    originalEditProc_ =
        reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(
                addressEdit_,
                GWLP_WNDPROC,
                reinterpret_cast<LONG_PTR>(EditProc)));

    LayoutControls();

    return true;
}

void SearchEngine::LayoutControls() {
    if (!addressEdit_) {
        return;
    }

    // Navigation controls live in their own strip to the left of the address
    // pill. Let the pill use all remaining horizontal space up to Settings.
    const int addressRight = std::max(kEditLeft + 50,
        width_ - kGearAreaWidth - kOuterPadding - RightReserve());
    const int editWidth = std::max(
        50, addressRight - kEditLeft - kEditRightPadding -
                (bookmarkable_ ? kBookmarkRoom : 0));

    // A single-line EDIT draws its text at the top of its client area, so make
    // the control exactly one text line tall and centre it vertically inside
    // the pill. That puts the URL in the middle of the pill's height instead of
    // hugging its top-left corner.
    int lineHeight = 20;
    if (HDC dc = GetDC(addressEdit_)) {
        HGDIOBJ oldFont = SelectObject(dc, font_);
        TEXTMETRICW tm{};
        if (GetTextMetricsW(dc, &tm)) {
            lineHeight = tm.tmHeight;
        }
        SelectObject(dc, oldFont);
        ReleaseDC(addressEdit_, dc);
    }
    const int editHeight = std::min(lineHeight, std::max(1, height_ - 2));
    const int editY = (height_ - editHeight) / 2;

    MoveWindow(
        addressEdit_,
        kEditLeft,
        editY,
        editWidth,
        editHeight,
        TRUE);
}

void SearchEngine::Resize(
    int x,
    int y,
    int width,
    int height) {

    width_ = width;
    height_ = height;

    if (!hwnd_) {
        return;
    }

    MoveWindow(hwnd_, x, y, width, height, TRUE);
    LayoutControls();

    InvalidateRect(hwnd_, nullptr, TRUE);
}

void SearchEngine::FocusAddress() {
    if (!addressEdit_) return;
    SetFocus(addressEdit_);
    SendMessageW(addressEdit_, EM_SETSEL, 0, -1);
}

SearchEngine::Security SearchEngine::ClassifyUrl(const std::wstring& url) {
    std::wstring lower;
    lower.reserve(url.size());
    for (wchar_t c : url) {
        lower.push_back(static_cast<wchar_t>(std::towlower(c)));
        if (lower.size() >= 8) break;
    }
    if (lower.rfind(L"https://", 0) == 0) return Security::kSecure;
    if (lower.rfind(L"http://", 0) == 0) return Security::kNotSecure;
    return Security::kNeutral;  // file://, about:, internal pages, empty
}

void SearchEngine::SetText(const std::wstring& text) {
    if (addressEdit_) {
        SetWindowTextW(addressEdit_, text.c_str());
    }

    const Security state = ClassifyUrl(text);
    if (state != security_) {
        security_ = state;
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

int SearchEngine::BookmarkCenterX() const {
    const int addressRight = std::max(kEditLeft + 50,
        width_ - kGearAreaWidth - kOuterPadding - RightReserve());
    return addressRight - 22;
}

void SearchEngine::SetBookmarkState(bool bookmarkable, bool bookmarked) {
    if (bookmarkable == bookmarkable_ && bookmarked == bookmarked_) return;
    const bool room = bookmarkable != bookmarkable_;
    bookmarkable_ = bookmarkable;
    bookmarked_ = bookmarked;
    if (room) LayoutControls();  // the URL gives up / takes back the space
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SearchEngine::DrawSecurityIcon(HDC hdc, int cx, int cy) const {
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));

    // secure.png / warning.png / info.png from the icons folder (tinted). The hand-drawn
    // versions below are only a fallback if the files are missing.
    if (security_ == Security::kSecure &&
        DrawPngIcon(hdc, L"secure.png", kSecureColor, cx, cy, 16)) {
        SelectObject(hdc, oldBrush);
        return;
    }
    if (security_ == Security::kNotSecure &&
        DrawPngIcon(hdc, L"warning.png", kNotSecureColor, cx, cy, 17)) {
        SelectObject(hdc, oldBrush);
        return;
    }
    if (security_ != Security::kSecure && security_ != Security::kNotSecure &&
        DrawPngIcon(hdc, L"info.png", kNeutralIconColor, cx, cy, 16)) {
        SelectObject(hdc, oldBrush);
        return;
    }

    if (security_ == Security::kSecure) {
        // Closed padlock.
        HPEN pen = CreatePen(PS_SOLID, 2, kSecureColor);
        HBRUSH fill = CreateSolidBrush(kSecureColor);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        MoveToEx(hdc, cx - 4, cy - 1, nullptr);
        vibrium::SmoothLineTo(hdc, cx - 4, cy - 4);
        Arc(hdc, cx - 4, cy - 8, cx + 4, cy, cx + 4, cy - 4, cx - 4, cy - 4);
        MoveToEx(hdc, cx + 4, cy - 4, nullptr);
        vibrium::SmoothLineTo(hdc, cx + 4, cy - 1);
        SelectObject(hdc, fill);
        vibrium::SmoothRoundRect(hdc, cx - 6, cy - 1, cx + 7, cy + 8, 3, 3);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
        DeleteObject(fill);
    } else if (security_ == Security::kNotSecure) {
        // Warning triangle with an exclamation mark.
        HPEN pen = CreatePen(PS_SOLID, 1, kNotSecureColor);
        HBRUSH fill = CreateSolidBrush(kNotSecureColor);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        SelectObject(hdc, fill);
        const POINT tri[3] = {{cx, cy - 8}, {cx + 8, cy + 7}, {cx - 8, cy + 7}};
        vibrium::SmoothPolygon(hdc, tri, 3);
        HPEN mark = CreatePen(PS_SOLID, 2, PillColor());
        SelectObject(hdc, mark);
        MoveToEx(hdc, cx, cy - 3, nullptr);
        vibrium::SmoothLineTo(hdc, cx, cy + 2);
        MoveToEx(hdc, cx, cy + 4, nullptr);
        vibrium::SmoothLineTo(hdc, cx, cy + 5);
        SelectObject(hdc, oldPen);
        DeleteObject(mark);
        DeleteObject(pen);
        DeleteObject(fill);
    } else {
        // Neutral info circle (local files and browser pages).
        HPEN pen = CreatePen(PS_SOLID, 2, kNeutralIconColor);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        vibrium::SmoothEllipse(hdc, cx - 7, cy - 7, cx + 8, cy + 8);
        MoveToEx(hdc, cx, cy - 4, nullptr);
        vibrium::SmoothLineTo(hdc, cx, cy - 3);
        MoveToEx(hdc, cx, cy, nullptr);
        vibrium::SmoothLineTo(hdc, cx, cy + 4);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }

    SelectObject(hdc, oldBrush);
}

std::wstring SearchEngine::GetText() const {
    if (!addressEdit_) {
        return L"";
    }

    const int length = GetWindowTextLengthW(addressEdit_);

    if (length <= 0) {
        return L"";
    }

    std::wstring text(length + 1, L'\0');

    GetWindowTextW(
        addressEdit_,
        text.data(),
        length + 1);

    text.resize(length);
    return text;
}

void SearchEngine::SetSearchProvider(
    const std::wstring& provider) {

    if (!provider.empty()) {
        searchProvider_ = provider;
    }
}

bool SearchEngine::LooksLikeURL(
    const std::wstring& value) {

    if (value.empty() || ContainsWhitespace(value)) {
        return false;
    }

    if (StartsWith(value, L"https://") ||
        StartsWith(value, L"http://") ||
        StartsWith(value, L"file://") ||
        StartsWith(value, L"vibrium://")) {
        return true;
    }

    if (StartsWith(value, L"localhost") ||
        StartsWith(value, L"127.0.0.1")) {
        return true;
    }

    return value.find(L'.') != std::wstring::npos;
}

std::wstring SearchEngine::NormalizeURL(
    const std::wstring& value) {

    if (StartsWith(value, L"https://") ||
        StartsWith(value, L"http://") ||
        StartsWith(value, L"file://") ||
        StartsWith(value, L"vibrium://")) {
        return value;
    }

    return L"https://" + value;
}

std::wstring SearchEngine::EncodeURL(
    const std::wstring& value) {

    if (value.empty()) {
        return L"";
    }

    const int utf8Length = WideCharToMultiByte(
        CP_UTF8,
        0,
        value.c_str(),
        -1,
        nullptr,
        0,
        nullptr,
        nullptr);

    if (utf8Length <= 0) {
        return L"";
    }

    std::vector<char> utf8(utf8Length);

    WideCharToMultiByte(
        CP_UTF8,
        0,
        value.c_str(),
        -1,
        utf8.data(),
        utf8Length,
        nullptr,
        nullptr);

    static constexpr wchar_t hex[] =
        L"0123456789ABCDEF";

    std::wstring encoded;

    for (int i = 0; i < utf8Length - 1; ++i) {
        const unsigned char ch =
            static_cast<unsigned char>(utf8[i]);

        const bool unreserved =
            (ch >= 'a' && ch <= 'z') ||
            (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' ||
            ch == '.' || ch == '~';

        if (unreserved) {
            encoded += static_cast<wchar_t>(ch);
        } else {
            encoded += L'%';
            encoded += hex[(ch >> 4) & 0x0F];
            encoded += hex[ch & 0x0F];
        }
    }

    return encoded;
}

void SearchEngine::Navigate() {
    if (!onNavigate_) {
        return;
    }

    const std::wstring input = Trim(GetText());

    if (input.empty()) {
        return;
    }

    const std::wstring destination =
        LooksLikeURL(input)
        ? NormalizeURL(input)
        : searchProvider_ + EncodeURL(input);

    onNavigate_(destination);
}

void SearchEngine::SetOnNavigate(
    NavigateCallback callback) {

    onNavigate_ = std::move(callback);
}

void SearchEngine::SetIsolatedMenu(IsolatedMenuProvider provider,
                                   IsolatedChoiceCallback onChoice) {
    isolatedProvider_ = std::move(provider);
    onIsolatedChoice_ = std::move(onChoice);
}

void SearchEngine::SetOnSettings(
    SettingsCallback callback) {
    onSettings_ = std::move(callback);
}

void SearchEngine::SetOnHistory(SettingsCallback callback) {
    onHistory_ = std::move(callback);
}

void SearchEngine::SetOnDownloads(SettingsCallback callback) {
    onDownloads_ = std::move(callback);
}

void SearchEngine::SetOnPasswords(SettingsCallback callback) {
    onPasswords_ = std::move(callback);
}

void SearchEngine::SetOnNavigation(NavigationCallback callback) {
    onNavigation_ = std::move(callback);
}

RECT SearchEngine::GearRect(const RECT& client) const {
    const int areaLeft = client.right - kGearAreaWidth;
    const int left = areaLeft + (kGearAreaWidth - kGearSize) / 2 - 2;
    const int top = (client.bottom - kGearSize) / 2;

    return RECT{left, top, left + kGearSize, top + kGearSize};
}

bool SearchEngine::PointInGear(int x, int y) const {
    if (!hwnd_) {
        return false;
    }

    RECT client{};
    GetClientRect(hwnd_, &client);

    const RECT gear = GearRect(client);
    const POINT point{x, y};

    return PtInRect(&gear, point) != FALSE;
}

POINT SearchEngine::ButtonCenter(int index, const RECT& client) const {
    if (index >= 0 && index < 4) {
        return POINT{kNavCenters[index], client.bottom / 2};
    }
    if (index == 5) {
        return POINT{client.right - kGearAreaWidth - kSplitAreaWidth -
                         kAdblockAreaWidth - ChipSpace() - kIndicatorWidth / 2 - 2,
                     client.bottom / 2};
    }
    if (index == 6) {
        return POINT{client.right - kGearAreaWidth - kSplitAreaWidth / 2,
                     client.bottom / 2};
    }
    if (index == 7) {
        return POINT{client.right - kGearAreaWidth - kSplitAreaWidth -
                         kAdblockAreaWidth / 2,
                     client.bottom / 2};
    }
    const RECT gear = GearRect(client);
    return POINT{(gear.left + gear.right) / 2, (gear.top + gear.bottom) / 2};
}

int SearchEngine::HitButton(int x, int y) const {
    if (!hwnd_) return -1;
    RECT client{};
    GetClientRect(hwnd_, &client);
    for (int i = 0; i < kButtonCount; ++i) {
        if (i == 5 && !dlVisible_) continue;
        const POINT c = ButtonCenter(i, client);
        const int dx = x - c.x;
        const int dy = y - c.y;
        if (dx * dx + dy * dy <= kHoverHitRadius * kHoverHitRadius) return i;
    }
    return -1;
}

void SearchEngine::SetHot(int index) {
    if (hot_ == index) return;
    hot_ = index;
    if (hwnd_) SetTimer(hwnd_, kHoverTimer, kHoverTimerMs, nullptr);
}

// Moves every button's highlight a step toward its target (fade in / out).
void SearchEngine::StepHover() {
    bool active = false;
    for (int i = 0; i < kButtonCount; ++i) {
        const float target = (i == hot_ || (i == 4 && menuOpen_)) ? 1.0f : 0.0f;
        const float diff = target - hover_[i];
        const float mag = std::fabs(diff);
        if (mag < 0.001f) {
            hover_[i] = target;
            continue;
        }
        const float step = std::min(mag, std::max(0.08f, mag * 0.30f));
        hover_[i] += diff > 0 ? step : -step;
        active = true;
    }
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (!active) KillTimer(hwnd_, kHoverTimer);
    }
}

int SearchEngine::RightReserve() const {
    return kSplitAreaWidth + kAdblockAreaWidth + (dlVisible_ ? kIndicatorWidth : 0) + ChipSpace();
}

int SearchEngine::ChipSpace() const {
    return chipWidth_ > 0 ? chipWidth_ + kChipGap : 0;
}

RECT SearchEngine::ChipRect(const RECT& client) const {
    const int right = client.right - kGearAreaWidth - kSplitAreaWidth -
                      kAdblockAreaWidth;
    const int top = (client.bottom - kChipHeight) / 2;
    return RECT{right - chipWidth_, top, right, top + kChipHeight};
}

bool SearchEngine::PointInChip(int x, int y) const {
    if (!hwnd_ || chipWidth_ <= 0) return false;
    RECT client{};
    GetClientRect(hwnd_, &client);
    const RECT chip = ChipRect(client);
    const POINT point{x, y};
    return PtInRect(&chip, point) != FALSE;
}

void SearchEngine::SetIsolationChip(const std::wstring& label, COLORREF color) {
    chipLabel_ = label;
    chipColor_ = color;
    int textWidth = static_cast<int>(label.size()) * 8;  // before a window exists
    if (hwnd_) {
        if (HDC dc = GetDC(hwnd_)) {
            HGDIOBJ oldFont = SelectObject(dc, font_);
            SIZE extent{};
            if (GetTextExtentPoint32W(dc, label.c_str(),
                                      static_cast<int>(label.size()), &extent)) {
                textWidth = extent.cx;
            }
            SelectObject(dc, oldFont);
            ReleaseDC(hwnd_, dc);
        }
    }
    // pad + dot + gap + text + gap + chevron + pad
    chipWidth_ = kChipPad + kChipDot + 8 + std::min(textWidth, kChipMaxText) +
                 10 + 10 + kChipPad;
    if (hwnd_) {
        LayoutControls();  // the address pill gives up / takes back the room
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void SearchEngine::SetChipMenu(IsolatedMenuProvider provider,
                               IsolatedChoiceCallback onChoice) {
    chipProvider_ = std::move(provider);
    onChipChoice_ = std::move(onChoice);
}

void SearchEngine::ShowChipMenu() {
    if (!hwnd_ || !chipProvider_) return;
    const std::vector<IsolatedMenuEntry> entries = chipProvider_();
    if (entries.empty()) return;

    RECT client{};
    GetClientRect(hwnd_, &client);
    const RECT chip = ChipRect(client);
    POINT anchor{chip.right, chip.bottom + 4};
    ClientToScreen(hwnd_, &anchor);

    chipOpen_ = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
    const int chosen = ShowIsolatedMenu(entries, &anchor, /*alignRight=*/true);
    chipOpen_ = false;
    InvalidateRect(hwnd_, nullptr, FALSE);

    if (chosen >= 0 && onChipChoice_) onChipChoice_(chosen);
}

void SearchEngine::SetOnDownloadIndicator(SettingsCallback callback) {
    onDownloadIndicator_ = std::move(callback);
}

void SearchEngine::SetOnSplit(SettingsCallback callback) {
    onSplit_ = std::move(callback);
}

void SearchEngine::SetAdblockCount(unsigned long long count) {
    if (adblockCount_ == count) return;
    adblockCount_ = count;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SearchEngine::SetSplitActive(bool active) {
    if (splitActive_ == active) return;
    splitActive_ = active;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

std::wstring SearchEngine::ResolveInput(const std::wstring& text) const {
    const std::wstring input = Trim(text);
    if (input.empty()) return L"";
    return LooksLikeURL(input) ? NormalizeURL(input)
                               : searchProvider_ + EncodeURL(input);
}

POINT SearchEngine::SplitAnchorScreen() const {
    POINT anchor{0, 0};
    if (!hwnd_) return anchor;
    RECT client{};
    GetClientRect(hwnd_, &client);
    anchor = POINT{client.right - 10, client.bottom + 4};
    ClientToScreen(hwnd_, &anchor);
    return anchor;
}

void SearchEngine::SetDownloadIndicator(bool visible, int progress) {
    const bool layoutChanged = visible != dlVisible_;
    if (!layoutChanged && progress == dlProgress_) return;

    dlVisible_ = visible;
    dlProgress_ = progress;
    if (!hwnd_) return;

    if (layoutChanged) {
        if (!visible && hot_ == 5) hot_ = -1;
        LayoutControls();  // the pill gives up / takes back the room
    }
    if (visible && progress < 0) {
        SetTimer(hwnd_, kIndicatorTimer, kIndicatorTimerMs, nullptr);
    } else {
        KillTimer(hwnd_, kIndicatorTimer);
    }
    InvalidateRect(hwnd_, nullptr, layoutChanged ? TRUE : FALSE);
}

void SearchEngine::RefreshColours() {
    if (editBrush_) DeleteObject(editBrush_);
    editBrush_ = CreateSolidBrush(PillColor());
    if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
}

HWND SearchEngine::GetHandle() const {
    return hwnd_;
}

void SearchEngine::Paint(HDC hdc) {
    RECT client{};
    GetClientRect(hwnd_, &client);

    HBRUSH background = CreateSolidBrush(Background());
    FillRect(hdc, &client, background);
    DeleteObject(background);

    // Keep navigation completely outside the address pill. The pill stretches
    // across the full remaining width, stopping only before the Settings gear.
    const int addressRight =
        client.right - kGearAreaWidth - kOuterPadding - RightReserve();

    RECT pill{
        kNavigationWidth,
        kOuterPadding,
        addressRight,
        client.bottom - kOuterPadding
    };

    HBRUSH pillBrush = CreateSolidBrush(PillColor());
    HPEN pillPen = CreatePen(
        PS_SOLID,
        editFocused_ ? 2 : 1,
        editFocused_ ? vibrium::Theme::Accent() : PillBorder());

    HGDIOBJ oldBrush = SelectObject(hdc, pillBrush);
    HGDIOBJ oldPen = SelectObject(hdc, pillPen);

    vibrium::SmoothRoundRect(
        hdc,
        pill.left,
        pill.top,
        pill.right,
        pill.bottom,
        client.bottom - 6,
        client.bottom - 6);

    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);

    DeleteObject(pillBrush);
    DeleteObject(pillPen);

    // Secure / not secure indicator inside the pill, left of the URL.
    DrawSecurityIcon(hdc, kIconCenterX, client.bottom / 2);
    if (bookmarkable_) {
        const int starX = BookmarkCenterX();
        if (!vibrium::DrawTintedIcon(hdc,
                bookmarked_ ? L"bookmarked.png" : L"bookmark.png",
                RGB(235, 235, 240), starX, client.bottom / 2, 18)) {
            // Icon file missing: a plain star keeps the button usable.
            RECT star{starX - 10, 0, starX + 10, client.bottom};
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(235, 235, 240));
            DrawTextW(hdc, bookmarked_ ? L"\u2605" : L"\u2606", -1, &star,
                      DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }
    }

    // Circular hover highlight behind each button (fades in and out).
    vibrium::EnsureGdiplus();
    {
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        for (int i = 0; i < kButtonCount; ++i) {
            if (hover_[i] <= 0.01f) continue;
            const int maxAlpha = (pressed_ == i) ? kHoverPressedAlpha : kHoverAlpha;
            const BYTE alpha = static_cast<BYTE>(maxAlpha * hover_[i]);
            const POINT c = ButtonCenter(i, client);
            Gdiplus::SolidBrush brush(Gdiplus::Color(alpha, 255, 255, 255));
            g.FillEllipse(&brush, c.x - kHoverDiameter / 2, c.y - kHoverDiameter / 2,
                          kHoverDiameter, kHoverDiameter);
        }
    }

    // Compact native navigation controls: back, home, reload and forward.
    const int cy = client.bottom / 2;
    const COLORREF navColor = vibrium::Theme::Accent();
    HPEN navPen = CreatePen(PS_SOLID, 2, navColor);
    HGDIOBJ oldNavPen = SelectObject(hdc, navPen);
    SetBkMode(hdc, TRANSPARENT);
    const int centers[] = {kNavCenters[0], kNavCenters[1], kNavCenters[2], kNavCenters[3]};
    // Back (backward.png).
    if (!DrawPngIcon(hdc, L"backward.png", navColor, centers[0], cy, kNavIconSize)) {
        MoveToEx(hdc, centers[0] + 5, cy - 6, nullptr); vibrium::SmoothLineTo(hdc, centers[0] - 2, cy); vibrium::SmoothLineTo(hdc, centers[0] + 5, cy + 6);
    }
    // Home (home.png).
    if (!DrawPngIcon(hdc, L"home.png", navColor, centers[1], cy, kNavIconSize)) {
        MoveToEx(hdc, centers[1] - 8, cy - 1, nullptr); vibrium::SmoothLineTo(hdc, centers[1], cy - 9); vibrium::SmoothLineTo(hdc, centers[1] + 8, cy - 1);
        vibrium::SmoothLineTo(hdc, centers[1] + 6, cy - 1); vibrium::SmoothLineTo(hdc, centers[1] + 6, cy + 8); vibrium::SmoothLineTo(hdc, centers[1] - 6, cy + 8); vibrium::SmoothLineTo(hdc, centers[1] - 6, cy - 1);
    }
    // Reload (refresh.png). It is a 16x16 image, so it is drawn 1:1 to stay crisp.
    if (!DrawPngIcon(hdc, L"refresh.png", navColor, centers[2], cy, kReloadIconSize)) {
        Arc(hdc, centers[2] - 7, cy - 7, centers[2] + 7, cy + 7, centers[2] + 7, cy, centers[2], cy - 7);
        MoveToEx(hdc, centers[2] + 1, cy - 8, nullptr); vibrium::SmoothLineTo(hdc, centers[2] + 7, cy - 8); vibrium::SmoothLineTo(hdc, centers[2] + 7, cy - 2);
    }
    // Forward (forward.png).
    if (!DrawPngIcon(hdc, L"forward.png", navColor, centers[3], cy, kNavIconSize)) {
        MoveToEx(hdc, centers[3] - 5, cy - 6, nullptr); vibrium::SmoothLineTo(hdc, centers[3] + 2, cy); vibrium::SmoothLineTo(hdc, centers[3] - 5, cy + 6);
    }
    SelectObject(hdc, oldNavPen);
    DeleteObject(navPen);

    // Download indicator: icon with a very small linear progress bar below.
    if (dlVisible_) {
        const POINT c = ButtonCenter(5, client);
        const COLORREF accent = vibrium::Theme::Accent();
        DrawPngIcon(hdc, L"download.png", accent, c.x, c.y - 4, 18);

        const int barLeft = c.x - kIndicatorBarWidth / 2;
        const int barTop = c.y + 9;
        const RECT track{barLeft, barTop, barLeft + kIndicatorBarWidth,
                         barTop + 2};
        HBRUSH trackBrush = CreateSolidBrush(RGB(70, 70, 78));
        FillRect(hdc, &track, trackBrush);
        DeleteObject(trackBrush);

        RECT fill = track;
        if (dlProgress_ >= 0) {
            fill.right = track.left +
                kIndicatorBarWidth * std::min(dlProgress_, 100) / 100;
        } else {
            const int segment = 7;
            const int span = kIndicatorBarWidth + segment;
            const int pos = (dlPhase_ % span) - segment;
            fill.left = std::max<LONG>(track.left, track.left + pos);
            fill.right = std::min<LONG>(track.right, track.left + pos + segment);
        }
        if (fill.right > fill.left) {
            HBRUSH fillBrush = CreateSolidBrush(accent);
            FillRect(hdc, &fill, fillBrush);
            DeleteObject(fillBrush);
        }
    }

    // Container chip: dot + name + chevron.
    if (chipWidth_ > 0) {
        const RECT chip = ChipRect(client);
        const bool lit = chipHot_ || chipOpen_;
        HBRUSH chipBrush = CreateSolidBrush(lit ? GearHoverFill() : PillColor());
        HPEN chipPen = CreatePen(PS_SOLID, 1, PillBorder());
        HGDIOBJ oldBrush = SelectObject(hdc, chipBrush);
        HGDIOBJ oldPen = SelectObject(hdc, chipPen);
        vibrium::SmoothRoundRect(hdc, chip.left, chip.top, chip.right, chip.bottom,
                  kChipHeight, kChipHeight);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(chipBrush);
        DeleteObject(chipPen);

        const int midY = (chip.top + chip.bottom) / 2;
        const int dotX = chip.left + kChipPad + kChipDot / 2;
        HBRUSH dotBrush = CreateSolidBrush(chipColor_);
        HPEN noPen = static_cast<HPEN>(GetStockObject(NULL_PEN));
        oldBrush = SelectObject(hdc, dotBrush);
        oldPen = SelectObject(hdc, noPen);
        vibrium::SmoothEllipse(hdc, dotX - kChipDot / 2, midY - kChipDot / 2,
                dotX + kChipDot / 2 + 1, midY + kChipDot / 2 + 1);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(dotBrush);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, TextColor());
        HGDIOBJ oldFont = SelectObject(hdc, font_);
        RECT textRect{chip.left + kChipPad + kChipDot + 8, chip.top,
                      chip.right - kChipPad - 20, chip.bottom};
        DrawTextW(hdc, chipLabel_.c_str(), -1, &textRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
        SelectObject(hdc, oldFont);

        HPEN arrowPen = CreatePen(PS_SOLID, 2, TextColor());
        oldPen = SelectObject(hdc, arrowPen);
        const int arrowX = chip.right - kChipPad - 5;
        MoveToEx(hdc, arrowX - 4, midY - 2, nullptr);
        vibrium::SmoothLineTo(hdc, arrowX, midY + 2);
        vibrium::SmoothLineTo(hdc, arrowX + 5, midY - 3);
        SelectObject(hdc, oldPen);
        DeleteObject(arrowPen);
    }

    // Ad-block button (adblock.png) and its count badge.
    {
        const POINT c = ButtonCenter(7, client);
        if (!DrawPngIcon(hdc, L"adblock.png", kAdblockRed, c.x, c.y,
                         kAdblockIconSize)) {
            HPEN pen = CreatePen(PS_SOLID, 2, kAdblockRed);
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            vibrium::SmoothEllipse(hdc, c.x - 9, c.y - 9, c.x + 10, c.y + 10);
            MoveToEx(hdc, c.x - 6, c.y - 6, nullptr);
            vibrium::SmoothLineTo(hdc, c.x + 6, c.y + 6);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }
        if (adblockCount_ > 0) {
            const std::wstring label = adblockCount_ > 999
                ? std::to_wstring(adblockCount_ / 1000) + L"k"
                : std::to_wstring(adblockCount_);
            // All GDI+, so both the pill and the digits are anti-aliased.
            Gdiplus::Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
            Gdiplus::Font font(L"Segoe UI", 12.0f, Gdiplus::FontStyleBold,
                               Gdiplus::UnitPixel);
            Gdiplus::StringFormat format(
                Gdiplus::StringFormat::GenericTypographic());
            format.SetAlignment(Gdiplus::StringAlignmentCenter);
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::RectF measured;
            g.MeasureString(label.c_str(), -1, &font, Gdiplus::PointF(0, 0),
                            &format, &measured);
            constexpr float h = 18.0f;  // a circle for one digit
            const float w = std::max(h, std::ceil(measured.Width) + 9.0f);
            const float x = c.x + kAdblockAreaWidth / 2.0f + 1.0f - w;
            const float y = std::min(static_cast<float>(c.y),
                                     client.bottom - h);
            Gdiplus::GraphicsPath pill;
            pill.AddArc(x, y, h, h, 90, 180);
            pill.AddArc(x + w - h, y, h, h, 270, 180);
            pill.CloseFigure();
            // A thin ring in the toolbar colour separates it from the icon.
            const COLORREF back = Background();
            Gdiplus::Pen ring(Gdiplus::Color(255, GetRValue(back),
                GetGValue(back), GetBValue(back)), 2.0f);
            g.DrawPath(&ring, &pill);
            Gdiplus::SolidBrush fill(Gdiplus::Color(255,
                GetRValue(kAdblockRed), GetGValue(kAdblockRed),
                GetBValue(kAdblockRed)));
            g.FillPath(&fill, &pill);
            Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
            g.DrawString(label.c_str(), -1, &font, Gdiplus::RectF(x, y, w, h),
                         &format, &white);
        }
    }

    // Split-screen button (split_screen.png): accent while a layout is on.
    {
        const POINT c = ButtonCenter(6, client);
        const COLORREF color =
            splitActive_ ? vibrium::Theme::Accent() : TextColor();
        if (!DrawPngIcon(hdc, L"split_screen.png", color, c.x, c.y,
                         kSplitIconSize)) {
            HPEN pen = CreatePen(PS_SOLID, 2, color);
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, c.x - 8, c.y - 7, c.x + 9, c.y + 8);
            MoveToEx(hdc, c.x, c.y - 7, nullptr);
            vibrium::SmoothLineTo(hdc, c.x, c.y + 8);
            MoveToEx(hdc, c.x - 8, c.y, nullptr);
            vibrium::SmoothLineTo(hdc, c.x + 9, c.y);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }
    }

    const RECT gear = GearRect(client);

    // "More" button: three dots (3dots.png) that open a small menu.
    const COLORREF dotsColor = TextColor();
    const int dotsX = (gear.left + gear.right) / 2;
    const int dotsY = (gear.top + gear.bottom) / 2;
    if (!DrawPngIcon(hdc, L"3dots.png", dotsColor, dotsX, dotsY, kMoreIconSize)) {
        HBRUSH dotBrush = CreateSolidBrush(dotsColor);
        HPEN dotPen = CreatePen(PS_SOLID, 1, dotsColor);
        HGDIOBJ ob = SelectObject(hdc, dotBrush);
        HGDIOBJ op = SelectObject(hdc, dotPen);
        for (int i = -1; i <= 1; ++i) {
            vibrium::SmoothEllipse(hdc, dotsX - 2, dotsY + i * 7 - 2, dotsX + 3, dotsY + i * 7 + 3);
        }
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(dotBrush);
        DeleteObject(dotPen);
    }
}

void SearchEngine::ShowMoreMenu() {
    if (!hwnd_) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    // Dark background behind the (owner-drawn) item.
    HBRUSH background = CreateSolidBrush(PillColor());
    MENUINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = background;
    SetMenuInfo(menu, &info);

    AppendMenuW(menu, MF_OWNERDRAW, kMenuPasswordsId, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW, kMenuHistoryId, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW, kMenuDownloadsId, nullptr);

    // "Isolation" expands to a submenu: the containers, "New isolated
    // container..." and "Manage containers...". The rows are fetched now and
    // must outlive the (modal) TrackPopupMenu call.
    std::vector<IsolatedMenuEntry> isolatedEntries;
    if (isolatedProvider_) isolatedEntries = isolatedProvider_();
    if (!isolatedEntries.empty()) {
        HMENU submenu = CreatePopupMenu();
        if (submenu) {
            MENUINFO subInfo{};
            subInfo.cbSize = sizeof(subInfo);
            subInfo.fMask = MIM_BACKGROUND;
            subInfo.hbrBack = background;
            SetMenuInfo(submenu, &subInfo);
            for (size_t i = 0; i < isolatedEntries.size(); ++i) {
                UINT flags = MF_OWNERDRAW;
                if (isolatedEntries[i].kind == IsolatedMenuEntry::Kind::kInfo) {
                    flags |= MF_GRAYED;
                }
                AppendMenuW(submenu, flags,
                            kIsolatedItemBase + static_cast<UINT>(i),
                            reinterpret_cast<LPCWSTR>(&isolatedEntries[i]));
            }
            // The popup row owns the submenu: DestroyMenu(menu) frees both.
            AppendMenuW(menu, MF_OWNERDRAW | MF_POPUP,
                        reinterpret_cast<UINT_PTR>(submenu),
                        kIsolatedParentTag);
        } else {
            AppendMenuW(menu, MF_OWNERDRAW, kMenuIsolatedId, nullptr);
        }
    } else {
        AppendMenuW(menu, MF_OWNERDRAW, kMenuIsolatedId, nullptr);
    }
    AppendMenuW(menu, MF_OWNERDRAW, kMenuSettingsId, nullptr);

    RECT client{};
    GetClientRect(hwnd_, &client);
    const RECT gear = GearRect(client);
    POINT anchor{gear.right, gear.bottom + 4};
    ClientToScreen(hwnd_, &anchor);

    menuOpen_ = true;
    SetTimer(hwnd_, kHoverTimer, kHoverTimerMs, nullptr);

    SetForegroundWindow(GetAncestor(hwnd_, GA_ROOT));
    const UINT chosen = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN | TPM_TOPALIGN,
        anchor.x, anchor.y, 0, hwnd_, nullptr);

    DestroyMenu(menu);
    DeleteObject(background);

    menuOpen_ = false;
    pressed_ = -1;
    hot_ = -1;
    SetTimer(hwnd_, kHoverTimer, kHoverTimerMs, nullptr);

    if (chosen == kMenuPasswordsId && onPasswords_) {
        onPasswords_();
    } else if (chosen == kMenuHistoryId && onHistory_) {
        onHistory_();
    } else if (chosen == kMenuDownloadsId && onDownloads_) {
        onDownloads_();
    } else if (chosen == kMenuIsolatedId && onIsolatedChoice_) {
        onIsolatedChoice_(-1);  // no submenu: the main window decides what to do
    } else if (chosen >= kIsolatedItemBase &&
               chosen < kIsolatedItemBase + isolatedEntries.size()) {
        if (onIsolatedChoice_) {
            onIsolatedChoice_(static_cast<int>(chosen - kIsolatedItemBase));
        }
    } else if (chosen == kMenuSettingsId && onSettings_) {
        onSettings_();
    }
}

int SearchEngine::ShowIsolatedMenu(
    const std::vector<IsolatedMenuEntry>& entries,
    const POINT* screenAnchor, bool alignRight) {

    if (!hwnd_ || entries.empty()) return -1;

    HMENU menu = CreatePopupMenu();
    if (!menu) return -1;

    HBRUSH background = CreateSolidBrush(PillColor());
    MENUINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = background;
    SetMenuInfo(menu, &info);

    // Owner-drawn rows: the entry itself travels as the item data, and stays
    // alive for the whole (modal) TrackPopupMenu call.
    for (size_t i = 0; i < entries.size(); ++i) {
        UINT flags = MF_OWNERDRAW;
        if (entries[i].kind == IsolatedMenuEntry::Kind::kInfo) {
            flags |= MF_GRAYED;
        }
        AppendMenuW(menu, flags,
                    kIsolatedItemBase + static_cast<UINT>(i),
                    reinterpret_cast<LPCWSTR>(&entries[i]));
    }

    POINT anchor{};
    UINT alignment = TPM_LEFTALIGN;
    if (screenAnchor) {
        anchor = *screenAnchor;
        if (alignRight) alignment = TPM_RIGHTALIGN;
    } else {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const RECT gear = GearRect(client);
        anchor = POINT{gear.right, gear.bottom + 4};
        ClientToScreen(hwnd_, &anchor);
        alignment = TPM_RIGHTALIGN;
    }

    menuOpen_ = true;
    SetTimer(hwnd_, kHoverTimer, kHoverTimerMs, nullptr);

    SetForegroundWindow(GetAncestor(hwnd_, GA_ROOT));
    const UINT chosen = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_TOPALIGN | alignment,
        anchor.x, anchor.y, 0, hwnd_, nullptr);

    DestroyMenu(menu);
    DeleteObject(background);

    menuOpen_ = false;
    pressed_ = -1;
    hot_ = -1;
    SetTimer(hwnd_, kHoverTimer, kHoverTimerMs, nullptr);

    if (chosen >= kIsolatedItemBase &&
        chosen < kIsolatedItemBase + entries.size()) {
        return static_cast<int>(chosen - kIsolatedItemBase);
    }
    return -1;
}

LRESULT CALLBACK SearchEngine::EditProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    auto* self = reinterpret_cast<SearchEngine*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (self) {
        if (message == WM_KEYDOWN && wParam == VK_RETURN) { self->Navigate(); return 0; }
        if (message == WM_KEYDOWN && wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }

        if (message == WM_SETFOCUS ||
            message == WM_KILLFOCUS) {

            self->editFocused_ = (message == WM_SETFOCUS);

            if (self->hwnd_) {
                InvalidateRect(self->hwnd_, nullptr, TRUE);
            }
        }

        if (self->originalEditProc_) {
            return CallWindowProcW(
                self->originalEditProc_,
                hwnd,
                message,
                wParam,
                lParam);
        }
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK SearchEngine::WindowProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    auto* self = reinterpret_cast<SearchEngine*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (message == WM_NCCREATE) {
        auto* create =
            reinterpret_cast<CREATESTRUCTW*>(lParam);

        self = static_cast<SearchEngine*>(
            create->lpCreateParams);

        SetWindowLongPtrW(
            hwnd,
            GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(self));

        self->hwnd_ = hwnd;
    }

    if (!self) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        // Draw off-screen first so the hover animation does not flicker.
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        if (mem && bmp) {
            HGDIOBJ oldBmp = SelectObject(mem, bmp);
            self->Paint(mem);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
        } else {
            self->Paint(hdc);
        }
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        HDC editDC = reinterpret_cast<HDC>(wParam);

        SetTextColor(editDC, TextColor());
        SetBkColor(editDC, PillColor());

        return reinterpret_cast<LRESULT>(self->editBrush_);
    }

    case WM_MEASUREITEM: {
        auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (item && item->CtlType == ODT_MENU) {
            item->itemWidth = kMenuWidth;
            item->itemHeight = kMenuItemHeight;
            if (IsIsolatedParent(item->itemData)) return TRUE;
            if (item->itemID >= kIsolatedItemBase && item->itemData) {
                // Rows carry container names: size the menu to the text.
                const auto* entry = reinterpret_cast<const IsolatedMenuEntry*>(
                    item->itemData);
                HDC measureDC = GetDC(hwnd);
                if (measureDC) {
                    HGDIOBJ oldFont = SelectObject(measureDC, self->font_);
                    SIZE extent{};
                    GetTextExtentPoint32W(
                        measureDC, entry->label.c_str(),
                        static_cast<int>(entry->label.size()), &extent);
                    SelectObject(measureDC, oldFont);
                    ReleaseDC(hwnd, measureDC);
                    const int wanted = 44 + extent.cx + 24 + 22;  // + room for the tick
                    item->itemWidth = static_cast<UINT>(
                        std::min(360, std::max(static_cast<int>(kMenuWidth),
                                               wanted)));
                }
            }
            return TRUE;
        }
        break;
    }

    case WM_DRAWITEM: {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (item && item->CtlType == ODT_MENU &&
            !IsIsolatedParent(item->itemData) &&
            item->itemID >= kIsolatedItemBase) {
            // A row of the Isolation submenu.
            const auto* entry =
                reinterpret_cast<const IsolatedMenuEntry*>(item->itemData);
            const bool selected =
                (item->itemState & ODS_SELECTED) != 0 &&
                (item->itemState & ODS_GRAYED) == 0;
            HBRUSH fill = CreateSolidBrush(selected ? GearHoverFill() : PillColor());
            FillRect(item->hDC, &item->rcItem, fill);
            DeleteObject(fill);
            if (!entry) return TRUE;

            const int glyphX = item->rcItem.left + 22;
            const int midY = (item->rcItem.top + item->rcItem.bottom) / 2;
            using Kind = IsolatedMenuEntry::Kind;
            if (entry->kind == Kind::kOpen) {
                HBRUSH dot = CreateSolidBrush(entry->color);
                HPEN noPen = static_cast<HPEN>(GetStockObject(NULL_PEN));
                HGDIOBJ oldBrush = SelectObject(item->hDC, dot);
                HGDIOBJ oldPen = SelectObject(item->hDC, noPen);
                vibrium::SmoothEllipse(item->hDC, glyphX - 5, midY - 5, glyphX + 6, midY + 6);
                SelectObject(item->hDC, oldBrush);
                SelectObject(item->hDC, oldPen);
                DeleteObject(dot);
            } else if (entry->kind == Kind::kNew ||
                       entry->kind == Kind::kManage) {
                HPEN pen = CreatePen(PS_SOLID, 2, entry->color);
                HGDIOBJ oldPen = SelectObject(item->hDC, pen);
                if (entry->kind == Kind::kNew) {  // plus
                    MoveToEx(item->hDC, glyphX - 5, midY, nullptr);
                    vibrium::SmoothLineTo(item->hDC, glyphX + 6, midY);
                    MoveToEx(item->hDC, glyphX, midY - 5, nullptr);
                    vibrium::SmoothLineTo(item->hDC, glyphX, midY + 6);
                } else {  // three lines: a list to manage
                    for (int dy = -4; dy <= 4; dy += 4) {
                        MoveToEx(item->hDC, glyphX - 5, midY + dy, nullptr);
                        vibrium::SmoothLineTo(item->hDC, glyphX + 6, midY + dy);
                    }
                }
                SelectObject(item->hDC, oldPen);
                DeleteObject(pen);
            }

            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, entry->kind == Kind::kInfo
                                        ? RGB(150, 150, 158)
                                        : TextColor());
            HGDIOBJ oldFont = SelectObject(item->hDC, self->font_);
            RECT textRect = item->rcItem;
            textRect.left += 44;
            textRect.right -= 12;
            DrawTextW(item->hDC, entry->label.c_str(), -1, &textRect,
                      DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX |
                      DT_END_ELLIPSIS);
            SelectObject(item->hDC, oldFont);
            if (entry->checked) {  // the container in use right now
                HPEN tick = CreatePen(PS_SOLID, 2, TextColor());
                HGDIOBJ oldTick = SelectObject(item->hDC, tick);
                const int tickX = item->rcItem.right - 20;
                MoveToEx(item->hDC, tickX - 5, midY, nullptr);
                vibrium::SmoothLineTo(item->hDC, tickX - 1, midY + 4);
                vibrium::SmoothLineTo(item->hDC, tickX + 6, midY - 4);
                SelectObject(item->hDC, oldTick);
                DeleteObject(tick);
            }
            return TRUE;
        }

        if (item && item->CtlType == ODT_MENU) {
            const bool selected = (item->itemState & ODS_SELECTED) != 0;
            HBRUSH fill = CreateSolidBrush(selected ? GearHoverFill() : PillColor());
            FillRect(item->hDC, &item->rcItem, fill);
            DeleteObject(fill);

            const wchar_t* iconName = L"settings.png";
            const wchar_t* label = L"Settings";
            if (item->itemID == kMenuPasswordsId) {
                iconName = L"secure.png";
                label = L"Passwords";
            } else if (item->itemID == kMenuHistoryId) {
                iconName = L"history.png";
                label = L"History";
            } else if (item->itemID == kMenuDownloadsId) {
                iconName = L"download.png";
                label = L"Downloads";
            } else if (item->itemID == kMenuIsolatedId ||
                       IsIsolatedParent(item->itemData)) {
                iconName = L"isolated.png";
                label = L"Isolation";
            }

            const int midY = (item->rcItem.top + item->rcItem.bottom) / 2;
            DrawPngIcon(item->hDC, iconName, TextColor(),
                        item->rcItem.left + 22, midY, 18);
            if (IsIsolatedParent(item->itemData)) {
                // Chevron: this row expands to the container list.
                HPEN pen = CreatePen(PS_SOLID, 2, TextColor());
                HGDIOBJ oldPen = SelectObject(item->hDC, pen);
                const int cx = item->rcItem.right - 18;
                MoveToEx(item->hDC, cx - 3, midY - 5, nullptr);
                vibrium::SmoothLineTo(item->hDC, cx + 2, midY);
                vibrium::SmoothLineTo(item->hDC, cx - 3, midY + 5);
                SelectObject(item->hDC, oldPen);
                DeleteObject(pen);
            }

            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, TextColor());
            HGDIOBJ oldFont = SelectObject(item->hDC, self->font_);
            RECT textRect = item->rcItem;
            textRect.left += 44;
            DrawTextW(item->hDC, label, -1, &textRect,
                      DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            SelectObject(item->hDC, oldFont);
            return TRUE;
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        const int x = static_cast<short>(LOWORD(lParam));
        const int y = static_cast<short>(HIWORD(lParam));

        if (self->bookmarkable_ && self->onBookmark_ &&
            x >= self->BookmarkCenterX() - 13 &&
            x <= self->BookmarkCenterX() + 13) {
            // The box hangs below the icon, right edges roughly lined up.
            POINT at{self->BookmarkCenterX() - 320, self->height_};
            ClientToScreen(hwnd, &at);
            self->onBookmark_(at);
            return 0;
        }

        if (self->PointInChip(x, y)) {
            self->ShowChipMenu();
            return 0;
        }

        const int button = self->HitButton(x, y);
        if (button >= 0) {
            self->pressed_ = button;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (button == 4) {
                // Three dots: open the small menu (currently just Settings).
                self->ShowMoreMenu();
            } else if (button == 5) {
                if (self->onDownloadIndicator_) self->onDownloadIndicator_();
            } else if (button == 6) {
                if (self->onSplit_) self->onSplit_();
            } else if (button == 7) {
                if (self->onAdblock_) self->onAdblock_();
            } else if (self->onNavigation_) {
                self->onNavigation_(button);
            }
            return 0;
        }

        // The edit is now only one line tall, so clicks on the rest of the
        // pill should still focus the address box.
        if (x >= kNavigationWidth) {
            SetFocus(self->addressEdit_);
            return 0;
        }

        break;
    }

    case WM_MOUSEMOVE: {
        {
            const bool overChip = self->PointInChip(
                static_cast<short>(LOWORD(lParam)),
                static_cast<short>(HIWORD(lParam)));
            if (overChip != self->chipHot_) {
                self->chipHot_ = overChip;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        self->SetHot(self->HitButton(
            static_cast<short>(LOWORD(lParam)),
            static_cast<short>(HIWORD(lParam))));

        if (!self->trackingMouse_) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;

            if (TrackMouseEvent(&track)) {
                self->trackingMouse_ = true;
            }
        }

        break;
    }

    case WM_MOUSELEAVE:
        self->trackingMouse_ = false;
        if (self->chipHot_) {
            self->chipHot_ = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }

        self->pressed_ = -1;
        self->SetHot(-1);
        return 0;

    case WM_LBUTTONUP:
        if (self->pressed_ != -1) {
            self->pressed_ = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;

    case WM_TIMER:
        if (wParam == kHoverTimer) {
            self->StepHover();
            return 0;
        }
        if (wParam == kIndicatorTimer) {
            self->dlPhase_ += 2;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && self->hot_ >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }

        break;

    case WM_ERASEBKGND:
        return 1;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->hwnd_ = nullptr;
        break;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}