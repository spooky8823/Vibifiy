// Isolated containers: named "storage boxes" that keep websites apart.
//
// A normal tab uses the profile's own cookies and site data. An isolated
// container is another, separate box: it has its own cookies, localStorage,
// IndexedDB and cache, and it can hold any number of websites. Open a site in
// a container and it is signed in (or out) independently of the normal profile
// and of every other container, so several accounts of one service can live
// side by side in the same browser window.
//
//     <profile>/isolated-<id>/      the container's CEF storage folder
//     <profile>/app/isolated_containers.tsv      the list below
//
// This header owns the list of containers and which websites each one holds,
// and nothing else: it has no CEF dependency, so it can be unit-tested. The
// code that turns a container into a CefRequestContext lives in
// isolated_contexts.h, and the cookie / password work lives next to the UI.
//
// Earlier versions kept one "session" per website (isolated_sessions.tsv).
// Every such session is migrated to a container with the SAME id, so its
// storage folder, its tabs' scope and its saved passwords keep working.
//
// Everything runs on the browser's UI thread.
#ifndef VIBRIUM_ISOLATED_CONTAINERS_H_
#define VIBRIUM_ISOLATED_CONTAINERS_H_

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#include "profile_storage.h"

namespace vibrium {

struct IsolatedContainer {
  std::string id;               // folder-safe, e.g. "p3a9f01c2d4"; empty = invalid
  std::wstring name;            // shown everywhere, e.g. "Work"
  int colorIndex = 0;           // picks the tab badge colour
  std::vector<std::wstring> sites;  // lower-case hosts without "www."

  bool HasSite(const std::wstring& host) const {
    return std::find(sites.begin(), sites.end(), host) != sites.end();
  }
};

class IsolatedContainers {
 public:
  static IsolatedContainers& Get() {
    static IsolatedContainers instance;
    return instance;
  }

  static constexpr size_t kMaxSitesPerContainer = 200;
  static constexpr size_t kMaxContainers = 100;

  // Call once at start-up, before CEF is initialised: finishes deletions that
  // could not complete while the previous run still held the files, brings
  // older layouts forward, then loads the list.
  void Initialize(const std::filesystem::path& profileDir) {
    profileDir_ = profileDir;
    containers_.clear();
    MigrateLegacyNames();
    MigrateLegacyDataFolders();
    PurgeDeleted();
    Load();
    MergeLegacySessions();
  }

  const std::vector<IsolatedContainer>& All() const { return containers_; }

  // Appends a short report to <profile>/app/isolation.log: for every container
  // its id, name, storage folder, whether the folder exists and how much data
  // is in it (files, bytes, and whether a "Cookies" database is there). Written
  // at start-up (before CEF touches the folders) and at exit (after the cookie
  // stores were flushed), so a lost sign-in can be traced to "never reached
  // the disk" or "was on disk but not used". The file restarts at 64 KB.
  void WriteDiagnostics(const std::string& phase) const {
    if (profileDir_.empty()) return;
    std::error_code ec;
    const std::filesystem::path log =
        ProfileStorage(profileDir_).App() / "isolation.log";
    std::filesystem::create_directories(log.parent_path(), ec);
    if (std::filesystem::exists(log, ec) &&
        std::filesystem::file_size(log, ec) > 65536) {
      std::filesystem::remove(log, ec);
    }
    std::ofstream out(log, std::ios::app | std::ios::binary);
    if (!out) return;
    out << "[" << static_cast<long long>(std::time(nullptr)) << "] " << phase
        << "  profile=" << PathToUtf8(profileDir_) << "\n";
    for (const IsolatedContainer& container : containers_) {
      const std::filesystem::path dir = DataPath(container.id);
      size_t files = 0;
      uintmax_t bytes = 0;
      bool cookies = false;
      const bool exists = std::filesystem::is_directory(dir, ec);
      if (exists) {
        size_t seen = 0;
        for (std::filesystem::recursive_directory_iterator
                 it(dir, std::filesystem::directory_options::
                             skip_permission_denied, ec),
             end;
             !ec && it != end && seen < 20000; it.increment(ec), ++seen) {
          std::error_code entryError;
          if (!it->is_regular_file(entryError)) continue;
          ++files;
          bytes += it->file_size(entryError);
          if (it->path().filename() == "Cookies") cookies = true;
        }
      }
      out << "  " << container.id << "  name=\""
          << ToUtf8(Clean(container.name)) << "\"  sites="
          << container.sites.size() << "  dir=" << PathToUtf8(dir)
          << "  exists=" << (exists ? "yes" : "no") << "  files=" << files
          << "  bytes=" << bytes << "  cookies=" << (cookies ? "yes" : "no")
          << "\n";
    }
  }

