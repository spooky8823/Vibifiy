# Vibrium

Vibrium is an open-source desktop web browser built in C++ and Rust. The project focuses on a customizable browsing experience, privacy controls, ad blocking, and isolated browsing features.

## Current development

Vibrium is actively developed in this repository. Its build workflow compiles the browser on Windows and publishes a rolling snapshot release after successful builds.

## Highlights

- Desktop browser interface with tab and split-screen workflows.
- Integrated privacy and ad-blocking components.
- Rust-based ad-blocking engine with native C++ integration.
- Browser settings for appearance, profiles, and browsing controls.
- Automated native and Rust test suites in GitHub Actions.

## Downloads

The latest rolling build is published as **Vibrium latest build** in the repository releases. Download the ZIP, extract it, and run the browser executable from the extracted folder.

[Download latest release](https://github.com/spooky8823/Vibifiy/releases/tag/vibrium-latest) · [Browse Vibrium source](https://github.com/spooky8823/Vibifiy/tree/main/Vibrium)

## Build

The Windows build uses CMake, the pinned Chromium Embedded Framework distribution, and the Rust workspace under `rust/`. See `.github/workflows/vibrium.yml` for the automated build and test process.
