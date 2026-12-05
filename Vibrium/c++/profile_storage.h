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
//
// IMPORTANT - what CEF owns inside the root (CefSettings.root_cache_path):
//  * "Local State": installation-wide state, including the os_crypt key that
//    encrypts EVERY profile's cookies (normal and isolated-*).
//  * "Default": the global (Normal) request context's profile. CEF ignores any
//    child directory passed as CefSettings.cache_path and always uses
//    "Default", so Normal data cannot be relocated to e.g. "normal/".
//  * lockfile, caches, crash data, ...
// Vibrium must never move, copy-over or delete these. Doing so regenerates
// the os_crypt key (all stored cookies become undecryptable) and/or hands
// CEF an empty Normal profile on the next launch.
class ProfileStorage final {
 public:
  explicit ProfileStorage(std::filesystem::path root)
      : root_(std::move(root)) {}

  const std::filesystem::path& Root() const { return root_; }
  // CefSettings.cache_path. Equal to root_cache_path: CEF then stores the
  // Normal profile in <root>/Default (see the note above).
  std::filesystem::path CefRoot() const { return root_; }
  // The Normal (global request context) profile directory. Owned by CEF.
  std::filesystem::path Normal() const { return root_ / "Default"; }
  // CEF's installation-wide state file (holds the cookie-encryption key).
  std::filesystem::path LocalState() const { return root_ / "Local State"; }
  // Directory created by Vibrium builds that wrongly relocated CEF data on
  // every launch. Only ever read, to recover from it; never written.
  std::filesystem::path LegacyRelocated() const { return root_ / "normal"; }
  std::filesystem::path App() const { return root_ / "app"; }
  std::filesystem::path Appearance() const { return root_ / "theme"; }
  std::filesystem::path ThemeFile() const { return Appearance() / "theme.ini"; }
  std::filesystem::path NewTabState() const { return root_ / "newtab" / "newtab.json"; }
  std::filesystem::path HistoryFile() const { return root_ / "history" / "history.tsv"; }
  std::filesystem::path DownloadsFile() const { return root_ / "downloads" / "downloads.tsv"; }
  std::filesystem::path PasswordsFile() const { return root_ / "passwords" / "passwords.vault"; }
  std::filesystem::path IndexFile() const { return root_ / "profile-index.txt"; }

  // Best-effort safety snapshot of the profile's own data, taken at startup.
  //
  // It must never be able to stop the browser from starting, and it must stay
  // small: regenerable caches and files Chromium keeps open and locked while
  // any Vibrium process is alive (lockfile, singleton files) are skipped, one
  // unreadable file does not fail the snapshot, and only the newest
  // kKeepSnapshots snapshots are kept. Returns false only when the snapshot
  // folder itself could not be created. `skipped` receives the number of
  // files that could not be copied.
  static constexpr int kKeepSnapshots = 5;

  bool BackupProfile(std::filesystem::path* created = nullptr,
                     int* skipped = nullptr) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (skipped) *skipped = 0;
    if (!fs::is_directory(root_, ec) || ec) return false;
    const auto parent = root_.parent_path().parent_path() /
                        "backup" / "profiles" / root_.filename();
    fs::create_directories(parent, ec);
    if (ec) return false;
    long long stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    fs::path snapshot = parent / ("snapshot-" + std::to_string(stamp));
    while (fs::exists(snapshot, ec))
      snapshot = parent / ("snapshot-" + std::to_string(++stamp));
    fs::create_directories(snapshot, ec);
    if (ec) return false;

    static const char* const kSkipNames[] = {
        "Cache", "Code Cache", "GPUCache", "GrShaderCache", "ShaderCache",
        "GraphiteDawnCache", "DawnCache", "DawnGraphiteCache", "DawnWebGPUCache",
        "Crashpad", "CacheStorage", "ScriptCache", "component_crx_cache",
        "lockfile", "SingletonLock", "SingletonCookie", "SingletonSocket",
        "LOCK"};
    auto skippedName = [](const fs::path& name) {
      const std::string n = name.string();
      for (const char* skip : kSkipNames)
        if (n == skip) return true;
      return false;
    };