  // The container's profile picture (PNG) lives here once the user picked
  // one; the file's existence is the whole state, so the list format is
  // unchanged.
  std::filesystem::path AvatarPath(const std::string& id) const {
    return ProfileStorage(profileDir_).App() / "avatars" / (id + ".png");
  }

  const IsolatedContainer* Find(const std::string& id) const {
    for (const IsolatedContainer& container : containers_) {
      if (container.id == id) return &container;
    }
    return nullptr;
  }

  // Every container that holds `host`.
  std::vector<IsolatedContainer> WithSite(const std::wstring& host) const {
    std::vector<IsolatedContainer> matches;
    if (host.empty()) return matches;
    for (const IsolatedContainer& container : containers_) {
      if (container.HasSite(host)) matches.push_back(container);
    }
    return matches;
  }

  // Makes a new, empty container. A blank `requestedName` becomes
  // "Container 2", "Container 3"... Names are unique (ignoring case): a taken
  // name gets " 2", " 3"... added. Returns a container with an empty id when
  // the list is full or cannot be saved.
  IsolatedContainer Create(const std::wstring& requestedName = L"") {
    IsolatedContainer container;
    if (profileDir_.empty() || containers_.size() >= kMaxContainers) {
      return container;
    }
    std::wstring name = SanitizeName(requestedName);
    if (name.empty()) {
      size_t number = containers_.size() + 1;
      while (NameTaken(L"Container " + std::to_wstring(number))) ++number;
      name = L"Container " + std::to_wstring(number);
    }
    container.name = UniqueName(name, std::string());
    container.colorIndex = FreeColor();
    container.id = NewId();

    containers_.push_back(container);
    if (!Save()) {
      containers_.pop_back();
      container.id.clear();
    }
    return container;
  }

  // Gives a container a new name (made unique). False if it does not exist or
  // `name` is blank.
  bool Rename(const std::string& id, const std::wstring& name) {
    const std::wstring clean = SanitizeName(name);
    if (clean.empty()) return false;
    for (IsolatedContainer& container : containers_) {
      if (container.id != id) continue;
      const std::wstring previous = container.name;
      container.name = UniqueName(clean, id);
      if (!Save()) {
        container.name = previous;
        return false;
      }
      return true;
    }
    return false;
  }

  // True if `name` is already used by another container.
  bool NameTaken(const std::wstring& name,
                 const std::string& exceptId = std::string()) const {
    const std::wstring wanted = Lower(SanitizeName(name));
    return std::any_of(containers_.begin(), containers_.end(),
                       [&](const IsolatedContainer& c) {
                         return c.id != exceptId && Lower(c.name) == wanted;
                       });
  }

  // Adds a website (any address or bare host: "https://www.Instagram.com/x",
  // "instagram.com") to a container. True when the container now holds it,
  // including when it already did. False for an unknown container, an address
  // that is not http(s), a full container or a failed save.
  bool AddSite(const std::string& id, const std::wstring& siteUrl) {
    const std::wstring host = HostOf(NormalizeSiteUrl(siteUrl));
    if (host.empty()) return false;
    for (IsolatedContainer& container : containers_) {
      if (container.id != id) continue;
      if (container.HasSite(host)) return true;
      if (container.sites.size() >= kMaxSitesPerContainer) return false;
      container.sites.push_back(host);
      if (!Save()) {
        container.sites.pop_back();
        return false;
      }
      return true;
    }
    return false;
  }

  // Takes a website out of a container's list. Its cookies and passwords are
  // the caller's business (see isolation_data.h). True if it was listed.
  bool RemoveSite(const std::string& id, const std::wstring& host) {
    for (IsolatedContainer& container : containers_) {
      if (container.id != id) continue;
      const auto it =
          std::find(container.sites.begin(), container.sites.end(), host);
      if (it == container.sites.end()) return false;
      const std::vector<std::wstring> previous = container.sites;
      container.sites.erase(it);
      if (!Save()) {
        container.sites = previous;
        return false;
      }
      return true;
    }
    return false;
  }

