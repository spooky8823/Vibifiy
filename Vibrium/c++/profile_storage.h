#pragma once
#ifndef VIBRIUM_PROFILE_STORAGE_H_
#define VIBRIUM_PROFILE_STORAGE_H_

#include <filesystem>
#include <string>
#include <utility>

namespace vibrium {

// One path resolver for all data owned by a browser profile.
//
// CEF's root cache directory must remain the profile root: isolated CEF
// request-context directories must be direct children of that root. Vibrium's
// own application files live in app/, separate from Chromium-managed files.
class ProfileStorage final {
 public:
  explicit ProfileStorage(std::filesystem::path root)
      : root_(std::move(root)) {}

  const std::filesystem::path& Root() const { return root_; }
  std::filesystem::path CefRoot() const { return root_; }
  std::filesystem::path App() const { return root_ / L"app"; }
  std::filesystem::path Appearance() const { return App() / L"appearance"; }
  std::filesystem::path ThemeFile() const {
    return Appearance() / L"theme.ini";
  }
  std::filesystem::path NewTabState() const {
    return App() / L"newtab.json";
  }
  std::filesystem::path HistoryFile() const { return App() / L"history.tsv"; }
  std::filesystem::path DownloadsFile() const { return App() / L"downloads.tsv"; }
  std::filesystem::path PasswordsFile() const { return App() / L"passwords.vault"; }

  // Preserve legacy data by copying it once. The old location is deliberately
  // left intact until the user has had a chance to verify the selected profile.
  void MigrateLegacyFile(const std::filesystem::path& legacy,
                         const std::filesystem::path& destination) const {
    std::error_code ec;
    if (std::filesystem::exists(destination, ec) ||
        !std::filesystem::is_regular_file(legacy, ec)) return;
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) return;
    std::filesystem::copy_file(
        legacy, destination, std::filesystem::copy_options::none, ec);
  }
  // Isolated containers and the websites each one holds.
  std::filesystem::path ContainerManifest() const {
    return App() / L"isolated_containers.tsv";
  }
  // The old one-session-per-site list; only read, to migrate it.
  std::filesystem::path SessionManifest() const {
    return App() / L"isolated_sessions.tsv";
  }
  std::filesystem::path DeletedSessions() const {
    return App() / L"isolated_deleted.txt";
  }
  std::filesystem::path IsolatedData(const std::string& id) const {
    return root_ / (L"isolated-" + std::wstring(id.begin(), id.end()));
  }

 private:
  std::filesystem::path root_;
};

}  // namespace vibrium

#endif  // VIBRIUM_PROFILE_STORAGE_H_
