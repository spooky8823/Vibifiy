#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>
#include "profile_storage.h"

namespace vibrium::Theme {
inline constexpr COLORREF kDefaultAccent = RGB(0, 120, 215);
inline COLORREF accent = kDefaultAccent;
inline bool manual = false;
inline std::filesystem::path profileDirectory;
// "Tint the interface": panels and backgrounds take a dark shade of the accent
// instead of neutral black/grey. Pages register a hook that recomputes their
// palette; it runs whenever the accent or this option changes.
inline bool tintUi = false;
inline std::vector<void (*)()> paletteHooks;
inline void NotifyPaletteChanged() {
  for (void (*hook)() : paletteHooks) hook();
}
inline bool TintUi() { return tintUi; }

inline bool IsSystemDark() {
  HKEY key = nullptr;
  DWORD value = 1, size = sizeof(value), type = 0;
  if (RegOpenKeyExW(HKEY_CURRENT_USER,
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
      0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
    const LONG result = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr,
        &type, reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    if (result == ERROR_SUCCESS && type == REG_DWORD) return value == 0;
  }
  const COLORREF window = GetSysColor(COLOR_WINDOW);
  return (GetRValue(window) + GetGValue(window) + GetBValue(window)) < 384;
}
inline COLORREF Surface() { return IsSystemDark() ? RGB(0,0,0) : RGB(245,245,245); }
inline COLORREF Panel() { return IsSystemDark() ? RGB(18,18,18) : RGB(232,232,232); }
inline COLORREF RaisedPanel() { return IsSystemDark() ? RGB(30,30,30) : RGB(255,255,255); }
inline COLORREF Text() { return IsSystemDark() ? RGB(245,245,245) : RGB(28,28,28); }
inline COLORREF MutedText() { return IsSystemDark() ? RGB(165,165,165) : RGB(105,105,105); }
inline COLORREF Accent() { return accent; }
inline bool IsManual() { return manual; }

inline void SetProfileDirectory(const std::filesystem::path& directory) {
  profileDirectory = directory;
}
inline COLORREF ProfileDefaultAccent() {
  // Browser profiles retain a stable default. System light/dark detection is
  // used by the profile picker only, never to alter browser appearance.
  return kDefaultAccent;
}
inline std::filesystem::path ProfileThemeFile() {
  if (profileDirectory.empty()) return {};
  const ProfileStorage storage(profileDirectory);
  std::error_code ec;
  std::filesystem::create_directories(storage.Appearance(), ec);

  // One-time migration from the previous profile-root location.
  const auto legacy = profileDirectory / L"theme.ini";
  const auto current = storage.ThemeFile();
  if (!std::filesystem::exists(current, ec) &&
      std::filesystem::exists(legacy, ec)) {
    std::filesystem::rename(legacy, current, ec);
  }
  return current;
}
inline void SetAccent(COLORREF color) {
  accent = color; manual = true;
  NotifyPaletteChanged();
  const auto file = ProfileThemeFile();
  if (!file.empty()) {
    WritePrivateProfileStringW(L"Appearance", L"Accent", std::to_wstring(static_cast<DWORD>(color)).c_str(), file.c_str());
    WritePrivateProfileStringW(L"Appearance", L"HasAccent", L"1", file.c_str());
    return;
  }
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0,
      nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    DWORD value = static_cast<DWORD>(color);
    RegSetValueExW(key, L"Accent", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
  }
}
inline void ResetAccent() {
  accent = ProfileDefaultAccent(); manual = false;
  NotifyPaletteChanged();
  const auto file = ProfileThemeFile();
  if (!file.empty()) {
    WritePrivateProfileStringW(L"Appearance", L"HasAccent", L"0", file.c_str());
    return;
  }
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
    RegDeleteValueW(key, L"Accent"); RegCloseKey(key);
  }
}
inline void SetTintUi(bool on) {
  tintUi = on;
  NotifyPaletteChanged();
  const auto file = ProfileThemeFile();
  if (!file.empty()) {
    WritePrivateProfileStringW(L"Appearance", L"TintUi", on ? L"1" : L"0", file.c_str());
    return;
  }
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0,
      nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    DWORD value = on ? 1 : 0;
    RegSetValueExW(key, L"TintUi", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
  }
}
inline void LoadImpl() {
  tintUi = false;
  {
    const auto file = ProfileThemeFile();
    if (!file.empty()) {
      tintUi = GetPrivateProfileIntW(L"Appearance", L"TintUi", 0, file.c_str()) != 0;
    } else {
      HKEY key = nullptr;
      DWORD value = 0, size = sizeof(value), type = 0;
      if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"TintUi", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) == ERROR_SUCCESS && type == REG_DWORD) {
          tintUi = value != 0;
        }
        RegCloseKey(key);
      }
    }
  }
  const auto file = ProfileThemeFile();
  if (!file.empty()) {
    manual = GetPrivateProfileIntW(L"Appearance", L"HasAccent", 0, file.c_str()) != 0;
    accent = manual ? static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"Accent", static_cast<UINT>(ProfileDefaultAccent()), file.c_str())) : ProfileDefaultAccent();
    return;
  }
  HKEY key = nullptr;
  DWORD value = 0, size = sizeof(value), type = 0;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
    if (RegQueryValueExW(key, L"Accent", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) == ERROR_SUCCESS && type == REG_DWORD) {
      accent = static_cast<COLORREF>(value); manual = true; RegCloseKey(key); return;
    }
    RegCloseKey(key);
  }
  accent = ProfileDefaultAccent(); manual = false;
}
inline void Load() {
  LoadImpl();
  NotifyPaletteChanged();
}
inline COLORREF Mix(COLORREF a, COLORREF b, int amount) {
  const int inv = 100 - amount;
  return RGB((GetRValue(a)*inv + GetRValue(b)*amount)/100,
             (GetGValue(a)*inv + GetGValue(b)*amount)/100,
             (GetBValue(a)*inv + GetBValue(b)*amount)/100);
}
// `base` (a neutral dark) with a share of a darkened accent mixed in when the
// interface tint is on; `base` itself otherwise.
inline COLORREF Tinted(COLORREF base, int percent) {
  if (!tintUi) return base;
  return Mix(base, Mix(accent, RGB(0, 0, 0), 35), percent);
}
}