  // Moves the website's membership from one container to another (it is only
  // copied when `keepInSource`). Both containers must exist and differ.
  bool MoveSite(const std::string& fromId, const std::string& toId,
                const std::wstring& host, bool keepInSource = false) {
    if (fromId == toId || !Find(fromId) || !Find(toId)) return false;
    if (!Find(fromId)->HasSite(host)) return false;
    if (!AddSite(toId, host)) return false;
    if (!keepInSource) RemoveSite(fromId, host);
    return true;
  }

  // Forgets the container and queues its folder for deletion. The folder may
  // still be locked by running tabs, so it is removed now if possible and
  // otherwise at the next start-up.
  bool Remove(const std::string& id) {
    auto it = std::find_if(
        containers_.begin(), containers_.end(),
        [&id](const IsolatedContainer& c) { return c.id == id; });
    if (it == containers_.end()) return false;
    const IsolatedContainer removed = *it;
    containers_.erase(it);
    if (!Save()) {
      containers_.push_back(removed);
      return false;
    }

    std::error_code ec;
    std::filesystem::remove(AvatarPath(id), ec);
    // Its bookmarks go with it.
    std::filesystem::remove(
        ProfileStorage(profileDir_).App() / "bookmarks" / (id + ".tsv"), ec);
    std::filesystem::remove_all(DataPath(id), ec);
    if (ec || std::filesystem::exists(DataPath(id), ec)) {
      std::ofstream list(DeletedListPath(), std::ios::app | std::ios::binary);
      if (list) list << id << "\n";
    }
    return true;
  }

  // Absolute folder CEF should use as this container's cache_path.
  //
  // It MUST be a DIRECT child of the profile folder (CEF's root_cache_path).
  // CEF's header only says "a child directory", but the Chrome runtime checks
  // `cache_path.DirName() == root_cache_path` (ChromeBrowserContext::
  // InitializeAsync, ProfileManager::IsAllowedProfilePath). Anything deeper,
  // for example <profile>/isolated/<id>, is refused with "Cannot create
  // profile at path ..." and CEF silently falls back to an in-memory incognito
  // profile: the container is isolated but nothing it stores ever reaches the
  // disk.
  // <profile>/Default: the Normal profile's folder (owned by CEF).
  std::wstring NormalDataDir() const {
    return PathToWide(ProfileStorage(profileDir_).Normal());
  }
  std::wstring DataDir(const std::string& id) const {
    return PathToWide(ProfileStorage(profileDir_).IsolatedData(id));
  }

  // True when a cookie set for `cookieDomain` ("instagram.com",
  // ".instagram.com", "i.instagram.com") belongs to the website `host`:
  //   - the same host, with or without the leading dot / "www."
  //   - a parent domain, which the site shares ("web.whatsapp.com" sends the
  //     ".whatsapp.com" cookies too)
  //   - a subdomain of the site ("accounts.google.com" for "google.com")
  // Never matches "evilgoogle.com" for "google.com": a domain only matches on a
  // whole label.
  static bool DomainCoversHost(const std::wstring& cookieDomain,
                               const std::wstring& host) {
    std::wstring domain = Lower(cookieDomain);
    while (!domain.empty() && domain.front() == L'.') domain.erase(0, 1);
    if (domain.rfind(L"www.", 0) == 0 && domain.size() > 4) domain.erase(0, 4);
    const std::wstring site = Lower(host);
    if (domain.empty() || site.empty()) return false;
    if (domain == site) return true;
    auto endsWithLabel = [](const std::wstring& whole, const std::wstring& tail) {
      return whole.size() > tail.size() &&
             whole.compare(whole.size() - tail.size(), tail.size(), tail) == 0 &&
             whole[whole.size() - tail.size() - 1] == L'.';
    };
    return endsWithLabel(site, domain) || endsWithLabel(domain, site);
  }

  // "Instagram.com", "https://www.instagram.com/a" -> "instagram.com". Empty
  // for anything that is not an http(s) address.
  static std::wstring HostFromUserText(const std::wstring& text) {
    return HostOf(NormalizeSiteUrl(text));
  }

  // ---- Helpers (pure functions) -----------------------------------------

