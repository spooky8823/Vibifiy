#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>
#include "profile_storage.h"

namespace vibrium::Theme {
inline constexpr COLORREF kDefaultAccent = RGB(0, 120, 215);
inline COLORREF accent = kDefaultAccent;
inline bool manual = false;
inline std::filesystem::path profileDirectory;
// The interface is always tinted by the accent: dark shades of it in dark mode,
// pale shades in light mode. Pages register a hook that recomputes their
// palette; it runs whenever the accent or the mode changes.
inline bool tintUi = true;
// 0 = follow Windows, 1 = dark, 2 = light.
inline int themeMode = 1;
// 1..100 user-controlled tint strength across the UI.
inline int tintStrength = 35;
inline bool systemDark = true;  // cached; see RefreshSystemTheme()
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
inline void RefreshSystemTheme() { systemDark = IsSystemDark(); }
inline bool IsLight() { return themeMode == 2 || (themeMode == 0 && !systemDark); }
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
inline void SetThemeMode(int mode) {
  themeMode = mode < 0 || mode > 2 ? 1 : mode;
  RefreshSystemTheme();
  NotifyPaletteChanged();
  const auto file = ProfileThemeFile();
  if (!file.empty()) {
    WritePrivateProfileStringW(L"Appearance", L"Mode", std::to_wstring(themeMode).c_str(), file.c_str());
    return;
  }
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0,
      nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    DWORD value = static_cast<DWORD>(themeMode);
    RegSetValueExW(key, L"Mode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
  }
}
inline void ApplyTintStrengthLive(int strength) {
  tintStrength = std::clamp(strength, 1, 100);
  NotifyPaletteChanged();
}
inline void SetTintStrength(int strength) {
  tintStrength = std::clamp(strength, 1, 100);
  NotifyPaletteChanged();
  const auto file = ProfileThemeFile();
  if (!file.empty()) {
    WritePrivateProfileStringW(L"Appearance", L"TintStrength", std::to_wstring(tintStrength).c_str(), file.c_str());
    return;
  }
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0,
      nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    DWORD value = static_cast<DWORD>(tintStrength);
    RegSetValueExW(key, L"TintStrength", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
  }
}
inline void LoadImpl() {
  themeMode = 1;
  tintStrength = 35;
  {
    const auto file = ProfileThemeFile();
    if (!file.empty()) {
      themeMode = static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"Mode", 1, file.c_str()));
      tintStrength = static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"TintStrength", 35, file.c_str()));
    } else {
      HKEY key = nullptr;
      DWORD value = 1, size = sizeof(value), type = 0;
      if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Vibrium\\Appearance", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"Mode", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) == ERROR_SUCCESS && type == REG_DWORD) {
          themeMode = static_cast<int>(value);
        }
        value = 35;
        size = sizeof(value);
        type = 0;
        if (RegQueryValueExW(key, L"TintStrength", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) == ERROR_SUCCESS && type == REG_DWORD) {
          tintStrength = static_cast<int>(value);
        }
        RegCloseKey(key);
      }
    }
    if (themeMode < 0 || themeMode > 2) themeMode = 1;
    tintStrength = std::clamp(tintStrength, 1, 100);
    RefreshSystemTheme();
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
// The light-mode counterpart of the neutral dark shades used across the UI.
inline COLORREF LightOf(COLORREF dark) {
  switch (GetRValue(dark)) {
    case 10: return RGB(228, 228, 232);
    case 14: return RGB(224, 224, 228);
    case 18: return RGB(230, 230, 234);  // page background
    case 27: return RGB(240, 240, 244);  // cards
    case 35: return RGB(235, 235, 240);
    case 43: return RGB(228, 228, 234);
    case 48: return RGB(214, 214, 220);
    case 52: return RGB(206, 206, 214);
    case 58: return RGB(198, 198, 208);
    case 68: return RGB(190, 190, 200);
    case 72: return RGB(182, 182, 194);
    default: {
      const int l = (GetRValue(dark) + GetGValue(dark) + GetBValue(dark)) / 3;
      const int v = std::clamp(245 - l / 3, 145, 245);
      return RGB(v, v, v);
    }
  }
}
// Light surfaces keep the accent's hue but stay bright and clean. Mixing a
// dark accent into grey (the old way) looked muddy. `amount` is 0..92.
inline COLORREF PastelOf(COLORREF acc, COLORREF lightBase, int amount) {
  const double r = GetRValue(acc) / 255.0, g = GetGValue(acc) / 255.0,
               b = GetBValue(acc) / 255.0;
  const double hi = std::max({r, g, b}), lo = std::min({r, g, b}), d = hi - lo;
  double h = 0, s = 0;
  if (d > 0.02) {  // greys stay grey
    s = std::max(d / (1 - std::abs(hi + lo - 1)), 0.80);
    if (hi == r) h = std::fmod((g - b) / d + 6, 6.0);
    else if (hi == g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
  }
  // Darker neutral bases (hover, borders) stay a step darker than the page.
  const double depth = std::max(0, 245 - GetRValue(lightBase)) / 255.0;
  const double l = 0.98 - depth * 0.6 - amount * 0.0018;
  const double c = (1 - std::abs(2 * l - 1)) * s;
  const double x = c * (1 - std::abs(std::fmod(h, 2.0) - 1));
  const double m = l - c / 2;
  const double rgb[6][3] = {{c, x, 0}, {x, c, 0}, {0, c, x},
                            {0, x, c}, {x, 0, c}, {c, 0, x}};
  const double* p = rgb[static_cast<int>(h) % 6];
  auto byte = [m](double v) { return static_cast<int>((v + m) * 255 + 0.5); };
  return RGB(byte(p[0]), byte(p[1]), byte(p[2]));
}
// `base` is a neutral dark shade. Dark mode: it with a share of a darkened
// accent mixed in. Light mode: its light counterpart mixed with a lightened
// accent scaled by `strength` (1..100).
inline COLORREF TintedForStrength(COLORREF acc, COLORREF base, int percent, int strength) {
  const int s = std::clamp(strength, 1, 100);
  const int scaled = std::clamp(percent * s / 30, 1, 92);
  if (!IsLight()) return Mix(base, Mix(acc, RGB(0, 0, 0), 35), scaled);
  return PastelOf(acc, LightOf(base), scaled);
}
inline COLORREF TintedFor(COLORREF acc, COLORREF base, int percent) {
  return TintedForStrength(acc, base, percent, tintStrength);
}
inline COLORREF Tinted(COLORREF base, int percent) { return TintedFor(accent, base, percent); }
inline COLORREF TextColor() { return IsLight() ? RGB(28, 26, 38) : RGB(241, 237, 250); }
inline COLORREF MutedColor() { return IsLight() ? RGB(98, 94, 116) : RGB(157, 148, 177); }
}