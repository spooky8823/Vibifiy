#pragma once
#ifndef VIBRIUM_PROFILE_SETTINGS_H_
#define VIBRIUM_PROFILE_SETTINGS_H_

#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include "include/cef_base.h"
#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_parser.h"
#include "include/cef_values.h"
#include "include/wrapper/cef_message_router.h"

namespace vibrium {

// Applies individual localStorage operations to the selected profile's
// settings document. Per-key updates avoid stale full-document writes when
// more than one new-tab page is open for the same profile.
class ProfileSettingsQueryHandler final
    : public CefMessageRouterBrowserSide::Handler {
 public:
  ProfileSettingsQueryHandler(std::filesystem::path file,
                              std::function<bool(int)> ownsBrowser)
      : file_(std::move(file)), ownsBrowser_(std::move(ownsBrowser)) {}

  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
               int64_t queryId, const CefString& request, bool persistent,
               CefRefPtr<Callback> callback) override {
    constexpr char kPrefix[] = "vibrium-storage:";
    const std::string message = request.ToString();
    if (message.rfind(kPrefix, 0) != 0) return false;

    CefRefPtr<CefFrame> mainFrame =
        browser ? browser->GetMainFrame() : nullptr;
    if (!browser || !frame || !frame->IsMain() || !mainFrame) return false;

    // Several native windows share one CEF message router. Let the owning
    // window's handler answer instead of rejecting another window's request.
    if (!ownsBrowser_ || !ownsBrowser_(browser->GetIdentifier())) return false;
    if (!IsNewTabUrl(mainFrame->GetURL().ToString())) {
      callback->Failure(
          403, "Profile storage is only available to Vibrium's new-tab page.");
      return true;
    }

    const std::string json = message.substr(sizeof(kPrefix) - 1);
    if (json.size() > kMaxBytes) {
      callback->Failure(413, "New-tab settings are too large.");
      return true;
    }

    CefRefPtr<CefValue> incoming = CefParseJSON(CefString(json), JSON_PARSER_RFC);
    if (!incoming || incoming->GetType() != VTYPE_DICTIONARY) {
      callback->Failure(400, "Invalid settings operation.");
      return true;
    }
    CefRefPtr<CefDictionaryValue> operation = incoming->GetDictionary();
    const std::string op = operation->GetString("op").ToString();

    CefRefPtr<CefDictionaryValue> settings = ReadSettings();
    if (!settings) {
      callback->Failure(500, "Could not read existing profile settings.");
      return true;
    }

    if (op == "set") {
      const std::string key = operation->GetString("key").ToString();
      if (key.empty() || key.size() > 4096) {
        callback->Failure(400, "Invalid settings key.");
        return true;
      }
      settings->SetString(key, operation->GetString("value"));
    } else if (op == "remove") {
      settings->Remove(operation->GetString("key"));
    } else if (op == "clear") {
      settings->Clear();
    } else if (op == "merge") {
      CefRefPtr<CefValue> valuesValue = operation->GetValue("values");
      CefRefPtr<CefDictionaryValue> values =
          valuesValue && valuesValue->GetType() == VTYPE_DICTIONARY
              ? valuesValue->GetDictionary()
              : nullptr;
      if (!values) {
        callback->Failure(400, "Invalid migration payload.");
        return true;
      }
      std::vector<CefString> keys;
      if (!values->GetKeys(keys)) {
        callback->Failure(400, "Could not read migration keys.");
        return true;
      }
      for (const CefString& key : keys) {
        if (!settings->HasKey(key)) {
          settings->SetValue(key, values->GetValue(key));
        }
      }
    } else {
      callback->Failure(400, "Unknown settings operation.");
      return true;
    }

    CefRefPtr<CefValue> root = CefValue::Create();
    if (!root || !root->SetDictionary(settings)) {
      callback->Failure(500, "Could not serialize profile settings.");
      return true;
    }
    const std::string output = CefWriteJSON(root, JSON_WRITER_DEFAULT).ToString();
    if (output.empty() || output.size() > kMaxBytes) {
      callback->Failure(413, "New-tab settings are too large.");
      return true;
    }

    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    if (ec) {
      callback->Failure(500, "Could not create the profile data directory.");
      return true;
    }

    const std::filesystem::path temp =
        file_.wstring() + L".tmp." + std::to_wstring(browser->GetIdentifier()) +
        L"." + std::to_wstring(queryId);
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      if (!out) {
        callback->Failure(500, "Could not write profile settings.");
        return true;
      }
      out.write(output.data(), static_cast<std::streamsize>(output.size()));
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

  CefRefPtr<CefDictionaryValue> ReadSettings() const {
    std::error_code ec;
    if (!std::filesystem::exists(file_, ec)) {
      return ec ? nullptr : CefDictionaryValue::Create();
    }
    std::ifstream in(file_, std::ios::binary);
    if (!in) return nullptr;

    std::string json((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    if (json.size() > kMaxBytes) return nullptr;

    CefRefPtr<CefValue> parsed =
        CefParseJSON(CefString(json), JSON_PARSER_RFC);
    if (!parsed || parsed->GetType() != VTYPE_DICTIONARY) return nullptr;
    return parsed->GetDictionary();
  }

  static bool IsNewTabUrl(std::string url) {
    for (char& ch : url) {
      if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    const size_t path = url.find("/html/newtab.html");
    if (url.rfind("file:///", 0) != 0 || path == std::string::npos) return false;
    const size_t end = path + sizeof("/html/newtab.html") - 1;
    return end == url.size() || url[end] == '?' || url[end] == '#';
  }

  std::filesystem::path file_;
  std::function<bool(int)> ownsBrowser_;
};

}  // namespace vibrium

#endif  // VIBRIUM_PROFILE_SETTINGS_H_
