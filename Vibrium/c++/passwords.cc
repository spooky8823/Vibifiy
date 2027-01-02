#include "passwords.h"
#include "smooth_gdi.h"

#include <commdlg.h>
#include <wincrypt.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "include/cef_frame.h"
#include "include/cef_browser.h"
#include "isolated_containers.h"
#include "theme.h"

namespace vibrium {
namespace {

constexpr char kVaultMagic[] = "VBPW1";
constexpr size_t kMaxFieldLength = 1024;
constexpr size_t kMaxEntries = 5000;
constexpr uint64_t kPendingMaxAgeMs = 30000;

// ---- small helpers --------------------------------------------------------

std::wstring ToLower(std::wstring value) {
  for (auto& ch : value) ch = static_cast<wchar_t>(std::towlower(ch));
  return value;
}

// "Isolated: Work" for a login saved inside the container with this id.
std::wstring ScopeLabel(const std::wstring& scope) {
  std::string id;  // container ids are plain ASCII
  for (wchar_t ch : scope) {
    if (ch > 0x7f) return L"Isolated";
    id.push_back(static_cast<char>(ch));
  }
  if (const IsolatedContainer* container = IsolatedContainers::Get().Find(id)) {
    return L"Isolated: " + container->name;
  }
  return L"Isolated";
}

// Does the stored origin belong to `host`? An empty host matches everything.
bool OriginIsHost(const std::wstring& origin, const std::wstring& host) {
  return host.empty() || IsolatedContainers::HostOf(origin) == host;
}

std::wstring Utf8ToWide(const std::string& value) {
  if (value.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                       static_cast<int>(value.size()),
                                       nullptr, 0);
  if (size <= 0) return {};
  std::wstring result(size, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), size);
  return result;
}

std::string WideToUtf8(const std::wstring& value) {
  if (value.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                       static_cast<int>(value.size()), nullptr,
                                       0, nullptr, nullptr);
  if (size <= 0) return {};
  std::string result(size, '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), size, nullptr, nullptr);
  return result;
}

uint64_t NowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(system_clock::now().time_since_epoch())
          .count());
}

void Wipe(std::string* value) {
  if (value && !value->empty()) {
    SecureZeroMemory(value->data(), value->size());
    value->clear();
  }
}
void Wipe(std::wstring* value) {
  if (value && !value->empty()) {
    SecureZeroMemory(value->data(), value->size() * sizeof(wchar_t));
    value->clear();
  }
}

// Percent-decoding for the "save:" query (the page uses encodeURIComponent).
std::string PercentDecode(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size() + 0 && hex(in[i + 1]) >= 0 &&
        hex(in[i + 2]) >= 0) {
      out.push_back(static_cast<char>(hex(in[i + 1]) * 16 + hex(in[i + 2])));
      i += 2;
    } else {
      out.push_back(in[i]);
    }
  }
  return out;
}

std::string PercentEncode(const std::string& in) {
  static const char* kHex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : in) {
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 15]);
    }
  }
  return out;
}

// Vault lines are tab separated; these keep tabs / newlines inside values.
std::string Escape(const std::string& in) {
  std::string out;
  for (char c : in) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '\t': out += "\\t"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

std::string Unescape(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '\\' && i + 1 < in.size()) {
      const char n = in[++i];
      out.push_back(n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n);
    } else {
      out.push_back(in[i]);
    }
  }
  return out;
}

std::vector<std::string> SplitTabs(const std::string& line) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    const size_t tab = line.find('\t', start);
    if (tab == std::string::npos) {
      parts.push_back(line.substr(start));
      break;
    }
    parts.push_back(line.substr(start, tab - start));
    start = tab + 1;
  }
  return parts;
}

// ---- DPAPI ----------------------------------------------------------------

// Extra secret mixed into the key so another program running as the same user
// cannot decrypt the vault with a bare CryptUnprotectData call.
DATA_BLOB Entropy() {
  static char kEntropy[] = "Vibrium.PasswordVault.v1";
  return DATA_BLOB{static_cast<DWORD>(sizeof(kEntropy) - 1),
                   reinterpret_cast<BYTE*>(kEntropy)};
}

bool Protect(const std::string& plain, std::string* out) {
  DATA_BLOB in{static_cast<DWORD>(plain.size()),
               reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
  DATA_BLOB entropy = Entropy();
  DATA_BLOB blob{};
  if (!CryptProtectData(&in, L"Vibrium passwords", &entropy, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &blob)) {
    return false;
  }
  out->assign(reinterpret_cast<const char*>(blob.pbData), blob.cbData);
  LocalFree(blob.pbData);
  return true;
}

bool Unprotect(const std::string& cipher, std::string* out) {
  DATA_BLOB in{static_cast<DWORD>(cipher.size()),
               reinterpret_cast<BYTE*>(const_cast<char*>(cipher.data()))};
  DATA_BLOB entropy = Entropy();
  DATA_BLOB blob{};
  if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &blob)) {
    return false;
  }
  out->assign(reinterpret_cast<const char*>(blob.pbData), blob.cbData);
  SecureZeroMemory(blob.pbData, blob.cbData);
  LocalFree(blob.pbData);
  return true;
}

// ---- CSV ------------------------------------------------------------------

std::vector<std::vector<std::string>> ParseCsv(const std::string& text) {
  std::vector<std::vector<std::string>> rows;
  std::vector<std::string> row;
  std::string field;
  bool quoted = false;
  bool any = false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quoted) {
      if (c == '"') {
        if (i + 1 < text.size() && text[i + 1] == '"') {
          field.push_back('"');
          ++i;
        } else {
          quoted = false;
        }
      } else {
        field.push_back(c);
      }
      continue;
    }
    if (c == '"') {
      quoted = true;
      any = true;
    } else if (c == ',') {
      row.push_back(field);
      field.clear();
      any = true;
    } else if (c == '\n' || c == '\r') {
      if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
      if (any || !field.empty()) {
        row.push_back(field);
        rows.push_back(row);
      }
      row.clear();
      field.clear();
      any = false;
    } else {
      field.push_back(c);
      any = true;
    }
  }
  if (any || !field.empty()) {
    row.push_back(field);
    rows.push_back(row);
  }
  return rows;
}

std::string CsvField(const std::string& value) {
  // Leading = + - @ can be run as formulas by spreadsheets: neutralise them.
  std::string v = value;
  if (!v.empty() && (v[0] == '=' || v[0] == '+' || v[0] == '@')) {
    v.insert(v.begin(), '\'');
  }
  std::string out = "\"";
  for (char c : v) {
    if (c == '"') out += "\"\"";
    else out.push_back(c);
  }
  out += "\"";
  return out;
}

// "https://www.example.com:8443/path" -> "example.com:8443" for display.
std::wstring DisplayHost(const std::wstring& origin) {
  size_t pos = origin.find(L"://");
  std::wstring host = pos == std::wstring::npos ? origin : origin.substr(pos + 3);
  if (host.rfind(L"www.", 0) == 0) host = host.substr(4);
  return host;
}

}  // namespace

// ---------------------------------------------------------------------------
// URL helper
// ---------------------------------------------------------------------------

bool IsPasswordsUrl(const std::wstring& url) {
  const size_t length = std::wstring(kPasswordsUrl).size();
  if (url.size() < length) return false;
  if (ToLower(url.substr(0, length)) != kPasswordsUrl) return false;
  if (url.size() == length) return true;
  const wchar_t next = url[length];
  return next == L'/' || next == L'#' || next == L'?';
}

// ---------------------------------------------------------------------------
// PasswordStore
// ---------------------------------------------------------------------------

PasswordStore& PasswordStore::Get() {
  static PasswordStore store;
  return store;
}

std::wstring PasswordStore::OriginOf(const std::wstring& url) {
  const size_t schemeEnd = url.find(L"://");
  if (schemeEnd == std::wstring::npos) return L"";
  const std::wstring scheme = ToLower(url.substr(0, schemeEnd));
  if (scheme != L"http" && scheme != L"https") return L"";

  size_t start = schemeEnd + 3;
  size_t end = url.find_first_of(L"/?#", start);
  std::wstring authority =
      url.substr(start, end == std::wstring::npos ? end : end - start);
  const size_t at = authority.rfind(L'@');
  if (at != std::wstring::npos) authority = authority.substr(at + 1);
  authority = ToLower(authority);
  if (authority.empty()) return L"";

  if (scheme == L"http" && authority.size() > 3 &&
      authority.compare(authority.size() - 3, 3, L":80") == 0) {
    authority.resize(authority.size() - 3);
  } else if (scheme == L"https" && authority.size() > 4 &&
             authority.compare(authority.size() - 4, 4, L":443") == 0) {
    authority.resize(authority.size() - 4);
  }
  return scheme + L"://" + authority;
}

