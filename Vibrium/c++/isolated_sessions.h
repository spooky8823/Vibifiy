// Isolated Sessions: extra, fully isolated "storage rooms" for a website.
//
// A normal tab uses the profile's own cookies and site data. A Isolated
// session is a second (third, fourth, ...) empty room for the same site, so
// several accounts of one service can be signed in side by side in the same
// browser. Each session has its own folder on disk:
//
//     <profile>/isolated/<id>/      cookies, localStorage, IndexedDB, cache...
//
// Sessions have names chosen by the user ("Work", "Personal") so two accounts of
// one site are easy to tell apart.
//
// This header owns the list of sessions (kept in <profile>/isolated_sessions.tsv)
// and nothing else: it has no CEF dependency, so it can be unit-tested. The
// code that turns a session into a CefRequestContext lives in main.cc.
//
// Everything runs on the browser's UI thread.
#ifndef VIBRIUM_ISOLATED_SESSIONS_H_
#define VIBRIUM_ISOLATED_SESSIONS_H_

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
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <vector>
#include "profile_storage.h"

namespace vibrium {

struct IsolatedSession {
  std::string id;        // folder-safe, e.g. "p3a9f01c2d4"; empty = invalid
  std::wstring name;     // shown in menus, e.g. "instagram.com 2"
  std::wstring siteUrl;  // origin the session was made for
  std::wstring host;     // lower-case host without "www."
  int colorIndex = 0;    // picks the tab badge colour
};

class IsolatedSessions {
 public:
  static IsolatedSessions& Get() {
    static IsolatedSessions instance;
    return instance;
  }

  // Call once at start-up, before CEF is initialised: finishes deletions that
  // could not complete while the previous run still held the files, then loads
  // the list.
  void Initialize(const std::filesystem::path& profileDir) {
    profileDir_ = profileDir;
    sessions_.clear();
    MigrateLegacyNames();
    MigrateLegacyDataFolders();
    PurgeDeleted();
    Load();
  }

  const std::vector<IsolatedSession>& All() const { return sessions_; }

  const IsolatedSession* Find(const std::string& id) const {
    for (const IsolatedSession& session : sessions_) {
      if (session.id == id) return &session;
    }
    return nullptr;
  }

  std::vector<IsolatedSession> ForHost(const std::wstring& host) const {
    std::vector<IsolatedSession> matches;
    if (host.empty()) return matches;
    for (const IsolatedSession& session : sessions_) {
      if (session.host == host) matches.push_back(session);
    }
    return matches;
  }

  // Makes a new, empty session for the site of `siteUrl`, called `name` (a
  // default such as "instagram.com 2" when `name` is empty). Names are unique
  // per site: a taken name gets " 2", " 3"... added. Returns a session with an
  // empty id if `siteUrl` is not an http(s) address.
  IsolatedSession Create(const std::wstring& siteUrl,
                         const std::wstring& requestedName = L"") {
    IsolatedSession session;
    const std::wstring origin = OriginOf(NormalizeSiteUrl(siteUrl));
    if (origin.empty() || profileDir_.empty()) return session;

    session.siteUrl = origin;
    session.host = HostOf(origin);

    std::wstring name = SanitizeName(requestedName);
    if (name.empty()) {
      // The profile's own storage is "#1"; default names count up from 2.
      size_t number = ForHost(session.host).size() + 2;
      while (NameTaken(session.host,
                       session.host + L" " + std::to_wstring(number))) {
        ++number;
      }
      name = session.host + L" " + std::to_wstring(number);
    }
    session.name = UniqueName(session.host, name, std::string());

    session.colorIndex = static_cast<int>(sessions_.size() % kColorCount);
    session.id = NewId();

    sessions_.push_back(session);
    if (!Save()) {
      sessions_.pop_back();
      session.id.clear();
      return session;
    }
    return session;
  }

  // Gives a session a new name (made unique among the site's sessions).
  // Returns false if the session does not exist or `name` is empty.
  bool Rename(const std::string& id, const std::wstring& name) {
    const std::wstring clean = SanitizeName(name);
    if (clean.empty()) return false;
    for (IsolatedSession& session : sessions_) {
      if (session.id != id) continue;
      const std::wstring previousName = session.name;
      session.name = UniqueName(session.host, clean, id);
      if (!Save()) {
        session.name = previousName;
        return false;
      }
      return true;
    }
    return false;
  }