    int failures = 0;
    fs::recursive_directory_iterator it(
        root_, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
      const fs::path rel = fs::relative(it->path(), root_, ec);
      if (ec) { ++failures; ec.clear(); continue; }
      if (skippedName(it->path().filename())) {
        if (it->is_directory(ec)) it.disable_recursion_pending();
        continue;
      }
      std::error_code entryError;
      if (it->is_directory(entryError)) {
        fs::create_directories(snapshot / rel, entryError);
      } else if (it->is_regular_file(entryError)) {
        fs::create_directories((snapshot / rel).parent_path(), entryError);
        fs::copy_file(it->path(), snapshot / rel,
                      fs::copy_options::skip_existing, entryError);
      }
      if (entryError) ++failures;
    }
    if (ec) ++failures;  // iteration itself failed part-way: keep what we have
    if (skipped) *skipped = failures;

    // Keep only the newest snapshots.
    std::vector<std::pair<long long, fs::path>> snapshots;
    std::error_code listError;
    for (fs::directory_iterator d(parent, listError), e; !listError && d != e;
         d.increment(listError)) {
      const std::string name = d->path().filename().string();
      if (name.rfind("snapshot-", 0) != 0) continue;
      try { snapshots.emplace_back(std::stoll(name.substr(9)), d->path()); }
      catch (...) {}
    }
    std::sort(snapshots.begin(), snapshots.end());
    while (static_cast<int>(snapshots.size()) > kKeepSnapshots) {
      std::error_code removeError;
      fs::remove_all(snapshots.front().second, removeError);
      snapshots.erase(snapshots.begin());
    }
    if (created) *created = snapshot;
    return true;
  }

  bool PrepareLayout() const {
    std::error_code ec;
    // Only Vibrium-owned folders are created here. CEF-owned entries in the
    // root (Default, Local State, lockfile, caches, ...) are left strictly
    // alone.
    for (const auto& dir : {App(), Appearance(), root_ / "newtab",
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
    RecoverRelocatedNormalProfile();
    return WriteIndex(ReadSelectedContainer());
  }

  // Earlier builds moved every unrecognised root entry (including CEF's
  // "Default" profile and "Local State") into <root>/normal on each launch,
  // so CEF started from an empty Normal profile with a new cookie key every
  // time. Nothing is deleted here: if CEF has not yet created the entry, the
  // relocated copy is restored next to its pair; if it already exists the
  // relocated copy is left untouched (it is never merged or overwritten).
  // Returns true when something was restored.
  bool RecoverRelocatedNormalProfile() const {
    std::error_code ec;
    const auto relocated = LegacyRelocated();
    if (!std::filesystem::is_directory(relocated, ec) || ec) return false;
    bool restored = false;
    const auto options = std::filesystem::copy_options::recursive |
                         std::filesystem::copy_options::copy_symlinks |
                         std::filesystem::copy_options::skip_existing;
    // Restore the profile and its key together; either one alone would leave
    // cookies undecryptable.
    const bool haveProfile = std::filesystem::exists(Normal(), ec);
    const bool haveState = std::filesystem::exists(LocalState(), ec);
    if (!haveProfile && std::filesystem::is_directory(relocated / "Default", ec)) {
      std::filesystem::copy(relocated / "Default", Normal(), options, ec);
      restored = !ec;
    }
    if (!haveState && std::filesystem::is_regular_file(relocated / "Local State", ec)) {
      std::filesystem::copy_file(relocated / "Local State", LocalState(),
                                 std::filesystem::copy_options::skip_existing, ec);
      restored = restored || !ec;
    }
    return restored;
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
        << "normal=Default\n"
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