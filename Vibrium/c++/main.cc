#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <unknwn.h>
#include <objidl.h>
#include <shobjidl.h>
#include <gdiplus.h>

// Common-controls macros collide with identically named CEF DOM methods.
#ifdef GetNextSibling
#undef GetNextSibling
#endif
#ifdef GetFirstChild
#undef GetFirstChild
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "include/cef_app.h"
#include "smooth_gdi.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_display_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_focus_handler.h"
#include "include/cef_audio_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_request_context.h"

#include "diagnostics.h"
#include "profile_picker.h"
#include "profile_storage.h"
#include "tabbar.h"
#include "bookmarks.h"
#include "searchengine.h"
#include "split_chooser.h"
#include "split_corner.h"
#include "split_hover.h"
#include "split_layout.h"
#include "split_menu.h"
#include "split_view.h"
#include "settings_page.h"
#include "history.h"
#include "downloads.h"
#include "passwords.h"
#include "update_launcher.h"
#include "accent_icon.h"
#include "resource.h"
#include "theme.h"
#include "memory_profile.h"
#include "isolated_containers.h"
#include "isolated_contexts.h"
#include "isolation_hooks.h"
#include "newtab_state.h"
#include "picture_cache.h"
#include "name_prompt.h"
#include "adblock/adblock_service.h"
#include "adblock/adblock_sitestats.h"
#include "adblock_popup.h"
#include "adblock/request_policy.h"
#include "adblock/scriptlet_engine.h"
#include <cwctype>
#include <cstdio>
#include <iostream>
#include "selftest.h"
#include "include/cef_load_handler.h"
#include "include/cef_image.h"
#include "include/cef_urlrequest.h"


namespace vibrium {

constexpr wchar_t kWindowClass[] = L"VibriumMainWindow";
constexpr wchar_t kWindowTitle[] = L"Vibrium";

constexpr UINT_PTR kMemoryTimer = 1;
constexpr UINT_PTR kSelfTestTimer = 2;
constexpr UINT_PTR kDownloadIndicatorTimer = 3;
constexpr UINT_PTR kPasswordPromptTimer = 9;
constexpr UINT_PTR kSplitHoverTimer = 10;
constexpr UINT_PTR kSplitHoverHideTimer = 11;
constexpr UINT_PTR kSplitCornerTimer = 12;
constexpr UINT_PTR kAdblockTimer = 13;  // live badge and panel numbers
// How long the mouse must rest in a page pane's top-right corner before the
// close / menu controls appear, so they do not cover the page's own buttons.
constexpr ULONGLONG kSplitCornerDwellMs = 1500;
// Size of the corner area that counts as resting there. Bigger than the
// controls themselves, so nobody has to hold the mouse on an invisible dot.
constexpr int kSplitCornerZone = 80;
constexpr UINT kFinalizeShutdownMessage = WM_APP + 1;
// Posted by BrowserClient when a page asks for a new window/tab. lParam is
// an OpenTabRequest* (owned by the receiver).
constexpr UINT kOpenTabMessage = WM_APP + 2;
// Posted when a download ended so hidden browsers kept alive for it can go.
constexpr UINT kReapRetiredMessage = WM_APP + 3;
// wParam = tab id: close a blank tab that only existed to start a download.
constexpr UINT kCloseTabMessage = WM_APP + 4;
// lParam = isolated-picker action URL from the built-in new-tab page.
constexpr UINT kIsolatedActionMessage = WM_APP + 6;
class MainWindow;
constexpr ULONG_PTR kNewWindowCopyData = 0x56494252; // 'VIBR'
extern int gMainWindowCount;
extern std::vector<std::unique_ptr<MainWindow>> gSecondaryWindows;
// Custom context-menu command (must be >= MENU_ID_USER_FIRST).
constexpr int kMenuOpenLinkInNewTab = MENU_ID_USER_FIRST + 1;
constexpr int kMenuOpenImageInNewTab = MENU_ID_USER_FIRST + 2;

// A closed tab's browser, kept alive (hidden) because a download it started
// is still running: CEF cancels a download when its browser is destroyed.
struct RetiredBrowser {
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefClient> client;
    int id = 0;
    bool closing = false;
};

// Chrome's built-in download bubble (the "Canceled" box on the left) is
// controlled by this preference. Vibrium draws its own panel instead. The
// request context is only ready once a browser exists, so keep trying until
// the preference is accepted.
void SuppressChromeDownloadBubble(CefRefPtr<CefBrowser> browser) {
    static bool done = false;
    if (done || !browser) return;

    CefRefPtr<CefRequestContext> context =
        browser->GetHost()->GetRequestContext();
    if (!context) return;

    CefRefPtr<CefValue> off = CefValue::Create();
    off->SetBool(false);
    CefString error;
    if (context->SetPreference("download_bubble.partial_view_enabled", off,
                               error)) {
        done = true;
    }
}

// Chrome draws its own "Save password?" bubble from inside Chromium, where it
// cannot be restyled. Vibrium has its own password manager (passwords.h), so
// Chrome's password manager and its prompts are switched off for every
// request context (the profile's and each isolated container's). Each browser
// asks again because a context only accepts preferences once it is ready.
void SuppressChromePasswordPrompt(CefRefPtr<CefBrowser> browser) {
    if (!browser) return;
    CefRefPtr<CefRequestContext> context =
        browser->GetHost()->GetRequestContext();
    if (!context) return;

    for (const char* name :
         {"credentials_enable_service", "profile.password_manager_enabled",
          "profile.password_manager_leak_detection",
          "password_manager.passkeys_enabled"}) {
        CefRefPtr<CefValue> off = CefValue::Create();
        off->SetBool(false);
        CefString error;
        context->SetPreference(name, off, error);  // unknown names are ignored
    }
}

struct OpenTabRequest {
    std::wstring url;
    bool activate = true;
    std::string containerId;  // empty = the profile's own storage
};


constexpr UINT kMemoryCheckInterval = 15000;
// How long a background tab may idle before its page is released is chosen
// from the machine's RAM: see UnloadTimeoutMs() in memory_profile.h.

constexpr int kTabBarHeight = 46;
constexpr int kTabBarClientOverlap = 9;
constexpr int kCaptionButtonsWidth = 138;
constexpr int kSearchBarTop = kTabBarHeight + 1;
constexpr int kSearchBarHeight = 44;  // the pill now fills the bar (was 47, 52 before that)
constexpr int kBrowserTop = kSearchBarTop + kSearchBarHeight;
// Exact gap, in pixels, between the bottom edge of the tab strip and the top
// edge of the address pill.
constexpr int kTabToAddressGap = 2;
// The address pill is drawn this many pixels inside the search bar window
// (must match kOuterPadding in searchengine.cc).
constexpr int kAddressPillInset = 1;

class MainWindow;

// ------------------------------------------------------------
// CEF application
// ------------------------------------------------------------

// Runs in the browser process and in every renderer. The renderer half
// exposes window.cefQuery to page scripts so the cosmetic content script can
// ask the browser for generic class/id selectors (see adblock/
// adblock_cosmetic_router.h).
class VibriumApp final
    : public CefApp,
      public CefBrowserProcessHandler,
      public CefRenderProcessHandler {
public:
    // Command-line switch that tells child processes where the filter lists
    // and resources.json are, so a renderer can build its scriptlet engine.
    static constexpr char kScriptletDirSwitch[] = "vibrium-scriptlet-dir";
    // Full path of the ad-block policy file (on/off switches, allowlist), so
    // a renderer can follow changes made on the settings page.
    static constexpr char kPolicyFileSwitch[] = "vibrium-policy-file";
    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
        return this;
    }

    CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override {
        return this;
    }

    // Browser process: runs before CEF parses its command line. Vibrium draws
    // its own download panel, so switch off Chrome's built-in download UI.
    void OnBeforeCommandLineProcessing(
        const CefString& process_type,
        CefRefPtr<CefCommandLine> command_line) override {
        if (!process_type.empty() || !command_line) return;
        const bool lowMemory =
            CurrentMemoryProfile() == MemoryProfile::kLowMemory;

        // ---- Features to switch off --------------------------------------
        std::string features =
            command_line->GetSwitchValue("disable-features").ToString();
        auto disableFeature = [&features](const char* feature) {
            const std::string padded = "," + features + ",";
            if (padded.find(std::string(",") + feature + ",") !=
                std::string::npos) {
                return;
            }
            if (!features.empty()) features += ",";
            features += feature;
        };

        // Vibrium draws its own download panel.
        disableFeature("DownloadBubble");
        disableFeature("DownloadBubbleV2");

        // Background services Vibrium has no UI for. Each of these keeps a
        // model, a cache or a network client alive in every process.
        for (const char* feature :
             {"Translate", "MediaRouter", "OptimizationHints",
              "OptimizationHintsFetching", "OptimizationGuideModelDownloading",
              "OptimizationTargetPrediction", "AutofillServerCommunication",
              "CertificateTransparencyComponentUpdater",
              "PrivacySandboxSettings4"}) {
            disableFeature(feature);
        }

        if (lowMemory) {
            // One renderer per site instead of one per origin/iframe, and no
            // cache of whole pages kept alive for the Back button. This is a
            // deliberate memory-for-isolation trade on low-RAM machines;
            // --vibrium-memory-profile=standard turns it off.
            disableFeature("IsolateOrigins");
            disableFeature("site-per-process");
            disableFeature("BackForwardCache");
        }
        command_line->AppendSwitchWithValue("disable-features", features);

        // ---- Switches -----------------------------------------------------
        auto addSwitch = [&command_line](const char* name) {
            if (!command_line->HasSwitch(name)) command_line->AppendSwitch(name);
        };
        addSwitch("disable-background-networking");
        addSwitch("disable-component-update");
        addSwitch("disable-sync");
        addSwitch("no-pings");
        addSwitch("disable-domain-reliability");
        addSwitch("disable-client-side-phishing-detection");
        // Tabs of the same site share one renderer process.
        addSwitch("process-per-site");

        if (lowMemory) {
            addSwitch("disable-site-isolation-trials");
            if (!command_line->HasSwitch("renderer-process-limit")) {
                command_line->AppendSwitchWithValue(
                    "renderer-process-limit", "4");
            }
        }
    }

    // Browser process: runs for every child process just before it launches.
    void OnBeforeChildProcessLaunch(
        CefRefPtr<CefCommandLine> command_line) override {
        CefRefPtr<CefCommandLine> own = CefCommandLine::GetGlobalCommandLine();
        if (own && own->HasSwitch("disable-scriptlets")) {
            return;
        }

        const vibrium::AdblockService& service =
            vibrium::AdblockService::Get();

        if (!service.enabled() || service.filter_dir().empty()) {
            return;
        }

        command_line->AppendSwitchWithValue(
            kScriptletDirSwitch, service.engine_dir());
        command_line->AppendSwitchWithValue(
            kPolicyFileSwitch, service.policy_file());
    }

    void OnWebKitInitialized() override {
        // Keep the renderer half of the cosmetic query router disabled during
        // the CI isolation run as well. Disabling only the browser-side router
        // is not a complete isolation because renderer-side callbacks still
        // participate in CEF teardown.
        CefRefPtr<CefCommandLine> command_line =
            CefCommandLine::GetGlobalCommandLine();
        if (command_line &&
            command_line->HasSwitch("disable-cosmetic-router")) {
            return;
        }

        rendererRouter_ = CefMessageRouterRendererSide::Create(
            vibrium::CosmeticRouterConfig());
    }

    void OnContextCreated(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefRefPtr<CefV8Context> context) override {
        // First, before the page runs anything: see InjectScriptlets().
        InjectScriptlets(browser, frame, context);

        if (rendererRouter_) {
            rendererRouter_->OnContextCreated(browser, frame, context);
        }
    }

    void OnContextReleased(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefRefPtr<CefV8Context> context) override {
        if (rendererRouter_) {
            rendererRouter_->OnContextReleased(browser, frame, context);
        }
    }

    bool OnProcessMessageReceived(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefProcessId source_process,
        CefRefPtr<CefProcessMessage> message) override {
        return rendererRouter_ &&
               rendererRouter_->OnProcessMessageReceived(
                   browser, frame, source_process, message);
    }

private:
    // Runs the ad-blocking scriptlets for `frame` (for example, the ones that
    // strip ads from YouTube's player data) in the page's own JavaScript
    // context. OnContextCreated fires when the context is created, before any
    // script of the page has run, and Eval is synchronous, so the scriptlet is
    // guaranteed to be in place first. V8 evaluation is not subject to the
    // page's Content-Security-Policy.
    void InjectScriptlets(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefRefPtr<CefV8Context> context) {
        if (scriptletsUnavailable_ || !frame || !context) {
            return;
        }

        const std::string url = frame->GetURL().ToString();

        if (!vibrium::IsFilterableUrl(url)) {
            return;  // about:blank, file:, devtools, ...
        }

        // The user's switches (Settings > Ad blocker): ad blocking off,
        // scriptlets off, or this page is on the "don't block" list. The
        // policy file is polled, so a change reaches open tabs too.
        if (!policyOpened_) {
            policyOpened_ = true;
            CefRefPtr<CefCommandLine> cmd =
                CefCommandLine::GetGlobalCommandLine();
            if (cmd && cmd->HasSwitch(kPolicyFileSwitch)) {
                policy_.Open(vibrium::PathFromUtf8(
                                 cmd->GetSwitchValue(kPolicyFileSwitch)
                                     .ToString()),
                             /*owner=*/false);
            }
        }
        policy_.RefreshIfChanged();
        // The allowlist is about the page in the address bar, not this frame.
        std::string top = url;
        if (browser) {
            if (CefRefPtr<CefFrame> main_frame = browser->GetMainFrame()) {
                const std::string main_url = main_frame->GetURL().ToString();
                if (vibrium::IsFilterableUrl(main_url)) top = main_url;
            }
        }
        if (!policy_.scriptlets_enabled() || policy_.ShouldBypass(top)) {
            return;
        }

        if (!scriptlets_) {
            CefRefPtr<CefCommandLine> command_line =
                CefCommandLine::GetGlobalCommandLine();

            if (!command_line ||
                !command_line->HasSwitch(kScriptletDirSwitch)) {
                scriptletsUnavailable_ = true;
                return;
            }

            scriptlets_ = std::make_unique<vibrium::ScriptletProvider>(
                command_line->GetSwitchValue(kScriptletDirSwitch).ToString());
        }

        const std::optional<std::string> script = scriptlets_->ScriptFor(url);

        if (!script) {
            return;
        }

        CefRefPtr<CefV8Value> result;
        CefRefPtr<CefV8Exception> exception;

        // A failing scriptlet must never break the page: errors are ignored.
        context->Eval(
            vibrium::BuildScriptletScript(*script),
            url,
            0,
            result,
            exception);
    }

    CefRefPtr<CefMessageRouterRendererSide> rendererRouter_;
    std::unique_ptr<vibrium::ScriptletProvider> scriptlets_;
    bool scriptletsUnavailable_ = false;
    vibrium::AdblockPolicy policy_;  // read-only copy, renderer process
    bool policyOpened_ = false;

    IMPLEMENT_REFCOUNTING(VibriumApp);
};

// ------------------------------------------------------------
// Branded window for sign-in popups (Google / Apple)
// ------------------------------------------------------------
//
// Sign-in flows talk back to the page that opened them through
// window.opener, so they cannot be turned into plain tabs. They get a real
// popup window instead, dressed in Vibrium's look: accent caption and border,
// Vibrium icon, dark address strip that always shows the site's real host.

namespace {

constexpr wchar_t kAuthPopupClass[] = L"VibriumAuthPopup";
constexpr int kAuthBarHeight = 30;
constexpr int kAuthBorder = 2;

std::wstring AuthHostOf(const std::wstring& url) {
    const size_t scheme = url.find(L"://");
    if (scheme == std::wstring::npos) return L"";
    const size_t start = scheme + 3;
    const size_t end = url.find_first_of(L"/?#", start);
    std::wstring host = url.substr(
        start, end == std::wstring::npos ? end : end - start);
    const size_t at = host.rfind(L'@');
    if (at != std::wstring::npos) host.erase(0, at + 1);
    const size_t colon = host.find(L':');
    if (colon != std::wstring::npos) host.erase(colon);
    for (auto& ch : host) ch = static_cast<wchar_t>(std::towlower(ch));
    return host;
}

bool AuthHostMatches(const std::wstring& host, const std::wstring& domain) {
    if (host == domain) return true;
    return host.size() > domain.size() &&
           host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
           host[host.size() - domain.size() - 1] == L'.';
}

// Add more sign-in providers here.
bool IsAuthPopupUrl(const std::wstring& url) {
    if (url.compare(0, 8, L"https://") != 0) return false;
    const std::wstring host = AuthHostOf(url);
    static const wchar_t* const kDomains[] = {
        L"accounts.google.com",
        L"appleid.apple.com",
        L"idmsa.apple.com",
    };
    for (const wchar_t* domain : kDomains) {
        if (AuthHostMatches(host, domain)) return true;
    }
    return false;
}

}  // namespace

class AuthPopup final : public CefClient,
                        public CefLifeSpanHandler,
                        public CefDisplayHandler {
public:
    explicit AuthPopup(HWND mainWindow, std::string containerId)
        : main_(mainWindow), containerId_(std::move(containerId)) {}

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }

    // Creates the (still hidden) frame window. width/height of 0 = default.
    bool CreateFrame(int width, int height) {
        HINSTANCE instance = GetModuleHandleW(nullptr);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = FrameProc;
        wc.hInstance = instance;
        wc.lpszClassName = kAuthPopupClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        if (!RegisterClassExW(&wc) &&
            GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        RECT mainRect{};
        GetWindowRect(main_, &mainRect);
        const int mainWidth = mainRect.right - mainRect.left;
        const int mainHeight = mainRect.bottom - mainRect.top;

        const int outerW = std::clamp(width > 0 ? width + 16 : 520, 380,
                                      std::max(380, mainWidth));
        const int outerH = std::clamp(height > 0 ? height + 39 + kAuthBarHeight : 720,
                                      420, std::max(420, mainHeight));
        const int x = mainRect.left + (mainWidth - outerW) / 2;
        const int y = mainRect.top + (mainHeight - outerH) / 2;

        // Owned by the main window: stays above it, closes with it.
        frame_ = CreateWindowExW(
            0, kAuthPopupClass, L"Vibrium", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            x, y, outerW, outerH, main_, nullptr, instance, this);
        if (!frame_) return false;

        const COLORREF accent = Theme::Accent();
        DwmSetWindowAttribute(frame_, DWMWA_CAPTION_COLOR, &accent, sizeof(accent));
        DwmSetWindowAttribute(frame_, DWMWA_BORDER_COLOR, &accent, sizeof(accent));
        const COLORREF captionText = RGB(255, 255, 255);
        DwmSetWindowAttribute(frame_, DWMWA_TEXT_COLOR, &captionText,
                              sizeof(captionText));

        // Same (accent-tinted) icon as the main window.
        // (not named "small": Windows headers #define it as char)
        const LRESULT iconBig = SendMessageW(main_, WM_GETICON, ICON_BIG, 0);
        const LRESULT iconSmall = SendMessageW(main_, WM_GETICON, ICON_SMALL, 0);
        if (iconBig) SendMessageW(frame_, WM_SETICON, ICON_BIG, iconBig);
        if (iconSmall) SendMessageW(frame_, WM_SETICON, ICON_SMALL, iconSmall);
        return true;
    }

    // Tells CEF to host the popup inside the frame.
    void PrepareWindowInfo(CefWindowInfo& info) {
        RECT area = BrowserArea();
        info.SetAsChild(frame_, CefRect(area.left, area.top,
                                        area.right - area.left,
                                        area.bottom - area.top));
    }

    static void CloseAll() {
        const auto copy = Open();
        for (AuthPopup* popup : copy) {
            if (popup->browser_) popup->browser_->GetHost()->CloseBrowser(true);
        }
    }

    // ---- CefLifeSpanHandler ----
    bool OnBeforePopup(
        CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
        int popup_id, const CefString& target_url,
        const CefString& target_frame_name,
        WindowOpenDisposition target_disposition, bool user_gesture,
        const CefPopupFeatures& popupFeatures, CefWindowInfo& windowInfo,
        CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
        CefRefPtr<CefDictionaryValue>& extra_info,
        bool* no_javascript_access) override {
        // Anything the sign-in window itself opens goes to a tab.
        auto* request = new OpenTabRequest{target_url.ToWString(), true, containerId_};
        if (!PostMessageW(main_, kOpenTabMessage, 0,
                          reinterpret_cast<LPARAM>(request))) {
            delete request;
        }
        return true;
    }

    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
        browser_ = browser;
        if (!frame_) {  // frame vanished while the browser was being created
            browser->GetHost()->CloseBrowser(true);
            return;
        }
        Open().push_back(this);
        LayoutBrowser();
        ShowWindow(frame_, SW_SHOW);
        SetForegroundWindow(frame_);
    }

    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
        auto& list = Open();
        list.erase(std::remove(list.begin(), list.end(), this), list.end());
        browser_ = nullptr;
        if (frame_) {
            HWND frame = frame_;
            frame_ = nullptr;
            SetWindowLongPtrW(frame, GWLP_USERDATA, 0);
            ShowWindow(frame, SW_HIDE);
            // Destroy from the message loop, not from inside this callback.
            PostMessageW(frame, WM_CLOSE, 0, 0);
        }
    }

    // ---- CefDisplayHandler ----
    void OnTitleChange(CefRefPtr<CefBrowser> browser,
                       const CefString& title) override {
        if (frame_) SetWindowTextW(frame_, title.ToWString().c_str());
    }

    void OnAddressChange(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         const CefString& url) override {
        if (!frame || !frame->IsMain()) return;
        host_ = AuthHostOf(url.ToWString());
        if (frame_) InvalidateRect(frame_, nullptr, FALSE);
    }

private:
    static std::vector<AuthPopup*>& Open() {
        static std::vector<AuthPopup*> open;
        return open;
    }

    RECT BrowserArea() const {
        RECT client{};
        GetClientRect(frame_, &client);
        return RECT{kAuthBorder, kAuthBarHeight, client.right - kAuthBorder,
                    client.bottom - kAuthBorder};
    }

    void LayoutBrowser() {
        if (!frame_ || !browser_) return;
        HWND window = browser_->GetHost()->GetWindowHandle();
        if (!window) return;
        const RECT area = BrowserArea();
        MoveWindow(window, area.left, area.top,
                   std::max<LONG>(0, area.right - area.left),
                   std::max<LONG>(0, area.bottom - area.top), TRUE);
        browser_->GetHost()->WasResized();
    }

    void Paint() {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(frame_, &ps);
        RECT client{};
        GetClientRect(frame_, &client);

        // Accent perimeter around everything...
        HBRUSH accentBrush = CreateSolidBrush(Theme::Accent());
        FillRect(hdc, &client, accentBrush);
        DeleteObject(accentBrush);

        // ...and the black address strip on top.
        RECT bar{kAuthBorder, kAuthBorder, client.right - kAuthBorder,
                 kAuthBarHeight};
        HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(hdc, &bar, black);
        DeleteObject(black);

        HFONT font = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        HGDIOBJ oldFont = SelectObject(hdc, font);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(241, 237, 250));
        RECT text{bar.left + 12, bar.top, bar.right - 12, bar.bottom};
        DrawTextW(hdc, host_.c_str(), static_cast<int>(host_.size()), &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        SelectObject(hdc, oldFont);
        DeleteObject(font);
        EndPaint(frame_, &ps);
    }

    static LRESULT CALLBACK FrameProc(HWND hwnd, UINT message, WPARAM wParam,
                                      LPARAM lParam) {
        if (message == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<AuthPopup*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

        switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            self->Paint();
            return 0;
        case WM_SIZE:
            self->LayoutBrowser();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize.x = 380;
            info->ptMinTrackSize.y = 420;
            return 0;
        }
        case WM_CLOSE:
            if (self->browser_) {  // let the page's beforeunload run
                self->browser_->GetHost()->CloseBrowser(false);
                return 0;
            }
            break;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->frame_ = nullptr;
            break;
        default:
            break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    HWND main_ = nullptr;
    std::string containerId_;
    HWND frame_ = nullptr;
    CefRefPtr<CefBrowser> browser_;
    std::wstring host_;

    IMPLEMENT_REFCOUNTING(AuthPopup);
};

// ------------------------------------------------------------
// Per-tab browser client
// ------------------------------------------------------------

