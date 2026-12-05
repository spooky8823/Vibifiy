// Copyright 2026 The Vibrium Authors
// SPDX-License-Identifier: MPL-2.0
//
// Tests for the isolated-container store (c++/isolated_containers.h): address
// parsing, containers and their
// websites, persistence, migration from the old per-site sessions, deletion and
// the guards against untrusted input.

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <string>

#include "isolated_containers.h"
#include "profile_storage.h"

namespace {

using vibrium::IsolatedContainer;
using vibrium::IsolatedContainers;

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
  const fs::path base = fs::temp_directory_path() /
                        ("vibrium_profile_storage_" + std::to_string(getpid()));
  const fs::path dir = base / "profiles" / "TestProfile";
  fs::remove_all(base);
  fs::create_directories(dir);
  const vibrium::ProfileStorage storage(dir);

  Expect(storage.CefRoot() == dir && storage.Root() == dir &&
             storage.Normal() == dir / "Default" &&
             storage.LocalState() == dir / "Local State",
         "profile storage: CefSettings.cache_path is the root; Normal data is CEF's Default profile");
  Expect(storage.NewTabState() == dir / "newtab" / "newtab.json" &&
             storage.ThemeFile() == dir / "theme" / "theme.ini" &&
             storage.HistoryFile() == dir / "history" / "history.tsv" &&
             storage.DownloadsFile() == dir / "downloads" / "downloads.tsv" &&
             storage.PasswordsFile() == dir / "passwords" / "passwords.vault",
         "profile storage: browser components have dedicated folders");
  Expect(storage.IsolatedData("p0123456789").parent_path() == dir,
         "profile storage: isolated CEF stores remain direct profile children");
  Expect(storage.ContainerManifest() == dir / "app" / "isolated_containers.tsv",
         "profile storage: container manifest has a stable indexed location");

  // Simulate what CEF leaves in the root after a run.
  fs::create_directories(storage.Normal() / "Local Storage" / "leveldb");
  { std::ofstream f(storage.Normal() / "Local Storage" / "leveldb" / "marker"); f << "shortcuts"; }
  { std::ofstream f(storage.LocalState()); f << "os-crypt-key-1"; }
  { std::ofstream f(dir / "lockfile"); f << "lock"; }
  fs::create_directories(dir / "GrShaderCache");
  fs::create_directories(storage.App());
  { std::ofstream old(storage.App() / "history.tsv"); old << "old-history"; }
  fs::create_directories(storage.IsolatedData("p0123456789"));
  { std::ofstream old(storage.IsolatedData("p0123456789") / "marker"); old << "isolated"; }
  fs::path backup;
  Expect(storage.BackupProfile(&backup) &&
             fs::exists(backup / "Default" / "Local Storage" / "leveldb" / "marker"),
         "profile storage: a complete snapshot is created before migration");

  // Regression: the startup snapshot must never block startup or balloon.
  // Caches and Chromium's locked files are skipped; old snapshots are pruned.
  {
    const fs::path bbase = base / "backup-check";
    const vibrium::ProfileStorage big(bbase / "profiles" / "P");
    fs::create_directories(big.Normal() / "Code Cache");
    fs::create_directories(big.Normal() / "Network");
    { std::ofstream f(big.Normal() / "Code Cache" / "blob"); f << "cache"; }
    { std::ofstream f(big.Normal() / "Network" / "Cookies"); f << "cookies"; }
    { std::ofstream f(bbase / "profiles" / "P" / "lockfile"); f << "locked"; }
    fs::path snap;
    int skipped = -1;
    Expect(big.BackupProfile(&snap, &skipped) && skipped == 0 &&
               fs::exists(snap / "Default" / "Network" / "Cookies") &&
               !fs::exists(snap / "Default" / "Code Cache") &&
               !fs::exists(snap / "lockfile"),
           "profile storage: snapshot keeps cookies, skips caches and locked files");
    for (int i = 0; i < 9; ++i) big.BackupProfile();
    int count = 0;
    for (const auto& e : fs::directory_iterator(snap.parent_path())) { (void)e; ++count; }
    Expect(count == vibrium::ProfileStorage::kKeepSnapshots,
           "profile storage: only the newest snapshots are kept");
  }