std::wstring PasswordStore::FilePath() const {
  if (!Theme::profileDirectory.empty()) {
    const ProfileStorage storage(Theme::profileDirectory);
    const auto target = storage.PasswordsFile();
    storage.MigrateLegacyFile(
        Theme::profileDirectory / L"passwords.vault", target);
    if (const wchar_t* base = _wgetenv(L"LOCALAPPDATA")) {
      storage.MigrateLegacyFile(
          std::filesystem::path(base) / L"Vibrium" / L"passwords.vault",
          target);
    }
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    return target.wstring();
  }

  const wchar_t* base = _wgetenv(L"LOCALAPPDATA");
  if (!base) return L"";
  std::filesystem::path dir = std::filesystem::path(base) / L"Vibrium";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return (dir / L"passwords.vault").wstring();
}

void PasswordStore::Load() {
  if (loaded_) return;
  loaded_ = true;

  const std::wstring path = FilePath();
  if (path.empty()) return;

  std::ifstream in{std::filesystem::path(path), std::ios::binary};
  if (!in) return;  // first run: nothing saved yet
  std::string file((std::istreambuf_iterator<char>(in)),
                   std::istreambuf_iterator<char>());
  const size_t magicLen = sizeof(kVaultMagic) - 1;
  if (file.size() <= magicLen || file.compare(0, magicLen, kVaultMagic) != 0) {
    loadFailed_ = true;  // not ours: never overwrite it
    return;
  }

  std::string plain;
  if (!Unprotect(file.substr(magicLen), &plain)) {
    // Another Windows user, or a restored profile. Keep the file untouched.
    loadFailed_ = true;
    return;
  }

  std::istringstream lines(plain);
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::vector<std::string> p = SplitTabs(line);
    if (p.empty()) continue;
    if (p[0] == "enabled" && p.size() >= 2) {
      enabled_ = p[1] != "0";
    } else if (p[0] == "next" && p.size() >= 2) {
      nextId_ = std::max<uint64_t>(1, std::strtoull(p[1].c_str(), nullptr, 10));
    } else if (p[0] == "never" && p.size() >= 2) {
      never_.push_back(Utf8ToWide(Unescape(p[1])));
    } else if (p[0] == "entry" && p.size() >= 8 && entries_.size() < kMaxEntries) {
      PasswordEntry e;
      e.id = std::strtoull(p[1].c_str(), nullptr, 10);
      e.createdMs = std::strtoull(p[2].c_str(), nullptr, 10);
      e.modifiedMs = std::strtoull(p[3].c_str(), nullptr, 10);
      e.scope = Utf8ToWide(Unescape(p[4]));
      e.origin = Utf8ToWide(Unescape(p[5]));
      e.username = Utf8ToWide(Unescape(p[6]));
      e.password = Utf8ToWide(Unescape(p[7]));
      if (e.id == 0 || e.origin.empty()) continue;
      nextId_ = std::max(nextId_, e.id + 1);
      entries_.push_back(std::move(e));
    }
  }
  Wipe(&plain);
  ++revision_;
}

bool PasswordStore::Save() const {
  if (loadFailed_) return false;  // would destroy a vault we could not read
  const std::wstring path = FilePath();
  if (path.empty()) return false;

  std::string plain = "enabled\t" + std::string(enabled_ ? "1" : "0") + "\n";
  plain += "next\t" + std::to_string(nextId_) + "\n";
  for (const auto& origin : never_) {
    plain += "never\t" + Escape(WideToUtf8(origin)) + "\n";
  }
  for (const PasswordEntry& e : entries_) {
    plain += "entry\t" + std::to_string(e.id) + "\t" +
             std::to_string(e.createdMs) + "\t" +
             std::to_string(e.modifiedMs) + "\t" +
             Escape(WideToUtf8(e.scope)) + "\t" +
             Escape(WideToUtf8(e.origin)) + "\t" +
             Escape(WideToUtf8(e.username)) + "\t" +
             Escape(WideToUtf8(e.password)) + "\n";
  }

  std::string cipher;
  const bool ok = Protect(plain, &cipher);
  Wipe(&plain);
  if (!ok) return false;

  // Write beside the vault, then swap it in, so a crash mid-write can never
  // leave a half-written vault behind.
  const std::wstring temp = path + L".tmp";
  {
    std::ofstream out{std::filesystem::path(temp),
                      std::ios::binary | std::ios::trunc};
    if (!out) return false;
    out.write(kVaultMagic, sizeof(kVaultMagic) - 1);
    out.write(cipher.data(), static_cast<std::streamsize>(cipher.size()));
    out.flush();
    if (!out) return false;
  }
  return MoveFileExW(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

void PasswordStore::SetEnabled(bool enabled) {
  if (enabled_ == enabled) return;
  enabled_ = enabled;
  Save();
  ++revision_;
}

SaveResult PasswordStore::Upsert(const std::wstring& origin,
                                 const std::wstring& username,
                                 const std::wstring& password,
                                 const std::wstring& scope) {
  if (origin.empty() || password.empty() ||
      password.size() > kMaxFieldLength || username.size() > kMaxFieldLength) {
    return SaveResult::kRejected;
  }
  const uint64_t now = NowMs();
  for (PasswordEntry& e : entries_) {
    if (e.origin == origin && e.scope == scope && e.username == username) {
      if (e.password == password) return SaveResult::kUnchanged;
      e.password = password;
      e.modifiedMs = now;
      Save();
      ++revision_;
      return SaveResult::kUpdated;
    }
  }
  if (entries_.size() >= kMaxEntries) return SaveResult::kRejected;

  PasswordEntry e;
  e.id = nextId_++;
  e.origin = origin;
  e.username = username;
  e.password = password;
  e.scope = scope;
  e.createdMs = now;
  e.modifiedMs = now;
  entries_.push_back(std::move(e));
  Save();
  ++revision_;
  return SaveResult::kAdded;
}

std::vector<const PasswordEntry*> PasswordStore::Find(
    const std::wstring& origin, const std::wstring& scope) const {
  std::vector<const PasswordEntry*> found;
  for (const PasswordEntry& e : entries_) {
    if (e.origin == origin && e.scope == scope) found.push_back(&e);
  }
  std::sort(found.begin(), found.end(),
            [](const PasswordEntry* a, const PasswordEntry* b) {
              return a->modifiedMs > b->modifiedMs;
            });
  return found;
}

bool PasswordStore::Has(const std::wstring& origin,
                        const std::wstring& username,
                        const std::wstring& password,
                        const std::wstring& scope) const {
  for (const PasswordEntry& e : entries_) {
    if (e.origin == origin && e.scope == scope && e.username == username &&
        e.password == password) {
      return true;
    }
  }
  return false;
}

void PasswordStore::RemoveId(uint64_t id) {
  for (size_t i = 0; i < entries_.size(); ++i) {
    if (entries_[i].id == id) {
      Wipe(&entries_[i].password);
      entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(i));
      Save();
      ++revision_;
      return;
    }
  }
}

int PasswordStore::CountForHost(const std::wstring& scope,
                                const std::wstring& host) const {
  int count = 0;
  for (const PasswordEntry& e : entries_) {
    if (e.scope == scope && OriginIsHost(e.origin, host)) ++count;
  }
  return count;
}

int PasswordStore::RemoveForHost(const std::wstring& scope,
                                 const std::wstring& host) {
  int removed = 0;
  for (size_t i = 0; i < entries_.size();) {
    if (entries_[i].scope == scope && OriginIsHost(entries_[i].origin, host)) {
      Wipe(&entries_[i].password);
      entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(i));
      ++removed;
    } else {
      ++i;
    }
  }
  if (removed > 0) {
    Save();
    ++revision_;
  }
  return removed;
}