// True when both addresses have the same scheme and host (port included).
bool SameSiteForIcon(const std::wstring& a, const std::wstring& b) {
    auto siteOf = [](const std::wstring& url) {
        const size_t sep = url.find(L"://");
        if (sep == std::wstring::npos) return url;
        size_t end = url.find_first_of(L"/?#", sep + 3);
        if (end == std::wstring::npos) end = url.size();
        std::wstring site = url.substr(0, end);
        for (wchar_t& ch : site) {
            if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
        return site;
    };
    // Local files have no host: a different file is a different page.
    if (a.rfind(L"file:", 0) == 0 || b.rfind(L"file:", 0) == 0) return a == b;
    return !a.empty() && siteOf(a) == siteOf(b);
}

class BrowserClient final
    : public CefClient,
      public CefLifeSpanHandler,
      public CefDisplayHandler,
      public CefDownloadHandler,
      public CefContextMenuHandler,
      public CefAudioHandler,
      public CefFocusHandler,
      public CefLoadHandler {
public:
    BrowserClient(MainWindow* owner, int tabId,
                  std::string containerId = std::string())
        : owner_(owner), tabId_(tabId), containerId_(std::move(containerId)) {}

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override {
        return this;
    }

    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override {
        return this;
    }

    CefRefPtr<CefDownloadHandler> GetDownloadHandler() override {
        return this;
    }

    CefRefPtr<CefAudioHandler> GetAudioHandler() override {
        return this;
    }

    CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
        return this;
    }

    // Ad blocking: shared request handler + cosmetic filter injection.
    CefRefPtr<CefRequestHandler> GetRequestHandler() override {
        return AdblockService::Get().request_handler();
    }

    CefRefPtr<CefLoadHandler> GetLoadHandler() override {
        return this;
    }

    // Split screen: clicking into a pane makes it the focused pane.
    CefRefPtr<CefFocusHandler> GetFocusHandler() override {
        return this;
    }

    void OnGotFocus(CefRefPtr<CefBrowser> browser) override;

    // window.cefQuery calls from page scripts (generic cosmetic selectors).
    bool OnProcessMessageReceived(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefProcessId source_process,
        CefRefPtr<CefProcessMessage> message) override {
        return AdblockService::Get().OnProcessMessageReceived(
            browser, frame, source_process, message);
    }

    void OnLoadStart(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        TransitionType transition_type) override;

    void OnLoadEnd(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        int httpStatusCode) override;

    // Links, target=_blank and window.open() become tabs of this window
    // instead of CEF's default popup windows.
    bool OnBeforePopup(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        int popup_id,
        const CefString& target_url,
        const CefString& target_frame_name,
        WindowOpenDisposition target_disposition,
        bool user_gesture,
        const CefPopupFeatures& popupFeatures,
        CefWindowInfo& windowInfo,
        CefRefPtr<CefClient>& client,
        CefBrowserSettings& settings,
        CefRefPtr<CefDictionaryValue>& extra_info,
        bool* no_javascript_access) override;

    void OnBeforeContextMenu(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefRefPtr<CefContextMenuParams> params,
        CefRefPtr<CefMenuModel> model) override;

    bool OnContextMenuCommand(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        CefRefPtr<CefContextMenuParams> params,
        int command_id,
        EventFlags event_flags) override;

    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;

    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

    void OnAddressChange(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame,
        const CefString& url) override;

    void OnTitleChange(
        CefRefPtr<CefBrowser> browser,
        const CefString& title) override;

    void OnFaviconURLChange(
        CefRefPtr<CefBrowser> browser,
        const std::vector<CefString>& icon_urls) override;

    // Downloads the page's icon candidates one after the other until one
    // decodes (see FaviconDownloadCallback). `serial` identifies the page that
    // asked: an answer for an older page is dropped.
    void LoadFavicon(CefRefPtr<CefBrowser> browser,
                     std::vector<std::string> urls,
                     size_t index,
                     int serial);

    void OnFullscreenModeChange(
        CefRefPtr<CefBrowser> browser,
        bool fullscreen) override;

    bool OnBeforeDownload(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefDownloadItem> item,
        const CefString& suggestedName,
        CefRefPtr<CefBeforeDownloadCallback> callback) override;

    void OnDownloadUpdated(
        CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefDownloadItem> item,
        CefRefPtr<CefDownloadItemCallback> callback) override;

    void OnAudioStreamStarted(
        CefRefPtr<CefBrowser> browser,
        const CefAudioParameters& params,
        int channels) override;

    void OnAudioStreamStopped(
        CefRefPtr<CefBrowser> browser) override;

    void OnAudioStreamPacket(
        CefRefPtr<CefBrowser> browser,
        const float** data,
        int frames,
        int64_t pts) override;

    void OnAudioStreamError(
        CefRefPtr<CefBrowser> browser,
        const CefString& message) override;

private:
    MainWindow* owner_;
    int tabId_;
    std::string containerId_;  // Isolated container of this tab (empty = none)
    // The one browser this client was created for. Any other browser that
    // reaches this client (e.g. a popup) must never replace the tab's browser.
    int primaryBrowserId_ = 0;
    // Favicons: bumped whenever a newer page/icon list replaces older requests.
    int faviconSerial_ = 0;
    // True once the current page has listed at least one icon of its own.
    bool faviconUrlsSeen_ = false;

    IMPLEMENT_REFCOUNTING(BrowserClient);
};

// ------------------------------------------------------------
// Generate the themed window/taskbar icon from the repository's original
// PNG. Hue is taken directly from the selected accent; luminance and alpha
// remain from the artwork so its petals and glow keep their depth.
namespace {
struct FlowerHsv { double h, s, v; };

FlowerHsv FlowerRgbToHsv(BYTE r, BYTE g, BYTE b) {
    double rf=r/255.0, gf=g/255.0, bf=b/255.0;
    double mx=std::max({rf,gf,bf}), mn=std::min({rf,gf,bf}), d=mx-mn;
    FlowerHsv out{0.0, mx==0.0?0.0:d/mx, mx};
    if (d==0.0) return out;
    if (mx==rf) out.h=60.0*std::fmod((gf-bf)/d,6.0);
    else if (mx==gf) out.h=60.0*((bf-rf)/d+2.0);
    else out.h=60.0*((rf-gf)/d+4.0);
    if (out.h<0.0) out.h+=360.0;
    return out;
}

void FlowerHsvToRgb(FlowerHsv c, BYTE& r, BYTE& g, BYTE& b) {
    double chroma=c.v*c.s;
    double x=chroma*(1.0-std::abs(std::fmod(c.h/60.0,2.0)-1.0));
    double m=c.v-chroma, rf=0, gf=0, bf=0;
    if(c.h<60){rf=chroma;gf=x;} else if(c.h<120){rf=x;gf=chroma;}
    else if(c.h<180){gf=chroma;bf=x;} else if(c.h<240){gf=x;bf=chroma;}
    else if(c.h<300){rf=x;bf=chroma;} else {rf=chroma;bf=x;}
    r=static_cast<BYTE>(std::clamp((rf+m)*255.0,0.0,255.0));
    g=static_cast<BYTE>(std::clamp((gf+m)*255.0,0.0,255.0));
    b=static_cast<BYTE>(std::clamp((bf+m)*255.0,0.0,255.0));
}

HICON CreateAccentFlowerIcon(COLORREF accent) {
    constexpr int size=256;
    wchar_t exe[MAX_PATH*4]{};
    DWORD n=GetModuleFileNameW(nullptr,exe,static_cast<DWORD>(std::size(exe)));
    if(!n || n>=std::size(exe)) return nullptr;
    auto path=std::filesystem::path(exe).parent_path()/L"icons"/L"appicon.png";
    Gdiplus::Bitmap source(path.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok) return nullptr;
    Gdiplus::Bitmap image(size,size,PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&image);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    if(graphics.DrawImage(&source,0,0,size,size)!=Gdiplus::Ok) return nullptr;
    Gdiplus::Rect rect(0,0,size,size);
    Gdiplus::BitmapData data{};
    if(image.LockBits(&rect,Gdiplus::ImageLockModeRead|Gdiplus::ImageLockModeWrite,
       PixelFormat32bppARGB,&data)!=Gdiplus::Ok) return nullptr;
    FlowerHsv target=FlowerRgbToHsv(GetRValue(accent),GetGValue(accent),GetBValue(accent));
    for(int y=0;y<size;++y){
        BYTE* row=static_cast<BYTE*>(data.Scan0)+static_cast<ptrdiff_t>(y)*data.Stride;
        for(int x=0;x<size;++x){
            BYTE* p=row+x*4; BYTE a=p[3]; if(!a) continue;
            FlowerHsv original=FlowerRgbToHsv(p[2],p[1],p[0]);
            if(original.s<0.075 || original.v<0.035) continue; // neutral detail/background
            original.h=target.h;
            original.s*=target.s;
            original.v*=0.72+0.28*target.v;
            BYTE r=0,g=0,b=0; FlowerHsvToRgb(original,r,g,b);
            p[0]=b;p[1]=g;p[2]=r;
        }
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth=size;
    bi.bmiHeader.biHeight=-size; bi.bmiHeader.biPlanes=1;
    bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;
    HBITMAP color=CreateDIBSection(nullptr,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!color||!bits){if(color)DeleteObject(color);image.UnlockBits(&data);return nullptr;}
    for(int y=0;y<size;++y){
        const BYTE* src=static_cast<const BYTE*>(data.Scan0)+static_cast<ptrdiff_t>(y)*data.Stride;
        BYTE* dst=static_cast<BYTE*>(bits)+y*size*4;
        for(int x=0;x<size;++x){
            BYTE a=src[x*4+3];dst[x*4+3]=a;
            dst[x*4]=static_cast<BYTE>(src[x*4]*a/255);
            dst[x*4+1]=static_cast<BYTE>(src[x*4+1]*a/255);
            dst[x*4+2]=static_cast<BYTE>(src[x*4+2]*a/255);
        }
    }
    image.UnlockBits(&data);
    HBITMAP mask=CreateBitmap(size,size,1,1,nullptr);
    if(mask){HDC dc=CreateCompatibleDC(nullptr);HGDIOBJ old=SelectObject(dc,mask);
        PatBlt(dc,0,0,size,size,BLACKNESS);SelectObject(dc,old);DeleteDC(dc);}
    ICONINFO ii{};ii.fIcon=TRUE;ii.hbmColor=color;ii.hbmMask=mask;
    HICON icon=mask?CreateIconIndirect(&ii):nullptr;
    DeleteObject(color);if(mask)DeleteObject(mask);return icon;
}
} // namespace

// Tab state
// ------------------------------------------------------------

// Built-in pages that are shown as native views instead of a CEF browser.
enum InternalPage : int {
    kPageNone = 0,
    kPageSettings = 1,
    kPageHistory = 2,
    kPageDownloads = 3,
    kPagePasswords = 4,
};

struct TabRecord {
    int id = 0;

    std::wstring title = L"New Tab";
    std::wstring url;

    CefRefPtr<CefBrowser> browser;
    CefRefPtr<BrowserClient> client;

    ULONGLONG lastActiveTime = 0;

    // Where the CEF page window was last placed, so a layout pass that did
    // not change the page area does not move, re-clip or repaint it.
    HWND placedWindow = nullptr;
    int placedX = 0;
    int placedY = 0;
    int placedW = -1;
    int placedH = -1;

    int activeDownloads = 0;
    bool openedForPopup = false;  // created from a link / window.open

    // Which isolated container's storage this tab uses (empty = the profile's
    // own). Everything a tab opens (links, popups) stays in the same container.
    std::string containerId;

    bool playingAudio = false;
    bool closingBrowser = false;
    bool browserCreating = false;

    // Which built-in page this tab shows (kPageNone for a normal web tab).
    // Built-in pages are native views with no CEF browser.
    int internalPage = kPageNone;

    // A copy of the page's favicon (owned), for the split hover card and the
    // pane chooser. The tab strip keeps its own copy.
    HBITMAP icon = nullptr;

    // A snapshot of the page (owned), taken when its split tab is left or
    // hovered, for the hover card.
    HBITMAP thumb = nullptr;

    // True for a page that sits in a pane of another tab's split screen. Such
    // pages live in MainWindow::splitChildren_, not in the tab strip.
    bool isSplitChild = false;

    // Split screen. A tab can host up to four panes. The tab's own page sits
    // in one of them (its id is in splitPane); the other panes hold the id of
    // a page in splitChildren_, or -1 while the pane still shows the chooser.
    // splitLayout is the live layout, which the user can resize by dragging
    // the dividers.
    int splitPreset = split::kPresetOff;
    split::Layout splitLayout;
    int splitPane[split::kMaxPanes] = {-1, -1, -1, -1};
    int splitFocus = 0;
    // The split tab shrunk to one normal tab, and the name it shows then.
    bool splitCollapsed = false;
    std::wstring splitName = L"Split View";
    int savedSplitId = 0;  // the saved view this split came from (0 = none)
    // The pane is showing the chooser to change its page. The old page is
    // kept (hidden) until the new one has loaded.
    bool splitChanging[split::kMaxPanes] = {false, false, false, false};
};

// ------------------------------------------------------------
// Main window
// ------------------------------------------------------------

class MainWindow {
public:
    explicit MainWindow(std::string initialContainer = {})
        : currentContainer_(std::move(initialContainer)) {}

    ~MainWindow() {
        if (windowIconSmall_) DestroyIcon(windowIconSmall_);
        if (windowIconLarge_ && windowIconLarge_ != windowIconSmall_) DestroyIcon(windowIconLarge_);
        if (gdiplusToken_) Gdiplus::GdiplusShutdown(gdiplusToken_);
    }

