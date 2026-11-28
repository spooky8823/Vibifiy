// Memory profile for Vibrium: decides how aggressively the browser trades
// background resources for lower RAM use. Header-only, Win32 only (no CEF
// dependency) so both the CEF app class and the window code can share it.
//
// Profiles
//   kStandard  machines with more than ~8 GB of RAM. Keeps Chromium's full
//              process isolation; only trims background services.
//   kLowMemory machines with ~8 GB of RAM or less. Additionally shares
//              renderer processes and relaxes site isolation (a deliberate
//              security/memory trade-off for low-end devices).
//
// Override on the command line (any case):
//   --vibrium-memory-profile=low        force kLowMemory
//   --vibrium-memory-profile=standard   force kStandard (full isolation)
//
// Nothing here changes how the browser looks.
#ifndef VIBRIUM_MEMORY_PROFILE_H_
#define VIBRIUM_MEMORY_PROFILE_H_

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cwctype>
#include <string>

namespace vibrium {

enum class MemoryProfile { kStandard, kLowMemory };

namespace memory_profile_internal {

// Machines report slightly under their nominal RAM (an "8 GB" laptop shows
// about 7.4-7.9 GB usable), so the low-memory threshold sits a little above
// 8 GB.
inline constexpr ULONGLONG kLowMemoryThresholdMb = 8704;

inline std::wstring Lower(std::wstring text) {
  for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
  return text;
}

// Returns the value of --vibrium-memory-profile=<value>, or empty.
inline std::wstring ProfileOverride() {
  const std::wstring commandLine = Lower(GetCommandLineW());
  const std::wstring key = L"--vibrium-memory-profile=";
  const size_t at = commandLine.find(key);
  if (at == std::wstring::npos) return L"";
  size_t begin = at + key.size();
  size_t end = commandLine.find_first_of(L" \t\"", begin);
  if (end == std::wstring::npos) end = commandLine.size();
  return commandLine.substr(begin, end - begin);
}

}  // namespace memory_profile_internal

// Installed physical memory in MB (0 if it cannot be read).
inline ULONGLONG TotalPhysicalMemoryMb() {
  MEMORYSTATUSEX status{};
  status.dwLength = sizeof(status);
  if (!GlobalMemoryStatusEx(&status)) return 0;
  return status.ullTotalPhys / (1024ULL * 1024ULL);
}

// Current system-wide memory load, 0-100 (0 if it cannot be read).
inline int SystemMemoryLoadPercent() {
  MEMORYSTATUSEX status{};
  status.dwLength = sizeof(status);
  if (!GlobalMemoryStatusEx(&status)) return 0;
  return static_cast<int>(status.dwMemoryLoad);
}

// Chosen once per process (the CEF switches are fixed at start-up anyway).
inline MemoryProfile CurrentMemoryProfile() {
  static const MemoryProfile profile = [] {
    const std::wstring forced = memory_profile_internal::ProfileOverride();
    if (forced == L"low") return MemoryProfile::kLowMemory;
    if (forced == L"standard") return MemoryProfile::kStandard;
    const ULONGLONG totalMb = TotalPhysicalMemoryMb();
    if (totalMb != 0 &&
        totalMb <= memory_profile_internal::kLowMemoryThresholdMb) {
      return MemoryProfile::kLowMemory;
    }
    return MemoryProfile::kStandard;
  }();
  return profile;
}

// How long a background tab may sit unused before its page is released.
// (The tab keeps its title and URL and reloads when selected again.)
// Tabs that play audio or have a download running are never unloaded; that
// check lives in the caller.
//
// 10 minutes is the ceiling on every machine, so switching away from a tab
// for a while never costs a reload. Only when the whole system is nearly out
// of memory (90% or more in use) is it shortened, and never below 5 minutes.
inline ULONGLONG UnloadTimeoutMs() {
  constexpr ULONGLONG kMinute = 60ULL * 1000ULL;
  ULONGLONG timeout = 10 * kMinute;
  if (SystemMemoryLoadPercent() >= 90) timeout = 5 * kMinute;
  return timeout;
}

}  // namespace vibrium

#endif  // VIBRIUM_MEMORY_PROFILE_H_