  // Regression: several complete restarts must leave every CEF-owned root
  // entry exactly where CEF put it. Moving "Local State" regenerates the
  // cookie-encryption key (all logins lost in Normal AND isolated containers);
  // moving "Default" hands CEF an empty Normal profile (shortcuts lost).
  bool layoutOk = true;
  for (int restart = 0; restart < 3; ++restart) layoutOk = storage.PrepareLayout() && layoutOk;
  auto slurp = [](const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  Expect(layoutOk &&
             slurp(storage.Normal() / "Local Storage" / "leveldb" / "marker") == "shortcuts" &&
             slurp(storage.LocalState()) == "os-crypt-key-1" &&
             fs::exists(dir / "lockfile") && fs::exists(dir / "GrShaderCache") &&
             !fs::exists(storage.LegacyRelocated()),
         "profile storage: restarts never move CEF's Default profile, Local State or caches");
  Expect(fs::exists(storage.IsolatedData("p0123456789") / "marker") &&
             fs::exists(storage.HistoryFile()),
         "profile storage: legacy app files migrate without touching isolated stores");

  // Recovery from builds that relocated CEF data into <root>/normal.
  {
    const fs::path rbase = base / "relocated";
    const vibrium::ProfileStorage broken(rbase);
    fs::create_directories(broken.LegacyRelocated() / "Default" / "Local Storage");
    { std::ofstream f(broken.LegacyRelocated() / "Default" / "Local Storage" / "marker"); f << "old-shortcuts"; }
    { std::ofstream f(broken.LegacyRelocated() / "Local State"); f << "old-key"; }
    Expect(broken.PrepareLayout() &&
               slurp(broken.Normal() / "Local Storage" / "marker") == "old-shortcuts" &&
               slurp(broken.LocalState()) == "old-key" &&
               fs::exists(broken.LegacyRelocated() / "Default" / "Local Storage" / "marker"),
           "profile storage: relocated Normal profile and key are restored together, copy kept");
    { std::ofstream f(broken.Normal() / "Local Storage" / "marker", std::ios::trunc); f << "newer"; }
    { std::ofstream f(broken.LocalState(), std::ios::trunc); f << "newer-key"; }
    Expect(broken.PrepareLayout() &&
               slurp(broken.Normal() / "Local Storage" / "marker") == "newer" &&
               slurp(broken.LocalState()) == "newer-key",
           "profile storage: recovery never overwrites a current Normal profile or key");
  }
  Expect(storage.WriteIndex("p0123456789") &&
             storage.ReadSelectedContainer() == "p0123456789",
         "profile storage: selected container survives an index reload");
  std::ifstream index(storage.IndexFile(), std::ios::binary);
  const std::string indexText((std::istreambuf_iterator<char>(index)),
                              std::istreambuf_iterator<char>());
  Expect(indexText.find("normal=Default") != std::string::npos &&
             indexText.find("history=history/history.tsv") != std::string::npos &&
             indexText.find("selected_container=p0123456789") != std::string::npos,
         "profile storage: index lists component paths and last selection");

  const fs::path legacy = dir / "legacy" / "history.tsv";
  const fs::path target = dir / "migration-check" / "history.tsv";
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
  fs::remove_all(base);
}

void TestAddressParsing() {
  Expect(IsolatedContainers::HostOf(L"https://www.Example.com:8080/a?b#c") ==
             L"example.com",
         "host: lower-cased, www and port removed");
  Expect(IsolatedContainers::HostOf(L"http://user:pw@sub.site.org/x") ==
             L"sub.site.org",
         "host: user:password@ is ignored");
  Expect(IsolatedContainers::HostOf(L"https://[::1]:3000/") == L"[::1]",
         "host: IPv6 literal");
  Expect(IsolatedContainers::HostOf(L"file:///C:/a.html").empty(),
         "host: file:// is not a site");
  Expect(IsolatedContainers::HostOf(L"vibrium://isolated/menu").empty(),
         "host: internal scheme is not a site");
  Expect(IsolatedContainers::HostOf(L"https://not a url").empty(),
         "host: spaces are rejected");
  Expect(IsolatedContainers::OriginOf(L"https://user@Web.WhatsApp.com/chat?x=1") ==
             L"https://web.whatsapp.com",
         "origin: scheme + host, no path or user");
  Expect(IsolatedContainers::NormalizeSiteUrl(L"  instagram.com ") ==
             L"https://instagram.com",
         "normalize: adds https://");
  Expect(IsolatedContainers::NormalizeSiteUrl(L"http://a.b") == L"http://a.b",
         "normalize: keeps an existing scheme");
}

void TestIds() {
  Expect(IsolatedContainers::ValidId("p0123456789"), "id: valid");
  Expect(!IsolatedContainers::ValidId("../../etc"), "id: path traversal");
  Expect(!IsolatedContainers::ValidId("p"), "id: too short");
  Expect(!IsolatedContainers::ValidId("pABCDEFG"), "id: upper case");
  Expect(!IsolatedContainers::ValidId("p12/34567"), "id: separator");
}

void TestNames() {
  Expect((IsolatedContainers::SanitizeName(L"  Work\t\n  Account ")) ==
             L"Work Account",
         "name: trims and collapses whitespace");
  Expect(IsolatedContainers::SanitizeName(L"   \t ").empty(),
         "name: blank becomes empty");
  Expect(IsolatedContainers::SanitizeName(std::wstring(100, L'x')).size() == 40,
         "name: cut to 40 characters");
}

namespace fs = std::filesystem;

fs::path FreshDir(const char* tag) {
  const fs::path dir = fs::temp_directory_path() /
                       (std::string("vibrium_containers_") + tag + "_" +
                        std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  return dir;
}

void TestContainers() {
  const fs::path dir = FreshDir("basic");
  const fs::path marker = FreshDir("basic_marker");
  IsolatedContainers& store = IsolatedContainers::Get();
  store.Initialize(dir);
  Expect(store.All().empty(), "store: starts empty");

  const IsolatedContainer work = store.Create(L"  Work  ");
  const IsolatedContainer home = store.Create(L"Home");
  const IsolatedContainer dup = store.Create(L"work");
  const IsolatedContainer blank = store.Create(L"   ");
  Expect(!work.id.empty() && work.id != home.id && home.id != dup.id,
         "create: unique ids");
  Expect(work.name == L"Work" && home.name == L"Home",
         "create: user-chosen names are used and trimmed");
  Expect(dup.name == L"work 2", "create: duplicate name (any case) is numbered");
  Expect(blank.name == L"Container 4", "create: blank name gets a default");
  Expect(work.colorIndex != home.colorIndex && home.colorIndex != dup.colorIndex,
         "create: neighbouring colours differ");
  Expect(work.sites.empty(), "create: a new container holds no websites");
  Expect(fs::path(store.DataDir(work.id)).parent_path() == dir &&
             store.DataDir(work.id) != store.DataDir(home.id),
         "data dir: own folder, direct child of the profile (CEF requirement)");

  Expect(store.AddSite(work.id, L"https://www.Instagram.com/direct/inbox"),
         "site: add from a full address");
  Expect(store.AddSite(work.id, L"web.whatsapp.com"), "site: add a bare host");
  Expect(store.AddSite(work.id, L"instagram.com"),
         "site: adding a listed site again succeeds");
  Expect(store.Find(work.id)->sites.size() == 2 &&
             store.Find(work.id)->HasSite(L"instagram.com"),
         "site: no duplicates, www and path stripped");
  Expect(!store.AddSite(work.id, L"not a url"), "site: rejects non-sites");
  Expect(!store.AddSite(work.id, L"file:///C:/a.html"), "site: rejects file://");
  Expect(!store.AddSite("pnotthere0", L"a.com"), "site: unknown container");
  Expect(store.AddSite(home.id, L"instagram.com"),
         "site: one website may live in several containers");
  Expect(store.WithSite(L"instagram.com").size() == 2 &&
             store.WithSite(L"web.whatsapp.com").size() == 1 &&
             store.WithSite(L"").empty() && store.WithSite(L"x.org").empty(),
         "WithSite: lists every container holding the host");

  Expect(store.RemoveSite(home.id, L"instagram.com") &&
             !store.Find(home.id)->HasSite(L"instagram.com") &&
             store.Find(work.id)->HasSite(L"instagram.com"),
         "removeSite: only the chosen container loses it");
  Expect(!store.RemoveSite(home.id, L"instagram.com"), "removeSite: unlisted host");

  Expect(store.MoveSite(work.id, home.id, L"web.whatsapp.com") &&
             store.Find(home.id)->HasSite(L"web.whatsapp.com") &&
             !store.Find(work.id)->HasSite(L"web.whatsapp.com"),
         "move: website leaves the source and joins the destination");
  Expect(store.MoveSite(work.id, home.id, L"instagram.com", true) &&
             store.Find(home.id)->HasSite(L"instagram.com") &&
             store.Find(work.id)->HasSite(L"instagram.com"),
         "move: keepInSource copies instead of moving");
  Expect(!store.MoveSite(work.id, work.id, L"instagram.com"),
         "move: same container rejected");
  Expect(!store.MoveSite(work.id, "pnotthere0", L"instagram.com"),
         "move: unknown destination leaves the source alone");
  Expect(store.Find(work.id)->HasSite(L"instagram.com"),
         "move: failed move changes nothing");
  Expect(!store.MoveSite(work.id, home.id, L"never-added.com"),
         "move: host must be in the source");

  Expect(store.NameTaken(L"HOME") && !store.NameTaken(L"Home", home.id),
         "names: ignore case, container does not clash with itself");
  Expect(store.Rename(home.id, L"Personal") &&
             store.Find(home.id)->name == L"Personal",
         "rename: succeeds");
  Expect(store.Rename(home.id, L"Work") &&
             store.Find(home.id)->name == L"Work 3",
         "rename: clash skips numbers that are already taken");
  Expect(!store.Rename(home.id, L"   "), "rename: blank rejected");
  Expect(!store.Rename("pnotthere0", L"x"), "rename: unknown id");

  store.Initialize(dir);
  const IsolatedContainer* reloaded = store.Find(work.id);
  Expect(store.All().size() == 4 && reloaded != nullptr &&
             reloaded->name == L"Work" &&
             reloaded->colorIndex == work.colorIndex &&
             reloaded->HasSite(L"instagram.com"),
         "persistence: containers and their websites survive a restart");
  Expect(store.Find(home.id)->name == L"Work 3" &&
             store.Find(home.id)->sites.size() == 2,
         "persistence: renamed container and its websites survive");

  fs::create_directories(dir / ("isolated-" + work.id) / "Cookies");
  Expect(store.Remove(work.id), "remove: succeeds");
  Expect(!fs::exists(dir / ("isolated-" + work.id)), "remove: data folder deleted");
  Expect(store.Find(work.id) == nullptr && store.All().size() == 3,
         "remove: container forgotten");
  Expect(!store.Remove("pnotthere0"), "remove: unknown id");
  Expect(store.Create(L"Work").name == L"Work",
         "create: a removed container's name is free again");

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
    std::ofstream list(dir / "app" / "isolated_containers.tsv");
    list << "garbage\n"
            "bad id\t1\tn\tx.com\n"
            "pabcdef0123\t2\t\tx.com\n"
            "pabcdef0124\t2\tOK\tok.com https://bad.example.com a/b ok.com\n";
  }
  store.Initialize(dir);
  Expect(store.All().size() == 1 && store.All()[0].id == "pabcdef0124" &&
             store.All()[0].name == L"OK" &&
             store.All()[0].sites.size() == 1 &&
             store.All()[0].sites[0] == L"ok.com",
         "load: corrupt rows skipped, bad and repeated hosts dropped");

  fs::remove_all(dir);
  fs::remove_all(marker);
}

void TestStorageMapping() {
  const fs::path dir = FreshDir("mapping");
  IsolatedContainers& store = IsolatedContainers::Get();
  store.Initialize(dir);
  const IsolatedContainer a = store.Create(L"Work");
  const IsolatedContainer b = store.Create(L"Personal");
  const IsolatedContainer c = store.Create(L"Shop");
  const std::wstring dirA = store.DataDir(a.id);
  const std::wstring dirC = store.DataDir(c.id);
  Expect(dirA != store.DataDir(b.id) && dirA != dirC &&
             store.DataDir(b.id) != dirC,
         "mapping: every container has its own folder");
  Expect(fs::path(dirA).filename() == "isolated-" + a.id &&
             fs::path(dirA).parent_path() == dir,
         "mapping: folder is isolated-<id>, a direct child of the profile root");

  Expect(store.Rename(a.id, L"Renamed") && store.Remove(b.id) &&
             store.AddSite(c.id, L"chatgpt.com"),
         "mapping: rename / remove / add website succeed");
  Expect(store.DataDir(a.id) == dirA && store.DataDir(c.id) == dirC,
         "mapping: renaming or removing others never changes a folder");

  for (int restart = 0; restart < 3; ++restart) {
    store.Initialize(dir);
    Expect(store.All().size() == 2 && store.All()[0].id == a.id &&
               store.All()[1].id == c.id,
           "mapping: same ids, in order, after a restart");
    Expect(store.Find(a.id)->name == L"Renamed" &&
               store.DataDir(a.id) == dirA && store.DataDir(c.id) == dirC,
           "mapping: same id -> same folder after a restart");
  }

  fs::create_directories(dir / ("isolated-" + b.id));
  bool reused = false;
  for (int i = 0; i < 200; ++i) {
    const IsolatedContainer extra = store.Create(L"Extra");
    if (extra.id.empty()) break;
    if (extra.id == b.id || extra.id == a.id || extra.id == c.id) reused = true;
    store.Remove(extra.id);
  }
  Expect(!reused, "mapping: ids are never reused");
  fs::remove_all(dir);
}

void TestDiagnostics() {
  const fs::path dir = FreshDir("diag");
  IsolatedContainers& store = IsolatedContainers::Get();
  store.Initialize(dir);
  const IsolatedContainer saved = store.Create(L"Has data");
  const IsolatedContainer empty = store.Create(L"No data");
  fs::create_directories(dir / ("isolated-" + saved.id) / "Network");
  {
    std::ofstream cookies(dir / ("isolated-" + saved.id) / "Network" / "Cookies",
                          std::ios::binary);
    cookies << "0123456789";
  }
  store.WriteDiagnostics("test-phase");

  std::ifstream in(dir / "app" / "isolation.log", std::ios::binary);
  const std::string log((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
  Expect(log.find("test-phase") != std::string::npos &&
             log.find("profile=") != std::string::npos,
         "diagnostics: phase and profile are recorded");
  const size_t savedAt = log.find(saved.id);
  const size_t emptyAt = log.find(empty.id);
  Expect(savedAt != std::string::npos && emptyAt != std::string::npos,
         "diagnostics: every container is listed");
  Expect(log.find("exists=yes  files=1  bytes=10  cookies=yes", savedAt) !=
             std::string::npos,
         "diagnostics: a stored cookie database is reported with its size");
  Expect(log.find("exists=no  files=0  bytes=0  cookies=no", emptyAt) !=
             std::string::npos,
         "diagnostics: a container with nothing on disk says so");

  store.WriteDiagnostics("second");
  std::ifstream again(dir / "app" / "isolation.log", std::ios::binary);
  const std::string twice((std::istreambuf_iterator<char>(again)),
                          std::istreambuf_iterator<char>());
  Expect(twice.find("test-phase") != std::string::npos &&
             twice.find("second") != std::string::npos,
         "diagnostics: entries are appended");
  {
    std::ofstream big(dir / "app" / "isolation.log", std::ios::binary);
    big << std::string(70000, 'x');
  }
  store.WriteDiagnostics("after-reset");
  Expect(fs::file_size(dir / "app" / "isolation.log") < 4096,
         "diagnostics: the file restarts once it passes 64 KB");

  const fs::path unicode = FreshDir("diag_unicode") / u8"profil\u00e9_\u65e5\u672c";
  fs::create_directories(unicode);
  store.Initialize(unicode);
  store.Create(L"Unicode");
  store.WriteDiagnostics("unicode");
  Expect(fs::exists(unicode / "app" / "isolation.log"),
         "diagnostics: works in a profile folder with non-ASCII characters");
  fs::remove_all(dir);
  fs::remove_all(unicode.parent_path());
}

void TestCookieDomains() {
  using C = IsolatedContainers;
  Expect(C::DomainCoversHost(L".instagram.com", L"instagram.com") &&
             C::DomainCoversHost(L"instagram.com", L"instagram.com") &&
             C::DomainCoversHost(L"WWW.Instagram.com", L"instagram.com"),
         "cookie domain: same site, dot / www / case ignored");
  Expect(C::DomainCoversHost(L".whatsapp.com", L"web.whatsapp.com"),
         "cookie domain: a shared parent-domain cookie belongs to the site");
  Expect(C::DomainCoversHost(L"accounts.google.com", L"google.com") &&
             C::DomainCoversHost(L".mail.google.com", L"google.com"),
         "cookie domain: a subdomain's cookie belongs to the site");
  Expect(!C::DomainCoversHost(L"evilgoogle.com", L"google.com") &&
             !C::DomainCoversHost(L"google.com", L"evilgoogle.com") &&
             !C::DomainCoversHost(L"other.org", L"google.com"),
         "cookie domain: only whole labels match");
  Expect(!C::DomainCoversHost(L"", L"google.com") &&
             !C::DomainCoversHost(L".", L"google.com") &&
             !C::DomainCoversHost(L"google.com", L""),
         "cookie domain: empty input never matches");
  Expect(C::HostFromUserText(L" Instagram.com ") == L"instagram.com" &&
             C::HostFromUserText(L"https://www.X.org/a?b").compare(L"x.org") == 0 &&
             C::HostFromUserText(L"not a url").empty() &&
             C::HostFromUserText(L"   ").empty(),
         "host from user text: bare hosts and addresses");
}

void TestLimits() {
  const fs::path dir = FreshDir("limits");
  IsolatedContainers& store = IsolatedContainers::Get();
  store.Initialize(dir);
  const IsolatedContainer box = store.Create(L"Box");
  bool all = true;
  for (size_t i = 0; i < IsolatedContainers::kMaxSitesPerContainer; ++i) {
    all = store.AddSite(box.id, L"site" + std::to_wstring(i) + L".com") && all;
  }
  Expect(all, "limits: a container can hold the maximum number of sites");
  Expect(!store.AddSite(box.id, L"one-too-many.com") &&
             store.Find(box.id)->sites.size() ==
                 IsolatedContainers::kMaxSitesPerContainer,
         "limits: one website too many is refused");
  fs::remove_all(dir);
}

void TestMigration() {
  const fs::path dir = FreshDir("migrate");
  fs::create_directories(dir / "parallel" / "pabcdef0124" / "Cookies");
  fs::create_directories(dir / "isolated" / "pabcdef0125" / "Cookies");
  fs::create_directories(dir / "isolated" / "notasession");
  {
    std::ofstream list(dir / "parallel_sessions.tsv");
    list << "pabcdef0124\t2\thttps://ok.com\tok.com 2\n"
            "pabcdef0125\t3\thttps://ok.com\tok.com 3\n";
  }
  {
    std::ofstream list(dir / "isolated_sessions.tsv");
    list << "pabcdef0126\t4\thttps://example.com\tok.com 2\n";
  }
  IsolatedContainers& store = IsolatedContainers::Get();
  store.Initialize(dir);

  const IsolatedContainer* first = store.Find("pabcdef0124");
  const IsolatedContainer* second = store.Find("pabcdef0125");
  const IsolatedContainer* third = store.Find("pabcdef0126");
  Expect(store.All().size() == 3 && first && second && third,
         "migrate: every old session becomes a container with the same id");
  Expect(first->HasSite(L"ok.com") && first->colorIndex == 2 &&
             first->sites.size() == 1 && third->HasSite(L"example.com") &&
             third->colorIndex == 4 && second->colorIndex == 3,
         "migrate: colour and website are kept");
  Expect(first->name != third->name && first->name != second->name &&
             second->name != third->name &&
             (first->name == L"ok.com 2" || third->name == L"ok.com 2") &&
             second->name == L"ok.com 3",
         "migrate: container names are unique across all sites");
  Expect(fs::exists(dir / "isolated-pabcdef0124" / "Cookies") &&
             fs::exists(dir / "isolated-pabcdef0125" / "Cookies"),
         "migrate: data folders move to their new place, not lost");
  Expect(!fs::exists(dir / "parallel"), "migrate: empty old folder removed");
  Expect(fs::exists(dir / "isolated" / "notasession"),
         "migrate: unrelated folders are never touched");
  Expect(fs::exists(dir / "app" / "isolated_containers.tsv") &&
             !fs::exists(dir / "parallel_sessions.tsv") &&
             !fs::exists(dir / "isolated_sessions.tsv") &&
             !fs::exists(dir / "app" / "isolated_sessions.tsv") &&
             fs::exists(dir / "app" / "isolated_sessions.tsv.migrated"),
         "migrate: old manifests are retired, one backup copy is kept");

  store.Initialize(dir);
  Expect(store.All().size() == 3 && store.Find("pabcdef0124")->sites.size() == 1,
         "migrate: running again changes nothing");

  Expect(store.Rename("pabcdef0124", L"Shop") &&
             store.AddSite("pabcdef0124", L"b.com"),
         "migrate: containers can be edited afterwards");
  {
    std::ofstream list(dir / "app" / "isolated_sessions.tsv");
    list << "pabcdef0124\t2\thttps://ok.com\tok.com 2\n";
  }
  store.Initialize(dir);
  Expect(store.Find("pabcdef0124")->name == L"Shop" &&
             store.Find("pabcdef0124")->HasSite(L"b.com") &&
             store.All().size() == 3,
         "migrate: a leftover legacy row never overwrites a changed container");
  fs::remove_all(dir);
}

}  // namespace

int main() {
  // std::filesystem keeps its own conversion locale. Set it explicitly:
  // the Ubuntu CI runner uses UTF-8 paths, including the Unicode-path test.
  std::locale::global(std::locale("C.UTF-8"));
  TestProfileStorage();
  TestAddressParsing();
  TestIds();
  TestNames();
  TestContainers();
  TestStorageMapping();
  TestDiagnostics();
  TestCookieDomains();
  TestLimits();
  TestMigration();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "All isolated-container tests passed\n";
  return 0;
}