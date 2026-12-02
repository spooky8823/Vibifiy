// Vibrium's password manager: an encrypted per-profile vault, the themed
// "Save password?" bubble and the native vibrium://passwords page.
//
// Why this exists
//   Chrome draws its own save-password bubble from inside Chromium, so an
//   embedder cannot restyle it. Vibrium therefore turns Chrome's prompt off
//   (see SuppressChromePasswordPrompt in main.cc), watches sign-in forms
//   itself with a small page script and keeps the result in this vault.
//
// Storage
//   %LOCALAPPDATA%\Vibrium\passwords.vault (or <profile>\passwords.vault).
//   The whole file is one Windows DPAPI blob (CryptProtectData, current user),
//   so it only opens for the same Windows user on the same machine. Nothing
//   is ever sent anywhere.
//
// Threading: browser UI thread only.
#ifndef VIBRIUM_PASSWORDS_H_
#define VIBRIUM_PASSWORDS_H_

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "include/cef_base.h"
#include "include/wrapper/cef_message_router.h"
#include "native_page.h"

namespace vibrium {

// What the address bar shows for the passwords tab. Typing it opens the page.
inline constexpr wchar_t kPasswordsUrl[] = L"vibrium://passwords";

// True for "vibrium://passwords" (case-insensitive), optionally followed by a
// path, query or fragment.
bool IsPasswordsUrl(const std::wstring& url);

struct PasswordEntry {
  uint64_t id = 0;         // stable for the life of the entry
  std::wstring origin;     // "https://accounts.google.com" (scheme + host[:port])
  std::wstring username;
  std::wstring password;
  std::wstring scope;      // Isolated container id; empty = the profile itself
  uint64_t createdMs = 0;  // Unix ms
  uint64_t modifiedMs = 0;
};

// What Upsert() did.
enum class SaveResult { kAdded, kUpdated, kUnchanged, kRejected };

class PasswordStore {
 public:
  static PasswordStore& Get();

  // Reads and decrypts the vault. Call once at startup.
  void Load();

  // "https://host[:port]" of an http(s) URL, lower-cased; empty for anything
  // else (internal pages, file:, data: ...).
  static std::wstring OriginOf(const std::wstring& url);

  bool enabled() const { return enabled_; }
  void SetEnabled(bool enabled);

  // Adds a login, or updates the password of the same origin+username+scope.
  SaveResult Upsert(const std::wstring& origin, const std::wstring& username,
                    const std::wstring& password, const std::wstring& scope);

  // Logins for exactly this origin and scope, most recently changed first.
  std::vector<const PasswordEntry*> Find(const std::wstring& origin,
                                         const std::wstring& scope) const;
  // True if a login for origin+username+scope exists with this very password.
  bool Has(const std::wstring& origin, const std::wstring& username,
           const std::wstring& password, const std::wstring& scope) const;

  void RemoveId(uint64_t id);
  void Clear();

  // ---- Isolated containers -------------------------------------------------
  // A login belongs to a container through `scope` (the container's id; empty
  // = the normal profile). `host` is a website such as "instagram.com" (any
  // "www." or scheme in the stored origin is ignored); empty = every website.
  int CountForHost(const std::wstring& scope, const std::wstring& host) const;
  // Deletes those logins. Returns how many were removed.
  int RemoveForHost(const std::wstring& scope, const std::wstring& host);
  // Moves those logins to another scope. When the target already has the same
  // origin + username, the newer password wins and only one entry remains.
  // Returns how many logins were moved or merged.
  int MoveToScope(const std::wstring& fromScope, const std::wstring& toScope,
                  const std::wstring& host);

  // Sites the user chose "Never" for.
  bool IsNeverSaved(const std::wstring& origin) const;
  void AddNeverSaved(const std::wstring& origin);
  void RemoveNeverSaved(const std::wstring& origin);
  const std::vector<std::wstring>& neverSaved() const { return never_; }

  // CSV in the format other browsers export (name,url,username,password,note)
  // so logins can be moved in and out. Returns the number of rows handled, or
  // -1 on a file error.
  int ImportCsv(const std::wstring& path);
  int ExportCsv(const std::wstring& path) const;

  const std::vector<PasswordEntry>& entries() const { return entries_; }
  // Bumped on every change, so the page knows when to refresh.
  uint64_t revision() const { return revision_; }

 private:
  PasswordStore() = default;

  std::wstring FilePath() const;
  bool Save() const;

  std::vector<PasswordEntry> entries_;
  std::vector<std::wstring> never_;
  uint64_t nextId_ = 1;
  uint64_t revision_ = 1;
  bool enabled_ = true;
  bool loaded_ = false;
  // The vault exists but could not be decrypted (another Windows user, a
  // copied profile). It is left untouched on disk and nothing is saved over it.
  bool loadFailed_ = false;
};

// Handles window.cefQuery("vibrium-pw:...") from the page script:
//   save:<json>   a sign-in form was submitted -> remembered as "pending"
//   fill          the user focused a login field -> answers with saved logins
// Origins always come from the browser's own view of the frame URL, never from
// anything the page claims.
class PasswordQueryHandler : public CefMessageRouterBrowserSide::Handler {
 public:
  // Called when a sign-in was captured for a tab and a bubble may be shown.
  struct Capture {
    int browserId = 0;
    std::wstring origin;
    std::wstring username;
    std::wstring password;
  };
  using CaptureCallback = std::function<void(const Capture&)>;
  // Resolves a browser id to the Isolated container id of its tab.
  using ScopeLookup = std::function<std::wstring(int browserId)>;
  // True if the browser is a tab of the window that owns this handler. Every
  // window registers a handler on the one shared router, so each must decline
  // queries from other windows' tabs.
  using OwnsLookup = std::function<bool(int browserId)>;