    bool Create(HINSTANCE instance) {
        instance_ = instance;
        Theme::Load();
        Gdiplus::GdiplusStartupInput gdiplusInput;
        if (Gdiplus::GdiplusStartup(&gdiplusToken_, &gdiplusInput, nullptr) != Gdiplus::Ok) {
            gdiplusToken_ = 0;  // Browser remains usable with the default icon.
        }

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = instance_;
        wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_VIBRIUM));
        wc.hIconSm = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_VIBRIUM));
        wc.lpszClassName = kWindowClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        // The client area extends into the caption for the integrated tab row.
        // Paint that area explicitly; COLOR_WINDOW would leave an ugly white
        // rectangle behind the native caption buttons.
        wc.hbrBackground = nullptr;

        if (!RegisterClassExW(&wc) &&
            GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        hwnd_ = CreateWindowExW(
            0,
            kWindowClass,
            kWindowTitle,
            WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            1280,
            800,
            nullptr,
            nullptr,
            instance_,
            this);

        if (!hwnd_) {
            return false;
        }

        TabBar::SetAccentColor(Theme::Accent());
        ApplyTitleBarTheme();
        UpdateWindowIcon();

        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);

        return true;
    }

    void ApplyTitleBarTheme() {
        if (!hwnd_) return;

        // Keep the real Windows non-client title bar. DWM paints its native
        // caption buttons; the tab strip is a separate, non-activating overlay
        // positioned over the left side of that same row.
        const COLORREF accent = Theme::Accent();
        DwmSetWindowAttribute(
            hwnd_, DWMWA_CAPTION_COLOR, &accent, sizeof(accent));

        const COLORREF captionText = RGB(255, 255, 255);
        DwmSetWindowAttribute(
            hwnd_, DWMWA_TEXT_COLOR, &captionText, sizeof(captionText));

        SetWindowPos(
            hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
            SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    // --------------------------------------------------------
    // UI initialization
    // --------------------------------------------------------

    bool InitializeUI() {
        tabBar_ = std::make_unique<TabBar>();

        if (!tabBar_->Create(
                hwnd_,
                instance_,
                0,
                0,
                1280,
                kTabBarHeight)) {
            return false;
        }

        searchBar_ = std::make_unique<SearchEngine>();

        if (!searchBar_->Create(
                hwnd_,
                instance_,
                0,
                kSearchBarTop,
                1280,
                kSearchBarHeight)) {
            return false;
        }

        tabBar_->SetOnTabSelected(
            [this](int index) {
                SelectTab(index);
            });

        tabBar_->SetOnTabClosed(
            [this](int index) {
                CloseTab(index);
                RefreshChoosers();
            });

        tabBar_->SetOnNewTab(
            [this]() {
                CreateNewTab();
            });

        searchBar_->SetOnBookmark([this](POINT at) {
            TabRecord* tab = GetActiveTab();
            if (!tab) return;
            vibrium::Bookmark page{tab->url, tab->title};
            if (const auto* saved =
                    vibrium::BookmarkStore::Get().Find(tab->url)) {
                page = *saved;
            }
            EditBookmark(page, at);
        });

        bookmarkBar_ = std::make_unique<vibrium::BookmarkBar>();
        bookmarkBar_->Create(
            hwnd_,
            [this](const std::wstring& url) { OpenBookmark(url); },
            [this](const vibrium::Bookmark& item, POINT at) {
                EditBookmark(item, at);
            },
            {});

        searchBar_->SetOnNavigate(
            [this](const std::wstring& url) {
                NavigateActiveTab(url);
            });

        searchBar_->SetOnSettings(
            [this]() {
                OpenSettings();
            });

        searchBar_->SetOnHistory(
            [this]() {
                OpenHistory();
            });

        searchBar_->SetOnDownloads(
            [this]() {
                OpenDownloads();
            });

        searchBar_->SetOnPasswords(
            [this]() {
                OpenPasswords();
            });

        searchBar_->SetIsolatedMenu(
            [this]() { return BuildIsolationMenu(); },
            [this](int index) { HandleIsolationChoice(index); });

        searchBar_->SetOnNavigation([this](int action) {
            TabRecord* tab = GetActiveTab();
            if (!tab || !tab->browser) return;
            switch (action) {
                case 0: tab->browser->GoBack(); break;
                case 1: NavigateActiveTab(GetNewTabUrl()); break;
                case 2: tab->browser->Reload(); break;
                case 3: tab->browser->GoForward(); break;
                default: break;
            }
        });

        settingsPage_ = std::make_unique<SettingsPage>();

        if (!settingsPage_->Create(hwnd_, instance_)) {
            // Not fatal: browsing works, the gear button just does nothing.
            settingsPage_.reset();
        }

        if (settingsPage_) {
            settingsPage_->SetOnUpdateRequested([this]() {
                std::wstring error;
                if (!StartUpdater(&error)) {
                    MessageBoxW(hwnd_, error.c_str(), L"Vibrium update", MB_OK | MB_ICONERROR);
                    return;
                }
                // The updater waits for this process to exit, then installs
                // the newest build and starts Vibrium again.
                RequestClose();
            });
            settingsPage_->SetOnReloadNewTabs([this]() {
                for (auto& tab : tabs_) {
                    if (!tab.browser) continue;
                    CefRefPtr<CefFrame> frame = tab.browser->GetMainFrame();
                    if (frame && NewTabStateQueryHandler::IsNewTabPage(frame->GetURL().ToWString())) {
                        frame->ExecuteJavaScript(L"location.reload();", frame->GetURL(), 0);
                    }
                }
            });
            settingsPage_->SetOnShortcutIconsChanged([this](bool on) {
                // Open new-tab pages switch at once (and save the choice into
                // the shared newtab.json through their own sync); pages opened
                // later read the value WriteShortcutIcons() stored.
                const wchar_t* script = on
                    ? L"window.vibriumSetShortcutIcons&&window.vibriumSetShortcutIcons(true);"
                    : L"window.vibriumSetShortcutIcons&&window.vibriumSetShortcutIcons(false);";
                for (auto& tab : tabs_) {
                    if (!tab.browser) continue;
                    CefRefPtr<CefFrame> frame = tab.browser->GetMainFrame();
                    if (frame && NewTabStateQueryHandler::IsNewTabPage(frame->GetURL().ToWString())) {
                        frame->ExecuteJavaScript(script, frame->GetURL(), 0);
                    }
                }
            });
            settingsPage_->SetOnThemeChanged([this](COLORREF color) {
                wchar_t script[128]{};
                swprintf_s(script, L"document.documentElement.style.setProperty('--vibrium-accent', '#%02X%02X%02X');",
                    GetRValue(color), GetGValue(color), GetBValue(color));
                for (auto& tab : tabs_) {
                    if (tab.browser) {
                        tab.browser->GetMainFrame()->ExecuteJavaScript(script, tab.browser->GetMainFrame()->GetURL(), 0);
                    }
                }
                ApplyTitleBarTheme();
                UpdateWindowIcon();
                if (tabBar_) InvalidateRect(tabBar_->GetHandle(), nullptr, TRUE);
                if (searchBar_) {
                    searchBar_->RefreshColours();
                    InvalidateRect(searchBar_->GetHandle(), nullptr, TRUE);
                }
                // Bookmark strip and the frame around the page.
                UpdateBookmarks();
                RedrawWindow(hwnd_, nullptr, nullptr,
                             RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            });
        }

        // History and downloads: load saved data, then create their pages.
        HistoryStore::Get().Load();
        DownloadManager::Get().Load();
        PasswordStore::Get().Load();

        historyPage_ = std::make_unique<HistoryPage>();
        if (!historyPage_->Create(hwnd_, instance_)) {
            historyPage_.reset();
        } else {
            // Clicking an entry opens it in the current tab.
            historyPage_->SetOnOpenUrl([this](const std::wstring& url) {
                NavigateActiveTab(url);
            });
        }

        downloadsPage_ = std::make_unique<DownloadsPage>();
        if (!downloadsPage_->Create(hwnd_, instance_)) {
            downloadsPage_.reset();
        }

        // Passwords: the vault page, the themed "Save password?" bubble and
        // the handler that receives sign-ins from the page script.
        passwordsPage_ = std::make_unique<PasswordsPage>();
        if (!passwordsPage_->Create(hwnd_, instance_)) {
            passwordsPage_.reset();
        } else {
            passwordsPage_->SetOnOpenUrl([this](const std::wstring& url) {
                NavigateActiveTab(url);
            });
        }

        passwordBubble_ = std::make_unique<SavePasswordBubble>();
        if (!passwordBubble_->Create(hwnd_, instance_)) {
            passwordBubble_.reset();
        } else {
            passwordBubble_->SetOnManage([this]() { OpenPasswords(); });
        }

        passwordHandler_ = std::make_unique<PasswordQueryHandler>(
            [this](const PasswordQueryHandler::Capture& capture) {
                OnPasswordCaptured(capture);
            },
            [this](int browserId) { return ScopeForBrowser(browserId); },
            [this](int browserId) { return OwnsBrowser(browserId); });
        AdblockService::Get().AddQueryHandler(passwordHandler_.get());

        // One copy of the new-tab page's settings for Normal and every container.
        newTabStateHandler_ = std::make_unique<NewTabStateQueryHandler>(
            []() { return Theme::profileDirectory; },
            [this](int browserId) { return ScopeForBrowser(browserId); },
            [this](int browserId) { return OwnsBrowser(browserId); });
        AdblockService::Get().AddQueryHandler(newTabStateHandler_.get());
        RepositionPasswordBubble();

        // Vibrium's own download panel (top-right, black with accent border).
        downloadPopup_ = std::make_unique<DownloadPopup>();
        if (!downloadPopup_->Create(hwnd_, instance_)) {
            downloadPopup_.reset();
        } else {
            downloadPopup_->SetOnShowAll([this]() { OpenDownloads(); });
        }

        // The toolbar download icon opens / closes the panel.
        if (searchBar_) {
            searchBar_->SetOnDownloadIndicator([this]() {
                if (downloadPopup_) downloadPopup_->Toggle();
            });
        }

        // Split screen: the button next to the three dots opens the picker;
        // resting on a split tab shows its panes.
        splitPicker_ = std::make_unique<SplitPicker>();
        if (!splitPicker_->Create(hwnd_, instance_)) {
            splitPicker_.reset();
        } else {
            splitPicker_->SetOnChoose(
                [this](int presetId) { ApplySplitPreset(presetId); });
            splitPicker_->SetOnSave([this]() { SaveSplitView(); });
            splitPicker_->SetOnLoad(
                [this](const vibrium::SavedSplit& view) { LoadSplitView(view); });
            if (searchBar_) {
                searchBar_->SetOnSplit([this]() {
                    if (splitPicker_ && searchBar_) {
                        splitPicker_->SetCanSave(SplitVisible());
                        splitPicker_->Toggle(searchBar_->SplitAnchorScreen());
                    }
                });
            }
        }
        adblockPopup_ = std::make_unique<vibrium::AdblockPopup>();
        if (!adblockPopup_->Create(hwnd_, instance_)) {
            adblockPopup_.reset();
        } else {
            adblockPopup_->SetOnEnabled(
                [this](bool on) { SetAdblockEnabled(on); });
            adblockPopup_->SetOnSiteEnabled(
                [this](bool on) { SetAdblockOnSite(on); });
            if (searchBar_) {
                searchBar_->SetOnAdblock([this]() {
                    if (adblockPopup_ && searchBar_) {
                        adblockPopup_->Show(searchBar_->SplitAnchorScreen(),
                                            AdblockData());
                    }
                });
            }
        }
        SetTimer(hwnd_, kAdblockTimer, 500, nullptr);
        hoverCard_ = std::make_unique<SplitHoverCard>();
        if (!hoverCard_->Create(hwnd_, instance_)) {
            hoverCard_.reset();
        } else {
            hoverCard_->SetOnAction(
                [this](int pane, SplitHoverCard::PaneAction action) {
                    OnSplitPaneAction(hoverCardHostId_, pane, action);
                });
        }
        corner_ = std::make_unique<SplitCorner>();
        if (!corner_->Create(hwnd_, instance_)) {
            corner_.reset();
        } else {
            corner_->SetOnAction(
                [this](int pane, SplitHoverCard::PaneAction action) {
                    if (const TabRecord* host = HostTabConst()) {
                        OnSplitPaneAction(host->id, pane, action);
                    }
                });
        }
        paneMenu_ = std::make_unique<SplitPaneMenu>();
        if (!paneMenu_->Create(hwnd_, instance_)) {
            paneMenu_.reset();
        } else {
            paneMenu_->SetOnChoose([this](SplitHoverCard::PaneAction action) {
                OnSplitPaneAction(paneMenuHostId_, paneMenuPane_, action);
            });
        }
        tabBar_->SetOnTabHover([this](int index) { OnTabHover(index); });
        tabBar_->SetOnSegmentAction(
            [this](int tab, int segment, TabBar::SegmentAction action) {
                OnTabSegmentAction(tab, segment, action);
            });

        // "Retry" on a failed download requests the same file again.
        DownloadManager::Get().SetRetryStarter(
            [this](const std::wstring& url) { StartRetryDownload(url); });

        SetTimer(hwnd_, kDownloadIndicatorTimer, 250, nullptr);

        SetTimer(
            hwnd_,
            kMemoryTimer,
            kMemoryCheckInterval,
            nullptr);

        if (SelfTest::Get().enabled()) {
            SetTimer(hwnd_, kSelfTestTimer, SelfTest::kTimeoutMs, nullptr);
        }

        CreateNewTab();

        return true;
    }

    // --------------------------------------------------------
    // Tab lookup
    // --------------------------------------------------------

    // Looks in the tab strip and in the pages that sit in split panes.
    TabRecord* FindTab(int id) {
        for (auto& tab : tabs_) {
            if (tab.id == id) {
                return &tab;
            }
        }
        for (auto& child : splitChildren_) {
            if (child.id == id) {
                return &child;
            }
        }

        return nullptr;
    }

    int FindTabIndex(int id) const {
        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            if (tabs_[i].id == id) {
                return i;
            }
        }

        return -1;
    }

    // The tab selected in the tab strip (the host, when it is split).
    TabRecord* GetHostTab() {
        if (activeTab_ < 0 ||
            activeTab_ >= static_cast<int>(tabs_.size())) {
            return nullptr;
        }

        return &tabs_[activeTab_];
    }

    const TabRecord* HostTabConst() const {
        if (activeTab_ < 0 ||
            activeTab_ >= static_cast<int>(tabs_.size())) {
            return nullptr;
        }

        return &tabs_[activeTab_];
    }

    // The page the user is working in: the focused pane's page while a tab is
    // split, otherwise the selected tab. Null while the focused pane still
    // shows the chooser. Navigation, the address bar and shortcuts use this.
    TabRecord* GetActiveTab() {
        TabRecord* host = GetHostTab();
        if (host && SplitVisible()) {
            if (host->splitChanging[host->splitFocus]) return nullptr;
            return FindTab(host->splitPane[host->splitFocus]);
        }
        return host;
    }

    // --------------------------------------------------------
    // Isolated containers
    // --------------------------------------------------------

    // Shows the little coloured dot on a tab that runs in a container.
    void ApplyIsolatedBadge(int index, const std::string& containerId) {
        int colorIndex = 0;
        if (const IsolatedContainer* container =
                IsolatedContainers::Get().Find(containerId)) {
            colorIndex = container->colorIndex;
        }
        int r = 0, g = 0, b = 0;
        IsolatedContainers::ColorRgb(colorIndex, &r, &g, &b);
        tabBar_->SetTabBadge(index, RGB(r, g, b));
    }

    // Closes every tab of this window that runs in the container, so nothing
    // keeps the container's files open while they are deleted.
    void CloseContainerTabs(const std::string& id) {
        for (const TabRecord& tab : tabs_) {
            if (tab.containerId == id) {
                PostMessageW(hwnd_, kCloseTabMessage,
                             static_cast<WPARAM>(tab.id), 0);
            }
        }
    }

    // Opens `site` (an address or a bare host) in a new tab that uses the
    // container's storage. The website is added to the container first, so the
    // list always shows what has been opened in it.
    void OpenInContainer(const std::string& id, const std::wstring& site) {
        IsolatedContainers& store = IsolatedContainers::Get();
        if (!store.Find(id) || closeRequested_) return;
        const std::wstring normalized = IsolatedContainers::NormalizeSiteUrl(site);
        if (normalized.empty()) return;
        store.AddSite(id, normalized);
        CreateTab(normalized, L"New Tab", kPageNone, true, id);
    }

    void ShowIsolationSettings() {
        OpenSettings();
        if (settingsPage_) settingsPage_->SelectSectionByName(L"Isolation");
    }

    // The Isolation settings page reaches the window through these.
    void InstallIsolationHooks() {
        IsolationHooks& hooks = GetIsolationHooks();
        hooks.closeTabs = [this](const std::string& id) { CloseContainerTabs(id); };
        hooks.changed = [this]() {
            PersistContainerSelection();
            ProfileStorage(Theme::profileDirectory).WriteIndex(currentContainer_);
            UpdateIsolationChip();
            RefreshIsolatedContainersPages();
        };
        hooks.openSite = [this](const std::string& id, const std::wstring& host) {
            OpenInContainer(id, L"https://" + host);
        };
    }

    // Queue isolated-container actions from CEF callbacks; mutate state later
    // on the browser UI thread, never inside the popup callback.
    void QueueIsolatedAction(const std::wstring& requestUrl) {
        if (!hwnd_ || closeRequested_) return;
        auto* request = new std::wstring(requestUrl);
        if (!PostMessageW(hwnd_, kIsolatedActionMessage, 0,
                          reinterpret_cast<LPARAM>(request))) delete request;
    }

    static std::wstring JsonQuote(const std::wstring& value) {
        std::wstring out = L"\"";
        const wchar_t* hex = L"0123456789abcdef";
        for (wchar_t ch : value) {
            switch (ch) {
                case L'\\': out += L"\\\\"; break;
                case L'"': out += L"\\\""; break;
                case L'\b': out += L"\\b"; break;
                case L'\f': out += L"\\f"; break;
                case L'\n': out += L"\\n"; break;
                case L'\r': out += L"\\r"; break;
                case L'\t': out += L"\\t"; break;
                default:
                    if (ch < 0x20) {
                        out += L"\\u00";
                        out += hex[(ch >> 4) & 0x0f];
                        out += hex[ch & 0x0f];
                    } else out += ch;
            }
        }
        out += L'"';
        return out;
    }

    // {"containers":[{"id","name","color","sites":["host",...]}]}
    std::wstring IsolatedContainersJson() const {
        std::wstring json = L"{\"selected\":" + JsonQuote(std::wstring(currentContainer_.begin(), currentContainer_.end())) + L",\"containers\":[";
        bool first = true;
        for (const IsolatedContainer& container : IsolatedContainers::Get().All()) {
            if (!first) json += L',';
            first = false;
            int red = 0, green = 0, blue = 0;
            IsolatedContainers::ColorRgb(container.colorIndex, &red, &green, &blue);
            const wchar_t* digits = L"0123456789abcdef";
            std::wstring color = L"#";
            for (int value : {red, green, blue}) {
                color += digits[(value >> 4) & 0x0f];
                color += digits[value & 0x0f];
            }
            const std::wstring id(container.id.begin(), container.id.end());
            json += L"{\"id\":" + JsonQuote(id) +
                    L",\"name\":" + JsonQuote(container.name) +
                    L",\"color\":" + JsonQuote(color) + L",\"sites\":[";
            for (size_t i = 0; i < container.sites.size(); ++i) {
                if (i) json += L',';
                json += JsonQuote(container.sites[i]);
            }
            json += L"]}";
        }
        json += L"]}";
        return json;
    }

    void PushIsolatedContainersToTab(int tabId) {
        TabRecord* tab = FindTab(tabId);
        if (!tab || !tab->browser || tab->internalPage || !IsNewTabPageUrl(tab->url)) return;
        CefRefPtr<CefFrame> frame = tab->browser->GetMainFrame();
        if (!frame) return;
        const std::wstring script =
            L"if(window.vibriumIsolated){window.vibriumIsolated.update(" +
            IsolatedContainersJson() + L");}";
        frame->ExecuteJavaScript(script, frame->GetURL(), 0);
    }

    void RefreshIsolatedContainersPages() {
        for (const TabRecord& tab : tabs_) {
            if (tab.browser && !tab.internalPage && IsNewTabPageUrl(tab.url))
                PushIsolatedContainersToTab(tab.id);
        }
    }

    // Actions emitted only by the isolation selector on the built-in new-tab page.
    void HandleIsolationPickerAction(const std::wstring& requestUrl) {
        const std::wstring prefix = L"vibrium://isolated/";
        if (requestUrl.compare(0, prefix.size(), prefix) != 0) return;
        const size_t queryAt = requestUrl.find(L'?', prefix.size());
        const std::wstring action = requestUrl.substr(
            prefix.size(), queryAt == std::wstring::npos
                ? std::wstring::npos : queryAt - prefix.size());

        if (action == L"create") {
            std::wstring name;
            if (!PromptForName(hwnd_, L"New Isolation",
                               L"Name this isolation (for example Work or Personal)",
                               L"", Theme::Accent(), &name, 40, L"Create")) return;
            const IsolatedContainer created = IsolatedContainers::Get().Create(name);
            if (!created.id.empty()) SwitchContainer(created.id);
            return;
        }
        if (action != L"select") return;

        std::string id;
        if (queryAt != std::wstring::npos) {
            const std::wstring needle = L"id=";
            size_t at = requestUrl.find(needle, queryAt + 1);
            if (at != std::wstring::npos) {
                at += needle.size();
                const size_t end = requestUrl.find(L'&', at);
                const std::wstring value = requestUrl.substr(
                    at, end == std::wstring::npos ? std::wstring::npos : end - at);
                for (wchar_t ch : value) {
                    if (!((ch >= L'a' && ch <= L'z') ||
                          (ch >= L'0' && ch <= L'9'))) return;
                    id.push_back(static_cast<char>(ch));
                }
            }
        }
        if (!id.empty() && !IsolatedContainers::Get().Find(id)) return;
        SwitchContainer(id);
    }

    // ---- The container chip (top right of the toolbar) ----
    // currentContainer_ is the isolated container this window is "in": the one
    // the active tab runs in, and the one new tabs open in. "" is the normal
    // profile. Picking another one never touches the tabs that are already
    // open; they keep the storage they were created with.

    std::string ValidCurrentContainer() const {
        return IsolatedContainers::Get().Find(currentContainer_)
                   ? currentContainer_
                   : std::string();
    }

    void PersistContainerSelection() const {
        const ProfileStorage storage(Theme::profileDirectory);
        const IsolatedContainer* selected = IsolatedContainers::Get().Find(currentContainer_);
        const std::string name = selected ? IsolatedContainers::ToUtf8(selected->name) : "Normal";
        const std::string path = currentContainer_.empty()
            ? storage.Normal().string()
            : IsolatedContainers::ToUtf8(IsolatedContainers::Get().DataDir(currentContainer_));
        const bool written = storage.WriteIndex(currentContainer_);
        LogDiagnostic("CONTEXT", "persist name=" + name + " id=" +
            (currentContainer_.empty() ? std::string("<normal>") : currentContainer_) +
            " storage=" + path + " index_write=" + (written ? "ok" : "FAILED"));
    }

    void UpdateIsolationChip() {
        if (!searchBar_) return;
        currentContainer_ = ValidCurrentContainer();  // it may have been removed
        std::wstring label = L"Normal";
        COLORREF color = RGB(150, 150, 158);
        if (const IsolatedContainer* container =
                IsolatedContainers::Get().Find(currentContainer_)) {
            label = container->name;
            int r = 0, g = 0, b = 0;
            IsolatedContainers::ColorRgb(container->colorIndex, &r, &g, &b);
            color = RGB(r, g, b);
        }
        (void)label;
        (void)color;  // Isolation is selected on the new-tab page, not in the toolbar.
    }

    // The chip follows the tab on screen. Built-in pages (Settings, History)
    // belong to no container, so the chip keeps showing what it showed.
    void SyncContainerFromActiveTab() {
        const TabRecord* tab = GetActiveTab();
        if (tab && !tab->internalPage) {
            currentContainer_ = tab->containerId;
            PersistContainerSelection();
        }
        UpdateIsolationChip();
        const TabRecord* active = GetActiveTab();
        if (active && !active->internalPage && IsNewTabPageUrl(active->url))
            PushIsolatedContainersToTab(active->id);
    }

    // Dropdown rows: Normal, New Isolation, then every container.
    std::vector<SearchEngine::IsolatedMenuEntry> BuildChipMenu() {
        using Entry = SearchEngine::IsolatedMenuEntry;
        std::vector<Entry> entries;
        chipMenuIds_.clear();
        chipMenuKinds_.clear();
        auto add = [&](Entry::Kind kind, std::wstring label, COLORREF color,
                       const std::string& containerId, bool checked) {
            entries.push_back({kind, std::move(label), color, checked});
            chipMenuKinds_.push_back(kind);
            chipMenuIds_.push_back(containerId);
        };
        const std::string current = ValidCurrentContainer();
        add(Entry::Kind::kOpen, L"Normal", RGB(150, 150, 158), std::string(),
            current.empty());
        add(Entry::Kind::kNew, L"New Isolation", RGB(245, 245, 247),
            std::string(), false);
        for (const IsolatedContainer& container :
             IsolatedContainers::Get().All()) {
            int r = 0, g = 0, b = 0;
            IsolatedContainers::ColorRgb(container.colorIndex, &r, &g, &b);
            add(Entry::Kind::kOpen, container.name, RGB(r, g, b), container.id,
                container.id == current);
        }
        add(Entry::Kind::kManage, L"Manage containers\u2026",
            RGB(245, 245, 247), std::string(), false);
        return entries;
    }

    void HandleChipChoice(int index) {
        if (closeRequested_ || index < 0 ||
            index >= static_cast<int>(chipMenuKinds_.size())) {
            return;
        }
        using Kind = SearchEngine::IsolatedMenuEntry::Kind;
        const std::string id = chipMenuIds_[static_cast<size_t>(index)];
        switch (chipMenuKinds_[static_cast<size_t>(index)]) {
            case Kind::kOpen:
                SwitchContainer(id);
                break;
            case Kind::kNew: {
                std::wstring name;
                if (!PromptForName(hwnd_, L"New Isolation",
                                   L"Name this isolation (for example Work or Personal)",
                                   L"", Theme::Accent(), &name, 40, L"Create")) {
                    return;
                }
                const IsolatedContainer created =
                    IsolatedContainers::Get().Create(name);
                if (created.id.empty()) return;
                SwitchContainer(created.id);
                break;
            }
            case Kind::kManage:
                ShowIsolationSettings();
                break;
            case Kind::kInfo:
                break;
        }
    }

    // Makes `id` the container this window uses from now on.
    //  - A blank new tab page is replaced by a fresh one in that container, so
    //    typing a website there opens it in the chosen container.
    //  - Any other tab (a real page, Settings...) is left exactly as it is:
    //    a new tab page is opened in the chosen container next to it.
    // Other tabs, and the containers they run in, are never disturbed.
    void SwitchContainer(const std::string& id) {
        if (closeRequested_) return;
        LogDiagnostic("CONTEXT", "switch from=" +
            (currentContainer_.empty() ? std::string("<normal>") : currentContainer_) +
            " to=" + (id.empty() ? std::string("<normal>") : id));
        const TabRecord* active = GetActiveTab();
        const bool blank = active && !active->internalPage &&
                           IsNewTabPageUrl(active->url);
        if (blank && active->containerId == id) {
            currentContainer_ = id;
            PersistContainerSelection();
            UpdateIsolationChip();
            return;
        }
        const int replaceTabId = blank ? active->id : -1;  // `active` dies below
        currentContainer_ = id;
        PersistContainerSelection();
        CreateTab(GetNewTabUrl(), L"New Tab", kPageNone, true, id);
        if (replaceTabId >= 0 && hwnd_) {
            PostMessageW(hwnd_, kCloseTabMessage,
                         static_cast<WPARAM>(replaceTabId), 0);
        }
        UpdateIsolationChip();
    }

    // ---- The "Isolation" submenu of the three-dots menu ----
    // The rows are rebuilt each time the three-dots menu opens (for the page
    // being shown); the choice then arrives as an index into the same rows.
    std::vector<SearchEngine::IsolatedMenuEntry> BuildIsolationMenu() {
        using Entry = SearchEngine::IsolatedMenuEntry;
        std::vector<Entry> entries;
        isolationMenuIds_.clear();
        isolationMenuKinds_.clear();
        isolationMenuSite_.clear();
        auto add = [&](Entry::Kind kind, std::wstring label, COLORREF color,
                       const std::string& containerId = std::string()) {
            entries.push_back({kind, std::move(label), color});
            isolationMenuKinds_.push_back(kind);
            isolationMenuIds_.push_back(containerId);
        };

        const TabRecord* tab = GetActiveTab();
        if (tab && !tab->internalPage && !IsNewTabPageUrl(tab->url)) {
            isolationMenuSite_ = IsolatedContainers::NormalizeSiteUrl(tab->url);
        }
        const std::wstring host = IsolatedContainers::HostOf(isolationMenuSite_);

        if (host.empty()) {
            add(Entry::Kind::kInfo, L"Open a website to isolate it",
                RGB(150, 150, 158));
        } else {
            add(Entry::Kind::kOpen, L"Normal (not isolated)", RGB(150, 150, 158));
            for (const IsolatedContainer& container :
                 IsolatedContainers::Get().All()) {
                int r = 0, g = 0, b = 0;
                IsolatedContainers::ColorRgb(container.colorIndex, &r, &g, &b);
                std::wstring label = container.name;
                if (container.HasSite(host)) label += L"  \u00B7  added";
                add(Entry::Kind::kOpen, label, RGB(r, g, b), container.id);
            }
        }
        add(Entry::Kind::kNew, L"New isolated container\u2026",
            RGB(245, 245, 247));
        add(Entry::Kind::kManage, L"Manage containers\u2026",
            RGB(245, 245, 247));
        return entries;
    }

    void HandleIsolationChoice(int index) {
        if (closeRequested_ || index < 0 ||
            index >= static_cast<int>(isolationMenuKinds_.size())) {
            return;
        }
        using Kind = SearchEngine::IsolatedMenuEntry::Kind;
        const std::wstring site = isolationMenuSite_;
        const std::string id = isolationMenuIds_[static_cast<size_t>(index)];

        switch (isolationMenuKinds_[static_cast<size_t>(index)]) {
            case Kind::kOpen:
                if (id.empty()) {
                    CreateTab(site, L"New Tab", kPageNone);  // normal profile
                } else {
                    OpenInContainer(id, site);
                }
                break;
            case Kind::kNew: {
                std::wstring name;
                if (!PromptForName(hwnd_, L"New isolated container",
                                   L"Name this container (for example Work or Personal)",
                                   L"", Theme::Accent(), &name, 40, L"Create")) {
                    return;
                }
                const IsolatedContainer created =
                    IsolatedContainers::Get().Create(name);
                if (created.id.empty()) return;
                UpdateIsolationChip();
                if (site.empty()) {
                    ShowIsolationSettings();  // nothing to open: let them add sites
                } else {
                    OpenInContainer(created.id, site);
                }
                break;
            }
            case Kind::kManage:
                ShowIsolationSettings();
                break;
            case Kind::kInfo:
                break;
        }
    }

    // --------------------------------------------------------
    // Tab creation
    // --------------------------------------------------------

    void CreateNewTab() {
        CreateTab(GetNewTabUrl(), L"New Tab", kPageNone, true,
                  ValidCurrentContainer());
    }

    // Opens `url` in a new tab of this window (links, target=_blank,
    // window.open, "Open link in new tab").
    void OpenUrlInNewTab(const std::wstring& requestedUrl, bool activate,
                         const std::string& containerId = std::string()) {
        const std::wstring url =
            requestedUrl.empty() ? std::wstring(L"about:blank") : requestedUrl;

        const int page = InternalPageForUrl(url);
        if (page != kPageNone) {
            OpenInternalPage(page);
            return;
        }
        CreateTab(IsNewTabAlias(url) ? GetNewTabUrl() : url,
                  L"New Tab", kPageNone, activate, containerId);
        if (!tabs_.empty()) {
            tabs_.back().openedForPopup = true;
        }
    }

    // A link that only triggers a download opens a tab that never shows a
    // page. Close it once the download is accepted or declined (as Chrome
    // does). A tab that already shows a real page is left alone.
    void MaybeCloseBlankPopupTab(int tabId) {
        TabRecord* tab = FindTab(tabId);
        if (!tab || !tab->openedForPopup || tab->internalPage) return;
        if (tab->title != L"New Tab") return;
        if (hwnd_) {
            PostMessageW(hwnd_, kCloseTabMessage,
                         static_cast<WPARAM>(tabId), 0);
        }
    }

    void CreateTab(
        const std::wstring& url,
        const std::wstring& title,
        int internalPage,
        bool activate = true,
        const std::string& containerId = std::string()) {

        TabRecord tab;

        tab.id = nextTabId_++;
        tab.title = title;
        tab.url = url;
        tab.internalPage = internalPage;
        tab.containerId = containerId;
        tab.lastActiveTime = GetTickCount64();

        const int id = tab.id;

        tabs_.push_back(std::move(tab));

        const int index = static_cast<int>(tabs_.size()) - 1;

        tabBar_->AddTab(title);
        RefreshChoosers();  // a new tab is a new choice in an empty pane
        if (NewTabStateQueryHandler::IsNewTabPage(url)) {
            tabBar_->SetTabIconBitmap(index,
                                      vibrium::LoadIconBitmap(L"appicon.png", 64));
        }
        if (!containerId.empty()) {
            ApplyIsolatedBadge(index, containerId);
        }
        if (activate) {
            SelectTab(index);
        }

        (void)id;
    }

    // --------------------------------------------------------
    // Built-in pages (native views shown in place of a browser)
    // --------------------------------------------------------

    bool HasInternalPage(int page) const {
        switch (page) {
            case kPageSettings: return settingsPage_ != nullptr;
            case kPageHistory: return historyPage_ != nullptr;
            case kPageDownloads: return downloadsPage_ != nullptr;
            case kPagePasswords: return passwordsPage_ != nullptr;
            default: return false;
        }
    }

    static const wchar_t* InternalPageUrl(int page) {
        switch (page) {
            case kPageSettings: return kSettingsUrl;
            case kPageHistory: return kHistoryUrl;
            case kPageDownloads: return kDownloadsUrl;
            case kPagePasswords: return kPasswordsUrl;
            default: return L"";
        }
    }

    static const wchar_t* InternalPageTitle(int page) {
        switch (page) {
            case kPageSettings: return L"Settings";
            case kPageHistory: return L"History";
            case kPageDownloads: return L"Downloads";
            case kPagePasswords: return L"Passwords";
            default: return L"";
        }
    }

    // Which built-in page a typed address refers to (kPageNone if none).
    static int InternalPageForUrl(const std::wstring& url) {
        if (IsSettingsUrl(url)) return kPageSettings;
        if (IsHistoryUrl(url)) return kPageHistory;
        if (IsDownloadsUrl(url)) return kPageDownloads;
        if (IsPasswordsUrl(url)) return kPagePasswords;
        return kPageNone;
    }

    // Opens a built-in page as a tab, or switches to it if it is open.
    void OpenInternalPage(int page) {
        if (!HasInternalPage(page)) {
            return;
        }

        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            if (tabs_[i].internalPage == page) {
                SelectTab(i);
                return;
            }
        }

        CreateTab(InternalPageUrl(page), InternalPageTitle(page), page);
    }

    void OpenSettings() { OpenInternalPage(kPageSettings); }
    void OpenHistory() { OpenInternalPage(kPageHistory); }
    void OpenDownloads() { OpenInternalPage(kPageDownloads); }
    void OpenPasswords() { OpenInternalPage(kPagePasswords); }

    // Shows one built-in page over the browser area and hides the others.
    void ShowInternalPage(int page) {
        RECT rect{};
        GetBrowserBounds(rect);

        if (page != kPageSettings && settingsPage_) settingsPage_->Hide();
        if (page != kPageHistory && historyPage_) historyPage_->Hide();
        if (page != kPageDownloads && downloadsPage_) downloadsPage_->Hide();
        if (page != kPagePasswords && passwordsPage_) passwordsPage_->Hide();

        if (page == kPageSettings && settingsPage_) {
            InstallIsolationHooks();  // this window is the one Settings talks to
            settingsPage_->Show(rect);
        }
        if (page == kPageHistory && historyPage_) historyPage_->Show(rect);
        if (page == kPageDownloads && downloadsPage_) downloadsPage_->Show(rect);
        if (page == kPagePasswords && passwordsPage_) passwordsPage_->Show(rect);

        HWND shown = nullptr;
        if (page == kPageSettings && settingsPage_) shown = settingsPage_->handle();
        if (page == kPageHistory && historyPage_) shown = historyPage_->handle();
        if (page == kPageDownloads && downloadsPage_) shown = downloadsPage_->handle();
        if (page == kPagePasswords && passwordsPage_) shown = passwordsPage_->handle();
        if (shown) {
            SetWindowPos(shown, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        EnforceSingleVisibleView();
    }

    // Exactly one content view may be visible: the active tab's browser, or
    // the active built-in page. Hides every other child of the main window
    // (the tab strip, address bar and built-in pages excepted), so a browser
    // window that lost its tab record can never cover a native page.
    void EnforceSingleVisibleView() {
        if (!hwnd_) return;

        // The browser windows that may stay visible: the page on screen, or
        // every pane's page while a split tab is showing.
        std::vector<HWND> keep;
        auto keepBrowserOf = [&keep](TabRecord* tab) {
            if (tab && !tab->internalPage && tab->browser) {
                if (HWND window = tab->browser->GetHost()->GetWindowHandle()) {
                    keep.push_back(window);
                }
            }
        };
        if (SplitVisible()) {
            TabRecord* host = GetHostTab();
            for (int pane = 0; host && pane < host->splitLayout.panes; ++pane) {
                if (host->splitChanging[pane]) continue;
                keepBrowserOf(FindTab(host->splitPane[pane]));
            }
        } else {
            keepBrowserOf(ActiveBrowserTab());
        }

        const HWND known[] = {
            tabBar_ ? tabBar_->GetHandle() : nullptr,
            searchBar_ ? searchBar_->GetHandle() : nullptr,
            // Without this the bar is hidden on every tab switch.
            bookmarkBar_ ? bookmarkBar_->Handle() : nullptr,
            settingsPage_ ? settingsPage_->handle() : nullptr,
            historyPage_ ? historyPage_->handle() : nullptr,
            downloadsPage_ ? downloadsPage_->handle() : nullptr,
            passwordsPage_ ? passwordsPage_->handle() : nullptr,
        };

        for (HWND child = GetWindow(hwnd_, GW_CHILD); child;
             child = GetWindow(child, GW_HWNDNEXT)) {
            if (std::find(keep.begin(), keep.end(), child) != keep.end()) continue;
            bool isChooser = false;
            for (const auto& chooser : choosers_) {
                if (chooser && chooser->handle() == child) isChooser = true;
            }
            if (isChooser) continue;  // shown and hidden by ShowSplitPanes()
            bool ours = false;
            for (HWND h : known) {
                if (h && h == child) ours = true;
            }
            if (ours) continue;
            if (IsWindowVisible(child)) ShowWindow(child, SW_HIDE);
        }
    }

    void HideInternalPages() {
        if (settingsPage_) settingsPage_->Hide();
        if (historyPage_) historyPage_->Hide();
        if (downloadsPage_) downloadsPage_->Hide();
        if (passwordsPage_) passwordsPage_->Hide();
    }

    // --------------------------------------------------------
    // Tab selection
    // --------------------------------------------------------

    void SelectTab(int index) {
        if (index < 0 ||
            index >= static_cast<int>(tabs_.size())) {
            return;
        }

        const bool cardWasUp = hoverCard_ && hoverCard_->IsShown();
        if (hoverCard_) hoverCard_->Hide();
        KillTimer(hwnd_, kSplitHoverTimer);
        if (corner_) corner_->HideNow();
        // Leaving a tab: remember what it looks like. Not while the card is
        // up (it was captured before the card opened, and would be in shot).
        if (index != activeTab_ && !cardWasUp) {
            CaptureSplitThumbs();
            CaptureTabThumb(activeTab_);
        }

        // A split tab keeps its panes on screen; everything else is hidden.
        const TabRecord& target = tabs_[index];
        const bool splitShown = target.splitPreset != split::kPresetOff &&
            !target.internalPage && !videoFullscreen_;

        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            if (i == index) continue;
            TabRecord& other = tabs_[i];

            if (other.browser) {
                HWND otherWindow =
                    other.browser->GetHost()->GetWindowHandle();

                if (otherWindow) {
                    ShowWindow(otherWindow, SW_HIDE);
                }

                other.browser->GetHost()->WasHidden(true);
            }
        }

        // The pages in other tabs' panes, and the choosers, go away too (the
        // target's own come back in ShowSplitPanes below).
        for (auto& child : splitChildren_) {
            if (!child.browser) continue;
            if (splitShown) {
                bool inTarget = false;
                for (int p = 0; p < target.splitLayout.panes; ++p) {
                    if (target.splitPane[p] == child.id) inTarget = true;
                }
                if (inTarget) continue;
            }
            if (HWND childWindow = child.browser->GetHost()->GetWindowHandle()) {
                ShowWindow(childWindow, SW_HIDE);
            }
            child.browser->GetHost()->WasHidden(true);
        }
        HideChoosers();

        activeTab_ = index;

        TabRecord& selected = tabs_[activeTab_];

        selected.lastActiveTime = GetTickCount64();

        tabBar_->SetActiveTab(index);

        UpdateAddressBar();
        SyncContainerFromActiveTab();
        SyncSplitUi();

        if (selected.internalPage) {
            ShowInternalPage(selected.internalPage);
            return;
        }

        HideInternalPages();

        if (splitShown) {
            ShowSplitPanes();
        } else if (selected.browser) {
            ShowBrowser(selected);
        } else if (!selected.browserCreating &&
                   !selected.closingBrowser) {
            CreateBrowserForTab(selected);
        }

        EnforceSingleVisibleView();
    }

    // --------------------------------------------------------
    // Browser creation
    // --------------------------------------------------------

    void CreateBrowserForTab(TabRecord& tab) {
        if (tab.internalPage ||
            tab.browser ||
            tab.browserCreating ||
            tab.closingBrowser) {
            return;
        }

        // A tab in an isolated container runs in its own storage. If that cannot be
        // opened, do not fall back to the profile's storage (that would mix
        // the accounts): leave the tab blank and say so.
        CefRefPtr<CefRequestContext> requestContext =
            RequestContextForContainer(tab.containerId);
        const std::string storagePath = tab.containerId.empty()
            ? IsolatedContainers::ToUtf8(ProfileStorage(Theme::profileDirectory).Normal().wstring())
            : IsolatedContainers::ToUtf8(IsolatedContainers::Get().DataDir(tab.containerId));
        LogDiagnostic("BROWSER", "create tab=" + std::to_string(tab.id) +
            " context=" + (tab.containerId.empty() ? std::string("<normal>") : tab.containerId) +
            " storage=" + storagePath + " request_context=" +
            (requestContext ? "available" : "NULL"));
        if (!requestContext) {
            MessageBoxW(
                hwnd_,
                L"Could not open this isolated container's storage.",
                L"Vibrium",
                MB_OK | MB_ICONERROR);
            return;
        }

        tab.browserCreating = true;

        RECT rect{};
        GetBoundsForTab(tab.id, rect);

        CefWindowInfo windowInfo;
        windowInfo.SetAsChild(
            hwnd_,
            CefRect(
                rect.left,
                rect.top,
                rect.right - rect.left,
                rect.bottom - rect.top
            )
        );

        CefBrowserSettings browserSettings{};

        tab.client = new BrowserClient(this, tab.id, tab.containerId);

        const bool created = CefBrowserHost::CreateBrowser(
            windowInfo,
            tab.client,
            tab.url,
            browserSettings,
            nullptr,
            requestContext);

        if (!created) {
            tab.browserCreating = false;
            tab.client = nullptr;

            MessageBoxW(
                hwnd_,
                L"Could not create this tab's browser.",
                L"Vibrium",
                MB_OK | MB_ICONERROR);
        }
    }

    void OnBrowserCreated(
    int tabId,
    CefRefPtr<CefBrowser> browser) {

    SuppressChromeDownloadBubble(browser);
    SuppressChromePasswordPrompt(browser);

    TabRecord* tab = FindTab(tabId);

    if (!tab) {
        browser->GetHost()->CloseBrowser(true);
        return;
    }

    // Verify that CEF attached the request context assigned to this tab.
    // A mismatch must not silently expose another container's cookies.
    CefRefPtr<CefRequestContext> expectedContext =
        RequestContextForContainer(tab->containerId);
    CefRefPtr<CefRequestContext> actualContext =
        browser->GetHost()->GetRequestContext();
    const bool contextMatches = expectedContext && actualContext &&
        expectedContext->IsSame(actualContext);
    LogDiagnostic("BROWSER", "created browser=" + std::to_string(browser->GetIdentifier()) +
        " tab=" + std::to_string(tabId) + " expected_context=" +
        (tab->containerId.empty() ? std::string("<normal>") : tab->containerId) +
        " actual_context=" + (actualContext ? "present" : "NULL") +
        " context_match=" + (contextMatches ? "yes" : "NO"));
    LogActualContextPath(
        "tab=" + std::to_string(tabId) + " (" +
            (tab->containerId.empty() ? std::string("<normal>") : tab->containerId) + ")",
        actualContext,
        tab->containerId.empty()
            ? IsolatedContainers::ToUtf8(ProfileStorage(Theme::profileDirectory).Normal().wstring())
            : IsolatedContainers::ToUtf8(IsolatedContainers::Get().DataDir(tab->containerId)));
    if (tab->containerId.empty()) {
        static bool normalProblemShown = false;
        const std::wstring problem = NormalContextProblem(
            ProfileStorage(Theme::profileDirectory).Root(), actualContext);
        if (!problem.empty() && !normalProblemShown) {
            normalProblemShown = true;
            LogDiagnostic("NORMAL-PROFILE", "problem on tab: " +
                IsolatedContainers::ToUtf8(problem));
            MessageBoxW(hwnd_,
                        (L"Vibrium could not load the Normal profile.\n\n" +
                         problem).c_str(),
                        L"Vibrium - Normal profile problem",
                        MB_OK | MB_ICONERROR);
        }
    }
    if (!contextMatches) {
        OutputDebugStringW(
            L"Vibrium: browser request context did not match its tab.\\n");
        tab->browserCreating = false;
        tab->closingBrowser = true;
        browser->GetHost()->CloseBrowser(true);
        MessageBoxW(
            hwnd_,
            L"Vibrium blocked this tab because Chromium did not use the "
            L"selected account's storage. Your other sessions were not changed.",
            L"Isolation safety check",
            MB_OK | MB_ICONERROR);
        return;
    }

    tab->browser = browser;
    tab->browserCreating = false;

    // If shutdown started while CEF was creating this browser,
    // close it immediately instead of displaying it.
    if (closeRequested_) {
        tab->closingBrowser = true;
        browser->GetHost()->CloseBrowser(true);
        return;
    }

    if (!tab->internalPage &&
        (tabId == GetActiveTabId() ||
         (SplitVisible() && PaneOfTab(tabId) >= 0))) {
        ShowBrowser(*tab);
    } else {
        browser->GetHost()->WasHidden(true);

        HWND window = browser->GetHost()->GetWindowHandle();

        if (window) {
            ShowWindow(window, SW_HIDE);
        }
    }

    EnforceSingleVisibleView();
 }

    void ShowBrowser(TabRecord& tab) {
        if (!tab.browser) {
            return;
        }

        RECT rect{};
        GetBoundsForTab(tab.id, rect);

        HWND window =
            tab.browser->GetHost()->GetWindowHandle();

        // True when the page needs a repaint nudge from CEF: it changed size
        // or it was hidden and is being shown again.
        bool needsResizeNotice = false;

        if (window) {
            const int rawPageWidth = rect.right - rect.left;
            const int pageWidth = rawPageWidth > 0 ? rawPageWidth : 0;
            const int rawPageHeight = rect.bottom - rect.top;
            const int pageHeight = rawPageHeight > 0 ? rawPageHeight : 0;

            // ResizeUI() runs on every window move as well as every resize,
            // but the page area is relative to the window, so most passes
            // leave it exactly where it was. Re-moving, re-clipping and
            // repainting a GPU-composited page on every pass is what made
            // heavy pages stutter while dragging, so only touch the page
            // window when its placement really changed. A different HWND
            // (the tab's page was unloaded and recreated) always counts as
            // changed.
            const bool newWindow = window != tab.placedWindow;
            const bool moved = newWindow ||
                rect.left != tab.placedX || rect.top != tab.placedY;
            const bool resized = newWindow ||
                pageWidth != tab.placedW || pageHeight != tab.placedH;

            if (moved || resized) {
                MoveWindow(
                    window,
                    rect.left,
                    rect.top,
                    pageWidth,
                    pageHeight,
                    TRUE);
            }

            // Clip the CEF child window to a subtle rounded rectangle. The
            // region only depends on the page size, so it is rebuilt only
            // when that changes.
            if (resized && pageWidth > 0 && pageHeight > 0) {
                constexpr int pageCornerRadius = 12;
                HRGN pageRegion = CreateRoundRectRgn(
                    0,
                    0,
                    pageWidth + 1,
                    pageHeight + 1,
                    pageCornerRadius,
                    pageCornerRadius);
                if (pageRegion && !SetWindowRgn(window, pageRegion, TRUE)) {
                    DeleteObject(pageRegion);
                }
            }

            tab.placedWindow = window;
            tab.placedX = rect.left;
            tab.placedY = rect.top;
            tab.placedW = pageWidth;
            tab.placedH = pageHeight;

            const bool wasVisible = IsWindowVisible(window) != FALSE;
            ShowWindow(window, SW_SHOW);
            needsResizeNotice = resized || !wasVisible;
        }

        tab.browser->GetHost()->WasHidden(false);
        if (needsResizeNotice) {
            tab.browser->GetHost()->WasResized();
        }

        tab.lastActiveTime = GetTickCount64();
    }

    // Stops the active page rendering while the window is minimized. Audio
    // keeps playing; ShowBrowser() resumes rendering when the window returns.
    void HideActiveBrowser() {
        TabRecord* host = GetHostTab();
        if (host && SplitVisible()) {
            for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
                TabRecord* page = FindTab(host->splitPane[pane]);
                if (page && page->browser) {
                    page->browser->GetHost()->WasHidden(true);
                }
            }
            return;
        }
        TabRecord* active = GetActiveTab();
        if (active && !active->internalPage && active->browser) {
            active->browser->GetHost()->WasHidden(true);
        }
    }

    int GetActiveTabId() const {
        const TabRecord* host = HostTabConst();
        if (!host) {
            return -1;
        }
        if (SplitVisible()) {
            if (host->splitChanging[host->splitFocus]) return -1;
            return host->splitPane[host->splitFocus];  // -1 on the chooser
        }

        return host->id;
    }

    // --------------------------------------------------------
    // Tab closing
    // --------------------------------------------------------

    void CloseTab(int index) {
        if (index < 0 ||
            index >= static_cast<int>(tabs_.size())) {
            return;
        }

        const int closingId = tabs_[index].id;
        (void)closingId;

        const bool wasActive = index == activeTab_;

        // A split tab takes the pages of its other panes with it.
        if (tabs_[index].splitPreset != split::kPresetOff) {
            FlushPendingReplacements(index);
            for (int p = 0; p < tabs_[index].splitLayout.panes; ++p) {
                const int pageId = tabs_[index].splitPane[p];
                if (pageId >= 0 && pageId != tabs_[index].id) {
                    DestroySplitChild(pageId);
                }
            }
            if (wasActive) HideChoosers();
        }
        if (hoverCard_) hoverCard_->Hide();
        if (tabs_[index].icon) {
            DeleteObject(tabs_[index].icon);
            tabs_[index].icon = nullptr;
        }
        if (tabs_[index].thumb) {
            DeleteObject(tabs_[index].thumb);
            tabs_[index].thumb = nullptr;
        }

        if (wasActive && tabs_[index].internalPage) {
            HideInternalPages();
        }

        if (tabs_[index].browser) {
            // Hide first: CEF destroys the window asynchronously, and the
            // tab record is gone by then.
            if (HWND closingWindow =
                    tabs_[index].browser->GetHost()->GetWindowHandle()) {
                ShowWindow(closingWindow, SW_HIDE);
            }
            const int browserId = tabs_[index].browser->GetIdentifier();
            if (!closeRequested_ &&
                DownloadManager::Get().HasActiveForBrowser(browserId)) {
                // Closing the browser would cancel its download. Keep it
                // alive, hidden, until the download is done.
                retired_.push_back({tabs_[index].browser,
                                    tabs_[index].client, browserId, false});
                tabs_[index].browser->GetHost()->WasHidden(true);
            } else {
                tabs_[index].closingBrowser = true;
                tabs_[index].browser->GetHost()->CloseBrowser(true);
            }
        }

        tabs_.erase(tabs_.begin() + index);
        tabBar_->RemoveTab(index);

        if (tabs_.empty()) {
            activeTab_ = -1;
            CreateNewTab();
            return;
        }

        if (wasActive) {
            activeTab_ = std::min(
                index,
                static_cast<int>(tabs_.size()) - 1);
        } else if (activeTab_ > index) {
            --activeTab_;
        }

        // Landing on a split tab: bring its panes back too.
        if (!tabs_[activeTab_].internalPage &&
            tabs_[activeTab_].splitPreset != split::kPresetOff) {
            SelectTab(activeTab_);
            return;
        }

        tabBar_->SetActiveTab(activeTab_);
        UpdateAddressBar();

        TabRecord& selected = tabs_[activeTab_];

        if (selected.internalPage) {
            ShowInternalPage(selected.internalPage);
        } else if (selected.browser) {
            ShowBrowser(selected);
        } else if (!selected.browserCreating &&
                   !selected.closingBrowser) {
            CreateBrowserForTab(selected);
        }

        EnforceSingleVisibleView();

        (void)closingId;
    }

    // --------------------------------------------------------
    // Navigation
    // --------------------------------------------------------

    void NavigateActiveTab(const std::wstring& requestedUrl) {
    TabRecord* tab = GetActiveTab();

    if (!tab) {
        // Typing in the address bar while a split pane shows the chooser
        // opens the page in that pane.
        if (SplitVisible()) {
            TabRecord* host = GetHostTab();
            const std::wstring target =
                IsNewTabAlias(requestedUrl) ? GetNewTabUrl() : requestedUrl;
            if (host && InternalPageForUrl(target) == kPageNone) {
                OpenInPane(host->splitFocus, target, ValidCurrentContainer());
            }
        }
        return;
    }

    // "vibrium://newtab" loads the new tab page in this tab.
    const std::wstring url =
        IsNewTabAlias(requestedUrl) ? GetNewTabUrl() : requestedUrl;

    // "vibrium://settings", "vibrium://history" and "vibrium://downloads"
    // open (or switch to) the matching built-in page tab.
    const int page = InternalPageForUrl(url);
    if (page != kPageNone) {
        if (tab->internalPage == page) {
            UpdateAddressBar();
        } else {
            OpenInternalPage(page);
        }
        return;
    }

    // Navigating away from a built-in page turns its tab into a normal tab.
    if (tab->internalPage) {
        tab->internalPage = kPageNone;
        HideInternalPages();
    }

    tab->url = url;

    if (tab->browser) {
        tab->browser->GetMainFrame()->LoadURL(url);
    } else if (!tab->browserCreating) {
        CreateBrowserForTab(*tab);
    }
}

    // A bookmark opens in the isolation chosen in the new tab's drop menu.
    void OpenBookmark(const std::wstring& url) {
        const std::string chosen = ValidCurrentContainer();
        const TabRecord* tab = GetActiveTab();
        if (tab && !tab->internalPage && tab->containerId == chosen) {
            NavigateActiveTab(url);
        } else {
            CreateTab(url, L"New Tab", kPageNone, true, chosen);
        }
    }

    void EditBookmark(vibrium::Bookmark page, POINT at) {
        auto& store = vibrium::BookmarkStore::Get();
        const std::wstring oldUrl = page.url;
        const bool existing = store.Find(oldUrl) != nullptr;
        const auto answer =
            vibrium::PromptForBookmark(hwnd_, at, existing, &page);
        if (answer == vibrium::BookmarkEdit::kDone) {
            store.Put(oldUrl, page);
        } else if (answer == vibrium::BookmarkEdit::kRemove) {
            store.Erase(oldUrl);
            return;
        }
        UpdateBookmarks();
    }

    // The icon follows the page on screen; the bar is the same everywhere.
    void UpdateBookmarks() {
        TabRecord* tab = GetActiveTab();
        auto& store = vibrium::BookmarkStore::Get();
        const bool web = tab && !tab->internalPage &&
            HistoryStore::ShouldRecord(tab->url);
        if (searchBar_) {
            searchBar_->SetBookmarkState(
                web, web && store.Find(tab->url));
        }
        if (!bookmarkBar_) return;
        const bool was = !bookmarkBar_->Empty();
        vibrium::bookmark_internal::Accent() = Theme::Accent();
        bookmarkBar_->SetItems(store.List());
        if (was == bookmarkBar_->Empty()) ResizeUI();  // shown or hidden
    }

    // Site of the page on screen (the focused pane while split), or empty.
    std::string AdblockSite() {
        TabRecord* tab = GetActiveTab();
        if (!tab || tab->internalPage) return std::string();
        return vibrium::AdblockSiteStats::SiteOf(
            CefString(tab->url).ToString());
    }

    vibrium::AdblockPopup::Data AdblockData() {
        auto& service = vibrium::AdblockService::Get();
        const std::string site = AdblockSite();
        const auto counts = vibrium::AdblockSiteStats::Get().For(site);
        vibrium::AdblockPopup::Data data;
        data.site = CefString(site).ToWString();
        data.siteSession = counts.session;
        data.siteLifetime = counts.lifetime;
        data.allLifetime = service.history().Summarize().lifetime_blocked;
        data.listsLoaded = service.enabled();
        data.enabled = service.policy().blocking_enabled();
        data.siteEnabled = site.empty() ||
            !service.policy().IsSiteAllowed("https://" + site + "/");
        return data;
    }

    void UpdateAdblock() {
        if (!searchBar_) return;
        searchBar_->SetAdblockCount(
            vibrium::AdblockSiteStats::Get().For(AdblockSite()).session);
        if (adblockPopup_ && adblockPopup_->IsOpen()) {
            adblockPopup_->Update(AdblockData());
        }
    }

    // A switch applies to what is already on screen only after a reload.
    void ApplyAdblockChange() {
        TabRecord* tab = GetActiveTab();
        if (tab && tab->browser) tab->browser->Reload();
        UpdateAdblock();
    }

    void SetAdblockEnabled(bool on) {
        vibrium::AdblockService::Get().policy().SetBlockingEnabled(on);
        ApplyAdblockChange();
    }

    void SetAdblockOnSite(bool on) {
        const std::string site = AdblockSite();
        if (site.empty()) return;
        auto& policy = vibrium::AdblockService::Get().policy();
        if (on) {
            // Drop every allowlist entry that covers this site, including a
            // parent domain added from Settings.
            for (const std::string& entry : policy.AllowedSites()) {
                const std::string suffix = "." + entry;
                if (site == entry ||
                    (site.size() > suffix.size() &&
                     site.compare(site.size() - suffix.size(), suffix.size(),
                                  suffix) == 0)) {
                    policy.RemoveAllowedSite(entry);
                }
            }
        } else {
            policy.AddAllowedSite(site, nullptr);
        }
        ApplyAdblockChange();
    }

    int BookmarkBarHeight() const {
        return bookmarkBar_ && !bookmarkBar_->Empty()
            ? vibrium::BookmarkBar::kHeight : 0;
    }

    void UpdateAddressBar() {
        UpdateBookmarks();
        UpdateAdblock();
        TabRecord* tab = GetActiveTab();

        // A pane that still shows the chooser has no address.
        if (!tab && SplitVisible() && searchBar_) {
            searchBar_->SetText(L"");
            return;
        }

        if (tab && searchBar_) {
            // The new tab page shows an empty address bar with the caret
            // blinking, instead of its long file:// URL.
            if (!tab->internalPage && IsNewTabPageUrl(tab->url)) {
                searchBar_->SetText(L"");
                if (!suppressAddressFocus_) searchBar_->FocusAddress();
            } else {
                searchBar_->SetText(tab->url);
            }
        }
    }

    // Called when a tab finishes loading its main frame. The page may have
    // taken keyboard focus while loading, so give it back to the address bar
    // when this is the visible new tab page.
    void OnTabLoadEnd(int tabId) {
        CompletePendingReplacement(tabId);

        // Only the tab the sign-in happened in decides when to offer to save.
        if (pendingLogin_.active) {
            const TabRecord* signedIn = FindTab(tabId);
            if (signedIn && signedIn->browser &&
                signedIn->browser->GetIdentifier() == pendingLogin_.browserId) {
                MaybeShowPasswordPrompt(true);
            }
        }

        // Log the visit in the history (web pages only).
        if (TabRecord* loaded = FindTab(tabId)) {
            if (!loaded->internalPage &&
                HistoryStore::ShouldRecord(loaded->url)) {
                HistoryStore::Get().AddVisit(
                    loaded->url,
                    loaded->title == L"New Tab" ? std::wstring() : loaded->title);
            }
        }

        // Sign-ins happen while pages load: commit this container's cookies to
        // disk now instead of waiting for Chromium's ~30 second timer.
        if (const TabRecord* loadedTab = FindTab(tabId)) {
            // Empty id = the Normal profile, which needs the same treatment.
            FlushContainerStore(loadedTab->containerId);
        }

        if (tabId != GetActiveTabId() || !searchBar_) return;
        TabRecord* tab = GetActiveTab();
        PushIsolatedContainersToTab(tabId);
        if (tabId == GetActiveTabId() && tab && !tab->internalPage && IsNewTabPageUrl(tab->url)) {
            searchBar_->FocusAddress();
        }
    }

    static std::wstring LowerCopy(const std::wstring& value) {
        std::wstring out = value;
        for (auto& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
        return out;
    }

    // True for "vibrium://newtab" (any case, optional trailing slash).
    static bool IsNewTabAlias(const std::wstring& url) {
        std::wstring v = LowerCopy(url);
        while (!v.empty() && (v.back() == L'/' || v.back() == L' ')) v.pop_back();
        return v == L"vibrium://newtab";
    }

    // True when `url` is the built-in new tab page (ignoring the ?query/#hash).
    bool IsNewTabPageUrl(const std::wstring& url) const {
        if (url.empty()) return false;
        if (IsNewTabAlias(url)) return true;
        auto strip = [](std::wstring v) {
            const size_t cut = v.find_first_of(L"?#");
            if (cut != std::wstring::npos) v.erase(cut);
            return LowerCopy(v);
        };
        return strip(url) == strip(GetNewTabUrl());
    }

    // --------------------------------------------------------
    // Address and title updates
    // --------------------------------------------------------

    void OnAddressChanged(
        int tabId,
        const std::wstring& url) {

        TabRecord* tab = FindTab(tabId);

        if (!tab) {
            return;
        }

        const std::wstring previousUrl = tab->url;
        tab->url = url;

        // A website visited inside a container is listed in it (shown in
        // Settings > Isolation). Does nothing for non-http(s) pages or sites
        // already listed.
        if (!tab->containerId.empty()) {
            IsolatedContainers::Get().AddSite(tab->containerId, url);
        }

        // Clear the previous site's icon while a page of ANOTHER site loads.
        // Moving inside one site (single-page apps change the address without
        // loading a new page) keeps its icon, because the page does not list
        // its icons again. A fresh favicon callback replaces it when needed.
        if (tab->icon && !SameSiteForIcon(previousUrl, url)) {
            DeleteObject(tab->icon);
            tab->icon = nullptr;
            SyncTabSegments();
        }
        const int tabIndex = FindTabIndex(tabId);
        if (tabIndex >= 0 && tabBar_ && !SameSiteForIcon(previousUrl, url)) {
            tabBar_->SetTabIconBitmap(tabIndex, nullptr);
        }
        // Vibrium's own new-tab page has no favicon: its tab shows the app icon.
        if (tabIndex >= 0 && tabBar_ &&
            NewTabStateQueryHandler::IsNewTabPage(url)) {
            tabBar_->SetTabIconBitmap(tabIndex,
                                      vibrium::LoadIconBitmap(L"appicon.png", 64));
        }

        if (tabId == GetActiveTabId()) {
            UpdateAddressBar();
        }
    }

    void OnFaviconReady(int tabId, HBITMAP bitmap) {
        if (TabRecord* record = FindTab(tabId)) {
            if (bitmap) {
                // Keep a copy on disk for the Isolation page (once per 24
                // hours) and one for the split hover card / pane chooser.
                vibrium::FaviconCache::Get().Store(record->url, bitmap);
                HBITMAP copy = reinterpret_cast<HBITMAP>(CopyImage(
                    bitmap, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
                if (copy) {
                    if (record->icon) DeleteObject(record->icon);
                    record->icon = copy;
                }
            }
        }

        SyncTabSegments();  // a page in a split tab changed its icon

        // Pages in split panes are not in the tab strip.
        const int index = FindTabIndex(tabId);
        if (index < 0 || !tabBar_) {
            if (bitmap) DeleteObject(bitmap);
            return;
        }
        tabBar_->SetTabIconBitmap(index, bitmap);
    }

    void OnTitleChanged(
    int tabId,
    const std::wstring& title) {

    TabRecord* tab = FindTab(tabId);

    if (!tab) {
        return;
    }

    tab->title = title.empty() ? L"New Tab" : title;

    if (!tab->internalPage) {
        HistoryStore::Get().UpdateTitle(tab->url, tab->title);
    }

    const int index = FindTabIndex(tabId);

    if (index >= 0 && tabBar_) {
        tabBar_->SetTabTitle(index, tab->title);
    }
    RefreshChoosers();
    SyncTabSegments();  // a page in a split tab changed its title

    if (SelfTest::Get().OnTitleChanged(tab->title)) {
        RequestClose();
    }
 }

    // --------------------------------------------------------
    // Activity protection
    // --------------------------------------------------------

    void OnDownloadStarted(int tabId) {
        TabRecord* tab = FindTab(tabId);

        if (tab) {
            ++tab->activeDownloads;
        }
    }

    void OnDownloadUpdated(
        int tabId,
        CefRefPtr<CefDownloadItem> item) {

        TabRecord* tab = FindTab(tabId);

        if (!tab || !item) {
            return;
        }

        if (item->IsComplete() || item->IsCanceled()) {
            tab->activeDownloads =
                std::max(0, tab->activeDownloads - 1);
        }
    }

    void OnAudioStarted(int tabId) {
        TabRecord* tab = FindTab(tabId);

        if (tab) {
            tab->playingAudio = true;
        }
    }

    void OnAudioStopped(int tabId) {
        TabRecord* tab = FindTab(tabId);

        if (tab) {
            tab->playingAudio = false;
        }
    }

    bool IsProtected(const TabRecord& tab) const {
        if (tab.playingAudio) return true;
        return tab.browser &&
               DownloadManager::Get().HasActiveForBrowser(
                   tab.browser->GetIdentifier());
    }

    // --------------------------------------------------------
    // Memory manager
    // --------------------------------------------------------

    void CheckInactiveTabs() {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG unloadAfterMs = UnloadTimeoutMs();

        for (auto& tab : tabs_) {
            if (tab.id == GetActiveTabId()) {
                continue;
            }

            if (!tab.browser ||
                tab.browserCreating ||
                tab.closingBrowser) {
                continue;
            }

            if (IsProtected(tab)) {
                continue;
            }

            // A page that is on screen in a split pane is in use.
            if (SplitVisible() && PaneOfTab(tab.id) >= 0) {
                continue;
            }

            const ULONGLONG inactiveFor =
                now - tab.lastActiveTime;

            if (inactiveFor >= unloadAfterMs) {
                UnloadTab(tab);
            }
        }

        // Pages in split panes that are not on screen are unloaded the same way.
        for (auto& child : splitChildren_) {
            if (!child.browser || child.browserCreating ||
                child.closingBrowser || IsProtected(child)) {
                continue;
            }
            if (SplitVisible() && PaneOfTab(child.id) >= 0) continue;
            if (now - child.lastActiveTime >= unloadAfterMs) {
                UnloadTab(child);
            }
        }
    }

    void UnloadTab(TabRecord& tab) {
        if (!tab.browser ||
            tab.closingBrowser ||
            IsProtected(tab)) {
            return;
        }

        // Keep the URL and title in TabRecord.
        // The CEF page instance is closed to release resources.
        tab.closingBrowser = true;

        tab.browser->GetHost()->CloseBrowser(true);
    }

    void OnBrowserClosed(int tabId) {
    TabRecord* tab = FindTab(tabId);

    if (tab) {
        tab->browser = nullptr;
        tab->client = nullptr;
        tab->browserCreating = false;
        tab->closingBrowser = false;
    }

    if (closeRequested_) {
        FinishShutdownIfReady();
    }
 }

    // --------------------------------------------------------
    // Window resizing
    // --------------------------------------------------------


    void SetVideoFullscreen(int tabId, bool fullscreen) {
        if (!hwnd_) {
            return;
        }

        if (fullscreen) {
            // Any page on screen may go full screen, including one in a pane.
            if (videoFullscreen_ ||
                (tabId != GetActiveTabId() && PaneOfTab(tabId) < 0)) {
                return;
            }

            videoFullscreen_ = true;
            fullscreenTabId_ = tabId;
            windowedStyle_ = GetWindowLongPtrW(hwnd_, GWL_STYLE);
            windowedExStyle_ = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
            windowedPlacement_ = {};
            windowedPlacement_.length = sizeof(windowedPlacement_);
            GetWindowPlacement(hwnd_, &windowedPlacement_);

            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            HMONITOR target = MonitorFromWindow(
                hwnd_, MONITOR_DEFAULTTONEAREST);

            if (GetMonitorInfoW(target, &monitor)) {
                SetWindowLongPtrW(
                    hwnd_,
                    GWL_STYLE,
                    WS_POPUP | WS_VISIBLE);

                SetWindowPos(
                    hwnd_,
                    HWND_TOPMOST,
                    monitor.rcMonitor.left,
                    monitor.rcMonitor.top,
                    monitor.rcMonitor.right - monitor.rcMonitor.left,
                    monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                    SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
            } else {
                videoFullscreen_ = false;
                fullscreenTabId_ = -1;
                return;
            }
        } else {
            if (!videoFullscreen_ || tabId != fullscreenTabId_) {
                return;
            }

            videoFullscreen_ = false;
            fullscreenTabId_ = -1;

            SetWindowLongPtrW(hwnd_, GWL_STYLE, windowedStyle_);
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, windowedExStyle_);
            SetWindowPlacement(hwnd_, &windowedPlacement_);

            SetWindowPos(
                hwnd_,
                (windowedExStyle_ & WS_EX_TOPMOST)
                    ? HWND_TOPMOST
                    : HWND_NOTOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED |
                    SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        }

        ResizeUI();
    }

    void ResizeUI() {
        if (!hwnd_) {
            return;
        }

        // A minimized window has a parked rectangle far off-screen. Laying
        // out against it would corrupt the address-bar offset and re-show the
        // tab strip over the desktop. WM_SIZE runs again on restore.
        if (IsIconic(hwnd_)) {
            return;
        }

        RECT client{};
        GetClientRect(hwnd_, &client);

        const int width = client.right;
        const int height = client.bottom;

        if (tabBar_) {
            ShowWindow(
                tabBar_->GetHandle(),
                videoFullscreen_ ? SW_HIDE : SW_SHOW);
            tabBar_->Resize(
                0, 0, width, kTabBarHeight);
        }

        if (searchBar_) {
            // The tab strip is an overlay that covers the native caption row,
            // so the client area starts below the strip's top. Place the
            // address bar relative to the strip's real bottom edge so the
            // gap between the two is exactly kTabToAddressGap pixels.
            if (tabBar_ && tabBar_->GetHandle()) {
                RECT stripRect{};
                GetWindowRect(tabBar_->GetHandle(), &stripRect);
                POINT clientOrigin{0, 0};
                ClientToScreen(hwnd_, &clientOrigin);
                const int top = static_cast<int>(stripRect.bottom) +
                    kTabToAddressGap - kAddressPillInset -
                    static_cast<int>(clientOrigin.y);
                // The strip is a separate top-level window, so its screen
                // rectangle can be momentarily stale while the window moves
                // between monitors. Reject impossible offsets instead of
                // pushing the address bar and page below the window (that
                // is what turned the content area grey).
                searchBarTop_ = (top > 0 && top < 160)
                    ? top
                    : kSearchBarTop;
            }

            ShowWindow(
                searchBar_->GetHandle(),
                videoFullscreen_ ? SW_HIDE : SW_SHOW);
            searchBar_->Resize(
                0, searchBarTop_,
                width, kSearchBarHeight);
        }

        if (bookmarkBar_) {
            const int barHeight = videoFullscreen_ ? 0 : BookmarkBarHeight();
            MoveWindow(bookmarkBar_->Handle(), 0,
                       searchBarTop_ + kSearchBarHeight, width, barHeight, TRUE);
            ShowWindow(bookmarkBar_->Handle(),
                       barHeight > 0 ? SW_SHOWNA : SW_HIDE);
        }

        if (splitPicker_) splitPicker_->Hide();
        if (hoverCard_) hoverCard_->Hide();
        if (corner_) corner_->HideNow();
        UpdateCornerTimer();

        if (SplitVisible()) {
            ShowSplitPanes(false);  // the lists do not change when resizing
            InvalidateSplitFrame();
        } else {
            // Full-screen video shows its own page, even from a split pane.
            TabRecord* shown = ActiveBrowserTab();
            if (shown && shown->browser) ShowBrowser(*shown);
            if (SplitOn()) EnforceSingleVisibleView();
        }

        if (TabRecord* host = GetHostTab()) {
            if (host->internalPage) {
                ShowInternalPage(host->internalPage);
            }
        }

        RepositionDownloadPopup();
        RepositionPasswordBubble();

        (void)height;
    }

    // Shows the download icon (with its mini progress bar) next to the address
    // bar while anything downloads, and keeps it for a moment after the last
    // download ends so the full bar is seen.
    void UpdateDownloadIndicator() {
        if (!searchBar_) return;
        int percent = -1;
        const bool active = DownloadManager::Get().ActiveProgress(&percent);
        const ULONGLONG now = GetTickCount64();
        if (active) {
            indicatorHideAtMs_ = now + 1500;
        }
        const bool show = active || now < indicatorHideAtMs_;
        searchBar_->SetDownloadIndicator(show, active ? percent : 100);
    }

    // Requests `url` again as a download, through any live browser.
    void StartRetryDownload(const std::wstring& url) {
        CefRefPtr<CefBrowser> browser;
        if (TabRecord* active = GetActiveTab()) {
            if (!active->internalPage) browser = active->browser;
        }
        if (!browser) {
            for (auto& tab : tabs_) {
                if (tab.browser && !tab.closingBrowser) {
                    browser = tab.browser;
                    break;
                }
            }
        }
        if (!browser) {
            for (auto& entry : retired_) {
                if (!entry.closing) {
                    browser = entry.browser;
                    break;
                }
            }
        }
        if (browser) {
            browser->GetHost()->StartDownload(url);
            return;
        }
        // No browser exists yet: a short-lived tab starts it (it closes itself
        // once the download has been accepted).
        OpenUrlInNewTab(url, false);
    }

    // Anchors the download panel to the top-right corner of the page area.
    void RepositionDownloadPopup() {
        if (!downloadPopup_ || !hwnd_) return;
        RECT client{};
        GetClientRect(hwnd_, &client);
        POINT anchor{client.right - 14, searchBarTop_ + kSearchBarHeight + 6};
        ClientToScreen(hwnd_, &anchor);
        downloadPopup_->SetAnchor(anchor);
    }

    // ---- Passwords ---------------------------------------------------------

    // Anchors the save-password bubble just under the toolbar, top-right.
    void RepositionPasswordBubble() {
        if (!passwordBubble_ || !hwnd_) return;
        RECT client{};
        GetClientRect(hwnd_, &client);
        POINT anchor{client.right - 14, searchBarTop_ + kSearchBarHeight + 6};
        ClientToScreen(hwnd_, &anchor);
        passwordBubble_->SetAnchor(anchor);
    }

    bool OwnsBrowser(int browserId) const {
        for (const TabRecord& tab : tabs_) {
            if (tab.browser && tab.browser->GetIdentifier() == browserId) {
                return true;
            }
        }
        return false;
    }

    // The isolated container of the tab that owns `browserId` ("" = profile).
    std::wstring ScopeForBrowser(int browserId) {
        for (const TabRecord& tab : tabs_) {
            if (tab.browser && tab.browser->GetIdentifier() == browserId) {
                return std::wstring(tab.containerId.begin(), tab.containerId.end());
            }
        }
        return std::wstring();
    }

    // A sign-in was submitted in a tab. Chrome only offers to save once the
    // login went through, so the offer waits for the next page load (or a few
    // seconds, for sites that sign in without navigating).
    void OnPasswordCaptured(const PasswordQueryHandler::Capture& capture) {
        pendingLogin_.browserId = capture.browserId;
        pendingLogin_.origin = capture.origin;
        pendingLogin_.username = capture.username;
        pendingLogin_.password = capture.password;
        pendingLogin_.atMs = GetTickCount64();
        pendingLogin_.active = true;
        SetTimer(hwnd_, kPasswordPromptTimer, 600, nullptr);
    }

    void ClearPendingLogin() {
        SecureZeroMemory(pendingLogin_.password.data(),
                         pendingLogin_.password.size() * sizeof(wchar_t));
        pendingLogin_ = PendingLogin{};
        KillTimer(hwnd_, kPasswordPromptTimer);
    }

    // `force` = a page finished loading; otherwise only after the grace time.
    void MaybeShowPasswordPrompt(bool pageLoaded) {
        if (!pendingLogin_.active || !passwordBubble_) return;
        const ULONGLONG age = GetTickCount64() - pendingLogin_.atMs;
        if (age > 60000) { ClearPendingLogin(); return; }
        if (!pageLoaded && age < 2500) return;
        if (pageLoaded && age < 250) return;  // the submit's own load events

        TabRecord* tab = GetActiveTab();
        if (!tab || !tab->browser ||
            tab->browser->GetIdentifier() != pendingLogin_.browserId) {
            ClearPendingLogin();  // the user left that tab: do not nag
            return;
        }

        PasswordStore& store = PasswordStore::Get();
        const std::wstring scope(tab->containerId.begin(), tab->containerId.end());
        bool update = false;
        for (const PasswordEntry* e :
             store.Find(pendingLogin_.origin, scope)) {
            if (e->username == pendingLogin_.username) update = true;
        }
        passwordBubble_->Prompt(pendingLogin_.origin, pendingLogin_.username,
                                pendingLogin_.password, scope, update);
        ClearPendingLogin();
    }

    // --------------------------------------------------------
    // Split screen
    // --------------------------------------------------------
    //
    // One tab can be split into up to four panes that share the page area. The
    // split belongs to that tab (the "host"): the tab's own page sits in one
    // pane and the pages of the other panes are held in splitChildren_, so the
    // tab strip still shows a single tab. A pane without a page shows the
    // chooser (URL box, isolation, open tabs). The gaps between panes are
    // dividers the user can drag. A built-in page (Settings...) covers the
    // whole area while it is the selected tab.

    static constexpr int kSplitGap = 10;        // pixels between panes
    static constexpr int kSplitFrameInset = 3;  // room for the focus ring

    // True when the selected tab is split (even if its panes are hidden).
    bool SplitOn() const {
        const TabRecord* host = HostTabConst();
        return host && host->splitPreset != split::kPresetOff;
    }

    // True while the selected tab's panes are on screen.
    bool SplitVisible() const {
        const TabRecord* host = HostTabConst();
        return host && host->splitPreset != split::kPresetOff &&
               !host->internalPage && !videoFullscreen_;
    }

    // The pane that shows page `tabId` in the selected tab's split, or -1.
    int PaneOfTab(int tabId) const {
        const TabRecord* host = HostTabConst();
        if (!host || host->splitPreset == split::kPresetOff || tabId < 0) {
            return -1;
        }
        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            if (host->splitPane[pane] == tabId) return pane;
        }
        return -1;
    }

    int IndexOfTab(int tabId) const {
        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            if (tabs_[i].id == tabId) return i;
        }
        return -1;
    }

    // The page that is on screen full size: the full-screen video's page, or
    // else the page the user is working in.
    TabRecord* ActiveBrowserTab() {
        return videoFullscreen_ ? FindTab(fullscreenTabId_) : GetActiveTab();
    }

    // The page area the panes share (a little smaller than a single page, to
    // leave room for the focus ring around the outer panes).
    void GetSplitArea(RECT& area) const {
        GetBrowserBounds(area);
        area.left += kSplitFrameInset;
        area.top += kSplitFrameInset;
        area.right -= kSplitFrameInset;
        area.bottom -= kSplitFrameInset;
        if (area.right < area.left) area.right = area.left;
        if (area.bottom < area.top) area.bottom = area.top;
    }

    split::PixelRect SplitAreaPixels() const {
        RECT area{};
        GetSplitArea(area);
        return split::PixelRect{area.left, area.top, area.right, area.bottom};
    }

    void GetPaneBounds(const TabRecord& host, int pane, RECT& rect) const {
        const split::PixelRect r = split::PaneRect(
            host.splitLayout, pane, SplitAreaPixels(), kSplitGap);
        rect = RECT{r.left, r.top, r.right, r.bottom};
    }

    // Where page `tabId` is drawn: its pane while a split is showing,
    // otherwise the whole page area.
    void GetBoundsForTab(int tabId, RECT& rect) const {
        GetBrowserBounds(rect);
        if (!SplitVisible()) return;

        const int pane = PaneOfTab(tabId);
        if (pane < 0) return;
        GetPaneBounds(*HostTabConst(), pane, rect);
    }

    // "https://www.example.com/a?b" -> "example.com"
    std::wstring DisplayHost(const std::wstring& url) const {
        if (url.empty() || IsNewTabPageUrl(url)) return L"New tab";
        size_t start = url.find(L"://");
        start = start == std::wstring::npos ? 0 : start + 3;
        const size_t end = url.find_first_of(L"/?#", start);
        std::wstring host = url.substr(
            start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (host.rfind(L"www.", 0) == 0) host.erase(0, 4);
        return host;
    }

    // ---- choosers (what an empty pane shows) ----

    SplitChooser* EnsureChooser(int pane) {
        if (pane < 0 || pane >= split::kMaxPanes || !hwnd_) return nullptr;
        if (!choosers_[pane]) {
            auto chooser = std::make_unique<SplitChooser>(pane);
            if (!chooser->Create(hwnd_, instance_)) return nullptr;
            chooser->SetOnOpenUrl([this](int p, const std::wstring& input,
                                         const std::string& isolationId) {
                const std::wstring url =
                    searchBar_ ? searchBar_->ResolveInput(input) : input;
                if (!url.empty()) OpenInPane(p, url, isolationId);
            });
            chooser->SetOnPickTab(
                [this](int p, int tabId) { MoveTabIntoPane(p, tabId); });
            chooser->SetOnFocus([this](int p) { SetSplitFocus(p); });
            chooser->SetOnBack([this](int p) { CancelChange(p); });
            choosers_[pane] = std::move(chooser);
            chooserCreated_ = true;
        }
        return choosers_[pane].get();
    }

    void HideChoosers() {
        for (auto& chooser : choosers_) {
            if (chooser) chooser->Hide();
        }
    }

    // Fills the visible choosers with the isolations and the open tabs.
    void RefreshChoosers() {
        const TabRecord* host = HostTabConst();
        if (!host || !SplitVisible()) return;

        bool anyEmpty = false;
        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            if (host->splitPane[pane] < 0 || host->splitChanging[pane]) {
                anyEmpty = true;
            }
        }
        if (!anyEmpty) return;

        std::vector<SplitChooser::Isolation> isolations;
        isolations.push_back({std::string(), L"Normal", RGB(150, 150, 158)});
        for (const IsolatedContainer& container :
             IsolatedContainers::Get().All()) {
            int r = 0, g = 0, b = 0;
            IsolatedContainers::ColorRgb(container.colorIndex, &r, &g, &b);
            isolations.push_back({container.id, container.name, RGB(r, g, b)});
        }

        // Open tabs a pane can take: ordinary pages that are not themselves
        // split (the selected tab is the host, so it is left out).
        std::vector<SplitChooser::OpenTab> openTabs;
        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            const TabRecord& tab = tabs_[i];
            if (i == activeTab_ || tab.internalPage != kPageNone ||
                tab.splitPreset != split::kPresetOff) {
                continue;
            }
            openTabs.push_back(
                {tab.id, tab.title, DisplayHost(tab.url), tab.icon});
        }

        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            if (host->splitPane[pane] >= 0 && !host->splitChanging[pane]) continue;
            if (SplitChooser* chooser = EnsureChooser(pane)) {
                chooser->RefreshColours();
                chooser->SetData(isolations, openTabs, ValidCurrentContainer());
            }
        }
    }

    // Puts every pane on screen: pages in their rectangles (created if they
    // are not loaded), choosers over the panes that have no page yet.
    void ShowSplitPanes(bool refreshChoosers = true) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible()) return;

        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            const int pageId = host->splitPane[pane];
            const bool changing = host->splitChanging[pane];
            TabRecord* page = pageId >= 0 ? FindTab(pageId) : nullptr;
            if (page && !page->internalPage && !changing) {
                if (choosers_[pane]) choosers_[pane]->Hide();
                if (page->browser) {
                    ShowBrowser(*page);
                } else if (!page->browserCreating && !page->closingBrowser) {
                    CreateBrowserForTab(*page);
                }
            } else if (SplitChooser* chooser = EnsureChooser(pane)) {
                // Empty, or the user chose "Change page": the old page waits
                // out of sight behind the chooser.
                if (changing && page && page->browser) {
                    if (HWND window = page->browser->GetHost()->GetWindowHandle()) {
                        ShowWindow(window, SW_HIDE);
                    }
                    page->browser->GetHost()->WasHidden(true);
                }
                chooser->SetBackVisible(changing);
                RECT rect{};
                GetPaneBounds(*host, pane, rect);
                chooser->Place(rect);
            }
        }
        for (int pane = host->splitLayout.panes; pane < split::kMaxPanes; ++pane) {
            if (choosers_[pane]) choosers_[pane]->Hide();
        }
        if (refreshChoosers || chooserCreated_) {
            chooserCreated_ = false;
            RefreshChoosers();
        }
    }

    // Keeps the toolbar button, the picker and the focus ring in step.
    void SyncSplitUi() {
        const TabRecord* host = HostTabConst();
        const bool on = host && host->splitPreset != split::kPresetOff;
        if (searchBar_) searchBar_->SetSplitActive(on);
        if (splitPicker_) {
            splitPicker_->SetCurrentPreset(on ? host->splitPreset
                                              : split::kPresetOff);
        }
        InvalidateSplitFrame();
        UpdateCornerTimer();
        SyncTabSegments();
    }

    // Repaints the gaps between the panes (where the focus ring is drawn).
    // The panes themselves are separate windows and are left alone.
    void InvalidateSplitFrame() {
        const TabRecord* host = HostTabConst();
        if (!hwnd_ || !host || !SplitVisible()) return;

        RECT outer{};
        GetSplitArea(outer);
        InflateRect(&outer, kSplitFrameInset + 1, kSplitFrameInset + 1);
        HRGN region = CreateRectRgnIndirect(&outer);
        if (!region) return;
        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            RECT paneRect{};
            GetPaneBounds(*host, pane, paneRect);
            HRGN paneRegion = CreateRectRgnIndirect(&paneRect);
            if (paneRegion) {
                CombineRgn(region, region, paneRegion, RGN_DIFF);
                DeleteObject(paneRegion);
            }
        }
        RedrawWindow(hwnd_, nullptr, region, RDW_INVALIDATE | RDW_ERASE);
        DeleteObject(region);
    }

    // Accent outline around the focused pane, drawn into the gap around it.
    void PaintSplitFrame(HDC hdc) {
        const TabRecord* host = HostTabConst();
        if (!host || !SplitVisible()) return;
        RECT ring{};
        GetPaneBounds(*host, host->splitFocus, ring);
        InflateRect(&ring, kSplitFrameInset, kSplitFrameInset);

        HPEN pen = CreatePen(PS_SOLID, 2, Theme::Accent());
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        vibrium::SmoothRoundRect(hdc, ring.left, ring.top, ring.right, ring.bottom, 18, 18);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }

    // ---- layouts ----

    // The user picked a layout in the picker: split the selected tab. Nothing
    // is opened; new panes show the chooser.
    void ApplySplitPreset(int presetId) {
        const split::Preset* preset = split::FindPreset(presetId);
        TabRecord* host = GetHostTab();
        if (!preset || !host || host->internalPage || closeRequested_) return;

        if (preset->panes <= 1) {
            ExitSplit();
            return;
        }

        FlushPendingReplacements(activeTab_);
        host = GetHostTab();

        // Pages already in panes keep their place. The tab's own page has to
        // stay in some pane, so it moves to the first one if its pane is gone.
        const bool wasSplit = host->splitPreset != split::kPresetOff;
        const int oldPanes = wasSplit ? host->splitLayout.panes : 1;
        int ids[split::kMaxPanes] = {-1, -1, -1, -1};
        if (wasSplit) {
            for (int i = 0; i < oldPanes && i < preset->panes; ++i) {
                ids[i] = host->splitPane[i];
            }
        } else {
            ids[0] = host->id;
        }
        bool hostKept = false;
        for (int i = 0; i < preset->panes; ++i) {
            if (ids[i] == host->id) hostKept = true;
        }
        if (!hostKept) ids[0] = host->id;

        // Pages that lost their pane go back to the tab strip.
        std::vector<int> dropped;
        if (wasSplit) {
            for (int i = 0; i < oldPanes; ++i) {
                const int id = host->splitPane[i];
                if (id < 0 || id == host->id) continue;
                bool stillThere = false;
                for (int j = 0; j < preset->panes; ++j) {
                    if (ids[j] == id) stillThere = true;
                }
                if (!stillThere) dropped.push_back(id);
            }
        }

        host->splitPreset = presetId;
        host->splitLayout = split::LayoutFromPreset(*preset);
        for (int i = 0; i < split::kMaxPanes; ++i) {
            host->splitPane[i] = i < preset->panes ? ids[i] : -1;
            host->splitChanging[i] = false;
        }
        if (host->splitFocus >= preset->panes) host->splitFocus = 0;

        for (int id : dropped) ReleaseSplitChild(id);  // may move tabs_

        SelectTab(activeTab_);
    }

    // Back to one page. The pages that were in other panes return to the tab
    // strip as normal tabs.
    void ExitSplit() { ExitSplitAt(activeTab_); }

    void ExitSplitAt(int hostIndex) {
        if (hostIndex < 0 || hostIndex >= static_cast<int>(tabs_.size()) ||
            tabs_[hostIndex].splitPreset == split::kPresetOff) {
            return;
        }
        FlushPendingReplacements(hostIndex);

        TabRecord& host = tabs_[hostIndex];
        std::vector<int> pages;
        for (int p = 0; p < host.splitLayout.panes; ++p) {
            const int id = host.splitPane[p];
            if (id >= 0 && id != host.id) pages.push_back(id);
        }
        host.splitPreset = split::kPresetOff;
        host.splitLayout = split::Layout();
        for (int& id : host.splitPane) id = -1;
        for (bool& changing : host.splitChanging) changing = false;
        host.splitFocus = 0;
        host.splitCollapsed = false;
        host.splitName = L"Split View";
        host.savedSplitId = 0;

        const bool isActive = hostIndex == activeTab_;
        if (isActive) HideChoosers();
        for (int id : pages) ReleaseSplitChild(id);  // may move tabs_
        if (isActive) SelectTab(activeTab_);
        SyncTabSegments();
    }

    // A pane's page becomes an ordinary tab at the end of the tab strip.
    void ReleaseSplitChild(int tabId) {
        for (size_t i = 0; i < splitChildren_.size(); ++i) {
            if (splitChildren_[i].id != tabId) continue;

            TabRecord page = std::move(splitChildren_[i]);
            splitChildren_.erase(splitChildren_.begin() + i);
            page.isSplitChild = false;
            if (page.browser) {
                if (HWND window = page.browser->GetHost()->GetWindowHandle()) {
                    ShowWindow(window, SW_HIDE);
                }
                page.browser->GetHost()->WasHidden(true);
            }

            tabs_.push_back(std::move(page));
            const int index = static_cast<int>(tabs_.size()) - 1;
            const TabRecord& added = tabs_[index];
            tabBar_->AddTab(added.title);
            if (added.icon) {
                tabBar_->SetTabIconBitmap(
                    index, reinterpret_cast<HBITMAP>(CopyImage(
                               added.icon, IMAGE_BITMAP, 0, 0,
                               LR_CREATEDIBSECTION)));
            }
            if (!added.containerId.empty()) {
                ApplyIsolatedBadge(index, added.containerId);
            }
            return;
        }
    }

    // Closes a pane's page for good (its tab was closed).
    void DestroySplitChild(int tabId) {
        for (size_t i = 0; i < splitChildren_.size(); ++i) {
            if (splitChildren_[i].id != tabId) continue;

            TabRecord& child = splitChildren_[i];
            if (child.browser) {
                if (HWND window = child.browser->GetHost()->GetWindowHandle()) {
                    ShowWindow(window, SW_HIDE);
                }
                const int browserId = child.browser->GetIdentifier();
                if (!closeRequested_ &&
                    DownloadManager::Get().HasActiveForBrowser(browserId)) {
                    // Keep it alive, hidden, until its download is done.
                    retired_.push_back(
                        {child.browser, child.client, browserId, false});
                    child.browser->GetHost()->WasHidden(true);
                } else {
                    child.closingBrowser = true;
                    child.browser->GetHost()->CloseBrowser(true);
                }
            }
            if (child.icon) DeleteObject(child.icon);
            if (child.thumb) DeleteObject(child.thumb);
            splitChildren_.erase(splitChildren_.begin() + i);
            return;
        }
    }

    // ---- saved split views ----

    void SaveSplitView() {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible()) return;
        vibrium::SavedSplit view;
        view.preset = host->splitPreset;
        std::wstring sites;
        for (int p = 0; p < host->splitLayout.panes; ++p) {
            const int id = host->splitPane[p];
            const TabRecord* page = id == host->id ? host : nullptr;
            for (const TabRecord& child : splitChildren_) {
                if (child.id == id) page = &child;
            }
            if (!page) continue;
            view.url[p] = page->url;
            view.container[p] = page->containerId;
            std::wstring site = vibrium::FaviconHost(page->url);
            if (site.rfind(L"www.", 0) == 0) site.erase(0, 4);
            site = site.substr(0, site.find(L'.'));
            if (!site.empty()) sites += (sites.empty() ? L"" : L" + ") + site;
        }
        view.name = host->splitName != L"Split View" || sites.empty()
                        ? host->splitName
                        : sites;
        const int id = vibrium::SavedSplitStore::Get().Add(std::move(view));
        if (id) host->savedSplitId = id;
    }

    // Opens a saved view in a new tab, leaving the current tabs alone.
    void LoadSplitView(const vibrium::SavedSplit& view) {
        if (closeRequested_) return;
        CreateTab(view.url[0].empty() ? GetNewTabUrl() : view.url[0],
                  L"New Tab", kPageNone, true, view.container[0]);
        ApplySplitPreset(view.preset);
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible()) return;
        host->splitName = view.name;
        host->savedSplitId = view.id;
        for (int p = 1; p < host->splitLayout.panes; ++p) {
            if (!view.url[p].empty()) {
                OpenInPane(p, view.url[p], view.container[p]);
            }
        }
        SyncTabSegments();
    }

    // ---- filling a pane ----

    // Loads `url` in a new page inside pane `pane` of the selected split tab.
    // On a pane that is changing its page, the old page closes once the new
    // one has loaded.
    void OpenInPane(int pane, const std::wstring& url,
                    const std::string& containerId) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible() || pane < 0 ||
            pane >= host->splitLayout.panes) {
            return;
        }
        const int existing = host->splitPane[pane];
        if (existing >= 0 && !host->splitChanging[pane]) return;

        const std::wstring target = IsNewTabAlias(url) ? GetNewTabUrl() : url;
        const int internal = InternalPageForUrl(target);
        if (internal != kPageNone) {  // Settings and friends are full tabs
            OpenInternalPage(internal);
            return;
        }

        TabRecord page;
        page.id = nextTabId_++;
        page.url = target;
        page.containerId = IsolatedContainers::Get().Find(containerId)
                               ? containerId
                               : std::string();
        page.isSplitChild = true;
        page.lastActiveTime = GetTickCount64();
        const int pageId = page.id;
        splitChildren_.push_back(std::move(page));
        if (existing >= 0) pendingReplace_.push_back({pageId, existing});

        host = GetHostTab();
        host->splitChanging[pane] = false;
        host->splitPane[pane] = pageId;
        host->splitFocus = pane;
        if (choosers_[pane]) choosers_[pane]->Hide();

        ShowSplitPanes();  // creates the page in the pane's rectangle
        suppressAddressFocus_ = true;
        UpdateAddressBar();
        suppressAddressFocus_ = false;
        SyncContainerFromActiveTab();
        InvalidateSplitFrame();
        SyncTabSegments();
    }

    // Takes an open tab out of the tab strip and shows it in pane `pane`. On a
    // pane that is changing its page the old page closes right away (the tab
    // is already loaded).
    void MoveTabIntoPane(int pane, int tabId) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible() || pane < 0 ||
            pane >= host->splitLayout.panes) {
            return;
        }
        const int existing = host->splitPane[pane];
        if (existing >= 0 && !host->splitChanging[pane]) return;

        const int index = FindTabIndex(tabId);
        if (index < 0 || index == activeTab_ ||
            tabs_[index].internalPage != kPageNone ||
            tabs_[index].splitPreset != split::kPresetOff) {
            return;
        }

        TabRecord moved = std::move(tabs_[index]);
        tabs_.erase(tabs_.begin() + index);
        tabBar_->RemoveTab(index);
        if (index < activeTab_) --activeTab_;

        moved.isSplitChild = true;
        splitChildren_.push_back(std::move(moved));

        host = GetHostTab();
        host->splitChanging[pane] = false;
        host->splitPane[pane] = tabId;
        host->splitFocus = pane;
        if (choosers_[pane]) choosers_[pane]->Hide();

        if (existing >= 0) ReplaceFinished(activeTab_, tabId, existing);

        ShowSplitPanes();
        suppressAddressFocus_ = true;
        UpdateAddressBar();
        suppressAddressFocus_ = false;
        SyncContainerFromActiveTab();
        InvalidateSplitFrame();
        SyncTabSegments();
    }

    // ---- close / remove / change a pane (the hover card's buttons) ----

    void OnSplitPaneAction(int hostTabId, int pane,
                           SplitHoverCard::PaneAction action) {
        const int index = IndexOfTab(hostTabId);
        if (index < 0) return;
        switch (action) {
            case SplitHoverCard::PaneAction::kClose:
                DetachPane(index, pane, true);
                break;
            case SplitHoverCard::PaneAction::kRemove:
                DetachPane(index, pane, false);
                break;
            case SplitHoverCard::PaneAction::kChange:
                BeginChangePage(hostTabId, pane);
                break;
            case SplitHoverCard::PaneAction::kRemoveAll:
                ExitSplitAt(index);
                break;
            case SplitHoverCard::PaneAction::kRename:
                RenameSplit(hostTabId);
                break;
        }
    }

    void RenameSplit(int hostTabId) {
        int index = IndexOfTab(hostTabId);
        if (index < 0) return;
        std::wstring name;
        if (!PromptForName(hwnd_, L"Rename", L"Name this split view",
                           tabs_[index].splitName, Theme::Accent(), &name)) {
            return;
        }
        // The tabs may have moved while the box was open.
        index = IndexOfTab(hostTabId);
        if (index < 0) return;
        tabs_[index].splitName = name;
        vibrium::SavedSplitStore::Get().Rename(tabs_[index].savedSplitId, name);
        SyncTabSegments();
    }

    // Closes the pane's page (close = true) or turns it into a tab of its own
    // (close = false). An empty pane is simply taken away.
    void DetachPane(int hostIndex, int pane, bool close) {
        if (hostIndex < 0 || hostIndex >= static_cast<int>(tabs_.size()) ||
            tabs_[hostIndex].splitPreset == split::kPresetOff || pane < 0 ||
            pane >= tabs_[hostIndex].splitLayout.panes) {
            return;
        }
        FlushPendingReplacements(hostIndex);

        TabRecord* host = &tabs_[hostIndex];
        const int page = host->splitPane[pane];

        if (page < 0) {
            RemovePaneSlot(hostIndex, pane);
            AfterSplitChange(hostIndex);
            return;
        }

        if (page == host->id) {
            // The tab's own page: another page takes over the tab first.
            int other = -1;
            for (int j = 0; j < host->splitLayout.panes; ++j) {
                if (j != pane && host->splitPane[j] >= 0 &&
                    host->splitPane[j] != host->id) {
                    other = host->splitPane[j];
                    break;
                }
            }
            if (other < 0) {
                // Nothing else is loaded in the split.
                if (close) {
                    CloseTab(hostIndex);
                } else {
                    ExitSplitAt(hostIndex);
                }
                return;
            }
            PromoteToHost(hostIndex, other);
            host = &tabs_[hostIndex];
            // `page` is now an ordinary page in splitChildren_.
        }

        if (close) {
            DestroySplitChild(page);
            host->splitPane[pane] = -1;
            host->splitChanging[pane] = false;
        } else {
            ReleaseSplitChild(page);  // appends to tabs_
            RemovePaneSlot(hostIndex, pane);
        }
        AfterSplitChange(hostIndex);
    }

    // Takes pane `pane` out of the layout. Fewer panes means the standard
    // layout for that count; with one pane left the split ends.
    void RemovePaneSlot(int hostIndex, int pane) {
        TabRecord& host = tabs_[hostIndex];
        const int count = host.splitLayout.panes;
        for (int i = pane; i < count - 1; ++i) {
            host.splitPane[i] = host.splitPane[i + 1];
            host.splitChanging[i] = host.splitChanging[i + 1];
        }
        host.splitPane[count - 1] = -1;
        host.splitChanging[count - 1] = false;

        const int remaining = count - 1;
        if (remaining <= 1) {
            ExitSplitAt(hostIndex);
            return;
        }
        const split::Preset* preset =
            split::FindPreset(split::DefaultPresetForCount(remaining));
        if (!preset) return;
        host.splitPreset = preset->id;
        host.splitLayout = split::LayoutFromPreset(*preset);
        if (host.splitFocus > pane) --host.splitFocus;
        if (host.splitFocus >= remaining) host.splitFocus = remaining - 1;
    }

    void AfterSplitChange(int hostIndex) {
        SyncTabSegments();
        if (hoverCard_) hoverCard_->Hide();
        if (hostIndex >= 0 && hostIndex < static_cast<int>(tabs_.size()) &&
            hostIndex == activeTab_) {
            SelectTab(activeTab_);
        }
    }

    // The page in `childId` takes over the tab strip entry of the host tab
    // (title, icon, isolation) and the split. The page the tab had becomes an
    // ordinary pane page in splitChildren_.
    void PromoteToHost(int hostIndex, int childId) {
        size_t childPos = splitChildren_.size();
        for (size_t i = 0; i < splitChildren_.size(); ++i) {
            if (splitChildren_[i].id == childId) childPos = i;
        }
        if (childPos == splitChildren_.size() || hostIndex < 0 ||
            hostIndex >= static_cast<int>(tabs_.size())) {
            return;
        }

        TabRecord& host = tabs_[hostIndex];
        TabRecord& child = splitChildren_[childPos];
        std::swap(host, child);  // ids, browsers and icons travel with pages

        // The split belongs to the tab: copy it to the promoted page.
        host.splitPreset = child.splitPreset;
        host.splitLayout = child.splitLayout;
        host.splitFocus = child.splitFocus;
        host.splitCollapsed = child.splitCollapsed;
        host.splitName = child.splitName;
        host.savedSplitId = child.savedSplitId;
        for (int i = 0; i < split::kMaxPanes; ++i) {
            host.splitPane[i] = child.splitPane[i];
            host.splitChanging[i] = child.splitChanging[i];
            child.splitPane[i] = -1;
            child.splitChanging[i] = false;
        }
        child.splitPreset = split::kPresetOff;
        child.splitLayout = split::Layout();
        child.splitFocus = 0;
        host.isSplitChild = false;
        child.isSplitChild = true;

        if (!tabBar_) return;
        tabBar_->SetTabTitle(hostIndex, host.title);
        HBITMAP icon = nullptr;
        if (host.icon) {
            icon = reinterpret_cast<HBITMAP>(
                CopyImage(host.icon, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
        } else if (NewTabStateQueryHandler::IsNewTabPage(host.url)) {
            icon = vibrium::LoadIconBitmap(L"appicon.png", 64);
        }
        tabBar_->SetTabIconBitmap(hostIndex, icon);
        if (host.containerId.empty()) {
            tabBar_->ClearTabBadge(hostIndex);
        } else {
            ApplyIsolatedBadge(hostIndex, host.containerId);
        }
    }

    // ---- "Change page" ----

    // Shows the chooser (with a back arrow) over the pane. The pane's page is
    // only closed after the replacement has loaded.
    void BeginChangePage(int hostTabId, int pane) {
        int index = IndexOfTab(hostTabId);
        if (index < 0) return;
        FlushPendingReplacements(index);
        index = IndexOfTab(hostTabId);
        if (index < 0) return;
        if (index != activeTab_) SelectTab(index);

        TabRecord* host = GetHostTab();
        if (!host || host->splitPreset == split::kPresetOff || pane < 0 ||
            pane >= host->splitLayout.panes || host->splitPane[pane] < 0) {
            return;
        }
        host->splitChanging[pane] = true;
        host->splitFocus = pane;

        ShowSplitPanes();
        if (choosers_[pane]) choosers_[pane]->FocusUrl();
        suppressAddressFocus_ = true;
        UpdateAddressBar();
        suppressAddressFocus_ = false;
        InvalidateSplitFrame();
    }

    // The back arrow: keep the page the pane had.
    void CancelChange(int pane) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible() || pane < 0 ||
            pane >= host->splitLayout.panes || !host->splitChanging[pane]) {
            return;
        }
        host->splitChanging[pane] = false;
        ShowSplitPanes();  // the old page comes back, the chooser goes
        suppressAddressFocus_ = true;
        UpdateAddressBar();
        suppressAddressFocus_ = false;
        SyncContainerFromActiveTab();
        InvalidateSplitFrame();
        SyncTabSegments();
    }

    // The new page of a "Change page" finished loading: now the old one goes.
    void CompletePendingReplacement(int newId) {
        for (size_t i = 0; i < pendingReplace_.size(); ++i) {
            if (pendingReplace_[i].first != newId) continue;
            const int oldId = pendingReplace_[i].second;
            pendingReplace_.erase(pendingReplace_.begin() + i);

            for (int h = 0; h < static_cast<int>(tabs_.size()); ++h) {
                for (int p = 0; p < tabs_[h].splitLayout.panes; ++p) {
                    if (tabs_[h].splitPane[p] == newId) {
                        ReplaceFinished(h, newId, oldId);
                        return;
                    }
                }
            }
            DestroySplitChild(oldId);  // the new page is gone; tidy up
            return;
        }
    }

    // Finishes every replacement still waiting in this tab's split (before
    // something else changes the split).
    void FlushPendingReplacements(int hostIndex) {
        for (;;) {
            bool didOne = false;
            for (size_t i = 0; i < pendingReplace_.size() && !didOne; ++i) {
                if (hostIndex < 0 ||
                    hostIndex >= static_cast<int>(tabs_.size())) {
                    return;
                }
                const int newId = pendingReplace_[i].first;
                const int oldId = pendingReplace_[i].second;
                const TabRecord& host = tabs_[hostIndex];
                for (int p = 0; p < host.splitLayout.panes; ++p) {
                    if (host.splitPane[p] == newId) {
                        pendingReplace_.erase(pendingReplace_.begin() + i);
                        ReplaceFinished(hostIndex, newId, oldId);
                        didOne = true;
                        break;
                    }
                }
            }
            if (!didOne) break;
        }
    }

    // Closes the page that `newId` replaced. If that was the tab's own page,
    // the new page takes over the tab first.
    void ReplaceFinished(int hostIndex, int newId, int oldId) {
        if (hostIndex < 0 || hostIndex >= static_cast<int>(tabs_.size())) return;
        if (oldId == tabs_[hostIndex].id) PromoteToHost(hostIndex, newId);
        DestroySplitChild(oldId);
        SyncTabSegments();
        if (hostIndex == activeTab_) {
            suppressAddressFocus_ = true;
            UpdateAddressBar();
            suppressAddressFocus_ = false;
            SyncContainerFromActiveTab();
            InvalidateSplitFrame();
        }
    }

    // ---- focus ----

    void SetSplitFocus(int pane) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible() || pane < 0 ||
            pane >= host->splitLayout.panes || pane == host->splitFocus) {
            return;
        }
        host->splitFocus = pane;

        // Do not pull the focus away from what the user just clicked.
        suppressAddressFocus_ = true;
        UpdateAddressBar();
        suppressAddressFocus_ = false;
        SyncContainerFromActiveTab();
        InvalidateSplitFrame();
        SyncTabSegments();
    }

    // A page in a pane received the keyboard focus.
    void OnPageFocused(int tabId) {
        if (!SplitVisible()) return;
        const int pane = PaneOfTab(tabId);
        if (pane < 0) return;

        // CEF also gives a page the focus on its own when it is created or
        // shown. Only a real click into the pane should change the focus.
        const bool mouseDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                               (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (!mouseDown) return;
        SetSplitFocus(pane);
    }

    // ---- dragging the dividers ----

    bool SplitDividerAt(int x, int y, split::Divider* out) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible()) return false;
        split::Divider lines[8];
        const int count = split::FindDividers(host->splitLayout, lines, 8);
        const int hit =
            split::HitDivider(host->splitLayout, lines, count,
                              SplitAreaPixels(), kSplitGap, x, y);
        if (hit < 0) return false;
        *out = lines[hit];
        return true;
    }

    void BeginSplitDrag(const split::Divider& divider) {
        if (corner_) corner_->HideNow();
        splitDragging_ = true;
        splitDrag_ = divider;
        SetCapture(hwnd_);
    }

    void UpdateSplitDrag(int x, int y) {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible()) {
            EndSplitDrag();
            return;
        }
        const split::PixelRect area = SplitAreaPixels();
        const int extent = splitDrag_.vertical ? area.right - area.left
                                               : area.bottom - area.top;
        if (extent <= 0) return;
        const int origin = splitDrag_.vertical ? area.left : area.top;
        const int coord = splitDrag_.vertical ? x : y;
        const int pos = static_cast<int>(
            (static_cast<long long>(coord - origin) * split::kScale) / extent);
        splitDrag_.pos = split::MoveDivider(host->splitLayout, splitDrag_, pos);

        ShowSplitPanes(false);
        InvalidateSplitFrame();
    }

    void EndSplitDrag() {
        if (!splitDragging_) return;
        splitDragging_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
    }

    // ---- the corner controls (close / menu) on each pane ----

    // Where pane `pane`'s corner buttons are, in screen coordinates: at the
    // top-right edge of the pane.
    void GetCornerStackScreenRect(const TabRecord& host, int pane,
                                  bool emptyPane, RECT& out) const {
        constexpr int kEdge = 4;
        RECT paneRect{};
        GetPaneBounds(host, pane, paneRect);
        const SIZE size = SplitCorner::StackSize(emptyPane);
        POINT topLeft{paneRect.right - kEdge - size.cx, paneRect.top + kEdge};
        POINT bottomRight{paneRect.right - kEdge, paneRect.top + kEdge + size.cy};
        ClientToScreen(hwnd_, &topLeft);
        ClientToScreen(hwnd_, &bottomRight);
        out = RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
    }

    void UpdateCornerTimer() {
        if (!hwnd_) return;
        if (SplitVisible()) {
            SetTimer(hwnd_, kSplitCornerTimer, 40, nullptr);
        } else {
            KillTimer(hwnd_, kSplitCornerTimer);
            if (corner_) corner_->HideNow();
        }
    }

    // Runs while panes are on screen. The controls stay invisible (and out of
    // the page's way) until the mouse is on them, then they fade in.
    void PollSplitCorners() {
        if (!corner_) return;
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible() || splitDragging_) {
            corner_->HideNow();
            return;
        }

        POINT cursor{};
        GetCursorPos(&cursor);

        // Only while the mouse is over this window (or the controls), not
        // over another program or one of our own popups.
        HWND under = WindowFromPoint(cursor);
        HWND root = under ? GetAncestor(under, GA_ROOT) : nullptr;
        if (root != hwnd_ && root != corner_->handle()) {
            if (!corner_->IsShown()) cornerDwellPane_ = -1;
            corner_->RequestHide();
            return;
        }

        const bool buttonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            const bool emptyPane = host->splitPane[pane] < 0;
            RECT stack{};
            GetCornerStackScreenRect(*host, pane, emptyPane, stack);
            // Up to the pane's very edge (the controls sit 4px inside it).
            const RECT zone{stack.right + 4 - kSplitCornerZone, stack.top - 4,
                            stack.right + 4, stack.top - 4 + kSplitCornerZone};
            if (PtInRect(&zone, cursor)) {
                // Do not pop up while the user is dragging something across.
                const ULONGLONG now = GetTickCount64();
                if (pane != cornerDwellPane_) {
                    cornerDwellPane_ = pane;
                    cornerDwellStart_ = now;
                }
                // Clicking the page restarts the wait.
                if (buttonDown && !corner_->IsShown()) cornerDwellStart_ = now;
                // An empty pane has no page underneath: show at once.
                if (emptyPane || now - cornerDwellStart_ >= kSplitCornerDwellMs) {
                    corner_->ShowFor(pane, emptyPane, stack);
                } else {
                    corner_->RequestHide();  // another pane's controls
                }
                return;
            }
        }
        if (!corner_->IsShown()) cornerDwellPane_ = -1;
        corner_->RequestHide();
    }

    // Takes a small picture of every pane's page, for the hover card. Reads
    // the screen, so it only works while the panes are visible and our window
    // is in front.
    void CaptureSplitThumbs() {
        TabRecord* host = GetHostTab();
        if (!host || !SplitVisible() || !hwnd_ || IsIconic(hwnd_) ||
            !IsWindowVisible(hwnd_)) {
            return;
        }
        if (GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != hwnd_) return;

        HDC screen = GetDC(nullptr);
        if (!screen) return;
        for (int pane = 0; pane < host->splitLayout.panes; ++pane) {
            const int pageId = host->splitPane[pane];
            if (pageId < 0 || host->splitChanging[pane]) continue;
            TabRecord* page = FindTab(pageId);
            if (!page || !page->browser) continue;

            RECT paneRect{};
            GetPaneBounds(*host, pane, paneRect);
            POINT topLeft{paneRect.left, paneRect.top};
            POINT bottomRight{paneRect.right, paneRect.bottom};
            ClientToScreen(hwnd_, &topLeft);
            ClientToScreen(hwnd_, &bottomRight);
            const int width = bottomRight.x - topLeft.x;
            const int height = bottomRight.y - topLeft.y;
            if (width < 40 || height < 40) continue;

            const int thumbWidth = std::min(width, 420);
            const int thumbHeight = std::max(1, height * thumbWidth / width);
            HDC mem = CreateCompatibleDC(screen);
            HBITMAP bitmap = CreateCompatibleBitmap(screen, thumbWidth, thumbHeight);
            if (mem && bitmap) {
                HGDIOBJ old = SelectObject(mem, bitmap);
                SetStretchBltMode(mem, HALFTONE);
                SetBrushOrgEx(mem, 0, 0, nullptr);
                StretchBlt(mem, 0, 0, thumbWidth, thumbHeight, screen, topLeft.x,
                           topLeft.y, width, height, SRCCOPY | CAPTUREBLT);
                SelectObject(mem, old);
                if (page->thumb) DeleteObject(page->thumb);
                page->thumb = bitmap;
                bitmap = nullptr;
            }
            if (bitmap) DeleteObject(bitmap);
            if (mem) DeleteDC(mem);
        }
        ReleaseDC(nullptr, screen);
    }

    // The same for an ordinary tab. Only a page that is actually on screen
    // can be captured; other tabs keep the last picture taken of them.
    void CaptureTabThumb(int index) {
        if (index < 0 || index >= static_cast<int>(tabs_.size()) || !hwnd_ ||
            IsIconic(hwnd_) || videoFullscreen_) {
            return;
        }
        TabRecord& tab = tabs_[index];
        if (tab.splitPreset != split::kPresetOff || tab.internalPage ||
            !tab.browser) {
            return;
        }
        HWND window = tab.browser->GetHost()->GetWindowHandle();
        RECT area{};
        if (!window || !IsWindowVisible(window) ||
            !GetWindowRect(window, &area)) {
            return;
        }
        if (GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != hwnd_) return;

        const int width = area.right - area.left;
        const int height = area.bottom - area.top;
        if (width < 40 || height < 40) return;
        const int thumbWidth = std::min(width, 600);
        const int thumbHeight = std::max(1, height * thumbWidth / width);

        HDC screen = GetDC(nullptr);
        if (!screen) return;
        HDC mem = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, thumbWidth, thumbHeight);
        if (mem && bitmap) {
            HGDIOBJ old = SelectObject(mem, bitmap);
            SetStretchBltMode(mem, HALFTONE);
            SetBrushOrgEx(mem, 0, 0, nullptr);
            StretchBlt(mem, 0, 0, thumbWidth, thumbHeight, screen, area.left,
                       area.top, width, height, SRCCOPY | CAPTUREBLT);
            SelectObject(mem, old);
            if (tab.thumb) DeleteObject(tab.thumb);
            tab.thumb = bitmap;
            bitmap = nullptr;
        }
        if (bitmap) DeleteObject(bitmap);
        if (mem) DeleteDC(mem);
        ReleaseDC(nullptr, screen);
    }

    // ---- the split tab in the tab strip ----

    // A split tab lists its pages inside the tab, separated by bars. Keeps
    // those entries in step with the panes (titles, icons, focus, empty panes).
    void SyncTabSegments() {
        if (!tabBar_) return;
        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            const TabRecord& host = tabs_[i];
            if (host.splitPreset == split::kPresetOff || host.internalPage) {
                tabBar_->SetTabSegments(i, {});
                continue;
            }
            std::vector<TabBar::SegmentInfo> infos;
            for (int pane = 0; pane < host.splitLayout.panes; ++pane) {
                TabBar::SegmentInfo info;
                const int pageId = host.splitPane[pane];
                info.focused = pane == host.splitFocus;
                const TabRecord* page = nullptr;
                if (pageId == host.id) {
                    page = &host;
                } else if (pageId >= 0) {
                    for (const auto& child : splitChildren_) {
                        if (child.id == pageId) page = &child;
                    }
                }
                if (page) {
                    info.title = page->title;
                    info.icon = page->icon;
                } else {
                    info.empty = true;
                }
                infos.push_back(std::move(info));
            }
            tabBar_->SetTabSegments(i, infos);
            tabBar_->SetTabGroup(i, host.splitCollapsed, host.splitName);
        }
    }

    // A section of a split tab was clicked, closed, or its menu opened.
    void OnTabSegmentAction(int tab, int segment, TabBar::SegmentAction action) {
        if (tab < 0 || tab >= static_cast<int>(tabs_.size()) ||
            tabs_[tab].splitPreset == split::kPresetOff) {
            return;
        }
        if (hoverCard_) hoverCard_->Hide();
        KillTimer(hwnd_, kSplitHoverTimer);

        const int hostId = tabs_[tab].id;
        switch (action) {
            case TabBar::SegmentAction::kFocus:
                SetSplitFocus(segment);  // the tab has just been selected
                break;
            case TabBar::SegmentAction::kClose:
                OnSplitPaneAction(hostId, segment,
                                  SplitHoverCard::PaneAction::kClose);
                break;
            case TabBar::SegmentAction::kToggleCollapse:
                tabs_[tab].splitCollapsed = !tabs_[tab].splitCollapsed;
                SyncTabSegments();
                break;
            case TabBar::SegmentAction::kGroupMenu:
                if (paneMenu_ && tabBar_) {
                    paneMenuHostId_ = hostId;
                    paneMenuPane_ = -1;
                    const RECT r = tabBar_->GetGroupMenuScreenRect(tab);
                    paneMenu_->Show(
                        POINT{r.left + 262, r.bottom + 8},
                        {{L"Rename", SplitHoverCard::PaneAction::kRename},
                         {L"Remove everything from split view",
                          SplitHoverCard::PaneAction::kRemoveAll}});
                }
                break;
            case TabBar::SegmentAction::kMenu:
                if (paneMenu_ && tabBar_) {
                    paneMenuHostId_ = hostId;
                    paneMenuPane_ = segment;
                    const RECT r = tabBar_->GetSegmentScreenRect(tab, segment);
                    paneMenu_->Show(
                        POINT{r.right - 4, r.bottom + 2},
                        {{L"Close", SplitHoverCard::PaneAction::kClose},
                         {L"Remove from split view",
                          SplitHoverCard::PaneAction::kRemove},
                         {L"Change page", SplitHoverCard::PaneAction::kChange},
                         {L"Remove everything from split view",
                          SplitHoverCard::PaneAction::kRemoveAll}});
                }
                break;
        }
    }

    // ---- the hover card on a tab ----

    void OnTabHover(int index) {
        hoverTabIndex_ = index;
        KillTimer(hwnd_, kSplitHoverTimer);
        KillTimer(hwnd_, kSplitHoverHideTimer);

        if (index < 0) {
            // The mouse left the strip: give it a moment to reach the card.
            if (hoverCard_ && hoverCard_->IsShown()) {
                if (hoverCard_->IsPage()) {
                    hoverCard_->Hide();  // nothing on it to click
                } else {
                    SetTimer(hwnd_, kSplitHoverHideTimer, 280, nullptr);
                }
            }
            return;
        }

        if (hoverCard_ && hoverCard_->IsShown()) {
            ShowSplitHoverFor(index);  // moving between tabs: no delay
        } else {
            SetTimer(hwnd_, kSplitHoverTimer, 350, nullptr);
        }
    }

    // The card stays while the mouse is on it (or on its open menu); it goes
    // once the mouse is on neither the card nor a split tab.
    void MaybeHideSplitHover() {
        if (!hoverCard_ || !hoverCard_->IsShown()) return;
        // A page card has nothing to click, so resting on it does not count.
        if (hoverCard_->IsBusy() ||
            (!hoverCard_->IsPage() && hoverCard_->ContainsCursor())) {
            SetTimer(hwnd_, kSplitHoverHideTimer, 280, nullptr);
            return;
        }
        // Keep watching: a missed "mouse left" must not strand the card.
        if (tabBar_ && tabBar_->CursorOnTab(hoverTabIndex_)) {
            SetTimer(hwnd_, kSplitHoverHideTimer, 200, nullptr);
            return;
        }
        hoverCard_->Hide();
        if (tabBar_) tabBar_->ResetHover();
    }

    void ShowSplitHoverFor(int index) {
        if (!hoverCard_ || !tabBar_ || index < 0 ||
            index >= static_cast<int>(tabs_.size())) {
            return;
        }
        if (tabs_[index].splitPreset == split::kPresetOff ||
            tabs_[index].internalPage) {
            // Picture the page on screen before the card covers part of it.
            if (!hoverCard_->IsShown()) CaptureTabThumb(activeTab_);
            const TabRecord& page = tabs_[index];
            SplitHoverCard::PaneInfo info;
            info.title = page.title;
            info.host = DisplayHost(page.url);
            info.thumb = page.internalPage ? nullptr : page.thumb;
            const RECT rect = tabBar_->GetTabScreenRect(index);
            hoverCard_->ShowPage(POINT{rect.left, rect.bottom + 2},
                                 std::move(info));
            SetTimer(hwnd_, kSplitHoverHideTimer, 200, nullptr);
            return;
        }
        // A fresh snapshot of the tab being looked at (not while the card is
        // already up, or it would end up in the picture).
        if (index == activeTab_ && SplitVisible() && !hoverCard_->IsShown()) {
            CaptureSplitThumbs();
        }
        const TabRecord& host = tabs_[index];
        hoverCardHostId_ = host.id;

        std::vector<SplitHoverCard::PaneInfo> panes;
        for (int pane = 0; pane < host.splitLayout.panes; ++pane) {
            SplitHoverCard::PaneInfo info;
            const int pageId = host.splitPane[pane];
            info.focused = pane == host.splitFocus;
            const TabRecord* page = nullptr;
            if (pageId == host.id) {
                page = &host;
            } else if (pageId >= 0) {
                for (const auto& child : splitChildren_) {
                    if (child.id == pageId) page = &child;
                }
            }
            if (page) {
                info.title = page->title;
                info.host = DisplayHost(page->url);
                info.icon = page->icon;
                info.thumb = page->thumb;
            } else {
                info.empty = true;
            }
            panes.push_back(std::move(info));
        }

        const RECT tab = tabBar_->GetTabScreenRect(index);
        hoverCard_->Show(POINT{tab.left, tab.bottom + 2}, host.splitLayout,
                         std::move(panes));
        SetTimer(hwnd_, kSplitHoverHideTimer, 200, nullptr);
    }

    void GetBrowserBounds(RECT& rect) const {
        RECT client{};
        GetClientRect(hwnd_, &client);

        // Keep a tiny two-pixel breathing edge around the page viewport.
        // It prevents the rounded browser surface from being clipped against
        // the host window while remaining visually unobtrusive.
        constexpr int pageInset = 2;
        // Extra breathing room between the address bar and the page.
        constexpr int kPageTopGap = 3;
        const int top = videoFullscreen_
            ? 0
            : searchBarTop_ + kSearchBarHeight + BookmarkBarHeight();
        rect.left = videoFullscreen_ ? 0 : pageInset;
        rect.top = videoFullscreen_ ? 0 : top + pageInset + kPageTopGap;
        const int availableRight =
            static_cast<int>(client.right) -
            (videoFullscreen_ ? 0 : pageInset);
        rect.right = availableRight > rect.left ? availableRight : rect.left;
        const int availableBottom =
            static_cast<int>(client.bottom) -
            (videoFullscreen_ ? 0 : pageInset);
        rect.bottom =
            availableBottom > rect.top ? availableBottom : rect.top;
    }

    // --------------------------------------------------------
    // Shutdown
    // --------------------------------------------------------

    void RequestClose() {
    if (closeRequested_) {
        return;
    }

    closeRequested_ = true;

    KillTimer(hwnd_, kMemoryTimer);
    KillTimer(hwnd_, kDownloadIndicatorTimer);

    AuthPopup::CloseAll();

    {
        std::vector<CefRefPtr<CefBrowser>> toClose;
        for (auto& entry : retired_) {
            if (entry.closing) continue;
            entry.closing = true;
            toClose.push_back(entry.browser);
        }
        for (auto& browser : toClose) {
            browser->GetHost()->CloseBrowser(true);
        }
    }

    for (auto& tab : tabs_) {
        if (tab.browser) {
            tab.closingBrowser = true;
            tab.browser->GetHost()->CloseBrowser(true);
        }
    }
    for (auto& child : splitChildren_) {
        if (child.browser) {
            child.closingBrowser = true;
            child.browser->GetHost()->CloseBrowser(true);
        }
    }

    FinishShutdownIfReady();
 }

    void PostReapRetired() {
        if (hwnd_) PostMessageW(hwnd_, kReapRetiredMessage, 0, 0);
    }

    // Closes hidden browsers whose downloads have finished.
    void ReapRetiredBrowsers() {
        std::vector<CefRefPtr<CefBrowser>> toClose;
        for (auto& entry : retired_) {
            if (entry.closing) continue;
            if (DownloadManager::Get().HasActiveForBrowser(entry.id)) continue;
            entry.closing = true;
            toClose.push_back(entry.browser);
        }
        for (auto& browser : toClose) {
            browser->GetHost()->CloseBrowser(true);
        }
    }

    void OnRetiredBrowserClosed(int browserId) {
        retired_.erase(
            std::remove_if(retired_.begin(), retired_.end(),
                           [&](const RetiredBrowser& r) {
                               return r.id == browserId;
                           }),
            retired_.end());
        if (closeRequested_) FinishShutdownIfReady();
    }

    // Safe to call from CEF callbacks: the tab is created from the window's
    // own message loop, not from inside the callback.
    void QueueOpenInNewTab(const std::wstring& url, bool activate,
                           const std::string& containerId = std::string()) {
        if (!hwnd_ || closeRequested_) return;
        auto* request = new OpenTabRequest{url, activate, containerId};
        if (!PostMessageW(hwnd_, kOpenTabMessage, 0,
                          reinterpret_cast<LPARAM>(request))) {
            delete request;
        }
    }