int PasswordStore::MoveToScope(const std::wstring& fromScope,
                               const std::wstring& toScope,
                               const std::wstring& host) {
  if (fromScope == toScope) return 0;
  int moved = 0;
  for (size_t i = 0; i < entries_.size();) {
    PasswordEntry& e = entries_[i];
    if (e.scope != fromScope || !OriginIsHost(e.origin, host)) {
      ++i;
      continue;
    }
    PasswordEntry* twin = nullptr;
    for (PasswordEntry& other : entries_) {
      if (&other != &e && other.scope == toScope && other.origin == e.origin &&
          other.username == e.username) {
        twin = &other;
        break;
      }
    }
    ++moved;
    if (!twin) {
      e.scope = toScope;
      ++i;
      continue;
    }
    if (e.modifiedMs > twin->modifiedMs) {
      twin->password = e.password;
      twin->modifiedMs = e.modifiedMs;
    }
    Wipe(&e.password);
    entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(i));
  }
  if (moved > 0) {
    Save();
    ++revision_;
  }
  return moved;
}

void PasswordStore::Clear() {
  for (auto& e : entries_) Wipe(&e.password);
  entries_.clear();
  Save();
  ++revision_;
}

bool PasswordStore::IsNeverSaved(const std::wstring& origin) const {
  return std::find(never_.begin(), never_.end(), origin) != never_.end();
}

void PasswordStore::AddNeverSaved(const std::wstring& origin) {
  if (origin.empty() || IsNeverSaved(origin)) return;
  never_.push_back(origin);
  Save();
  ++revision_;
}

void PasswordStore::RemoveNeverSaved(const std::wstring& origin) {
  const auto it = std::find(never_.begin(), never_.end(), origin);
  if (it == never_.end()) return;
  never_.erase(it);
  Save();
  ++revision_;
}

int PasswordStore::ImportCsv(const std::wstring& path) {
  std::ifstream in{std::filesystem::path(path), std::ios::binary};
  if (!in) return -1;
  std::string text((std::istreambuf_iterator<char>(in)),
                   std::istreambuf_iterator<char>());
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB &&
      static_cast<unsigned char>(text[2]) == 0xBF) {
    text.erase(0, 3);
  }

  const auto rows = ParseCsv(text);
  Wipe(&text);
  if (rows.size() < 2) return 0;

  int urlCol = -1, userCol = -1, passCol = -1;
  for (size_t c = 0; c < rows[0].size(); ++c) {
    std::string h = rows[0][c];
    for (auto& ch : h) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (h == "url" || h == "origin" || h == "login_uri" || h == "website") urlCol = static_cast<int>(c);
    else if (h == "username" || h == "login" || h == "login_username" || h == "email") userCol = static_cast<int>(c);
    else if (h == "password" || h == "login_password") passCol = static_cast<int>(c);
  }
  if (urlCol < 0 || userCol < 0 || passCol < 0) return -1;

  int handled = 0;
  for (size_t r = 1; r < rows.size(); ++r) {
    const auto& row = rows[r];
    const size_t need = static_cast<size_t>(std::max({urlCol, userCol, passCol}));
    if (row.size() <= need) continue;
    const std::wstring origin = OriginOf(Utf8ToWide(row[urlCol]));
    const SaveResult result = Upsert(origin, Utf8ToWide(row[userCol]),
                                     Utf8ToWide(row[passCol]), L"");
    if (result == SaveResult::kAdded || result == SaveResult::kUpdated) ++handled;
  }
  return handled;
}

int PasswordStore::ExportCsv(const std::wstring& path) const {
  std::ofstream out{std::filesystem::path(path),
                    std::ios::binary | std::ios::trunc};
  if (!out) return -1;
  out << "name,url,username,password,note\r\n";
  int count = 0;
  for (const PasswordEntry& e : entries_) {
    out << CsvField(WideToUtf8(DisplayHost(e.origin))) << ','
        << CsvField(WideToUtf8(e.origin)) << ','
        << CsvField(WideToUtf8(e.username)) << ','
        << CsvField(WideToUtf8(e.password)) << ",\"\"\r\n";
    ++count;
  }
  out.flush();
  return out ? count : -1;
}

// ---------------------------------------------------------------------------
// PasswordQueryHandler: window.cefQuery("vibrium-pw:...")
// ---------------------------------------------------------------------------