  // True if `name` is already used by another session of `host`.
  bool NameTaken(const std::wstring& host, const std::wstring& name,
                 const std::string& exceptId = std::string()) const {
    const std::wstring wanted = Lower(SanitizeName(name));
    return std::any_of(
        sessions_.begin(), sessions_.end(),
        [&](const IsolatedSession& s) {
          return s.host == host && s.id != exceptId &&
                 Lower(s.name) == wanted;
        });
  }

  // Forgets the session and queues its folder for deletion. The folder may
  // still be locked by running tabs, so it is removed now if possible and
  // otherwise at the next start-up.
  bool Remove(const std::string& id) {
    auto it = std::find_if(
        sessions_.begin(), sessions_.end(),
        [&id](const IsolatedSession& s) { return s.id == id; });
    if (it == sessions_.end()) return false;
    const IsolatedSession removed = *it;
    sessions_.erase(it);
    if (!Save()) {
      sessions_.push_back(removed);
      return false;
    }

    std::error_code ec;
    std::filesystem::remove_all(DataPath(id), ec);
    if (ec || std::filesystem::exists(DataPath(id), ec)) {
      std::ofstream list(DeletedListPath(), std::ios::app | std::ios::binary);
      if (list) list << id << "\n";
    }
    return true;
  }

  // Absolute folder CEF should use as this session's cache_path.
  //
  // It MUST be a DIRECT child of the profile folder (CEF's root_cache_path).
  // CEF's header only says "a child directory", but the Chrome runtime checks
  // `cache_path.DirName() == root_cache_path` (ChromeBrowserContext::
  // InitializeAsync, ProfileManager::IsAllowedProfilePath). Anything deeper, for
  // example <profile>/isolated/<id>, is refused with "Cannot create profile at
  // path ..." and CEF silently falls back to an in-memory incognito profile:
  // the session is isolated but nothing it stores ever reaches the disk.
  std::wstring DataDir(const std::string& id) const {
    return ProfileStorage(profileDir_).IsolatedData(id).wstring();
  }

  // ---- Helpers (pure functions) -----------------------------------------