private:
    void UpdateWindowIcon() {
        if (!hwnd_ || !gdiplusToken_) return;
        HICON large = CreateAccentFlowerIcon(Theme::Accent());
        if (!large) return;  // Keep the last valid icon if the source is unavailable.
        HICON iconSmall = CopyIcon(large);
        if (!iconSmall) iconSmall = large;
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large));
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall));
        // Windows 7+ taskbar can request ICON_SMALL2 separately from ICON_SMALL.
        // Update that slot too, otherwise the caption icon can change while
        // the running taskbar button keeps showing the old cached artwork.
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL2, reinterpret_cast<LPARAM>(iconSmall));

        // Explorer and the taskbar may query the window-class icons rather
        // than the per-window WM_SETICON values. Keep both sources in sync so
        // the live accent icon is visible outside the client area as well.
        SetClassLongPtrW(hwnd_, GCLP_HICON, reinterpret_cast<LONG_PTR>(large));
        SetClassLongPtrW(hwnd_, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(iconSmall));
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);

        // Explorer can cache the taskbar button's icon after the window was
        // first added. Re-register the existing button after changing its
        // WM_SETICON values so the shell obtains the newly rendered accent.
        ITaskbarList* taskbar = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr,
                                      CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&taskbar)))) {
            if (SUCCEEDED(taskbar->HrInit())) {
                taskbar->DeleteTab(hwnd_);
                taskbar->AddTab(hwnd_);
            }
            taskbar->Release();
        }

        if (windowIconLarge_) DestroyIcon(windowIconLarge_);
        if (windowIconSmall_ && windowIconSmall_ != windowIconLarge_) DestroyIcon(windowIconSmall_);
        windowIconLarge_ = large;
        windowIconSmall_ = iconSmall;

        // The caption and the running taskbar button now show the accent. The
        // pinned taskbar button, desktop / Start shortcuts and vibrium.exe read
        // their icon from files, so update those too (debounced, off-thread).
        if (!SelfTest::Get().enabled()) {
            AccentIcon::Request(Theme::Accent());
        }
    }

    std::wstring GetNewTabUrl() const {
        if (SelfTest::Get().enabled()) {
            return SelfTest::Get().start_url();
        }

        const auto path =
            std::filesystem::absolute(
                std::filesystem::current_path() /
                L"html" /
                L"newtab.html");

        std::wstring value = path.generic_wstring();
        std::wstring encoded;

        for (wchar_t ch : value) {
            if (ch == L' ') encoded += L"%20";
            else if (ch == L'#') encoded += L"%23";
            else if (ch == L'%') encoded += L"%25";
            else if (ch == L'?') encoded += L"%3F";
            else encoded += ch;
        }

        wchar_t accent[32]{};
        const COLORREF color = Theme::Accent();
        swprintf_s(accent, L"?vibriumAccent=%02X%02X%02X",
            GetRValue(color), GetGValue(color), GetBValue(color));
        return L"file:///" + encoded + accent;
    }

    static LRESULT CALLBACK WindowProc(
        HWND hwnd,
        UINT message,
        WPARAM wParam,
        LPARAM lParam) {

        MainWindow* self = nullptr;

        if (message == WM_NCCREATE) {
            auto* create =
                reinterpret_cast<CREATESTRUCTW*>(lParam);

            self = static_cast<MainWindow*>(
                create->lpCreateParams);

            self->hwnd_ = hwnd;

            SetWindowLongPtrW(
                hwnd,
                GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<MainWindow*>(
                GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (!self) {
            return DefWindowProcW(
                hwnd, message, wParam, lParam);
        }

        switch (message) {
        case WM_GETICON:
            // Return the current accent-rendered icon for every icon size the
            // shell may request. In particular, taskbar buttons often ask for
            // ICON_SMALL2 rather than the caption's ICON_SMALL slot.
            if (wParam == ICON_BIG && self->windowIconLarge_) {
                return reinterpret_cast<LRESULT>(self->windowIconLarge_);
            }
            if ((wParam == ICON_SMALL || wParam == ICON_SMALL2) &&
                self->windowIconSmall_) {
                return reinterpret_cast<LRESULT>(self->windowIconSmall_);
            }
            break;

        case WM_CREATE:
            if (!self->InitializeUI()) return -1;
            self->countedWindow_ = true;
            ++gMainWindowCount;
            return 0;

        case WM_COPYDATA: {
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (!data || data->dwData != kNewWindowCopyData) break;
            // A new native window belongs to the same browser profile and
            // should start in the isolation context selected by the window
            // that requested it. Otherwise its first tab silently falls back
            // to Normal even though the user is working in an isolated context.
            auto window = std::make_unique<MainWindow>(self->currentContainer_);
            if (window->Create(self->instance_)) {
                gSecondaryWindows.push_back(std::move(window));
                SetForegroundWindow(gSecondaryWindows.back()->hwnd_);
            }
            return TRUE;
        }

        // Leave WM_NCCALCSIZE and all non-client messages to Windows. This
        // preserves the genuine title bar, resize frame and caption buttons.

        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT client{};
            GetClientRect(hwnd, &client);
            HBRUSH contentBrush = CreateSolidBrush(Theme::Tinted(RGB(18, 18, 20), 18));
            FillRect(hdc, &client, contentBrush);
            DeleteObject(contentBrush);
            self->PaintSplitFrame(hdc);
            return 1;
        }

        case WM_DWMCOLORIZATIONCOLORCHANGED:
            // Vibrium owns its accent palette. Windows accent changes must not
            // alter the browser theme or its dynamically tinted app icon.
            return 0;

        case WM_SYSCOLORCHANGE:
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;

        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                // Nothing is visible: stop painting the page. ResizeUI() is
                // skipped while minimized and runs again on restore.
                self->HideActiveBrowser();
                return 0;
            }
            self->ResizeUI();
            return 0;

        case WM_MOVE:
            self->ResizeUI();
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            // Monitor layout / DPI changed: the work area and the caption
            // height may differ, so recompute where the tab strip belongs.
            self->ResizeUI();
            break;

        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETWORKAREA) self->ResizeUI();
            // Windows switched between light and dark apps: "System default"
            // follows it.
            if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0 &&
                Theme::themeMode == 0) {
                Theme::RefreshSystemTheme();
                Theme::NotifyPaletteChanged();
                self->ApplyTitleBarTheme();
                if (self->searchBar_) self->searchBar_->RefreshColours();
                self->UpdateBookmarks();
                RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            }
            break;

        case WM_TIMER:
            if (wParam == kMemoryTimer) {
                HistoryStore::Get().Flush();
                self->CheckInactiveTabs();
                self->ReapRetiredBrowsers();
            } else if (wParam == kDownloadIndicatorTimer) {
                self->UpdateDownloadIndicator();
            } else if (wParam == kSplitHoverTimer) {
                KillTimer(hwnd, kSplitHoverTimer);
                // Only if the mouse is still really on that tab.
                if (self->tabBar_ &&
                    self->tabBar_->CursorOnTab(self->hoverTabIndex_)) {
                    self->ShowSplitHoverFor(self->hoverTabIndex_);
                } else if (self->tabBar_) {
                    self->tabBar_->ResetHover();
                }
            } else if (wParam == kSplitHoverHideTimer) {
                KillTimer(hwnd, kSplitHoverHideTimer);
                self->MaybeHideSplitHover();
            } else if (wParam == kAdblockTimer) {
                self->UpdateAdblock();
                static int ticks = 0;  // save the counts every 30 seconds
                if (++ticks % 60 == 0) {
                    vibrium::AdblockSiteStats::Get().Save();
                }
            } else if (wParam == kSplitCornerTimer) {
                self->PollSplitCorners();
            } else if (wParam == kPasswordPromptTimer) {
                self->MaybeShowPasswordPrompt(false);
            } else if (wParam == kSelfTestTimer) {
                KillTimer(hwnd, kSelfTestTimer);
                SelfTest::Get().OnTimeout();
                self->RequestClose();
            }
            return 0;

        // Split screen: the gaps between the panes are dividers to drag.
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT cursor{};
                GetCursorPos(&cursor);
                ScreenToClient(hwnd, &cursor);
                split::Divider divider;
                if (self->splitDragging_ ||
                    self->SplitDividerAt(cursor.x, cursor.y, &divider)) {
                    const bool vertical = self->splitDragging_
                                              ? self->splitDrag_.vertical
                                              : divider.vertical;
                    SetCursor(LoadCursorW(nullptr,
                                          vertical ? IDC_SIZEWE : IDC_SIZENS));
                    return TRUE;
                }
            }
            break;

        case WM_LBUTTONDOWN: {
            split::Divider divider;
            if (self->SplitDividerAt(GET_X_LPARAM(lParam),
                                     GET_Y_LPARAM(lParam), &divider)) {
                self->BeginSplitDrag(divider);
                return 0;
            }
            break;
        }

        case WM_MOUSEMOVE:
            if (self->splitDragging_) {
                self->UpdateSplitDrag(GET_X_LPARAM(lParam),
                                      GET_Y_LPARAM(lParam));
                return 0;
            }
            break;

        case WM_LBUTTONUP:
            if (self->splitDragging_) {
                self->EndSplitDrag();
                return 0;
            }
            break;

        case WM_CAPTURECHANGED:
            if (self->splitDragging_ &&
                reinterpret_cast<HWND>(lParam) != hwnd) {
                self->splitDragging_ = false;
            }
            break;

        case WM_CLOSE:
            self->RequestClose();
            return 0;

        // Windows sign-out / shutdown / restart: no WM_CLOSE follows, and the
        // process is terminated soon after WM_ENDSESSION. Commit cookies and
        // history now, otherwise a sign-in is lost on a laptop restart.
        case WM_QUERYENDSESSION:
            ShutdownBlockReasonCreate(hwnd, L"Saving your browser data");
            // Start committing the cookie stores NOW (fire and forget). Once
            // WM_ENDSESSION arrives Windows may terminate the process at any
            // moment, so the flush must already be under way. It is harmless
            // if the user cancels the shutdown.
            LogDiagnostic("COOKIE", "WM_QUERYENDSESSION: starting early flush");
            HistoryStore::Get().Flush();
            StartFlushAllCookieStores();
            return TRUE;

        case WM_ENDSESSION:
            if (wParam) {
                static bool sessionEndFlushed = false;
                if (!sessionEndFlushed) {
                    sessionEndFlushed = true;
                    LogDiagnostic("COOKIE", "WM_ENDSESSION: flushing stores");
                    HistoryStore::Get().Flush();
                    FlushAllCookieStoresForSessionEnd(8000);
                }
            }
            ShutdownBlockReasonDestroy(hwnd);
            return 0;

        // Defer final window destruction until the current CEF callback has
        // returned. Destroying the parent HWND from OnBeforeClose can re-enter
        // CEF's native window teardown while it is still dispatching callbacks.
        case kFinalizeShutdownMessage:
            self->FinalizeShutdown();
            return 0;

        case kReapRetiredMessage:
            self->ReapRetiredBrowsers();
            return 0;

        case kCloseTabMessage: {
            const int index = self->FindTabIndex(static_cast<int>(wParam));
            if (index >= 0 && !self->closeRequested_) {
                self->CloseTab(index);
            }
            return 0;
        }

        case kIsolatedActionMessage: {
            std::unique_ptr<std::wstring> request(
                reinterpret_cast<std::wstring*>(lParam));
            if (request && !self->closeRequested_)
                self->HandleIsolationPickerAction(*request);
            return 0;
        }

        case kOpenTabMessage: {
            std::unique_ptr<OpenTabRequest> request(
                reinterpret_cast<OpenTabRequest*>(lParam));
            if (request && !self->closeRequested_) {
                self->OpenUrlInNewTab(request->url, request->activate,
                                      request->containerId);
            }
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hwnd, kMemoryTimer);
            KillTimer(hwnd, kPasswordPromptTimer);
            // The shared router keeps a raw pointer to this window's handler.
            if (self->passwordHandler_) {
                AdblockService::Get().RemoveQueryHandler(
                    self->passwordHandler_.get());
            }
            if (self->newTabStateHandler_) {
                AdblockService::Get().RemoveQueryHandler(
                    self->newTabStateHandler_.get());
            }
            HistoryStore::Get().Flush();
            if (self->countedWindow_) {
                self->countedWindow_ = false;
                --gMainWindowCount;
            }
            // Keep the shared CEF message loop alive until the last Vibrium
            // window is closed. Closing one window must not kill the others.
            if (gMainWindowCount <= 0) CefQuitMessageLoop();
            return 0;

        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->hwnd_ = nullptr;
            return DefWindowProcW(
                hwnd, message, wParam, lParam);

        default:
            break;
        }

        // Keep every path through this window procedure returning a result.
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    bool AllBrowsersClosed() const {
        if (!retired_.empty()) {
            return false;
        }
        for (const auto& tab : tabs_) {
            // A browser creation can complete asynchronously after shutdown
            // starts. OnBrowserCreated() closes it, and OnBeforeClose() clears
            // the record before finalization is allowed.
            if (tab.browser || tab.browserCreating) {
                return false;
            }
        }
        for (const auto& child : splitChildren_) {
            if (child.browser || child.browserCreating) {
                return false;
            }
        }
        return true;
    }

    void FinishShutdownIfReady() {
        if (!closeRequested_ || !hwnd_ || shutdownFinalizePosted_ ||
            !AllBrowsersClosed()) {
            return;
        }

        // Never destroy the parent window synchronously from a CEF lifecycle
        // callback. Queue finalization onto the host window's message queue so
        // CEF can finish the current OnBeforeClose dispatch first.
        shutdownFinalizePosted_ = true;
        if (!PostMessageW(hwnd_, kFinalizeShutdownMessage, 0, 0)) {
            shutdownFinalizePosted_ = false;
        }
    }

    void FinalizeShutdown() {
        shutdownFinalizePosted_ = false;
        if (!closeRequested_ || !hwnd_ || !AllBrowsersClosed()) {
            return;
        }

        KillTimer(hwnd_, kMemoryTimer);
        KillTimer(hwnd_, kSelfTestTimer);
        DestroyWindow(hwnd_);
    }