bool PasswordQueryHandler::OnQuery(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame, int64_t /*id*/,
                                   const CefString& request, bool persistent,
                                   CefRefPtr<Callback> callback) {
  const std::string text = request.ToString();
  static const std::string kPrefix = "vibrium-pw:";
  if (text.rfind(kPrefix, 0) != 0) return false;  // not ours
  if (persistent || !browser || !frame || !frame->IsValid()) return false;
  if (owns_ && !owns_(browser->GetIdentifier())) return false;  // other window

  // The browser's own view of the frame, never anything the page claims.
  const std::wstring frameUrl = frame->GetURL().ToWString();
  const std::wstring origin = PasswordStore::OriginOf(frameUrl);
  if (origin.empty()) return false;

  PasswordStore& store = PasswordStore::Get();
  if (!store.enabled()) {
    callback->Success("");
    return true;
  }
  const std::wstring scope =
      scopeOf_ ? scopeOf_(browser->GetIdentifier()) : std::wstring();
  const std::string command = text.substr(kPrefix.size());

  if (command.rfind("save:", 0) == 0) {
    // Only the top-level page may offer to save, so a hidden ad frame cannot
    // pop a "save password" prompt for a site the user is not looking at.
    if (!frame->IsMain()) return false;
    if (store.IsNeverSaved(origin)) {
      callback->Success("");
      return true;
    }
    const std::string body = command.substr(5);
    const size_t amp = body.find('&');
    if (amp == std::string::npos) return false;
    std::string user = PercentDecode(body.substr(0, amp));
    std::string pass = PercentDecode(body.substr(amp + 1));
    if (pass.empty() || pass.size() > kMaxFieldLength ||
        user.size() > kMaxFieldLength) {
      Wipe(&pass);
      return false;
    }
    Capture capture;
    capture.browserId = browser->GetIdentifier();
    capture.origin = origin;
    capture.username = Utf8ToWide(user);
    capture.password = Utf8ToWide(pass);
    Wipe(&pass);
    if (!store.Has(origin, capture.username, capture.password, scope) &&
        onCapture_) {
      onCapture_(capture);
    }
    Wipe(&capture.password);
    callback->Success("");
    return true;
  }

  if (command == "fill") {
    // Autofill only on secure pages (or the local machine), like Chrome.
    const bool secure = origin.rfind(L"https://", 0) == 0 ||
                        origin.rfind(L"http://localhost", 0) == 0 ||
                        origin.rfind(L"http://127.0.0.1", 0) == 0;
    std::string reply;
    if (secure) {
      const auto found = store.Find(origin, scope);
      for (size_t i = 0; i < found.size() && i < 5; ++i) {
        if (i) reply += ",";
        reply += PercentEncode(WideToUtf8(found[i]->username)) + "&" +
                 PercentEncode(WideToUtf8(found[i]->password));
      }
    }
    callback->Success(reply);
    Wipe(&reply);
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Page script
// ---------------------------------------------------------------------------

const char* PasswordCaptureScript() {
  // Runs in the page's own world. It only ever *reads* a form the user just
  // submitted, and only *writes* a saved login after a real click / keypress
  // in a login field (isTrusted), so a page cannot pull passwords out of the
  // vault on its own. Every failure is swallowed: the page must never see an
  // error from this script.
  return R"JS((function () {
  'use strict';
  try {
    if (window.__vibriumPw) { return; }
    Object.defineProperty(window, '__vibriumPw', { value: true });
  } catch (e) { return; }

  var USER_KEY = '__vibriumPwUser';
  var lastSent = '';
  var pendingPw = null;
  var filled = false;

  function ask(req, ok) {
    try {
      if (!window.cefQuery) { return; }
      window.cefQuery({ request: req, persistent: false,
                        onSuccess: ok || function () {},
                        onFailure: function () {} });
    } catch (e) {}
  }
  function visible(el) {
    try {
      if (!el || !el.getBoundingClientRect) { return false; }
      var r = el.getBoundingClientRect();
      if (r.width <= 0 || r.height <= 0) { return false; }
      var cs = getComputedStyle(el);
      return cs.visibility !== 'hidden' && cs.display !== 'none';
    } catch (e) { return false; }
  }
  function visiblePasswords(root) {
    return [].filter.call((root || document).querySelectorAll('input[type=password]'), visible);
  }
  function isUserField(el) {
    if (!el || el.tagName !== 'INPUT') { return false; }
    var t = (el.type || 'text').toLowerCase();
    if (t !== 'text' && t !== 'email' && t !== 'tel' && t !== 'url') { return false; }
    return true;
  }
  function rememberUser(v) {
    try { sessionStorage.setItem(USER_KEY, JSON.stringify({ u: v, t: Date.now() })); } catch (e) {}
  }
  function rememberedUser() {
    try {
      var d = JSON.parse(sessionStorage.getItem(USER_KEY) || 'null');
      if (d && d.u && Date.now() - d.t < 600000) { return d.u; }
    } catch (e) {}
    return '';
  }
  function userFor(pw) {
    var scope = pw.form || document;
    var list = scope.querySelectorAll('input');
    var best = null;
    for (var i = 0; i < list.length; i++) {
      var el = list[i];
      if (el === pw || !isUserField(el) || !visible(el) || !el.value) { continue; }
      if (el.compareDocumentPosition(pw) & Node.DOCUMENT_POSITION_FOLLOWING) { best = el; }
    }
    if (best) { return best.value; }
    var hidden = scope.querySelector('input[autocomplete~=username],input[name=identifier],input[name=username],input[name=email]');
    if (hidden && hidden.value) { return hidden.value; }
    return rememberedUser();
  }
  function snapshot(pw) {
    var scope = pw.form || document;
    var np = scope.querySelector('input[autocomplete=new-password]');
    var pass = (np && np.value) ? np.value : pw.value;
    return { u: userFor(pw), p: pass };
  }
  function report(s) {
    if (!s || !s.p) { return; }
    var key = s.u + '\u0000' + s.p;
    if (key === lastSent) { return; }
    lastSent = key;
    ask('vibrium-pw:save:' + encodeURIComponent(s.u) + '&' + encodeURIComponent(s.p));
  }
  function reportFrom(scope) {
    var pws = visiblePasswords(scope);
    for (var i = 0; i < pws.length; i++) {
      if (pws[i].value) { report(snapshot(pws[i])); return true; }
    }
    if (pendingPw && pendingPw.value) { report(snapshot(pendingPw)); return true; }
    return false;
  }
  function setValue(el, v) {
    if (!el || el.value === v) { return; }
    try {
      var d = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value');
      d.set.call(el, v);
      el.dispatchEvent(new Event('input', { bubbles: true }));
      el.dispatchEvent(new Event('change', { bubbles: true }));
    } catch (e) {}
  }

  document.addEventListener('input', function (e) {
    if (!e.isTrusted) { return; }
    var t = e.target;
    if (!t || t.tagName !== 'INPUT') { return; }
    if (t.type === 'password') { pendingPw = t; }
    else if (isUserField(t) && t.value) { rememberUser(t.value); }
  }, true);

  document.addEventListener('submit', function (e) {
    reportFrom(e.target);
  }, true);

  document.addEventListener('keydown', function (e) {
    if (!e.isTrusted || e.key !== 'Enter') { return; }
    var t = e.target;
    if (t && t.tagName === 'INPUT') { reportFrom(t.form || document); }
  }, true);

  document.addEventListener('click', function (e) {
    if (!e.isTrusted || !e.target || !e.target.closest) { return; }
    var b = e.target.closest('button,input[type=submit],input[type=button],[role=button]');
    if (b) { reportFrom(b.form || document); }
  }, true);

  document.addEventListener('focusin', function (e) {
    if (filled || !e.isTrusted) { return; }
    var t = e.target;
    if (!t || t.tagName !== 'INPUT') { return; }
    var pws = visiblePasswords(document);
    if (!pws.length) { return; }
    if (t.type !== 'password' && !isUserField(t)) { return; }
    filled = true;
    ask('vibrium-pw:fill', function (resp) {
      try {
        if (!resp) { return; }
        var first = resp.split(',')[0].split('&');
        var u = decodeURIComponent(first[0] || '');
        var p = decodeURIComponent(first[1] || '');
        var pw = pws[0];
        if (!pw || pw.value) { return; }
        var userEl = null;
        var inputs = (pw.form || document).querySelectorAll('input');
        for (var i = 0; i < inputs.length; i++) {
          var el = inputs[i];
          if (el !== pw && isUserField(el) && visible(el) &&
              (el.compareDocumentPosition(pw) & Node.DOCUMENT_POSITION_FOLLOWING)) { userEl = el; }
        }
        if (userEl && !userEl.value && u) { setValue(userEl, u); }
        setValue(pw, p);
      } catch (e) {}
    });
  }, true);
})();)JS";
}

// ---------------------------------------------------------------------------
// SavePasswordBubble
// ---------------------------------------------------------------------------

namespace {

constexpr wchar_t kBubbleClass[] = L"VibriumSavePasswordBubble";
constexpr UINT_PTR kBubbleTimer = 1;
constexpr UINT kBubblePollMs = 250;
constexpr uint64_t kBubbleLingerMs = 25000;
constexpr int kBubbleWidth = 380;
constexpr int kBubbleHeight = 252;
constexpr int kBubblePad = 16;
constexpr int kBubbleRadius = 16;
constexpr COLORREF kBubbleBg = RGB(0, 0, 0);

constexpr int kBHitClose = 1;
constexpr int kBHitEye = 2;
constexpr int kBHitSave = 3;
constexpr int kBHitNotNow = 4;
constexpr int kBHitNever = 5;
constexpr int kBHitManage = 6;

inline int Px(LPARAM lp) { return static_cast<int>(static_cast<short>(LOWORD(lp))); }
inline int Py(LPARAM lp) { return static_cast<int>(static_cast<short>(HIWORD(lp))); }

HFONT MakeUiFont(int pixels, int weight) {
  return CreateFontW(-pixels, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

void RoundBox(HDC hdc, const RECT& r, int radius, COLORREF fill,
              COLORREF border, int penWidth = 1) {
  HBRUSH brush = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, penWidth, border);
  HGDIOBJ ob = SelectObject(hdc, brush);
  HGDIOBJ op = SelectObject(hdc, pen);
  vibrium::SmoothRoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
  SelectObject(hdc, ob);
  SelectObject(hdc, op);
  DeleteObject(brush);
  DeleteObject(pen);
}

void Text(HDC hdc, const std::wstring& text, RECT r, HFONT font,
          COLORREF color, UINT flags) {
  HGDIOBJ old = SelectObject(hdc, font);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, color);
  DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &r,
            flags | DT_NOPREFIX);
  SelectObject(hdc, old);
}

// A small key: ring + shaft + two teeth, centred on (cx, cy).
void DrawKey(HDC hdc, int cx, int cy, COLORREF color) {
  HPEN pen = CreatePen(PS_SOLID, 2, color);
  HGDIOBJ op = SelectObject(hdc, pen);
  HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  vibrium::SmoothEllipse(hdc, cx - 8, cy - 4, cx, cy + 4);
  MoveToEx(hdc, cx, cy, nullptr);
  vibrium::SmoothLineTo(hdc, cx + 9, cy);
  MoveToEx(hdc, cx + 6, cy, nullptr);
  vibrium::SmoothLineTo(hdc, cx + 6, cy + 4);
  MoveToEx(hdc, cx + 9, cy, nullptr);
  vibrium::SmoothLineTo(hdc, cx + 9, cy + 3);
  SelectObject(hdc, ob);
  SelectObject(hdc, op);
  DeleteObject(pen);
}

void DrawEye(HDC hdc, int cx, int cy, COLORREF color, bool slashed) {
  HPEN pen = CreatePen(PS_SOLID, 2, color);
  HGDIOBJ op = SelectObject(hdc, pen);
  HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  vibrium::SmoothEllipse(hdc, cx - 9, cy - 5, cx + 10, cy + 6);
  vibrium::SmoothEllipse(hdc, cx - 2, cy - 2, cx + 3, cy + 3);
  if (slashed) {
    MoveToEx(hdc, cx - 8, cy + 7, nullptr);
    vibrium::SmoothLineTo(hdc, cx + 9, cy - 8);
  }
  SelectObject(hdc, ob);
  SelectObject(hdc, op);
  DeleteObject(pen);
}