  static bool ValidId(const std::string& id) {
    if (id.size() < 6 || id.size() > 24 || id[0] != 'p') return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    });
  }

  static constexpr size_t kMaxNameLength = 40;

  // Cleans a user-typed session name: control characters and runs of spaces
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

  // "vibrium://isolated/rename?id=p1&name=Work%20Account" -> "rename".
  static std::wstring ActionOf(const std::wstring& url) {
    const std::wstring prefix = L"vibrium://isolated/";
    if (url.compare(0, prefix.size(), prefix) != 0) return L"";
    const size_t end = url.find_first_of(L"?#", prefix.size());
    return Lower(url.substr(
        prefix.size(),
        end == std::wstring::npos ? std::wstring::npos
                                  : end - prefix.size()));
  }

  // The ?key=value&... part of an address, with every value percent-decoded.
  static std::map<std::wstring, std::wstring> ParseQuery(
      const std::wstring& url) {
    std::map<std::wstring, std::wstring> values;
    const size_t question = url.find(L'?');
    if (question == std::wstring::npos) return values;
    const size_t hash = url.find(L'#', question);
    const std::wstring query = url.substr(
        question + 1,
        hash == std::wstring::npos ? std::wstring::npos : hash - question - 1);
    size_t position = 0;
    while (position <= query.size()) {
      size_t amp = query.find(L'&', position);
      if (amp == std::wstring::npos) amp = query.size();
      const std::wstring piece = query.substr(position, amp - position);
      if (!piece.empty()) {
        const size_t equals = piece.find(L'=');
        const std::wstring key =
            equals == std::wstring::npos ? piece : piece.substr(0, equals);
        const std::wstring value =
            equals == std::wstring::npos ? L"" : piece.substr(equals + 1);
        values[PercentDecode(key)] = PercentDecode(value);
      }
      position = amp + 1;
    }
    return values;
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

  // Decodes %XX escapes (as produced by JavaScript's encodeURIComponent).
  static std::wstring PercentDecode(const std::wstring& in) {
    std::string bytes;
    for (size_t i = 0; i < in.size(); ++i) {
      const wchar_t c = in[i];
      if (c == L'%' && i + 2 < in.size() && HexValue(in[i + 1]) >= 0 &&
          HexValue(in[i + 2]) >= 0) {
        bytes += static_cast<char>(HexValue(in[i + 1]) * 16 +
                                   HexValue(in[i + 2]));
        i += 2;
      } else if (c < 0x80) {
        bytes += static_cast<char>(c);
      } else {
        bytes += ToUtf8(std::wstring(1, c));
      }
    }
    return FromUtf8(bytes);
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
  IsolatedSessions() = default;

  static std::wstring Lower(std::wstring text) {
    for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
  }

  static int HexValue(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
    if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
    return -1;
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

  // `base`, or `base 2`, `base 3`... until no other session of the site has it.
  std::wstring UniqueName(const std::wstring& host, const std::wstring& base,
                          const std::string& exceptId) const {
    if (!NameTaken(host, base, exceptId)) return base;
    for (int n = 2;; ++n) {
      const std::wstring suffix = L" " + std::to_wstring(n);
      std::wstring head = base;
      if (head.size() + suffix.size() > kMaxNameLength) {
        head.resize(kMaxNameLength - suffix.size());
      }
      if (!NameTaken(host, head + suffix, exceptId)) return head + suffix;
    }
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
    return ProfileStorage(profileDir_).SessionManifest();
  }
  std::filesystem::path DeletedListPath() const {
    return ProfileStorage(profileDir_).DeletedSessions();
  }

  // One line per session: id <TAB> colour <TAB> site <TAB> name  (UTF-8).
  void Load() {
    std::ifstream in(ListPath(), std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      std::vector<std::string> parts;
      size_t begin = 0;
      for (int i = 0; i < 3; ++i) {
        const size_t tab = line.find('\t', begin);
        if (tab == std::string::npos) break;
        parts.push_back(line.substr(begin, tab - begin));
        begin = tab + 1;
      }
      if (parts.size() != 3) continue;
      parts.push_back(line.substr(begin));

      IsolatedSession session;
      session.id = parts[0];
      if (!ValidId(session.id) || Find(session.id)) continue;
      session.colorIndex = std::atoi(parts[1].c_str());
      session.siteUrl = OriginOf(FromUtf8(parts[2]));
      session.host = HostOf(session.siteUrl);
      session.name = FromUtf8(parts[3]);
      if (session.siteUrl.empty() || session.name.empty()) continue;
      sessions_.push_back(session);
    }
  }

  bool Save() const {
    if (profileDir_.empty()) return false;

    std::error_code ec;
    std::filesystem::create_directories(ListPath().parent_path(), ec);
    if (ec) return false;

    const std::filesystem::path target = ListPath();
    const std::filesystem::path temp = target.wstring() + L".tmp";
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      if (!out) return false;
      for (const IsolatedSession& session : sessions_) {
        out << session.id << '\t' << session.colorIndex << '\t'
            << ToUtf8(session.siteUrl) << '\t' << ToUtf8(Clean(session.name))
            << '\n';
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

  // Earlier versions kept a session's data in <profile>/isolated/<id> (or
  // <profile>/parallel/<id>): too deep for CEF, so it was never saved to disk
  // (see DataDir). Move any such folder to its proper place and remove the empty
  // leftovers.
  void MigrateLegacyDataFolders() {
    std::error_code ec;
    for (const wchar_t* legacyRoot : {L"isolated", L"parallel"}) {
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

  // Merge both historical manifest names into the current app/ location.
  // Some installs can contain both files after an interrupted earlier move;
  // preserve every valid row instead of silently discarding the second file.
  void MigrateLegacyNames() {
    std::error_code ec;
    std::filesystem::create_directories(ProfileStorage(profileDir_).App(), ec);
    if (ec) return;
    const std::pair<const wchar_t*, std::filesystem::path> moves[] = {
        {L"isolated_sessions.tsv", ListPath()},
        {L"parallel_sessions.tsv", ListPath()},
        {L"isolated_deleted.txt", DeletedListPath()},
        {L"parallel_deleted.txt", DeletedListPath()}};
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
  std::vector<IsolatedSession> sessions_;
};

}  // namespace vibrium

#endif  // VIBRIUM_ISOLATED_SESSIONS_H_