  PasswordQueryHandler(CaptureCallback onCapture, ScopeLookup scopeOf,
                       OwnsLookup owns)
      : onCapture_(std::move(onCapture)),
        scopeOf_(std::move(scopeOf)),
        owns_(std::move(owns)) {}

  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
               int64_t queryId, const CefString& request, bool persistent,
               CefRefPtr<Callback> callback) override;

 private:
  CaptureCallback onCapture_;
  ScopeLookup scopeOf_;
  OwnsLookup owns_;
};

// The script injected into every http(s) frame. See passwords.cc.
const char* PasswordCaptureScript();

// ---------------------------------------------------------------------------
// Save-password bubble
// ---------------------------------------------------------------------------

// A small themed panel under the toolbar (black, accent border, same look as
// the download panel). Shows the site and username, a masked password with a
// show/hide eye, and Save / Not now / Never.
class SavePasswordBubble {
 public:
  SavePasswordBubble() = default;
  ~SavePasswordBubble();
  SavePasswordBubble(const SavePasswordBubble&) = delete;
  SavePasswordBubble& operator=(const SavePasswordBubble&) = delete;

  bool Create(HWND owner, HINSTANCE instance);
  // Top-right corner of the bubble, screen coordinates (under the toolbar).
  void SetAnchor(POINT topRightScreen) { anchor_ = topRightScreen; }

  // Asks whether to save. `update` is true when the site already has this
  // username with a different password.
  void Prompt(const std::wstring& origin, const std::wstring& username,
              const std::wstring& password, const std::wstring& scope,
              bool update);
  void Dismiss();
  bool visible() const { return visible_; }

  // Called after the user clicks "Save" / "Update".
  void SetOnSaved(std::function<void()> callback) {
    onSaved_ = std::move(callback);
  }
  // Called when the user clicks "Manage passwords".
  void SetOnManage(std::function<void()> callback) {
    onManage_ = std::move(callback);
  }

 private:
  struct Hit {
    RECT rect;
    int id;
  };

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                     LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void Paint(HDC hdc, const RECT& client);
  int HitTest(int x, int y) const;
  void OnClick(int id);
  void Place();

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  HINSTANCE instance_ = nullptr;
  POINT anchor_{0, 0};
  bool visible_ = false;
  bool tracking_ = false;
  bool reveal_ = false;
  bool update_ = false;
  int hoverId_ = 0;
  uint64_t hideAtMs_ = 0;

  std::wstring origin_;
  std::wstring username_;
  std::wstring password_;
  std::wstring scope_;

  std::vector<Hit> hits_;
  HFONT fontUi_ = nullptr;
  HFONT fontBold_ = nullptr;
  HFONT fontSmall_ = nullptr;
  HFONT fontTitle_ = nullptr;
  std::function<void()> onSaved_;
  std::function<void()> onManage_;
};

// ---------------------------------------------------------------------------
// vibrium://passwords
// ---------------------------------------------------------------------------

// Saved logins grouped by site, searchable, with show / copy / delete, plus
// import and export (CSV) and a "Never saved" list.
class PasswordsPage final : public NativePage {
 public:
  ~PasswordsPage() override;

  bool Create(HWND parent, HINSTANCE instance) {
    return NativePage::Create(parent, instance, L"VibriumPasswordsPage");
  }
  // Called with the origin of an entry whose site the user wants to open.
  void SetOnOpenUrl(std::function<void(const std::wstring&)> callback) {
    onOpenUrl_ = std::move(callback);
  }

 protected:
  void OnCreated() override;
  void OnShown() override;
  void OnResized(int width, int height) override;
  bool OnTick() override;
  void Paint(HDC hdc, const RECT& client) override;
  void OnClick(int id, int x, int y) override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam,
                 LRESULT* result) override;

 private:
  void Rebuild();
  void LayoutSearch(int width);
  void CopyToClipboard(const std::wstring& text);
  bool Confirm(const wchar_t* text) const;

  std::vector<size_t> rows_;  // indices into PasswordStore::entries()
  uint64_t builtRevision_ = 0;
  bool rebuild_ = true;
  std::wstring query_;  // lower-cased

  uint64_t revealedId_ = 0;   // entry whose password is shown
  uint64_t revealedAtMs_ = 0;
  uint64_t copiedId_ = 0;     // entry that was just copied
  uint64_t copiedAtMs_ = 0;
  uint64_t clipboardClearAtMs_ = 0;
  std::wstring clipboardText_;
  std::wstring notice_;       // one-line status (imported N, exported...)
  uint64_t noticeAtMs_ = 0;

  HWND searchEdit_ = nullptr;
  HBRUSH editBrush_ = nullptr;

  std::function<void(const std::wstring&)> onOpenUrl_;
};

}  // namespace vibrium

#endif  // VIBRIUM_PASSWORDS_H_