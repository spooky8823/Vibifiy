// Copyright 2026 The Vibrium Authors
// SPDX-License-Identifier: MPL-2.0
//
// Tests for the Isolated-session store (c++/isolated_sessions.h): address
// parsing, the new tab page's request encoding, persistence, deletion and the
// guards against untrusted input.

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "isolated_sessions.h"
#include "profile_storage.h"

namespace {

using vibrium::IsolatedSession;
using vibrium::IsolatedSessions;

int failures = 0;

void Expect(bool condition, const char* description) {
  if (condition) {
    std::cout << "[PASS] " << description << '\n';
  } else {
    std::cerr << "[FAIL] " << description << '\n';
    ++failures;
  }
}

void TestProfileStorage() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() /
                       ("vibrium_profile_storage_" + std::to_string(getpid()));
  fs::remove_all(dir);
  const vibrium::ProfileStorage storage(dir);

  Expect(storage.CefRoot() == dir && storage.Root() == dir,
         "profile storage: Chromium keeps the profile root");
  Expect(storage.NewTabState() == dir / "app" / "newtab.json" &&
             storage.ThemeFile() == dir / "app" / "appearance" / "theme.ini" &&
             storage.HistoryFile() == dir / "app" / "history.tsv" &&
             storage.DownloadsFile() == dir / "app" / "downloads.tsv" &&
             storage.PasswordsFile() == dir / "app" / "passwords.vault",
         "profile storage: Vibrium-owned files share the app directory");
  Expect(storage.IsolatedData("p0123456789").parent_path() == dir,
         "profile storage: isolated CEF stores remain direct profile children");

  const fs::path legacy = dir / "legacy" / "history.tsv";
  const fs::path target = storage.HistoryFile();
  fs::create_directories(legacy.parent_path());
  {
    std::ofstream out(legacy, std::ios::binary);
    out << "older-profile-history";
  }
  storage.MigrateLegacyFile(legacy, target);
  std::ifstream copied(target, std::ios::binary);
  const std::string value((std::istreambuf_iterator<char>(copied)),
                          std::istreambuf_iterator<char>());
  Expect(value == "older-profile-history" && fs::exists(legacy),
         "profile storage: legacy data is copied and original is preserved");

  {
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    out << "newer-profile-history";
  }
  storage.MigrateLegacyFile(legacy, target);
  std::ifstream retained(target, std::ios::binary);
  const std::string retainedValue((std::istreambuf_iterator<char>(retained)),
                                  std::istreambuf_iterator<char>());
  Expect(retainedValue == "newer-profile-history",
         "profile storage: migration never overwrites current profile data");
  fs::remove_all(dir);
}

void TestAddressParsing() {
  Expect(IsolatedSessions::HostOf(L"https://www.Example.com:8080/a?b#c") ==
             L"example.com",
         "host: lower-cased, www and port removed");
  Expect(IsolatedSessions::HostOf(L"http://user:pw@sub.site.org/x") ==
             L"sub.site.org",
         "host: user:password@ is ignored");
  Expect(IsolatedSessions::HostOf(L"https://[::1]:3000/") == L"[::1]",
         "host: IPv6 literal");
  Expect(IsolatedSessions::HostOf(L"file:///C:/a.html").empty(),
         "host: file:// is not a site");
  Expect(IsolatedSessions::HostOf(L"vibrium://isolated/menu").empty(),
         "host: internal scheme is not a site");
  Expect(IsolatedSessions::HostOf(L"https://not a url").empty(),
         "host: spaces are rejected");
  Expect(IsolatedSessions::OriginOf(L"https://user@Web.WhatsApp.com/chat?x=1") ==
             L"https://web.whatsapp.com",
         "origin: scheme + host, no path or user");
  Expect(IsolatedSessions::NormalizeSiteUrl(L"  instagram.com ") ==
             L"https://instagram.com",
         "normalize: adds https://");
  Expect(IsolatedSessions::NormalizeSiteUrl(L"http://a.b") == L"http://a.b",
         "normalize: keeps an existing scheme");
}

void TestRequestDecoding() {
  Expect(IsolatedSessions::PercentDecode(
             L"https%3A%2F%2Fa.com%2Fp%3Fq%3D1%26r%3D2") ==
             L"https://a.com/p?q=1&r=2",
         "decode: encodeURIComponent output");
  Expect(IsolatedSessions::PercentDecode(L"https%3A%2F%2Fa.com%2F%C3%A9") ==
             std::wstring(L"https://a.com/") + wchar_t(0xE9),
         "decode: UTF-8 sequences");
  Expect(IsolatedSessions::PercentDecode(L"100%") == L"100%",
         "decode: trailing % is kept");
  Expect(IsolatedSessions::PercentDecode(L"%zz") == L"%zz",
         "decode: bad escape is kept");
}