void DrawCross(HDC hdc, const RECT& r, COLORREF color) {
  const int cx = (r.left + r.right) / 2;
  const int cy = (r.top + r.bottom) / 2;
  HPEN pen = CreatePen(PS_SOLID, 2, color);
  HGDIOBJ op = SelectObject(hdc, pen);
  MoveToEx(hdc, cx - 5, cy - 5, nullptr);
  vibrium::SmoothLineTo(hdc, cx + 6, cy + 6);
  MoveToEx(hdc, cx + 5, cy - 5, nullptr);
  vibrium::SmoothLineTo(hdc, cx - 6, cy + 6);
  SelectObject(hdc, op);
  DeleteObject(pen);
}

}  // namespace

SavePasswordBubble::~SavePasswordBubble() {
  Wipe(&password_);
  if (hwnd_) {
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    if (IsWindow(hwnd_)) {
      KillTimer(hwnd_, kBubbleTimer);
      DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
  }
  for (HFONT font : {fontUi_, fontBold_, fontSmall_, fontTitle_}) {
    if (font) DeleteObject(font);
  }
}

bool SavePasswordBubble::Create(HWND owner, HINSTANCE instance) {
  owner_ = owner;
  instance_ = instance;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance_;
  wc.lpszClassName = kBubbleClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }

  // Owned popup: stays above the browser view, hides with the main window and
  // never steals focus from the page the user is typing in.
  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kBubbleClass,
                          L"", WS_POPUP, 0, 0, kBubbleWidth, kBubbleHeight,
                          owner_, nullptr, instance_, this);
  if (!hwnd_) return false;

  fontUi_ = MakeUiFont(14, FW_NORMAL);
  fontBold_ = MakeUiFont(13, FW_SEMIBOLD);
  fontSmall_ = MakeUiFont(12, FW_NORMAL);
  fontTitle_ = MakeUiFont(16, FW_SEMIBOLD);
  SetTimer(hwnd_, kBubbleTimer, kBubblePollMs, nullptr);
  return true;
}

void SavePasswordBubble::Place() {
  SetWindowPos(hwnd_, nullptr, anchor_.x - kBubbleWidth, anchor_.y,
               kBubbleWidth, kBubbleHeight, SWP_NOACTIVATE | SWP_NOZORDER);
  HRGN region = CreateRoundRectRgn(0, 0, kBubbleWidth + 1, kBubbleHeight + 1,
                                   kBubbleRadius, kBubbleRadius);
  if (vibrium::DwmRound(hwnd_, vibrium::Theme::Accent())) {
    if (region) DeleteObject(region);
  } else if (region && !SetWindowRgn(hwnd_, region, TRUE)) {
    DeleteObject(region);
  }
}

