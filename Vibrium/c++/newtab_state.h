// Profile-wide state of the new-tab page.
//
// The new-tab page keeps its shortcuts, background, clock, search engine and
// dark/light choice in localStorage. localStorage belongs to a request context,
// so Normal and every isolated container used to have their OWN copy. This
// handler keeps one copy per browser profile instead, in
// <profile>/newtab/newtab.json, and the page (js/newtab-sync.js) loads it
// before it starts and saves every change back.
//
// Queries (window.cefQuery, text requests):
//   vibrium-newtab:get          -> the saved JSON object ("{...}"), or
//                                  "SEED" (nothing saved yet; the Normal tab
//                                  should upload its state) or
//                                  "NONE" (nothing saved yet; not Normal)
//   vibrium-newtab:set:<json>   -> "OK", or "NONE" when a container tries to
//                                  create the very first copy
// Only the main frame of Vibrium's own new-tab file (.../html/newtab.html) is
// served: the URL is the browser's view of the frame, never the page's claim.
#ifndef VIBRIUM_NEWTAB_STATE_H_
#define VIBRIUM_NEWTAB_STATE_H_

#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <utility>

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/wrapper/cef_message_router.h"
#include "profile_storage.h"

namespace vibrium {

class NewTabStateQueryHandler : public CefMessageRouterBrowserSide::Handler {
 public:
  using ProfileRoot = std::function<std::filesystem::path()>;
  // Isolated container id of a browser's tab; empty = Normal.
  using ScopeLookup = std::function<std::wstring(int browserId)>;
  // True if the browser is a tab of the window that owns this handler.
  using OwnsLookup = std::function<bool(int browserId)>;

  NewTabStateQueryHandler(ProfileRoot root, ScopeLookup scopeOf, OwnsLookup owns)
      : root_(std::move(root)),
        scopeOf_(std::move(scopeOf)),
        owns_(std::move(owns)) {}

  static constexpr size_t kMaxStateBytes = 24u * 1024u * 1024u;

  // True for file:///.../html/newtab.html (query and fragment ignored).
  static bool IsNewTabPage(const std::wstring& url) {
    std::wstring path = url;
    const size_t cut = path.find_first_of(L"?#");
    if (cut != std::wstring::npos) path.resize(cut);
    for (wchar_t& ch : path) {
      if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    static const std::wstring kScheme = L"file:///";
    static const std::wstring kTail = L"/html/newtab.html";
    return path.size() > kScheme.size() + kTail.size() &&
           path.compare(0, kScheme.size(), kScheme) == 0 &&
           path.compare(path.size() - kTail.size(), kTail.size(), kTail) == 0;
  }

  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
               int64_t /*id*/, const CefString& request, bool persistent,
               CefRefPtr<Callback> callback) override {
    const std::string text = request.ToString();
    static const std::string kPrefix = "vibrium-newtab:";
    if (text.rfind(kPrefix, 0) != 0) return false;  // not ours
    if (persistent || !browser || !frame || !frame->IsValid()) return false;
    if (!frame->IsMain()) return false;
    if (owns_ && !owns_(browser->GetIdentifier())) return false;  // other window
    if (!IsNewTabPage(frame->GetURL().ToWString())) return false;

    const std::filesystem::path root = root_ ? root_() : std::filesystem::path();
    if (root.empty()) return false;
    const std::filesystem::path file = ProfileStorage(root).NewTabState();
    const bool isNormal =
        !scopeOf_ || scopeOf_(browser->GetIdentifier()).empty();
    const std::string command = text.substr(kPrefix.size());

    std::error_code ec;
    const bool exists = std::filesystem::is_regular_file(file, ec);

    if (command == "get") {
      if (!exists) {
        callback->Success(isNormal ? "SEED" : "NONE");
        return true;
      }
      std::ifstream in(file, std::ios::binary);
      std::string body((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
      if (body.size() < 2 || body.front() != '{') {
        callback->Success(isNormal ? "SEED" : "NONE");  // unreadable: re-seed
      } else {
        callback->Success(body);
      }
      return true;
    }

    if (command.rfind("set:", 0) == 0) {
      const std::string body = command.substr(4);
      if (body.size() < 2 || body.size() > kMaxStateBytes ||
          body.front() != '{' || body.back() != '}') {
        callback->Failure(1, "invalid state");
        return true;
      }
      // The first copy comes from Normal, so a container's own leftovers never
      // become everyone's settings.
      if (!exists && !isNormal) {
        callback->Success("NONE");
        return true;
      }
      callback->Success(Write(file, body) ? "OK" : "FAILED");
      return true;
    }
    return false;
  }

 private:
  static bool Write(const std::filesystem::path& file, const std::string& body) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) return false;
    auto temp = file;
    temp += ".tmp";
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      if (!out) return false;
      out.write(body.data(), static_cast<std::streamsize>(body.size()));
      out.flush();
      if (!out.good()) {
        out.close();
        std::filesystem::remove(temp, ec);
        return false;
      }
    }
#ifdef _WIN32
    if (!MoveFileExW(temp.c_str(), file.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::filesystem::remove(temp, ec);
      return false;
    }
#else
    std::filesystem::rename(temp, file, ec);
    if (ec) {
      std::filesystem::remove(temp, ec);
      return false;
    }
#endif
    return true;
  }

  ProfileRoot root_;
  ScopeLookup scopeOf_;
  OwnsLookup owns_;
};

}  // namespace vibrium

#endif  // VIBRIUM_NEWTAB_STATE_H_