private:
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    ULONG_PTR gdiplusToken_ = 0;
    HICON windowIconSmall_ = nullptr;
    HICON windowIconLarge_ = nullptr;

    bool videoFullscreen_ = false;
    int fullscreenTabId_ = -1;
    LONG_PTR windowedStyle_ = 0;
    LONG_PTR windowedExStyle_ = 0;
    WINDOWPLACEMENT windowedPlacement_{};

    std::unique_ptr<TabBar> tabBar_;
    std::unique_ptr<SearchEngine> searchBar_;
    std::unique_ptr<vibrium::BookmarkBar> bookmarkBar_;
    // Client-area Y of the address bar window; recomputed in ResizeUI().
    int searchBarTop_ = kSearchBarTop;
    std::unique_ptr<SettingsPage> settingsPage_;
    std::unique_ptr<HistoryPage> historyPage_;
    std::unique_ptr<DownloadsPage> downloadsPage_;
    std::unique_ptr<DownloadPopup> downloadPopup_;

    // Split screen (the state itself lives in the host tab's TabRecord).
    std::unique_ptr<SplitPicker> splitPicker_;
    std::unique_ptr<vibrium::AdblockPopup> adblockPopup_;
    std::unique_ptr<SplitHoverCard> hoverCard_;
    std::unique_ptr<SplitCorner> corner_;  // close / menu in a pane's corner
    int cornerDwellPane_ = -1;       // pane whose corner the mouse is in
    ULONGLONG cornerDwellStart_ = 0;  // when it got there
    std::unique_ptr<SplitPaneMenu> paneMenu_;  // menu of a split tab's section
    int paneMenuHostId_ = -1;
    int paneMenuPane_ = -1;
    std::unique_ptr<SplitChooser> choosers_[split::kMaxPanes];
    std::vector<TabRecord> splitChildren_;  // pages in panes, not in the strip
    bool splitDragging_ = false;
    split::Divider splitDrag_;
    int hoverTabIndex_ = -1;
    int hoverCardHostId_ = -1;  // tab the hover card is showing
    // "Change page": {new page, old page}. The old page closes once the new
    // one has finished loading.
    std::vector<std::pair<int, int>> pendingReplace_;
    bool suppressAddressFocus_ = false;
    bool chooserCreated_ = false;  // a new chooser still needs its lists
    std::unique_ptr<PasswordsPage> passwordsPage_;
    std::unique_ptr<SavePasswordBubble> passwordBubble_;
    std::unique_ptr<PasswordQueryHandler> passwordHandler_;
    std::unique_ptr<NewTabStateQueryHandler> newTabStateHandler_;

    struct PendingLogin {
        bool active = false;
        int browserId = 0;
        std::wstring origin;
        std::wstring username;
        std::wstring password;
        ULONGLONG atMs = 0;
    };
    PendingLogin pendingLogin_;
    ULONGLONG indicatorHideAtMs_ = 0;

    std::vector<TabRecord> tabs_;

    // The rows of the three-dots menu's Isolation submenu as last built (see
    // BuildIsolationMenu): the container id, the kind and the page's address.
    // The container this window is in (see UpdateIsolationChip), and the rows
    // of the chip's dropdown as last built.
    std::string currentContainer_;
    std::vector<std::string> chipMenuIds_;
    std::vector<SearchEngine::IsolatedMenuEntry::Kind> chipMenuKinds_;

    std::vector<std::string> isolationMenuIds_;
    std::vector<SearchEngine::IsolatedMenuEntry::Kind> isolationMenuKinds_;
    std::wstring isolationMenuSite_;
    std::vector<RetiredBrowser> retired_;

    int activeTab_ = -1;
    int nextTabId_ = 1;

    bool closeRequested_ = false;
    bool shutdownFinalizePosted_ = false;
    bool countedWindow_ = false;

    friend class BrowserClient;
};