  static bool ValidId(const std::string& id) {
    if (id.size() < 6 || id.size() > 24 || id[0] != 'p') return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    });
  }

  static constexpr size_t kMaxNameLength = 40;

  // Cleans a user-typed container name: control characters and runs of spaces
  // collapse to one space, the ends are trimmed, and it is cut to 40 characters.
  static std::wstring SanitizeName(const std::wstring& raw) {
    std::wstring out;
    bool pendingSpace = false;
    for (wchar_t ch : raw) {
      if (ch < 0x20 || ch == 0x7F || std::iswspace(ch)) {
        pendingSpace = !out.empty();
        continue;
      }
      if (pendingSpace) {
        out += L' ';
        pendingSpace = false;
      }
      out += ch;
    }
    if (out.size() > kMaxNameLength) out.resize(kMaxNameLength);
    // Do not leave half of a surrogate pair at the cut.
    if (!out.empty() && out.back() >= 0xD800 && out.back() <= 0xDBFF) {
      out.pop_back();
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
  }

  // Tab badge colours (R, G, B). Chosen to stay clear of the red accent.
  static constexpr int kColorCount = 8;
  static void ColorRgb(int index, int* r, int* g, int* b) {
    static const int kPalette[kColorCount][3] = {
        {45, 212, 191},  {251, 191, 36}, {56, 189, 248}, {167, 139, 250},
        {163, 230, 53},  {244, 114, 182}, {251, 146, 60}, {74, 222, 128}};
    const int i = ((index % kColorCount) + kColorCount) % kColorCount;
    *r = kPalette[i][0];
    *g = kPalette[i][1];
    *b = kPalette[i][2];
  }

  // "https://www.Example.com:8080/a?b" -> "example.com". Empty for anything
  // that is not an http(s) address.
  static std::wstring HostOf(const std::wstring& url) {
    std::wstring scheme, authority;
    if (!SplitUrl(url, &scheme, &authority)) return L"";
    if (scheme != L"http" && scheme != L"https") return L"";
    const size_t at = authority.rfind(L'@');  // drop "user:password@"
    if (at != std::wstring::npos) authority.erase(0, at + 1);
    if (authority.empty()) return L"";
    std::wstring host;
    if (authority[0] == L'[') {  // IPv6 literal
      const size_t close = authority.find(L']');
      host = close == std::wstring::npos ? authority
                                         : authority.substr(0, close + 1);
    } else {
      const size_t colon = authority.find(L':');
      host = colon == std::wstring::npos ? authority
                                         : authority.substr(0, colon);
    }
    host = Lower(host);
    if (host.rfind(L"www.", 0) == 0 && host.size() > 4) host.erase(0, 4);
    return host;
  }

  // "https://user@Example.com:8080/a?b" -> "https://example.com:8080".
  static std::wstring OriginOf(const std::wstring& url) {
    std::wstring scheme, authority;
    if (!SplitUrl(url, &scheme, &authority)) return L"";
    if (scheme != L"http" && scheme != L"https") return L"";
    const size_t at = authority.rfind(L'@');
    if (at != std::wstring::npos) authority.erase(0, at + 1);
    if (authority.empty()) return L"";
    return scheme + L"://" + Lower(authority);
  }

  // "instagram.com" -> "https://instagram.com". Addresses that already have a
  // scheme are returned unchanged.
  static std::wstring NormalizeSiteUrl(std::wstring url) {
    while (!url.empty() && std::iswspace(url.front())) url.erase(url.begin());
    while (!url.empty() && std::iswspace(url.back())) url.pop_back();
    if (url.empty()) return url;
    if (url.find(L"://") == std::wstring::npos) url = L"https://" + url;
    return url;
  }

  static std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) return std::string();
#ifdef _WIN32
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
        nullptr, nullptr);
    if (size <= 0) return std::string();
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        out.data(), size, nullptr, nullptr);
    return out;
#else
    std::string out;  // wchar_t is UTF-32 here (unit tests only)
    for (wchar_t w : text) {
      const uint32_t cp = static_cast<uint32_t>(w);
      if (cp < 0x80) {
        out += static_cast<char>(cp);
      } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
      } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
      } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
      }
    }
    return out;