void TestIds() {
  Expect(IsolatedSessions::ValidId("p0123456789"), "id: valid");
  Expect(!IsolatedSessions::ValidId("../../etc"), "id: path traversal");
  Expect(!IsolatedSessions::ValidId("p"), "id: too short");
  Expect(!IsolatedSessions::ValidId("pABCDEFG"), "id: upper case");
  Expect(!IsolatedSessions::ValidId("p12/34567"), "id: separator");
}

void TestNamesAndRequests() {
  Expect((IsolatedSessions::SanitizeName(L"  Work\t\n  Account  ")) ==
             L"Work Account",
         "name: trims and collapses whitespace");
  Expect(IsolatedSessions::SanitizeName(L"   \t ").empty(),
         "name: blank becomes empty");
  Expect(IsolatedSessions::SanitizeName(std::wstring(100, L'x')).size() == 40,
         "name: cut to 40 characters");
  Expect(IsolatedSessions::ActionOf(L"vibrium://isolated/rename?id=p1&name=x") ==
             L"rename",
         "request: action name");
  Expect(IsolatedSessions::ActionOf(L"vibrium://isolated/NEW#x") == L"new",
         "request: action is case-insensitive and stops at #");
  Expect(IsolatedSessions::ActionOf(L"https://evil.example/rename").empty(),
         "request: other addresses have no action");
  const auto query = IsolatedSessions::ParseQuery(
      L"vibrium://isolated/new?u=https%3A%2F%2Fa.com%2F%3Fx%3D1%26y%3D2"
      L"&name=Work%20%26%20Home&flag");
  Expect(query.at(L"u") == L"https://a.com/?x=1&y=2" &&
             query.at(L"name") == L"Work & Home" && query.at(L"flag").empty(),
         "request: query values are decoded");
  Expect(IsolatedSessions::ParseQuery(L"vibrium://isolated/sync").empty(),
         "request: no query");
}

void TestStore() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() /
                       ("vibrium_isolated_tests_" + std::to_string(getpid()));
  const fs::path marker = dir.parent_path() /
                          ("vibrium_isolated_marker_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::remove_all(marker);
  fs::create_directories(dir);
  fs::create_directories(marker);

  IsolatedSessions& store = IsolatedSessions::Get();
  store.Initialize(dir);
  Expect(store.All().empty(), "store: starts empty");
  Expect(store.Create(L"not a url").id.empty(), "create: rejects non-sites");

  const IsolatedSession a = store.Create(L"https://www.instagram.com/direct/inbox");
  const IsolatedSession b = store.Create(L"https://instagram.com/");
  const IsolatedSession c = store.Create(L"web.whatsapp.com");
  Expect(!a.id.empty() && a.id != b.id && b.id != c.id, "create: unique ids");
  Expect(a.name == L"instagram.com 2" && b.name == L"instagram.com 3",
         "create: numbering starts at 2 per site");
  Expect(c.name == L"web.whatsapp.com 2", "create: numbering is per site");
  Expect(store.ForHost(L"instagram.com").size() == 2, "ForHost: groups by site");
  Expect(store.ForHost(L"").empty(), "ForHost: empty host");
  Expect(a.colorIndex != b.colorIndex, "create: neighbouring colours differ");
  // CEF's Chrome runtime only gives a request context a disk profile when its
  // folder is a DIRECT child of the root cache folder (the profile folder).
  // Anything deeper silently becomes an in-memory incognito profile, so nothing
  // a session stores would ever be saved. This is the regression test for that.
  Expect(fs::path(store.DataDir(a.id)).parent_path() == dir &&
             fs::path(store.DataDir(b.id)).parent_path() == dir &&
             fs::path(store.DataDir(c.id)).parent_path() == dir,
         "data dir is a direct child of the profile folder (CEF requirement)");
  Expect(store.DataDir(a.id) != store.DataDir(b.id),
         "every session has its own folder");

  store.Initialize(dir);  // simulate a restart
  const IsolatedSession* reloaded = store.Find(b.id);
  Expect(store.All().size() == 3 && reloaded != nullptr &&
             reloaded->name == b.name && reloaded->colorIndex == b.colorIndex,
         "persistence: sessions survive a restart");

  fs::create_directories(dir / ("isolated-" + a.id) / "Cookies");
  Expect(store.Remove(a.id), "remove: succeeds");
  Expect(!fs::exists(dir / ("isolated-" + a.id)), "remove: data folder deleted");
  Expect(store.Find(a.id) == nullptr && store.All().size() == 2,
         "remove: session forgotten");
  Expect(!store.Remove("pnotthere0"), "remove: unknown id");
  Expect(store.Create(L"https://instagram.com").name == L"instagram.com 4",
         "create: never reuses a taken name");

  // A folder that could not be deleted is finished at the next start, and an
  // untrusted id in the pending list must never be turned into a path.
  fs::create_directories(dir / "isolated-pdeadbeef01" / "x");
  {
    fs::create_directories(dir / "app");
    std::ofstream list(dir / "app" / "isolated_deleted.txt");
    list << "pdeadbeef01\n../../evil\n";
  }
  store.Initialize(dir);
  Expect(!fs::exists(dir / "isolated-pdeadbeef01"),
         "purge: pending deletion completed");
  Expect(fs::exists(marker), "purge: traversal id ignored");
  Expect(!fs::exists(dir / "app" / "isolated_deleted.txt"), "purge: list cleared");

  {
    std::ofstream list(dir / "app" / "isolated_sessions.tsv");
    list << "garbage\nbad id\t1\thttps://x.com\tn\n"
            "pabcdef0123\t2\tnot-a-url\tn\n"
            "pabcdef0124\t2\thttps://ok.com\tok.com 2\n";
  }
  store.Initialize(dir);
  Expect(store.All().size() == 1 && store.All()[0].id == "pabcdef0124",
         "load: corrupt lines are skipped");

  fs::remove_all(dir);
  fs::remove_all(marker);
}