// All secondary windows live in the browser process that owns the shared CEF
// runtime. This avoids competing CEF browser processes when the user launches
// Vibrium again from the desktop shortcut.
int gMainWindowCount = 0;
std::vector<std::unique_ptr<MainWindow>> gSecondaryWindows;

// ---- Favicons ---------------------------------------------------------------
// Icons are fetched with CefBrowserHost::DownloadImage, so Chromium itself
// decodes whatever the page declares in <link rel="icon">: PNG, ICO (all its
// sizes), JPEG, GIF, WebP, and inline data: URLs. The download uses the tab's
// own request context, so a container's icons come from that container.

// BGRA pixels of `image` as a top-down 32-bit DIB section (premultiplied
// alpha). Null when the image is empty or implausible.
HBITMAP BitmapFromCefImage(CefRefPtr<CefImage> image) {
    if (!image || image->IsEmpty()) return nullptr;
    // Prefer the 2x version when the icon has one: the tab strip scales it
    // down smoothly, which stays sharp on high-DPI screens.
    const float scale = image->HasRepresentation(2.0f) ? 2.0f : 1.0f;
    int width = 0;
    int height = 0;
    CefRefPtr<CefBinaryValue> pixels = image->GetAsBitmap(
        scale, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED,
        width, height);
    if (!pixels || width <= 0 || height <= 0 || width > 256 || height > 256) {
        return nullptr;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(
        screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);

    const size_t byteCount =
        static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (!bitmap || !bits || pixels->GetSize() < byteCount ||
        pixels->GetData(bits, byteCount, 0) != byteCount) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }
    return bitmap;
}

