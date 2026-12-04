#pragma once
#ifndef VIBRIUM_PROFILE_STORAGE_H_
#define VIBRIUM_PROFILE_STORAGE_H_

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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
  std::filesystem::path CefRoot() const { return Normal(); }
  std::filesystem::path Normal() const { return root_ / "normal"; }
  std::filesystem::path App() const { return root_ / "app"; }
  std::filesystem::path Appearance() const { return root_ / "theme"; }
  std::filesystem::path ThemeFile() const { return Appearance() / "theme.ini"; }
  std::filesystem::path NewTabState() const { return root_ / "newtab" / "newtab.json"; }
  std::filesystem::path HistoryFile() const { return root_ / "history" / "history.tsv"; }
  std::filesystem::path DownloadsFile() const { return root_ / "downloads" / "downloads.tsv"; }
  std::filesystem::path PasswordsFile() const { return root_ / "passwords" / "passwords.vault"; }
  std::filesystem::path IndexFile() const { return root_ / "profile-index.txt"; }

  bool BackupProfile(std::filesystem::path* created = nullptr) const {
    std::error_code ec;
    if (!std::filesystem::is_directory(root_, ec) || ec) return false;
    const auto parent = root_.parent_path().parent_path() /
                        "backup" / "profiles" / root_.filename();
    std::filesystem::create_directories(parent, ec);
    if (ec) return false;
    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto snapshot = parent / ("snapshot-" + std::to_string(stamp));
    std::filesystem::copy(root_, snapshot,
        std::filesystem::copy_options::recursive |
        std::filesystem::copy_options::copy_symlinks, ec);
    if (ec) {
      std::error_code cleanup;
      std::filesystem::remove_all(snapshot, cleanup);
      return false;
    }
    if (created) *created = snapshot;
    return true;
  }

  bool PrepareLayout() const {
    std::error_code ec;
    for (const auto& dir : {Normal(), App(), Appearance(), root_ / "newtab",
                            root_ / "history", root_ / "downloads",
                            root_ / "passwords"}) {
      std::filesystem::create_directories(dir, ec);
      if (ec) return false;
    }
    MigrateLegacyFile(App() / "newtab.json", NewTabState());
    MigrateLegacyFile(App() / "history.tsv", HistoryFile());
    MigrateLegacyFile(App() / "downloads.tsv", DownloadsFile());
    MigrateLegacyFile(App() / "passwords.vault", PasswordsFile());
    MigrateLegacyFile(root_ / "passwords.vault", PasswordsFile());
    MigrateLegacyFile(root_ / "theme.ini", ThemeFile());
    MigrateLegacyFile(App() / "appearance" / "theme.ini", ThemeFile());
    const auto options = std::filesystem::copy_options::recursive |
                         std::filesystem::copy_options::copy_symlinks |
                         std::filesystem::copy_options::overwrite_existing;
    for (std::filesystem::directory_iterator it(root_, ec), end;
         !ec && it != end; it.increment(ec)) {
      const std::string name = it->path().filename().string();
      if (name == "normal" || name == "app" || name == "isolated" ||
          name == "profile-index.txt" || name.rfind("isolated-", 0) == 0 ||
          name == "newtab" || name == "history" || name == "downloads" ||
          name == "passwords" || name == "theme") continue;
      std::error_code copyError;
      std::filesystem::copy(it->path(), Normal() / it->path().filename(),
                            options, copyError);
      if (copyError) return false;
      std::filesystem::remove_all(it->path(), copyError);
      if (copyError) return false;
    }
    if (ec) return false;
    return WriteIndex(ReadSelectedContainer());
  }

  std::string ReadSelectedContainer() const {
    std::ifstream in(IndexFile(), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      const std::string key = "selected_container=";
      if (line.rfind(key, 0) == 0) return line.substr(key.size());
    }
    return {};
  }

  bool WriteIndex(const std::string& selected) const {
    std::error_code ec;
    std::filesystem::create_directories(root_, ec);
    if (ec) return false;
    const auto target = IndexFile();
    auto temp = target;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "VIBRIUM_PROFILE_INDEX 1\n"
        << "profile=";
    const auto profileName = root_.filename().u8string();
    out.write(reinterpret_cast<const char*>(profileName.data()),
              static_cast<std::streamsize>(profileName.size()));
    out << "\n"
        << "normal=normal\n"
        << "isolated_storage=isolated-<container-id>\n"
        << "isolated_manifest=app/isolated_containers.tsv\n"
        << "newtab=newtab/newtab.json\n"
        << "history=history/history.tsv\n"
        << "downloads=downloads/downloads.tsv\n"
        << "passwords=passwords/passwords.vault\n"
        << "theme=theme/theme.ini\n"
        << "selected_container=" << selected << "\n";
    std::ifstream manifest(ContainerManifest(), std::ios::binary);
    std::string row;
    while (std::getline(manifest, row)) {
      const auto a = row.find('\t');
      const auto b = a == std::string::npos ? a : row.find('\t', a + 1);
      const auto c = b == std::string::npos ? b : row.find('\t', b + 1);
      if (a == std::string::npos || b == std::string::npos || c == std::string::npos) continue;
      const std::string id = row.substr(0, a);
      if (id.size() < 6 || id.size() > 24 || id[0] != 'p' ||
          !std::all_of(id.begin(), id.end(), [](char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
          })) continue;
      out << "container." << id << ".storage=isolated-" << id << "\n"
          << "container." << id << ".name=" << row.substr(b + 1, c - b - 1) << "\n";
    }
    out.flush();
    if (!out.good()) { out.close(); std::filesystem::remove(temp, ec); return false; }
    out.close();
    if (!out.good()) { std::filesystem::remove(temp, ec); return false; }
#ifdef _WIN32
    if (!MoveFileExW(temp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::filesystem::remove(temp, ec);
      return false;
    }
#else
    std::filesystem::rename(temp, target, ec);
    if (ec) { std::filesystem::remove(temp, ec); return false; }
#endif
    return true;
  }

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
    return App() / "isolated_containers.tsv";
  }
  // The old one-session-per-site list; only read, to migrate it.
  std::filesystem::path SessionManifest() const {
    return App() / "isolated_sessions.tsv";
  }
  std::filesystem::path DeletedSessions() const {
    return App() / "isolated_deleted.txt";
  }
  std::filesystem::path IsolatedData(const std::string& id) const {
    return root_ / ("isolated-" + id);
  }

 private:
  std::filesystem::path root_;
};

}  // namespace vibrium

#endif  // VIBRIUM_PROFILE_STORAGE_H_