#endif
  }

  // std::filesystem::path uses native narrow UTF-8 bytes on POSIX, but
  // wide native paths on Windows. Avoid locale-dependent path conversions.
  static std::string PathToUtf8(const std::filesystem::path& path) {
#ifdef _WIN32
    return ToUtf8(path.wstring());
#else
    return path.string();
#endif
  }

  static std::wstring PathToWide(const std::filesystem::path& path) {
#ifdef _WIN32
    return path.wstring();
#else
    return FromUtf8(path.string());
#endif
  }

  static std::wstring FromUtf8(const std::string& text) {
    if (text.empty()) return std::wstring();
#ifdef _WIN32
    const int size = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(),
                        static_cast<int>(text.size()), out.data(), size);
    return out;
#else
    std::wstring out;  // unit tests only
    for (size_t i = 0; i < text.size();) {
      const unsigned char c = static_cast<unsigned char>(text[i]);
      uint32_t cp = 0;
      int extra = 0;
      if (c < 0x80) { cp = c; }
      else if ((c >> 5) == 0x6) { cp = c & 0x1F; extra = 1; }
      else if ((c >> 4) == 0xE) { cp = c & 0x0F; extra = 2; }
      else { cp = c & 0x07; extra = 3; }
      ++i;
      for (int k = 0; k < extra && i < text.size(); ++k, ++i) {
        cp = (cp << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
      }
      out += static_cast<wchar_t>(cp);
    }
    return out;
#endif
  }

 private:
  IsolatedContainers() = default;

  static std::wstring Lower(std::wstring text) {
    for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
  }

  static bool SplitUrl(const std::wstring& url, std::wstring* scheme,
                       std::wstring* authority) {
    const size_t sep = url.find(L"://");
    if (sep == std::wstring::npos || sep == 0) return false;
    *scheme = Lower(url.substr(0, sep));
    const size_t start = sep + 3;
    size_t end = url.find_first_of(L"/?#", start);
    if (end == std::wstring::npos) end = url.size();
    *authority = url.substr(start, end - start);
    if (authority->empty()) return false;
    // Reject anything that cannot be part of a real host name.
    for (wchar_t ch : *authority) {
      if (ch <= 0x20 || ch == L'"' || ch == L'<' || ch == L'>' ||
          ch == L'\\' || ch == L'^' || ch == L'`' || ch == L'{' ||
          ch == L'|' || ch == L'}') {
        return false;
      }
    }
    return true;
  }

  // `base`, or `base 2`, `base 3`... until no other container has it.
  std::wstring UniqueName(const std::wstring& base,
                          const std::string& exceptId) const {
    if (!NameTaken(base, exceptId)) return base;
    for (int n = 2;; ++n) {
      const std::wstring suffix = L" " + std::to_wstring(n);
      std::wstring head = base;
      if (head.size() + suffix.size() > kMaxNameLength) {
        head.resize(kMaxNameLength - suffix.size());
      }
      if (!NameTaken(head + suffix, exceptId)) return head + suffix;
    }
  }

  // The first badge colour no container uses; wraps around when all are used.
  int FreeColor() const {
    for (int i = 0; i < kColorCount; ++i) {
      const bool used = std::any_of(
          containers_.begin(), containers_.end(),
          [i](const IsolatedContainer& c) { return c.colorIndex == i; });
      if (!used) return i;
    }
    return static_cast<int>(containers_.size() % kColorCount);
  }

  std::string NewId() const {
    static const char kDigits[] = "0123456789abcdef";
    std::random_device device;
    std::mt19937_64 engine(
        (static_cast<uint64_t>(device()) << 32) ^ device() ^
        static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    for (;;) {
      std::string id = "p";
      for (int i = 0; i < 10; ++i) id += kDigits[engine() & 0xF];
      std::error_code ec;
      if (!Find(id) && !std::filesystem::exists(DataPath(id), ec)) return id;
    }
  }

  // <profile>/isolated-<id>: one level below the profile folder (see DataDir).
  std::filesystem::path DataPath(const std::string& id) const {
    return ProfileStorage(profileDir_).IsolatedData(id);
  }
  std::filesystem::path ListPath() const {
    return ProfileStorage(profileDir_).ContainerManifest();
  }
  // The old one-session-per-site list; only read, to migrate it.
  std::filesystem::path LegacySessionsPath() const {
    return ProfileStorage(profileDir_).SessionManifest();
  }
  std::filesystem::path DeletedListPath() const {
    return ProfileStorage(profileDir_).DeletedSessions();
  }

  static std::vector<std::string> SplitTabs(const std::string& line,
                                            size_t fields) {
    std::vector<std::string> parts;
    size_t begin = 0;
    for (size_t i = 0; i + 1 < fields; ++i) {
      const size_t tab = line.find('\t', begin);
      if (tab == std::string::npos) return {};
      parts.push_back(line.substr(begin, tab - begin));
      begin = tab + 1;
    }
    parts.push_back(line.substr(begin));
    return parts;
  }

  // One line per container: id <TAB> colour <TAB> name <TAB> host host ...
  // (UTF-8; hosts never contain spaces).
  void Load() {
    std::ifstream in(ListPath(), std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const std::vector<std::string> parts = SplitTabs(line, 4);
      if (parts.size() != 4) continue;

      IsolatedContainer container;
      container.id = parts[0];
      if (!ValidId(container.id) || Find(container.id)) continue;
      container.colorIndex = std::atoi(parts[1].c_str());
      container.name = SanitizeName(FromUtf8(parts[2]));
      if (container.name.empty()) continue;
      container.name = UniqueName(container.name, std::string());

      const std::wstring hosts = FromUtf8(parts[3]);
      size_t position = 0;
      while (position < hosts.size()) {
        size_t space = hosts.find(L' ', position);
        if (space == std::wstring::npos) space = hosts.size();
        // A stored host must survive a round trip unchanged: this rejects
        // anything that is really an address ("https://x.com") or has a path.
        const std::wstring stored = hosts.substr(position, space - position);
        const std::wstring host = HostOf(L"https://" + stored);
        if (!host.empty() && host == stored && !container.HasSite(host) &&
            container.sites.size() < kMaxSitesPerContainer) {
          container.sites.push_back(host);
        }
        position = space + 1;
      }
      containers_.push_back(container);
    }
  }

  bool Save() const {
    if (profileDir_.empty()) return false;

    std::error_code ec;
    std::filesystem::create_directories(ListPath().parent_path(), ec);
    if (ec) return false;

    const std::filesystem::path target = ListPath();
    std::filesystem::path temp = target;
    temp += ".tmp";
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      if (!out) return false;
      for (const IsolatedContainer& container : containers_) {
        std::wstring hosts;
        for (const std::wstring& host : container.sites) {
          if (!hosts.empty()) hosts += L' ';
          hosts += host;
        }
        out << container.id << '\t' << container.colorIndex << '\t'
            << ToUtf8(Clean(container.name)) << '\t' << ToUtf8(hosts) << '\n';
      }
      out.flush();
      if (!out.good()) {
        out.close();
        std::filesystem::remove(temp, ec);
        return false;
      }
      out.close();
      if (!out.good()) {
        std::filesystem::remove(temp, ec);
        return false;
      }
    }

#ifdef _WIN32
    // std::filesystem::rename does not replace an existing destination on
    // Windows. Replace the manifest atomically so repeated saves survive
    // normal restarts without ever truncating the last known-good copy.
    if (!MoveFileExW(temp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::filesystem::remove(temp, ec);
      return false;
    }
#else
    std::filesystem::rename(temp, target, ec);
    if (ec) {
      std::filesystem::remove(temp, ec);
      return false;
    }
#endif
    return true;
  }

  static std::wstring Clean(std::wstring text) {
    for (wchar_t& ch : text) {
      if (ch == L'\t' || ch == L'\r' || ch == L'\n') ch = L' ';
    }
    return text;
  }

  // Turns every row of the old one-session-per-site list into a container
  // that keeps the session's id (so its folder and saved passwords still
  // belong to it). The old file is kept as ".migrated" until the next run
  // replaces it, so a bad migration can be recovered by hand.
  void MergeLegacySessions() {
    std::error_code ec;
    const std::filesystem::path legacy = LegacySessionsPath();
    if (!std::filesystem::is_regular_file(legacy, ec) || ec) return;

    std::ifstream in(legacy, std::ios::binary);
    if (!in) return;
    const size_t before = containers_.size();
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      // id <TAB> colour <TAB> site <TAB> name
      const std::vector<std::string> parts = SplitTabs(line, 4);
      if (parts.size() != 4) continue;
      IsolatedContainer container;
      container.id = parts[0];
      if (!ValidId(container.id) || Find(container.id)) continue;
      if (containers_.size() >= kMaxContainers) break;
      const std::wstring host = HostOf(OriginOf(FromUtf8(parts[2])));
      std::wstring name = SanitizeName(FromUtf8(parts[3]));
      if (host.empty() || name.empty()) continue;
      container.colorIndex = std::atoi(parts[1].c_str());
      container.name = UniqueName(name, std::string());
      container.sites.push_back(host);
      containers_.push_back(container);
    }
    in.close();

    if (containers_.size() != before && !Save()) {
      containers_.resize(before);  // keep the legacy file; try again next run
      return;
    }
    std::filesystem::path done = legacy;
    done += ".migrated";
    ec.clear();
    std::filesystem::remove(done, ec);
    ec.clear();
    std::filesystem::rename(legacy, done, ec);
  }

  // Earlier versions kept a session's data in <profile>/isolated/<id> (or
  // <profile>/parallel/<id>): too deep for CEF, so it was never saved to disk
  // (see DataDir). Move any such folder to its proper place and remove the
  // empty leftovers.
  void MigrateLegacyDataFolders() {
    std::error_code ec;
    for (const char* legacyRoot : {"isolated", "parallel"}) {
      const std::filesystem::path root = profileDir_ / legacyRoot;
      if (!std::filesystem::is_directory(root, ec)) continue;
      for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        const std::string name = entry.path().filename().string();
        if (!ValidId(name) || !entry.is_directory(ec)) continue;
        const std::filesystem::path target = DataPath(name);
        if (!std::filesystem::exists(target, ec)) {
          std::filesystem::rename(entry.path(), target, ec);
        }
      }
      std::filesystem::remove(root, ec);  // only succeeds when it is empty
    }
  }

  // Merge both historical manifest names into the app/ location. Some
  // installs can contain both files after an interrupted earlier move;
  // preserve every valid row instead of silently discarding the second file.
  void MigrateLegacyNames() {
    std::error_code ec;
    std::filesystem::create_directories(ProfileStorage(profileDir_).App(), ec);
    if (ec) return;
    const std::pair<const char*, std::filesystem::path> moves[] = {
        {"isolated_sessions.tsv", LegacySessionsPath()},
        {"parallel_sessions.tsv", LegacySessionsPath()},
        {"isolated_deleted.txt", DeletedListPath()},
        {"parallel_deleted.txt", DeletedListPath()}};
    for (const auto& move : moves) {
      const std::filesystem::path legacy = profileDir_ / move.first;
      ec.clear();
      if (!std::filesystem::is_regular_file(legacy, ec) || ec) continue;

      ec.clear();
      if (!std::filesystem::exists(move.second, ec) && !ec) {
        std::filesystem::rename(legacy, move.second, ec);
        if (!ec) continue;
      }

      // Destination already exists (or rename was unavailable): append the
      // legacy rows, then remove the source only after a successful write.
      ec.clear();
      std::ifstream in(legacy, std::ios::binary);
      std::ofstream out(move.second, std::ios::binary | std::ios::app);
      if (!in || !out) continue;
      out << in.rdbuf();
      out.flush();
      if (!out.good()) continue;
      in.close();
      out.close();
      if (out.good()) std::filesystem::remove(legacy, ec);
    }
  }

  // Finishes deletions queued by Remove() that could not complete earlier.
  void PurgeDeleted() {
    std::ifstream in(DeletedListPath(), std::ios::binary);
    if (!in) return;
    std::vector<std::string> failed;
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!ValidId(line)) continue;  // never build a path from untrusted text
      std::error_code ec;
      std::filesystem::remove_all(DataPath(line), ec);
      if (ec || std::filesystem::exists(DataPath(line), ec)) {
        failed.push_back(line);
      }
    }
    in.close();
    std::error_code ec;
    if (failed.empty()) {
      std::filesystem::remove(DeletedListPath(), ec);
    } else {
      std::ofstream out(DeletedListPath(), std::ios::binary | std::ios::trunc);
      for (const std::string& id : failed) out << id << "\n";
    }
  }

  std::filesystem::path profileDir_;
  std::vector<IsolatedContainer> containers_;
};

}  // namespace vibrium

#endif  // VIBRIUM_ISOLATED_CONTAINERS_H_