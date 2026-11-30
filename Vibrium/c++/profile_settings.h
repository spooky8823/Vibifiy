#pragma once
#ifndef VIBRIUM_PROFILE_SETTINGS_H_
#define VIBRIUM_PROFILE_SETTINGS_H_

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

#include <windows.h>

#include "include/cef_base.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_message_router.h"

namespace vibrium {

// Writes the new-tab page's complete localStorage-compatible state to the
// selected profile. Only the browser's own local new-tab document may write.
class ProfileSettingsQueryHandler final
    : public CefMessageRouterBrowserSide::Handler {
 public:
  explicit ProfileSettingsQueryHandler(std::filesystem::path file)
      : file_(std::move(file)) {}

  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
               int64_t queryId, const CefString& request, bool persistent,
               CefRefPtr<Callback> callback) override {
    constexpr char kPrefix[] = "vibrium-storage:set:";
    const std::string message = request.ToString();
    if (message.rfind(kPrefix, 0) != 0) return false;

    if (!browser || !frame || !frame->IsMain() ||
        !IsNewTabUrl(browser->GetMainFrame()->GetURL().ToString())) {
      callback->Failure(403, "Profile storage is only available to Vibrium's new-tab page.");
      return true;
    }

    const std::string json = message.substr(sizeof(kPrefix) - 1);
    if (json.size() > kMaxBytes) {
      callback->Failure(413, "New-tab settings are too large.");
      return true;
    }

    CefRefPtr<CefValue> parsed = CefParseJSON(CefString(json), JSON_PARSER_RFC);
    if (!parsed || parsed->GetType() != VTYPE_DICTIONARY) {
      callback->Failure(400, "Invalid settings document.");
      return true;
    }

    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    if (ec) {
      callback->Failure(500, "Could not create the profile data directory.");
      return true;
    }

    const std::filesystem::path temp =
        file_.wstring() + L".tmp." + std::to_wstring(queryId);
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      if (!out) {
        callback->Failure(500, "Could not write profile settings.");
        return true;
      }
      out.write(json.data(), static_cast<std::streamsize>(json.size()));
      out.flush();
      if (!out.good()) {
        out.close();
        std::filesystem::remove(temp, ec);
        callback->Failure(500, "Could not finish writing profile settings.");
        return true;
      }
    }

    if (!MoveFileExW(temp.c_str(), file_.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::filesystem::remove(temp, ec);
      callback->Failure(500, "Could not replace profile settings.");
      return true;
    }

    callback->Success("saved");
    return true;
  }

 private:
  static constexpr size_t kMaxBytes = 24 * 1024 * 1024;

  static bool IsNewTabUrl(std::string url) {
    for (char& ch : url) {
      if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return url.rfind("file:///", 0) == 0 &&
           url.find("/html/newtab.html") != std::string::npos;
  }

  std::filesystem::path file_;
};

}  // namespace vibrium

#endif  // VIBRIUM_PROFILE_SETTINGS_H_