void TestNamedSessions() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() /
                       ("vibrium_isolated_names_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  IsolatedSessions& store = IsolatedSessions::Get();
  store.Initialize(dir);

  const IsolatedSession work = store.Create(L"https://instagram.com", L"  Work ");
  const IsolatedSession home = store.Create(L"https://instagram.com", L"Home");
  const IsolatedSession dup = store.Create(L"https://instagram.com", L"work");
  const IsolatedSession other = store.Create(L"https://github.com", L"Work");
  Expect(work.name == L"Work" && home.name == L"Home",
         "named: user-chosen names are used");
  Expect(dup.name == L"work 2", "named: duplicate (any case) gets a number");
  Expect(other.name == L"Work", "named: names are unique per site, not global");
  Expect(store.NameTaken(L"instagram.com", L"HOME"), "named: NameTaken ignores case");
  Expect(!store.NameTaken(L"instagram.com", L"Home", home.id),
         "named: a session does not clash with itself");

  Expect(store.Rename(home.id, L"Personal"), "rename: succeeds");
  Expect(store.Find(home.id)->name == L"Personal", "rename: name updated");
  Expect(store.Rename(home.id, L"Work"), "rename: clash is made unique");
  Expect(store.Find(home.id)->name == L"Work 3",
         "rename: clash skips numbers that are already taken");
  Expect(!store.Rename(home.id, L"   "), "rename: blank rejected");
  Expect(!store.Rename("pnotthere0", L"x"), "rename: unknown id");

  store.Initialize(dir);  // restart
  Expect(store.Find(home.id) != nullptr && store.Find(home.id)->name == L"Work 3",
         "rename: persisted across a restart");
  Expect(store.Find(work.id)->colorIndex == work.colorIndex,
         "named: colour persisted");
  fs::remove_all(dir);
}

void TestMigration() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() /
                       ("vibrium_isolated_migrate_" + std::to_string(getpid()));
  fs::remove_all(dir);
  // Layout 1: the feature's first name ("parallel") and its first folder shape.
  fs::create_directories(dir / "parallel" / "pabcdef0124" / "Cookies");
  // Layout 2: renamed, but still one level too deep for CEF.
  fs::create_directories(dir / "isolated" / "pabcdef0125" / "Cookies");
  // A stray empty folder and a folder that is not a session id are left alone.
  fs::create_directories(dir / "isolated" / "notasession");
  {
    std::ofstream list(dir / "parallel_sessions.tsv");
    list << "pabcdef0124\t2\thttps://ok.com\tok.com 2\n"
            "pabcdef0125\t3\thttps://ok.com\tok.com 3\n";
  }
  {
    std::ofstream list(dir / "isolated_sessions.tsv");
    list << "pabcdef0126\t4\thttps://example.com\texample.com 2\n";
  }
  IsolatedSessions& store = IsolatedSessions::Get();
  store.Initialize(dir);
  const IsolatedSession* mergedCurrent = store.Find("pabcdef0124");
  Expect(store.All().size() == 3 && mergedCurrent != nullptr &&
             mergedCurrent->name == L"ok.com 2" &&
             store.Find("pabcdef0126") != nullptr,
         "migrate: both legacy manifests are merged without losing sessions");
  Expect(fs::exists(dir / "isolated-pabcdef0124" / "Cookies") &&
             fs::exists(dir / "isolated-pabcdef0125" / "Cookies"),
         "migrate: data folders move to their new place, not lost");
  Expect(!fs::exists(dir / "parallel"), "migrate: empty old folder removed");
  Expect(fs::exists(dir / "isolated" / "notasession"),
         "migrate: unrelated folders are never touched");
  Expect(fs::exists(dir / "app" / "isolated_sessions.tsv") &&
             !fs::exists(dir / "parallel_sessions.tsv") &&
             !fs::exists(dir / "isolated_sessions.tsv"),
         "migrate: legacy manifests merge into app data and old copies are retired");
  fs::remove_all(dir);
}

}  // namespace

int main() {
  TestProfileStorage();
  TestAddressParsing();
  TestRequestDecoding();
  TestIds();
  TestNamesAndRequests();
  TestStore();
  TestNamedSessions();
  TestMigration();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "All Isolated-session tests passed\n";
  return 0;
}