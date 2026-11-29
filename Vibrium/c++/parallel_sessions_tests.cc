// Copyright 2026 The Vibrium Authors
// SPDX-License-Identifier: MPL-2.0
//
// Tests for the Parallel-session store (c++/parallel_sessions.h): address
// parsing, the new tab page's request encoding, persistence, deletion and the
// guards against untrusted input.

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "parallel_sessions.h"

namespace {

using vibrium::ParallelSession;
using vibrium::ParallelSessions;

int failures = 0;

void Expect(bool condition, const char* description) {
  if (condition) {
    std::cout << "[PASS] " << description << '\n';
  } else {
    std::cerr << "[FAIL] " << description << '\n';
    ++failures;
  }
}

void TestAddressParsing() {
  Expect(ParallelSessions::HostOf(L"https://www.Example.com:8080/a?b#c") ==
             L"example.com",
         "host: lower-cased, www and port removed");
  Expect(ParallelSessions::HostOf(L"http://user:pw@sub.site.org/x") ==
             L"sub.site.org",
         "host: user:password@ is ignored");
  Expect(ParallelSessions::HostOf(L"https://[::1]:3000/") == L"[::1]",
         "host: IPv6 literal");
  Expect(ParallelSessions::HostOf(L"file:///C:/a.html").empty(),
         "host: file:// is not a site");
  Expect(ParallelSessions::HostOf(L"vibrium://parallel/menu").empty(),
         "host: internal scheme is not a site");
  Expect(ParallelSessions::HostOf(L"https://not a url").empty(),
         "host: spaces are rejected");
  Expect(ParallelSessions::OriginOf(L"https://user@Web.WhatsApp.com/chat?x=1") ==
             L"https://web.whatsapp.com",
         "origin: scheme + host, no path or user");
  Expect(ParallelSessions::NormalizeSiteUrl(L"  instagram.com ") ==
             L"https://instagram.com",
         "normalize: adds https://");
  Expect(ParallelSessions::NormalizeSiteUrl(L"http://a.b") == L"http://a.b",
         "normalize: keeps an existing scheme");
}

void TestRequestDecoding() {
  Expect(ParallelSessions::PercentDecode(
             L"https%3A%2F%2Fa.com%2Fp%3Fq%3D1%26r%3D2") ==
             L"https://a.com/p?q=1&r=2",
         "decode: encodeURIComponent output");
  Expect(ParallelSessions::PercentDecode(L"https%3A%2F%2Fa.com%2F%C3%A9") ==
             std::wstring(L"https://a.com/") + wchar_t(0xE9),
         "decode: UTF-8 sequences");
  Expect(ParallelSessions::PercentDecode(L"100%") == L"100%",
         "decode: trailing % is kept");
  Expect(ParallelSessions::PercentDecode(L"%zz") == L"%zz",
         "decode: bad escape is kept");
}

void TestIds() {
  Expect(ParallelSessions::ValidId("p0123456789"), "id: valid");
  Expect(!ParallelSessions::ValidId("../../etc"), "id: path traversal");
  Expect(!ParallelSessions::ValidId("p"), "id: too short");
  Expect(!ParallelSessions::ValidId("pABCDEFG"), "id: upper case");
  Expect(!ParallelSessions::ValidId("p12/34567"), "id: separator");
}

void TestStore() {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() /
                       ("vibrium_parallel_tests_" + std::to_string(getpid()));
  const fs::path marker = dir.parent_path() /
                          ("vibrium_parallel_marker_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::remove_all(marker);
  fs::create_directories(dir);
  fs::create_directories(marker);

  ParallelSessions& store = ParallelSessions::Get();
  store.Initialize(dir);
  Expect(store.All().empty(), "store: starts empty");
  Expect(store.Create(L"not a url").id.empty(), "create: rejects non-sites");

  const ParallelSession a = store.Create(L"https://www.instagram.com/direct/inbox");
  const ParallelSession b = store.Create(L"https://instagram.com/");
  const ParallelSession c = store.Create(L"web.whatsapp.com");
  Expect(!a.id.empty() && a.id != b.id && b.id != c.id, "create: unique ids");
  Expect(a.name == L"instagram.com 2" && b.name == L"instagram.com 3",
         "create: numbering starts at 2 per site");
  Expect(c.name == L"web.whatsapp.com 2", "create: numbering is per site");
  Expect(store.ForHost(L"instagram.com").size() == 2, "ForHost: groups by site");
  Expect(store.ForHost(L"").empty(), "ForHost: empty host");
  Expect(a.colorIndex != b.colorIndex, "create: neighbouring colours differ");
  Expect(store.DataDir(a.id).find(L"parallel") != std::wstring::npos,
         "data dir is under <profile>/parallel");

  store.Initialize(dir);  // simulate a restart
  const ParallelSession* reloaded = store.Find(b.id);
  Expect(store.All().size() == 3 && reloaded != nullptr &&
             reloaded->name == b.name && reloaded->colorIndex == b.colorIndex,
         "persistence: sessions survive a restart");

  fs::create_directories(dir / "parallel" / a.id / "Cookies");
  Expect(store.Remove(a.id), "remove: succeeds");
  Expect(!fs::exists(dir / "parallel" / a.id), "remove: data folder deleted");
  Expect(store.Find(a.id) == nullptr && store.All().size() == 2,
         "remove: session forgotten");
  Expect(!store.Remove("pnotthere0"), "remove: unknown id");
  Expect(store.Create(L"https://instagram.com").name == L"instagram.com 4",
         "create: never reuses a taken name");

  // A folder that could not be deleted is finished at the next start, and an
  // untrusted id in the pending list must never be turned into a path.
  fs::create_directories(dir / "parallel" / "pdeadbeef01" / "x");
  {
    std::ofstream list(dir / "parallel_deleted.txt");
    list << "pdeadbeef01\n../../evil\n";
  }
  store.Initialize(dir);
  Expect(!fs::exists(dir / "parallel" / "pdeadbeef01"),
         "purge: pending deletion completed");
  Expect(fs::exists(marker), "purge: traversal id ignored");
  Expect(!fs::exists(dir / "parallel_deleted.txt"), "purge: list cleared");

  {
    std::ofstream list(dir / "parallel_sessions.tsv");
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

}  // namespace

int main() {
  TestAddressParsing();
  TestRequestDecoding();
  TestIds();
  TestStore();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "All Parallel-session tests passed\n";
  return 0;
}