class FaviconDownloadCallback final : public CefDownloadImageCallback {
public:
    using Completion = std::function<void(CefRefPtr<CefImage>)>;

    explicit FaviconDownloadCallback(Completion completion)
        : completion_(std::move(completion)) {}

    void OnDownloadImageFinished(const CefString& /*image_url*/,
                                 int /*http_status_code*/,
                                 CefRefPtr<CefImage> image) override {
        if (completion_) {
            Completion done = std::move(completion_);
            completion_ = nullptr;
            done(image);
        }
    }

private:
    Completion completion_;
    IMPLEMENT_REFCOUNTING(FaviconDownloadCallback);
};

// Icons worth asking Chromium for: web icons, inline data: images and local
// files. Anything else (chrome:, javascript:, ...) is skipped.
bool IsFetchableIconUrl(const std::string& url) {
    auto startsWith = [&url](const char* prefix) {
        const size_t n = std::char_traits<char>::length(prefix);
        if (url.size() < n) return false;
        for (size_t i = 0; i < n; ++i) {
            const char c = url[i];
            const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            if (lower != prefix[i]) return false;
        }
        return true;
    };
    return startsWith("https://") || startsWith("http://") ||
           startsWith("data:image/") || startsWith("file:///");
}

// "<scheme>://<host>/favicon.ico" for an http(s) page, else empty. Used only
// when a page loaded without listing any icon.
std::string DefaultFaviconUrl(const std::string& pageUrl) {
    const size_t sep = pageUrl.find("://");
    if (sep == std::string::npos) return std::string();
    std::string scheme = pageUrl.substr(0, sep);
    for (char& c : scheme) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (scheme != "http" && scheme != "https") return std::string();
    const size_t start = sep + 3;
    size_t end = pageUrl.find_first_of("/?#", start);
    if (end == std::string::npos) end = pageUrl.size();
    if (end <= start) return std::string();
    return scheme + "://" + pageUrl.substr(start, end - start) + "/favicon.ico";
}

