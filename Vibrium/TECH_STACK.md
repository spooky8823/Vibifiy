# Vibrium Tech Stack

Vibrium is a Windows desktop browser built on the **Chromium Embedded Framework (CEF)**.
It is not a Chromium fork: Chromium is consumed as a pinned CEF binary distribution,
and all browser UI and features are written in C++ on top of the CEF API.

Exact versions live in the pin files named below. This page describes what the code
does today; update it when a pin or a major dependency changes.

## Core

| Component | Technology | Purpose |
|---|---|---|
| Browser engine | Chromium via CEF (`154.0.34`, Chromium 154) | Rendering, networking, V8, multi-process model. Pinned in `cef-version.txt` |
| HTML / CSS engine | Blink (inside CEF) | Page parsing, layout and rendering |
| JavaScript engine | V8 (inside CEF) | Runs website JavaScript |
| Application language | C++20 | Browser shell, tabs, profiles, settings, downloads, history, passwords, updater |
| Secondary language | Rust (toolchain `1.99.1`, edition 2024) | Ad-blocking engine wrapper (`vibrium-adblock`) |
| Platform | Windows x64 | Win32 / GDI / GDI+ native UI, DWM theming |
| Build system | CMake 3.21+ with MSVC (static CRT, `/MT`) | Builds `vibrium.exe` and `vibrium_updater.exe`; Cargo builds the Rust library |

## User interface

| Component | Technology | Purpose |
|---|---|---|
| Window, tab strip, dialogs, menus | Native Win32 + GDI/GDI+ (`c++/`) | Custom-drawn, accent-tinted browser chrome |
| Settings, history, downloads, passwords pages | Native pages rendered in C++ (`c++/settings/`, `native_page.*`) | Per-section settings UI |
| New tab page | Plain HTML, CSS and JavaScript (`html/`, `css/`, `js/`) | Search, shortcuts, folders, clocks, gauges, backgrounds |
| Theming | Per-profile accent and light/dark settings | Independent of the Windows system theme |

## Privacy and security

| Component | Technology | Purpose |
|---|---|---|
| Ad and tracker blocking | [Brave adblock-rust](https://github.com/brave/adblock-rust) (vendored, MPL-2.0) behind a C ABI | Network and cosmetic filtering. Wrapper crate: `rust/vibrium-adblock` |
| FFI | `cbindgen`-generated C header, Rust `staticlib` | Links the Rust engine into the C++ browser |
| Filter lists | EasyList, EasyPrivacy, uBlock Origin lists, HaGeZi Light | Downloaded at run time to `%LOCALAPPDATA%\Vibrium\filters`. Catalog in `c++/adblock/filter_list_catalog.h`; first-party baseline in `filters/` |
| Scriptlets | uBlock Origin scriptlets (GPL-3.0-or-later) converted to `resources.json` | Neutralises ad logic before it runs. Source commit pinned in `ubo-resources-version.txt` |
| Cosmetic filtering | In-page content script (`c++/adblock/cosmetic_content.js`) | Procedural filters and generic selectors |
| Profiles and isolation | CEF request contexts, per-profile and per-container storage folders | Separate profiles and isolated site-data containers |
| Password storage | Windows DPAPI (`CryptProtectData`) | Vault is encrypted to the user's Windows account |
| Privacy signals | Do Not Track, Global Privacy Control | Configurable in Settings |

## Media

| Component | Technology | Purpose |
|---|---|---|
| Codecs | Third-party CEF build with `proprietary_codecs=true`, `ffmpeg_branding=Chrome` | H.264 / AAC playback for streaming sites. Archive verified in CI by pinned SHA1 and SHA256. See `THIRD_PARTY_NOTICES.md` for the patent-licence caveat |

## Updates

| Component | Technology | Purpose |
|---|---|---|
| Updater | `vibrium_updater.exe` (C++, WinHTTP, bcrypt) | Waits for the browser to exit, downloads the latest CI build, swaps files, relaunches |
| Distribution | GitHub Actions build snapshots | Unsigned CI builds. No installer or code signing yet |

## Testing and CI

| Component | Technology | Purpose |
|---|---|---|
| Rust tests | `cargo test --workspace --locked` (Ubuntu) | Ad-block wrapper and FFI |
| Native C++ tests | g++ under AddressSanitizer/UBSan and ThreadSanitizer (Ubuntu), plus an MSVC static-CRT run (Windows) | Engine owner, request policy, isolated containers |
| Content-script tests | Node.js `node --test` with jsdom (dev only) | Cosmetic filtering against a simulated DOM |
| Test data | JSON case files in `tests/adblock`, `tests/privacy`, `tests/performance` | Filter, privacy and benchmark cases |
| Release pipeline | GitHub Actions (`.github/workflows/vibrium.yml`) | Verifies CEF hash and Rust pin, builds on `windows-latest`, runs tests, keeps `.pdb` symbols for crash analysis. Third-party actions pinned to commit SHAs |
| Helper scripts | Python and Node (`tools/`) | Fetch filter lists, embed the cosmetic script, build scriptlet resources |

## Not part of the stack

Earlier versions of this file listed technologies Vibrium does not use:
Chromium Views, WebUI, TypeScript, and GN + Ninja (it is a CEF app built with CMake,
not a Chromium source build). Chromium extension support and signed installers are
not implemented.

## Licensing

Vibrium bundles components under several licenses (CEF/Chromium BSD-3-Clause,
adblock-rust MPL-2.0, uBlock Origin scriptlets GPL-3.0-or-later). See
`THIRD_PARTY_NOTICES.md`.