void SavePasswordBubble::Prompt(const std::wstring& origin,
                                const std::wstring& username,
                                const std::wstring& password,
                                const std::wstring& scope, bool update) {
  if (!hwnd_) return;
  Wipe(&password_);
  origin_ = origin;
  username_ = username;
  password_ = password;
  scope_ = scope;
  update_ = update;
  reveal_ = false;
  hoverId_ = 0;
  hideAtMs_ = NowMs() + kBubbleLingerMs;
  Place();
  if (!visible_) {
    visible_ = true;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void SavePasswordBubble::Dismiss() {
  if (!hwnd_) return;
  visible_ = false;
  reveal_ = false;
  hoverId_ = 0;
  Wipe(&password_);
  ShowWindow(hwnd_, SW_HIDE);
}

int SavePasswordBubble::HitTest(int x, int y) const {
  const POINT pt{x, y};
  for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
    if (PtInRect(&it->rect, pt)) return it->id;
  }
  return 0;
}

void SavePasswordBubble::Paint(HDC hdc, const RECT& client) {
  hits_.clear();
  const COLORREF accent = Theme::Accent();
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;

  {
    HBRUSH bg = CreateSolidBrush(kBubbleBg);
    FillRect(hdc, &client, bg);
    DeleteObject(bg);
  }
  RoundBox(hdc, RECT{1, 1, width - 1, height - 1}, kBubbleRadius, kBubbleBg,
           accent, 2);

  // Title row: accent badge with a key, title, site, close.
  const RECT badge{kBubblePad + 2, 14, kBubblePad + 2 + 38, 14 + 38};
  RoundBox(hdc, badge, 38, Theme::Mix(accent, kBubbleBg, 70),
           Theme::Mix(accent, kBubbleBg, 70));
  DrawKey(hdc, (badge.left + badge.right) / 2 - 3,
          (badge.top + badge.bottom) / 2, accent);

  Text(hdc, update_ ? L"Update password?" : L"Save password?",
       RECT{badge.right + 12, 12, width - 52, 34}, fontTitle_, pageui::kText,
       DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  std::wstring site = origin_;
  const size_t scheme = site.find(L"://");
  if (scheme != std::wstring::npos) site = site.substr(scheme + 3);
  if (!scope_.empty()) site += L"  \u00B7  " + ScopeLabel(scope_);
  Text(hdc, site, RECT{badge.right + 12, 33, width - 52, 52}, fontSmall_,
       pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

  const RECT close{width - 44, 14, width - 14, 42};
  hits_.push_back({close, kBHitClose});
  if (hoverId_ == kBHitClose) {
    RoundBox(hdc, close, 28, pageui::kPanel2, pageui::kPanel2);
  }
  DrawCross(hdc, close, hoverId_ == kBHitClose ? accent : pageui::kMuted);

  // Username and password fields.
  const int fieldLeft = kBubblePad;
  const int fieldRight = width - kBubblePad;
  const RECT userBox{fieldLeft, 66, fieldRight, 106};
  RoundBox(hdc, userBox, 12, pageui::kPanel, pageui::kBorder);
  Text(hdc, L"Username", RECT{userBox.left + 14, userBox.top + 3,
                              userBox.left + 90, userBox.bottom - 3},
       fontSmall_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  Text(hdc, username_.empty() ? L"(no username)" : username_,
       RECT{userBox.left + 92, userBox.top, userBox.right - 12, userBox.bottom},
       fontUi_, username_.empty() ? pageui::kMuted : pageui::kText,
       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

  const RECT passBox{fieldLeft, 114, fieldRight, 154};
  RoundBox(hdc, passBox, 12, pageui::kPanel, pageui::kBorder);
  Text(hdc, L"Password", RECT{passBox.left + 14, passBox.top + 3,
                              passBox.left + 90, passBox.bottom - 3},
       fontSmall_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  std::wstring shown = reveal_
      ? password_
      : std::wstring(std::min<size_t>(password_.size(), 14), L'\u2022');
  Text(hdc, shown, RECT{passBox.left + 92, passBox.top, passBox.right - 44,
                        passBox.bottom},
       fontUi_, pageui::kText,
       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  const RECT eye{passBox.right - 40, passBox.top + 4, passBox.right - 6,
                 passBox.bottom - 4};
  hits_.push_back({eye, kBHitEye});
  DrawEye(hdc, (eye.left + eye.right) / 2, (eye.top + eye.bottom) / 2,
          hoverId_ == kBHitEye ? accent : pageui::kMuted, reveal_);
  if (reveal_) SecureZeroMemory(shown.data(), shown.size() * sizeof(wchar_t));

  // Buttons: Never | Not now | Save (accent).
  auto button = [&](const RECT& r, const wchar_t* label, int id,
                    bool primary) {
    hits_.push_back({r, id});
    const bool hot = hoverId_ == id;
    COLORREF fill = primary ? (hot ? Theme::Mix(accent, RGB(255, 255, 255), 15)
                                   : accent)
                            : (hot ? pageui::kPanel3 : pageui::kPanel2);
    RoundBox(hdc, r, r.bottom - r.top, fill, primary ? fill : pageui::kBorder);
    COLORREF color = pageui::kText;
    if (primary) {
      const int lum = (GetRValue(accent) * 299 + GetGValue(accent) * 587 +
                       GetBValue(accent) * 114) / 1000;
      color = lum > 150 ? RGB(0, 0, 0) : RGB(255, 255, 255);
    }
    Text(hdc, label, r, fontBold_, color, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  };
  const int top = 170;
  const int bottom = 204;
  button(RECT{width - kBubblePad - 96, top, width - kBubblePad, bottom},
         update_ ? L"Update" : L"Save", kBHitSave, true);
  button(RECT{width - kBubblePad - 96 - 8 - 88, top,
              width - kBubblePad - 96 - 8, bottom},
         L"Not now", kBHitNotNow, false);
  button(RECT{kBubblePad, top, kBubblePad + 76, bottom}, L"Never", kBHitNever,
         false);

  // Footer.
  const RECT footer{kBubblePad + 2, 214, width - kBubblePad, 240};
  Text(hdc, L"Encrypted on this device  \u00B7  ",
       RECT{footer.left, footer.top, footer.left + 190, footer.bottom},
       fontSmall_, pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  const RECT manage{footer.left + 176, footer.top, footer.right, footer.bottom};
  hits_.push_back({manage, kBHitManage});
  Text(hdc, L"Manage passwords", manage, fontSmall_,
       hoverId_ == kBHitManage ? Theme::Mix(accent, RGB(255, 255, 255), 25)
                               : accent,
       DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void SavePasswordBubble::OnClick(int id) {
  switch (id) {
    case kBHitClose:
    case kBHitNotNow:
      Dismiss();
      break;
    case kBHitEye:
      reveal_ = !reveal_;
      InvalidateRect(hwnd_, nullptr, FALSE);
      break;
    case kBHitSave: {
      const SaveResult result = PasswordStore::Get().Upsert(
          origin_, username_, password_, scope_);
      Dismiss();
      if (result != SaveResult::kRejected && onSaved_) onSaved_();
      break;
    }
    case kBHitNever:
      PasswordStore::Get().AddNeverSaved(origin_);
      Dismiss();
      break;
    case kBHitManage:
      Dismiss();
      if (onManage_) onManage_();
      break;
    default:
      break;
  }
}

LRESULT CALLBACK SavePasswordBubble::WindowProc(HWND hwnd, UINT message,
                                                WPARAM wParam, LPARAM lParam) {
  SavePasswordBubble* self = reinterpret_cast<SavePasswordBubble*>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    self = static_cast<SavePasswordBubble*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT SavePasswordBubble::HandleMessage(UINT message, WPARAM wParam,
                                          LPARAM lParam) {
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_ERASEBKGND:
      return 1;

    case WM_TIMER:
      if (wParam == kBubbleTimer && visible_) {
        // Stay while the pointer is on it; otherwise fade away on its own.
        if (hoverId_ != 0 || tracking_) hideAtMs_ = NowMs() + kBubbleLingerMs;
        if (NowMs() >= hideAtMs_) Dismiss();
        return 0;
      }
      break;

    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd_, &ps);
      RECT client{};
      GetClientRect(hwnd_, &client);
      const int width = client.right - client.left;
      const int height = client.bottom - client.top;
      if (width > 0 && height > 0) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
        if (mem && bitmap) {
          HGDIOBJ old = SelectObject(mem, bitmap);
          SetBkMode(mem, TRANSPARENT);
          Paint(mem, client);
          BitBlt(hdc, 0, 0, width, height, mem, 0, 0, SRCCOPY);
          SelectObject(mem, old);
        }
        if (bitmap) DeleteObject(bitmap);
        if (mem) DeleteDC(mem);
      }
      EndPaint(hwnd_, &ps);
      return 0;
    }

    case WM_MOUSEMOVE: {
      const int id = HitTest(Px(lParam), Py(lParam));
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&track)) tracking_ = true;
      }
      if (id != hoverId_) {
        hoverId_ = id;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      tracking_ = false;
      hoverId_ = 0;
      hideAtMs_ = NowMs() + kBubbleLingerMs;
      InvalidateRect(hwnd_, nullptr, FALSE);
      return 0;

    case WM_SETCURSOR:
      if (LOWORD(lParam) == HTCLIENT && hoverId_ > 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;

    case WM_LBUTTONUP: {
      const int id = HitTest(Px(lParam), Py(lParam));
      if (id > 0) OnClick(id);
      return 0;
    }

    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// PasswordsPage
// ---------------------------------------------------------------------------

namespace {

constexpr int kEditId = 6301;
constexpr int kPad = 32;
constexpr int kMaxContentWidth = 1000;
constexpr int kHeaderHeight = 144;
constexpr int kRowHeight = 64;
constexpr int kNeverRowHeight = 44;
constexpr int kSectionHeight = 48;
constexpr uint64_t kRevealMs = 15000;
constexpr uint64_t kClipboardClearMs = 30000;
constexpr uint64_t kNoticeMs = 6000;

constexpr int kHitImport = 11;
constexpr int kHitExport = 12;
constexpr int kHitToggle = 13;
constexpr int kHitRowBase = 1000;
constexpr int kHitEyeBase = 100000;
constexpr int kHitCopyBase = 200000;
constexpr int kHitDeleteBase = 300000;
constexpr int kHitNeverBase = 400000;

#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501
#endif

struct PageHeader {
  int left = 0;
  int right = 0;
  RECT title{};
  RECT search{};
  RECT importBtn{};
  RECT exportBtn{};
  RECT toggleRow{};
};

PageHeader ComputeHeader(int width) {
  PageHeader h;
  const int contentWidth = std::min(width - 2 * kPad, kMaxContentWidth);
  h.left = std::max(kPad, (width - contentWidth) / 2);
  h.right = h.left + std::max(0, contentWidth);
  h.title = RECT{h.left, 28, h.right, 72};
  const int searchLeft = std::max(h.left, h.right - 280);
  h.search = RECT{searchLeft, 34, h.right, 70};
  h.exportBtn = RECT{std::max(h.left, searchLeft - 10 - 92), 34,
                     std::max(h.left, searchLeft - 10), 70};
  const int exportLeft = static_cast<int>(h.exportBtn.left);
  h.importBtn = RECT{std::max(h.left, exportLeft - 10 - 92), 34,
                     std::max(h.left, exportLeft - 10), 70};
  h.toggleRow = RECT{h.left, 88, h.right, 124};
  return h;
}

std::wstring AskFile(HWND owner, bool save) {
  wchar_t file[MAX_PATH] = L"";
  if (save) wcscpy_s(file, L"Vibrium Passwords.csv");
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = owner;
  ofn.lpstrFilter = L"CSV files (*.csv)\0*.csv\0All files\0*.*\0";
  ofn.lpstrFile = file;
  ofn.nMaxFile = MAX_PATH;
  ofn.lpstrDefExt = L"csv";
  ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
              (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
  const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
  return ok ? std::wstring(file) : std::wstring();
}

}  // namespace

PasswordsPage::~PasswordsPage() {
  if (editBrush_) DeleteObject(editBrush_);
  Wipe(&clipboardText_);
}

void PasswordsPage::OnCreated() {
  editBrush_ = CreateSolidBrush(pageui::kPanel2);
  searchEdit_ = CreateWindowExW(
      0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 100, 20,
      hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditId)),
      instance_, nullptr);
  if (searchEdit_) {
    SendMessageW(searchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(fontUi_),
                 TRUE);
    SendMessageW(searchEdit_, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"Search passwords"));
  }
}

void PasswordsPage::OnShown() {
  rebuild_ = true;
  revealedId_ = 0;  // a password is never left showing when you come back
}

void PasswordsPage::OnResized(int width, int /*height*/) {
  LayoutSearch(width);
}

void PasswordsPage::LayoutSearch(int width) {
  if (!searchEdit_) return;
  const PageHeader h = ComputeHeader(width);
  MoveWindow(searchEdit_, h.search.left + 38, h.search.top + 8,
             std::max(20, static_cast<int>(h.search.right - h.search.left) - 38 - 14),
             20, TRUE);
}

bool PasswordsPage::OnTick() {
  const uint64_t now = NowMs();
  bool repaint = false;

  if (builtRevision_ != PasswordStore::Get().revision()) {
    rebuild_ = true;
    repaint = true;
  }
  if (revealedId_ != 0 && now - revealedAtMs_ > kRevealMs) {
    revealedId_ = 0;
    repaint = true;
  }
  if (copiedId_ != 0 && now - copiedAtMs_ > 1500) {
    copiedId_ = 0;
    repaint = true;
  }
  if (!notice_.empty() && now - noticeAtMs_ > kNoticeMs) {
    notice_.clear();
    repaint = true;
  }
  if (clipboardClearAtMs_ != 0 && now >= clipboardClearAtMs_) {
    clipboardClearAtMs_ = 0;
    // Only clear the clipboard if it still holds what we put there.
    if (OpenClipboard(hwnd_)) {
      bool ours = false;
      if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
          ours = clipboardText_ == p;
          GlobalUnlock(h);
        }
      }
      if (ours) EmptyClipboard();
      CloseClipboard();
    }
    Wipe(&clipboardText_);
  }
  return repaint;
}

bool PasswordsPage::OnMessage(UINT message, WPARAM wParam, LPARAM lParam,
                              LRESULT* result) {
  if (message == WM_COMMAND && LOWORD(wParam) == kEditId &&
      HIWORD(wParam) == EN_CHANGE && searchEdit_) {
    wchar_t buffer[256]{};
    GetWindowTextW(searchEdit_, buffer,
                   static_cast<int>(sizeof(buffer) / sizeof(buffer[0])));
    query_ = ToLower(buffer);
    rebuild_ = true;
    ScrollToTop();
    *result = 0;
    return true;
  }
  if (message == WM_CTLCOLOREDIT &&
      reinterpret_cast<HWND>(lParam) == searchEdit_) {
    HDC dc = reinterpret_cast<HDC>(wParam);
    SetTextColor(dc, pageui::kText);
    SetBkColor(dc, pageui::kPanel2);
    *result = reinterpret_cast<LRESULT>(editBrush_);
    return true;
  }
  return false;
}

void PasswordsPage::Rebuild() {
  rebuild_ = false;
  const PasswordStore& store = PasswordStore::Get();
  builtRevision_ = store.revision();
  rows_.clear();

  const auto& entries = store.entries();
  for (size_t i = 0; i < entries.size(); ++i) {
    if (!query_.empty()) {
      const std::wstring hay =
          ToLower(entries[i].origin + L" " + entries[i].username);
      if (hay.find(query_) == std::wstring::npos) continue;
    }
    rows_.push_back(i);
  }
  // Sites A-Z, then newest first within a site.
  std::sort(rows_.begin(), rows_.end(), [&entries](size_t a, size_t b) {
    const std::wstring ha = ToLower(DisplayHost(entries[a].origin));
    const std::wstring hb = ToLower(DisplayHost(entries[b].origin));
    if (ha != hb) return ha < hb;
    return entries[a].modifiedMs > entries[b].modifiedMs;
  });
}

void PasswordsPage::CopyToClipboard(const std::wstring& text) {
  if (!OpenClipboard(hwnd_)) return;
  EmptyClipboard();
  const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
    if (void* p = GlobalLock(mem)) {
      memcpy(p, text.c_str(), bytes);
      GlobalUnlock(mem);
      if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    } else {
      GlobalFree(mem);
    }
  }
  // Ask Windows not to keep it in clipboard history / cloud clipboard.
  auto flag = [](const wchar_t* name, DWORD value) {
    const UINT format = RegisterClipboardFormatW(name);
    if (!format) return;
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD))) {
      if (DWORD* p = static_cast<DWORD*>(GlobalLock(mem))) {
        *p = value;
        GlobalUnlock(mem);
        if (!SetClipboardData(format, mem)) GlobalFree(mem);
      } else {
        GlobalFree(mem);
      }
    }
  };
  flag(L"ExcludeClipboardContentFromMonitorProcessing", 1);
  flag(L"CanIncludeInClipboardHistory", 0);
  flag(L"CanUploadToCloudClipboard", 0);
  CloseClipboard();
}

bool PasswordsPage::Confirm(const wchar_t* text) const {
  return MessageBoxW(hwnd_, text, L"Vibrium",
                     MB_YESNO | MB_ICONQUESTION) == IDYES;
}

void PasswordsPage::Paint(HDC hdc, const RECT& client) {
  if (rebuild_) Rebuild();

  PasswordStore& store = PasswordStore::Get();
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  const PageHeader head = ComputeHeader(width);
  const COLORREF accent = Theme::Accent();

  // ---- header (fixed) ----
  DrawLabel(hdc, L"Passwords", head.title, fontTitle_, pageui::kText,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE);

  FillRound(hdc, head.search, 18, pageui::kPanel2, pageui::kBorder);
  {
    const int cx = head.search.left + 20;
    const int cy = (head.search.top + head.search.bottom) / 2 - 1;
    HPEN pen = CreatePen(PS_SOLID, 2, pageui::kMuted);
    HGDIOBJ op = SelectObject(hdc, pen);
    HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    vibrium::SmoothEllipse(hdc, cx - 6, cy - 6, cx + 5, cy + 5);
    MoveToEx(hdc, cx + 4, cy + 4, nullptr);
    vibrium::SmoothLineTo(hdc, cx + 8, cy + 8);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(pen);
  }
  DrawButton(hdc, head.importBtn, L"Import", kHitImport, false);
  DrawButton(hdc, head.exportBtn, L"Export", kHitExport, false);

  // Toggle row: switch + label, notice on the right.
  {
    const RECT sw{head.toggleRow.left, head.toggleRow.top + 6,
                  head.toggleRow.left + 44, head.toggleRow.top + 30};
    AddHit(sw, kHitToggle);
    const bool on = store.enabled();
    FillRound(hdc, sw, 24, on ? accent : pageui::kPanel3,
              on ? accent : pageui::kBorder);
    const int knob = 18;
    const float slide = vibrium::ToggleSlide(sw.left, sw.top, on);
        const int kx = sw.left + 3 +
            static_cast<int>((sw.right - sw.left - 6 - knob) * slide + 0.5f);
    FillRound(hdc, RECT{kx, sw.top + 3, kx + knob, sw.top + 3 + knob}, knob,
              RGB(255, 255, 255), RGB(255, 255, 255));
    DrawLabel(hdc, L"Offer to save passwords",
              RECT{sw.right + 12, head.toggleRow.top, head.toggleRow.left + 340,
                   head.toggleRow.bottom},
              fontUi_, pageui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const std::wstring right = notice_.empty()
        ? L"Encrypted on this device with your Windows account"
        : notice_;
    DrawLabel(hdc, right,
              RECT{head.toggleRow.left + 340, head.toggleRow.top,
                   head.toggleRow.right, head.toggleRow.bottom},
              fontSmall_, notice_.empty() ? pageui::kMuted : pageui::kGood,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }

  // ---- list ----
  const int viewTop = kHeaderHeight;
  const int viewHeight = std::max(0, height - viewTop);
  const auto& never = store.neverSaved();

  int contentHeight = 24 + static_cast<int>(rows_.size()) * kRowHeight;
  if (!never.empty()) {
    contentHeight += kSectionHeight + static_cast<int>(never.size()) * kNeverRowHeight;
  }
  SetScroll(contentHeight, viewHeight,
            RECT{width - 12, viewTop, width - 4, height});

  if (rows_.empty() && never.empty()) {
    RECT area{0, viewTop + 80, width, height};
    DrawLabel(hdc,
              query_.empty() ? L"No saved passwords yet. When you sign in to a site, Vibrium will offer to save it."
                             : L"No passwords match your search",
              area, fontBold_, pageui::kMuted, DT_CENTER | DT_TOP | DT_SINGLELINE);
    return;
  }

  const auto& entries = store.entries();
  IntersectClipRect(hdc, 0, viewTop, width, height);
  int y = viewTop - scrollY();

  for (size_t i = 0; i < rows_.size(); ++i, y += kRowHeight) {
    if (y + kRowHeight <= viewTop || y >= height) continue;
    if (rows_[i] >= entries.size()) continue;
    const PasswordEntry& e = entries[rows_[i]];
    const int n = static_cast<int>(i);
    const RECT row{head.left, y, head.right, y + kRowHeight - 4};
    const RECT eye{head.right - 150, y + 12, head.right - 118, y + 44};
    const RECT copy{head.right - 108, y + 12, head.right - 76, y + 44};
    const RECT del{head.right - 66, y + 12, head.right - 34, y + 44};
    const int rowId = kHitRowBase + n;
    const int eyeId = kHitEyeBase + n;
    const int copyId = kHitCopyBase + n;
    const int delId = kHitDeleteBase + n;
    AddHit(row, rowId);
    AddHit(eye, eyeId);
    AddHit(copy, copyId);
    AddHit(del, delId);

    const int hover = hoverId();
    const bool hot = hover == rowId || hover == eyeId || hover == copyId ||
                     hover == delId;
    FillRound(hdc, row, 14, hot ? pageui::kPanel : pageui::kBg,
              hot ? pageui::kBorder : pageui::kBg);

    // Avatar: first letter of the site on an accent-tinted disc.
    const RECT av{row.left + 14, y + 10, row.left + 14 + 40, y + 10 + 40};
    FillRound(hdc, av, 40, Theme::Mix(accent, pageui::kBg, 72),
              Theme::Mix(accent, pageui::kBg, 72));
    const std::wstring host = DisplayHost(e.origin);
    std::wstring letter(1, host.empty() ? L'?' : static_cast<wchar_t>(std::towupper(host[0])));
    DrawLabel(hdc, letter, av, fontBold_, accent,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    std::wstring site = host;
    if (!e.scope.empty()) site += L"  \u00B7  " + ScopeLabel(e.scope);
    DrawLabel(hdc, site, RECT{row.left + 68, y + 9, row.right - 400, y + 31},
              fontBold_, pageui::kText,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    DrawLabel(hdc, e.username.empty() ? L"(no username)" : e.username,
              RECT{row.left + 68, y + 31, row.right - 400, y + 51}, fontSmall_,
              pageui::kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    const bool shown = revealedId_ == e.id;
    std::wstring secret = shown
        ? e.password
        : std::wstring(std::min<size_t>(e.password.size(), 12), L'\u2022');
    DrawLabel(hdc, secret, RECT{row.right - 390, y, row.right - 160, y + kRowHeight - 4},
              fontUi_, shown ? pageui::kText : pageui::kMuted,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (shown) SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));

    // Icon buttons.
    auto disc = [&](const RECT& r, int id) {
      if (hover == id) FillRound(hdc, r, 32, pageui::kPanel3, pageui::kPanel3);
    };
    disc(eye, eyeId);
    disc(copy, copyId);
    disc(del, delId);

    DrawEye(hdc, (eye.left + eye.right) / 2, (eye.top + eye.bottom) / 2,
            hover == eyeId || shown ? accent : pageui::kMuted, shown);

    {
      // Copy glyph: two overlapping rounded rectangles (tick when copied).
      const COLORREF c = hover == copyId || copiedId_ == e.id ? accent : pageui::kMuted;
      const int cx = (copy.left + copy.right) / 2;
      const int cy = (copy.top + copy.bottom) / 2;
      if (copiedId_ == e.id) {
        HPEN pen = CreatePen(PS_SOLID, 2, pageui::kGood);
        HGDIOBJ op = SelectObject(hdc, pen);
        MoveToEx(hdc, cx - 6, cy, nullptr);
        vibrium::SmoothLineTo(hdc, cx - 2, cy + 5);
        vibrium::SmoothLineTo(hdc, cx + 7, cy - 5);
        SelectObject(hdc, op);
        DeleteObject(pen);
      } else {
        HPEN pen = CreatePen(PS_SOLID, 2, c);
        HGDIOBJ op = SelectObject(hdc, pen);
        HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        vibrium::SmoothRoundRect(hdc, cx - 7, cy - 4, cx + 3, cy + 8, 3, 3);
        vibrium::SmoothRoundRect(hdc, cx - 3, cy - 8, cx + 7, cy + 4, 3, 3);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(pen);
      }
    }

    {
      const int cx = (del.left + del.right) / 2;
      const int cy = (del.top + del.bottom) / 2;
      HPEN pen = CreatePen(PS_SOLID, 2, hover == delId ? accent : pageui::kMuted);
      HGDIOBJ op = SelectObject(hdc, pen);
      MoveToEx(hdc, cx - 5, cy - 5, nullptr);
      vibrium::SmoothLineTo(hdc, cx + 6, cy + 6);
      MoveToEx(hdc, cx + 5, cy - 5, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 6, cy + 6);
      SelectObject(hdc, op);
      DeleteObject(pen);
    }
  }

  // "Never saved" sites.
  if (!never.empty()) {
    const RECT label{head.left + 8, y + 12, head.right, y + kSectionHeight};
    DrawLabel(hdc, L"Never saved", label, fontBold_, pageui::kText,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    y += kSectionHeight;
    for (size_t i = 0; i < never.size(); ++i, y += kNeverRowHeight) {
      if (y + kNeverRowHeight <= viewTop || y >= height) continue;
      const int id = kHitNeverBase + static_cast<int>(i);
      const RECT row{head.left, y, head.right, y + kNeverRowHeight - 4};
      const RECT x{head.right - 44, y + 4, head.right - 12, y + 36};
      AddHit(x, id);
      DrawLabel(hdc, DisplayHost(never[i]),
                RECT{row.left + 16, y, row.right - 60, y + kNeverRowHeight - 4},
                fontUi_, pageui::kMuted,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      if (hoverId() == id) FillRound(hdc, x, 32, pageui::kPanel3, pageui::kPanel3);
      const int cx = (x.left + x.right) / 2;
      const int cy = (x.top + x.bottom) / 2;
      HPEN pen = CreatePen(PS_SOLID, 2, hoverId() == id ? accent : pageui::kMuted);
      HGDIOBJ op = SelectObject(hdc, pen);
      MoveToEx(hdc, cx - 5, cy - 5, nullptr);
      vibrium::SmoothLineTo(hdc, cx + 6, cy + 6);
      MoveToEx(hdc, cx + 5, cy - 5, nullptr);
      vibrium::SmoothLineTo(hdc, cx - 6, cy + 6);
      SelectObject(hdc, op);
      DeleteObject(pen);
    }
  }

  SelectClipRgn(hdc, nullptr);
  PaintScrollbar(hdc);
}

void PasswordsPage::OnClick(int id, int /*x*/, int /*y*/) {
  PasswordStore& store = PasswordStore::Get();
  auto notice = [this](const std::wstring& text) {
    notice_ = text;
    noticeAtMs_ = NowMs();
    Repaint();
  };

  if (id == kHitToggle) {
    store.SetEnabled(!store.enabled());
    Repaint();
    return;
  }

  if (id == kHitImport) {
    const std::wstring path = AskFile(hwnd_, false);
    if (path.empty()) return;
    const int count = store.ImportCsv(path);
    if (count < 0) {
      notice(L"Could not read that file (needs url, username, password columns)");
    } else {
      notice(L"Imported " + std::to_wstring(count) + L" password" +
             (count == 1 ? L"" : L"s"));
    }
    rebuild_ = true;
    return;
  }

  if (id == kHitExport) {
    if (store.entries().empty()) {
      notice(L"Nothing to export yet");
      return;
    }
    if (!Confirm(L"The exported file is plain text and anyone who can open it "
                 L"can read your passwords.\n\nExport anyway?")) {
      return;
    }
    const std::wstring path = AskFile(hwnd_, true);
    if (path.empty()) return;
    const int count = store.ExportCsv(path);
    notice(count < 0 ? std::wstring(L"Could not write the file")
                     : L"Exported " + std::to_wstring(count) + L" password" +
                           (count == 1 ? L"" : L"s"));
    return;
  }

  if (id >= kHitNeverBase) {
    const size_t i = static_cast<size_t>(id - kHitNeverBase);
    if (i < store.neverSaved().size()) {
      const std::wstring origin = store.neverSaved()[i];
      store.RemoveNeverSaved(origin);
      rebuild_ = true;
      Repaint();
    }
    return;
  }

  const auto& entries = store.entries();
  auto entryFor = [&](int base) -> const PasswordEntry* {
    const size_t row = static_cast<size_t>(id - base);
    return (row < rows_.size() && rows_[row] < entries.size())
               ? &entries[rows_[row]] : nullptr;
  };

  if (id >= kHitDeleteBase) {
    if (const PasswordEntry* e = entryFor(kHitDeleteBase)) {
      if (Confirm(L"Delete this saved password?")) {
        store.RemoveId(e->id);
        rebuild_ = true;
        Repaint();
      }
    }
    return;
  }
  if (id >= kHitCopyBase) {
    if (const PasswordEntry* e = entryFor(kHitCopyBase)) {
      Wipe(&clipboardText_);
      clipboardText_ = e->password;
      CopyToClipboard(e->password);
      clipboardClearAtMs_ = NowMs() + kClipboardClearMs;
      copiedId_ = e->id;
      copiedAtMs_ = NowMs();
      Repaint();
    }
    return;
  }
  if (id >= kHitEyeBase) {
    if (const PasswordEntry* e = entryFor(kHitEyeBase)) {
      revealedId_ = revealedId_ == e->id ? 0 : e->id;
      revealedAtMs_ = NowMs();
      Repaint();
    }
    return;
  }
  if (id >= kHitRowBase) {
    if (const PasswordEntry* e = entryFor(kHitRowBase)) {
      if (onOpenUrl_) {
        const std::wstring origin = e->origin;
        onOpenUrl_(origin);
      }
    }
  }
}

}  // namespace vibrium