// ------------------------------------------------------------
// CEF callbacks
// ------------------------------------------------------------

void BrowserClient::OnFaviconURLChange(
    CefRefPtr<CefBrowser> browser,
    const std::vector<CefString>& iconUrls) {
    if (iconUrls.empty()) {
        return;
    }

    faviconUrlsSeen_ = true;
    std::vector<std::string> urls;
    urls.reserve(iconUrls.size());
    for (const CefString& url : iconUrls) {
        urls.push_back(url.ToString());
    }
    LoadFavicon(browser, std::move(urls), 0, ++faviconSerial_);
}

void BrowserClient::LoadFavicon(CefRefPtr<CefBrowser> browser,
                                std::vector<std::string> urls,
                                size_t index,
                                int serial) {
    if (serial != faviconSerial_) return;  // a newer page replaced this request
    while (index < urls.size() && !IsFetchableIconUrl(urls[index])) ++index;
    if (index >= urls.size() || !browser || !browser->GetHost()) return;

    CefRefPtr<BrowserClient> self(this);
    const std::string url = urls[index];
    // Cookies are not sent for favicons; icons up to 64 DIP are kept (a bigger
    // icon with nothing smaller is scaled down to 64 by Chromium).
    browser->GetHost()->DownloadImage(
        url, /*is_favicon=*/true, /*max_image_size=*/64,
        /*bypass_cache=*/false,
        new FaviconDownloadCallback(
            [self, browser, urls = std::move(urls), index,
             serial](CefRefPtr<CefImage> image) mutable {
                if (serial != self->faviconSerial_) return;
                HBITMAP bitmap = BitmapFromCefImage(image);
                if (!bitmap) {
                    // This candidate could not be fetched or decoded: try the
                    // page's next one.
                    self->LoadFavicon(browser, std::move(urls), index + 1, serial);
                    return;
                }
                if (self->owner_) {
                    self->owner_->OnFaviconReady(self->tabId_, bitmap);
                } else {
                    DeleteObject(bitmap);
                }
            }));
}

bool BrowserClient::OnBeforePopup(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    int popup_id,
    const CefString& target_url,
    const CefString& target_frame_name,
    WindowOpenDisposition target_disposition,
    bool user_gesture,
    const CefPopupFeatures& popupFeatures,
    CefWindowInfo& windowInfo,
    CefRefPtr<CefClient>& client,
    CefBrowserSettings& settings,
    CefRefPtr<CefDictionaryValue>& extra_info,
    bool* no_javascript_access) {

    const std::wstring popupUrl = target_url.ToWString();

    // Only the built-in new-tab page may change the window's default container.
    if (popupUrl.compare(0, 19, L"vibrium://isolated/") == 0) {
        if (frame && owner_->IsNewTabPageUrl(frame->GetURL().ToWString()))
            owner_->QueueIsolatedAction(popupUrl);
        return true;
    }

    // Google / Apple sign-in needs a real popup (window.opener). Give it a
    // Vibrium-branded window instead of CEF's default one.
    if (target_disposition != CEF_WOD_NEW_BACKGROUND_TAB &&
        IsAuthPopupUrl(popupUrl)) {
        CefRefPtr<AuthPopup> popup =
            new AuthPopup(owner_->hwnd_, containerId_);
        const int width = popupFeatures.widthSet ? popupFeatures.width : 0;
        const int height = popupFeatures.heightSet ? popupFeatures.height : 0;
        if (popup->CreateFrame(width, height)) {
            popup->PrepareWindowInfo(windowInfo);
            client = popup;
            return false;  // let CEF create it (keeps window.opener)
        }
    }

    // Everything else: never let CEF create its own window, use a tab.
    const bool background =
        target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
    owner_->QueueOpenInNewTab(target_url.ToWString(), !background,
                              containerId_);
    return true;  // cancel CEF's popup
}

void BrowserClient::OnBeforeContextMenu(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefRefPtr<CefContextMenuParams> params,
    CefRefPtr<CefMenuModel> model) {

    if (!params || !model) return;

    const std::wstring linkUrl = params->GetLinkUrl().ToWString();
    const std::wstring imageUrl = params->GetSourceUrl().ToWString();

    if (!linkUrl.empty()) {
        // Replace Chromium's new-tab/window commands with Vibrium tab actions.
        for (int id : {50100, 50101, 50102}) {
            model->Remove(id);
        }
        model->InsertItemAt(0, kMenuOpenLinkInNewTab,
                            "Open link in new tab");
        model->InsertSeparatorAt(1);
    }

    if (!imageUrl.empty()) {
        // Chromium's built-in image-new-tab command would create a separate
        // browser window. Replace it with our own command and route it through
        // the main window's normal tab creation path.
        for (int id : {50123, 50125}) {
            model->Remove(id);
        }
        const int insertAt = linkUrl.empty() ? 0 : 2;
        model->InsertItemAt(insertAt, kMenuOpenImageInNewTab,
                            "Open image in new tab");
        model->InsertSeparatorAt(insertAt + 1);
    }
}

bool BrowserClient::OnContextMenuCommand(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefRefPtr<CefContextMenuParams> params,
    int command_id,
    EventFlags event_flags) {

    if (command_id == kMenuOpenLinkInNewTab && params) {
        owner_->QueueOpenInNewTab(params->GetLinkUrl().ToWString(), true,
                                  containerId_);
        return true;
    }
    if (command_id == kMenuOpenImageInNewTab && params) {
        owner_->QueueOpenInNewTab(params->GetSourceUrl().ToWString(), true,
                                  containerId_);
        return true;
    }
    return false;
}

void BrowserClient::OnAfterCreated(
    CefRefPtr<CefBrowser> browser) {

    if (primaryBrowserId_ == 0) {
        primaryBrowserId_ = browser->GetIdentifier();
        owner_->OnBrowserCreated(tabId_, browser);
        return;
    }

    // A second browser reached this client (a popup that slipped through).
    // It must not replace the tab's browser; close it.
    if (browser->GetIdentifier() != primaryBrowserId_) {
        browser->GetHost()->CloseBrowser(true);
    }
}

void BrowserClient::OnGotFocus(CefRefPtr<CefBrowser> browser) {
    (void)browser;
    if (owner_) owner_->OnPageFocused(tabId_);
}

void BrowserClient::OnFullscreenModeChange(
    CefRefPtr<CefBrowser> browser,
    bool fullscreen) {
    owner_->SetVideoFullscreen(tabId_, fullscreen);
}

void BrowserClient::OnBeforeClose(
    CefRefPtr<CefBrowser> browser) {

    AdblockService::Get().OnBrowserClosed(browser);

    // Whatever that browser was still downloading died with it.
    const int closedBrowserId = browser->GetIdentifier();
    DownloadManager::Get().OnBrowserClosed(closedBrowserId);
    owner_->OnRetiredBrowserClosed(closedBrowserId);

    // Only the tab's own browser closing may clear the tab record.
    if (browser->GetIdentifier() != primaryBrowserId_) {
        return;
    }
    primaryBrowserId_ = 0;
    owner_->OnBrowserClosed(tabId_);  // may release this client
}

void BrowserClient::OnLoadStart(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    TransitionType transition_type) {

    AdblockService::Get().ApplyCosmeticFilters(frame);

    // A new document starts its own favicon round: older answers are dropped.
    if (frame && frame->IsMain()) {
        ++faviconSerial_;
        faviconUrlsSeen_ = false;
    }

    // Password manager: watch sign-in forms on web pages (see passwords.h).
    if (frame && PasswordStore::Get().enabled() &&
        !PasswordStore::OriginOf(frame->GetURL().ToWString()).empty()) {
        frame->ExecuteJavaScript(PasswordCaptureScript(), frame->GetURL(), 0);
    }
}

void BrowserClient::OnLoadEnd(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    int httpStatusCode) {

    if (frame && frame->IsMain()) {
        owner_->OnTabLoadEnd(tabId_);
        // Like other browsers: a page that lists no icon gets /favicon.ico.
        if (!faviconUrlsSeen_ && httpStatusCode > 0 && httpStatusCode < 400) {
            const std::string fallback = DefaultFaviconUrl(frame->GetURL().ToString());
            if (!fallback.empty()) {
                LoadFavicon(browser, std::vector<std::string>{fallback}, 0,
                            faviconSerial_);
            }
        }
    }
}

void BrowserClient::OnAddressChange(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    const CefString& url) {

    if (frame && frame->IsMain()) {
        owner_->OnAddressChanged(
            tabId_,
            url.ToWString());
    }
}

void BrowserClient::OnTitleChange(
    CefRefPtr<CefBrowser> browser,
    const CefString& title) {

    owner_->OnTitleChanged(
        tabId_,
        title.ToWString());
}

bool BrowserClient::OnBeforeDownload(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefDownloadItem> item,
    const CefString& suggestedName,
    CefRefPtr<CefBeforeDownloadCallback> callback) {

    // DownloadManager picks the destination: the user's Downloads folder, or
    // its own Save As window when "Ask where to save each file" is on.
    const bool accepted = DownloadManager::Get().HandleBeforeDownload(
        item,
        suggestedName.ToWString(),
        callback,
        browser->GetIdentifier());

    if (accepted) {
        owner_->OnDownloadStarted(tabId_);
    }

    // Whether saved or declined, a blank tab opened only for this download
    // has done its job.
    owner_->MaybeCloseBlankPopupTab(tabId_);

    return true;
}

void BrowserClient::OnDownloadUpdated(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefDownloadItem> item,
    CefRefPtr<CefDownloadItemCallback> callback) {

    owner_->OnDownloadUpdated(tabId_, item);
    DownloadManager::Get().HandleUpdated(item, callback,
                                         browser->GetIdentifier());
    if (item && (item->IsComplete() || item->IsCanceled())) {
        owner_->PostReapRetired();
    }
}

void BrowserClient::OnAudioStreamStarted(
    CefRefPtr<CefBrowser> browser,
    const CefAudioParameters& params,
    int channels) {

    owner_->OnAudioStarted(tabId_);
}

void BrowserClient::OnAudioStreamStopped(
    CefRefPtr<CefBrowser> browser) {

    owner_->OnAudioStopped(tabId_);
}

void BrowserClient::OnAudioStreamPacket(
    CefRefPtr<CefBrowser> browser,
    const float** data,
    int frames,
    int64_t pts) {
    // Audio packet processing is intentionally not implemented yet.
}

void BrowserClient::OnAudioStreamError(
    CefRefPtr<CefBrowser> browser,
    const CefString& message) {
    // Audio error reporting can be added here later.
}

} // namespace vibrium

// ------------------------------------------------------------
// Application entry point
// ------------------------------------------------------------

int WINAPI wWinMain(
    HINSTANCE instance,
    HINSTANCE,
    PWSTR,
    int) {

    CefMainArgs mainArgs(instance);

    CefRefPtr<vibrium::VibriumApp> app =
        new vibrium::VibriumApp();

    const int subprocessExit =
        CefExecuteProcess(mainArgs, app, nullptr);

    if (subprocessExit >= 0) {
        return subprocessExit;
    }

    // A second desktop launch asks the existing Vibrium process to create a
    // fresh native MainWindow. CEF is initialized only once per browser
    // process, and each requested window gets Vibrium's complete UI.
    HANDLE instanceMutex = CreateMutexW(
        nullptr, FALSE, L"Local\\VibriumBrowserMainInstance");
    if (!instanceMutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = nullptr;
        for (int attempt = 0; attempt < 100 && !existing; ++attempt) {
            existing = FindWindowW(
                vibrium::kWindowClass, vibrium::kWindowTitle);
            if (!existing) Sleep(50);
        }
        if (existing) {
            COPYDATASTRUCT request{};
            request.dwData = vibrium::kNewWindowCopyData;
            request.cbData = 0;
            request.lpData = nullptr;
            DWORD_PTR result = 0;
            SendMessageTimeoutW(
                existing, WM_COPYDATA, 0,
                reinterpret_cast<LPARAM>(&request),
                SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &result);
        }
        CloseHandle(instanceMutex);
        return 0;
    }

    // Interactive launches choose a profile. Automated self-tests must run
    // headlessly without blocking on the native profile picker.
    std::filesystem::path profilePath;
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    bool isSelfTest = false;
    if (arguments) {
        for (int i = 1; i < argumentCount; ++i) {
            const std::wstring argument(arguments[i]);
            if (argument == L"--selftest" ||
                argument.rfind(L"--selftest=", 0) == 0) {
                isSelfTest = true;
                break;
            }
        }
        LocalFree(arguments);
    }
    if (isSelfTest) {
        std::wstring executable(32768, L'\\0');
        const DWORD length = GetModuleFileNameW(
            nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (length == 0 || length >= executable.size()) {
            CloseHandle(instanceMutex);
            return 1;
        }
        executable.resize(length);
        profilePath = std::filesystem::path(executable).parent_path() /
                      L"profiles" / L"__selftest";
    } else {
        const auto selectedProfile = vibrium::ProfilePicker::Show(instance);
        if (!selectedProfile) {
            CloseHandle(instanceMutex);
            return 0;
        }
        profilePath = selectedProfile->path;
    }

    std::error_code profilePathError;
    std::filesystem::create_directories(profilePath, profilePathError);
    if (profilePathError) {
        MessageBoxW(nullptr, L"Could not prepare the selected profile folder.",
                    L"Vibrium Profiles", MB_OK | MB_ICONERROR);
        CloseHandle(instanceMutex);
        return 1;
    }

    const vibrium::ProfileStorage profileStorage(profilePath);
    vibrium::LogDiagnostic("PROFILE", "selected profile=" + profileStorage.Root().string());
    if (!profileStorage.PrepareLayout()) {
        MessageBoxW(nullptr,
                    L"Vibrium could not prepare the profile layout. "
                    L"Your original profile data and its backup have been preserved.",
                    L"Vibrium Profiles", MB_OK | MB_ICONERROR);
        CloseHandle(instanceMutex);
        return 1;
    }

    // Appearance preferences belong to the selected browser profile.
    vibrium::Theme::SetProfileDirectory(profileStorage.Root());

    // Isolated containers live in folders under the profile (CEF's root cache
    // path). Finish any pending deletions before CEF can lock their files.
    vibrium::IsolatedContainers::Get().Initialize(profileStorage.Root());
    vibrium::BookmarkStore::Get().Initialize(profileStorage.App() / "bookmarks");
    vibrium::SavedSplitStore::Get().Initialize(profileStorage.App() / "splits");
    vibrium::FaviconCache::Get().Init(profileStorage.Root());
    std::string initialContainer = profileStorage.ReadSelectedContainer();
    if (!vibrium::IsolatedContainers::Get().Find(initialContainer))
        initialContainer.clear();
    vibrium::LogDiagnostic("CONTEXT", "startup selected=" +
        (initialContainer.empty() ? std::string("<normal>") : initialContainer) +
        " storage=" + (initialContainer.empty() ? vibrium::IsolatedContainers::ToUtf8(profileStorage.Normal().wstring())
            : vibrium::IsolatedContainers::ToUtf8(vibrium::IsolatedContainers::Get().DataDir(initialContainer))));
    if (!profileStorage.WriteIndex(initialContainer)) {
        MessageBoxW(nullptr, L"Vibrium could not write profile-index.txt.",
                    L"Vibrium Profiles", MB_OK | MB_ICONERROR);
        CloseHandle(instanceMutex);
        return 1;
    }
    vibrium::IsolatedContainers::Get().WriteDiagnostics("startup");

    // Snapshot of every cookie database BEFORE Chromium opens them: after a
    // reboot this shows what is really on disk.
    vibrium::LogStorageState("startup(before CEF)", profileStorage.Root(), initialContainer);
    {
        const std::wstring problem =
            vibrium::NormalStorageProblemOnDisk(profileStorage.Root());
        if (!problem.empty()) {
            vibrium::LogDiagnostic("NORMAL-PROFILE", "problem at startup: " +
                vibrium::IsolatedContainers::ToUtf8(problem));
            MessageBoxW(nullptr,
                        (L"Vibrium could not find the Normal profile's saved data.\n\n" +
                         problem +
                         L"\n\nContainers are not affected. The browser will "
                         L"continue, but Normal may be signed out.").c_str(),
                        L"Vibrium - Normal profile problem",
                        MB_OK | MB_ICONWARNING);
        } else {
            vibrium::WriteNormalMarker(profileStorage.Root());
        }
    }

    CefSettings settings;
    // cache_path == root_cache_path: CEF stores the Normal profile in
    // <root>/Default and the installation-wide "Local State" (the cookie
    // encryption key shared by every profile) in <root>. A child directory
    // here would be ignored by CEF. Isolated containers are direct children.
    CefString(&settings.root_cache_path) = profileStorage.Root().wstring();
    CefString(&settings.cache_path) = profileStorage.CefRoot().wstring();
    // Keep session cookies in the normal/global profile too. The isolated
    // request contexts opt in separately via CefRequestContextSettings.
    settings.persist_session_cookies = true;
    // DEVELOPMENT ONLY: a release build must run sandboxed (see
    // c++/adblock/README.md, "Sandbox").
    settings.no_sandbox = true;
    settings.multi_threaded_message_loop = false;
    settings.log_severity = LOGSEVERITY_WARNING;
    vibrium::LogDiagnostic("CEF", "initialize root_cache=" + profileStorage.Root().string() +
        " normal_cache=" + profileStorage.CefRoot().string() + " persist_session_cookies=true");

    if (!CefInitialize(
            mainArgs,
            settings,
            app,
            nullptr)) {
        vibrium::LogDiagnostic("CEF", "CefInitialize FAILED");
        return 1;
    }
    vibrium::LogDiagnostic("CEF", "CefInitialize succeeded");

    vibrium::SelfTest::Get().Configure(CefCommandLine::GetGlobalCommandLine());
    vibrium::AdblockService::Get().Initialize(
        CefCommandLine::GetGlobalCommandLine());

    int appExitCode = 1;
    {
        // Destroy the window and its TabRecord/BrowserClient references before
        // tearing down the process-wide CEF services.
        vibrium::MainWindow mainWindow(initialContainer);

        if (!mainWindow.Create(instance)) {
            vibrium::ReleaseIsolatedContexts();
            vibrium::AdblockService::Get().Shutdown();
            CefShutdown();
            app = nullptr;
            CloseHandle(instanceMutex);
            return 1;
        }

        vibrium::LogDiagnostic("PROCESS", "entering CEF message loop; terminal remains attached");
        CefRunMessageLoop();
        vibrium::LogDiagnostic("PROCESS", "CEF message loop returned; shutting down");
        appExitCode = vibrium::SelfTest::Get().exit_code();

        // Must run while GDI+ is alive (it is shut down by ~MainWindow below).
        vibrium::AccentIcon::Shutdown(
            vibrium::Theme::Accent(), !vibrium::SelfTest::Get().enabled());
    }

    // All browsers have delivered OnBeforeClose before the message loop exits.
    // Commit every sign-in to disk first: Chromium only writes cookies lazily,
    // so an account signed in shortly before closing would be lost otherwise.
    vibrium::LogDiagnostic("COOKIE", "shutdown: flushing normal and instantiated isolated stores");
    vibrium::FlushAllCookieStores(10000);
    vibrium::LogDiagnostic("COOKIE", "shutdown: flush phase finished");
    vibrium::IsolatedContainers::Get().WriteDiagnostics("exit");
    vibrium::LogStorageState("exit(after flush)", profileStorage.Root(), initialContainer);
    vibrium::WriteNormalMarker(profileStorage.Root());

    // Release router/request-handler refs before CefShutdown; releasing CEF
    // objects from static destructors after CefShutdown is unsafe.
    vibrium::ReleaseIsolatedContexts();
    vibrium::AdblockService::Get().Shutdown();
    CefShutdown();
    app = nullptr;
    vibrium::gSecondaryWindows.clear();
    CloseHandle(instanceMutex);

    return appExitCode;
}