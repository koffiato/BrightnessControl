# BrightnessControl

A lightweight, native Windows 11 system tray DDC/CI monitor brightness controller written in **C++23** using a **vanilla CMake** build system and zero third-party dependencies.

## Features

- **Native Windows 11 Fluent Flyout**: Borderless acrylic backdrop (`DWMSBT_TRANSIENTWINDOW`), rounded corners (`DWMWCP_ROUND`), and an ultra-lightweight 32bpp premultiplied GDI + `DrawThemeTextEx` renderer (`Segoe UI Variable Text` & `Segoe Fluent Icons`) that keeps idle memory usage minimal.
- **Live System Theme & Accent**: Automatically adapts to Windows 11 Light/Dark mode (`AppsUseLightTheme`, `SystemUsesLightTheme`) and the user's Fluent `AccentPalette`, including dark-mode tray context menus and a dynamically rendered Per-Monitor DPI V2 monochrome sun tray icon.
- **DDC/CI Hardware Control**: Enumerates displays via `EnumDisplayMonitors`, resolves EDID friendly names with `QueryDisplayConfig`, and controls brightness via DXVA2 (`GetMonitorBrightness`/`SetMonitorBrightness`) with automatic low-level VCP `0x10` fallback.
- **Smooth Async Worker**: Dedicated `std::jthread` worker owns physical monitor handles and coalesces/throttles rapid slider drags (~40 ms) so I2C communication stays responsive without flooding monitors.
- **Multi-Monitor Support**: Independent sliders per display plus a **Link Displays** toggle button when 2 or more DDC/CI-capable monitors are present.
- **Native Single-File Installer**: `BrightnessControlSetup.exe` embeds `BrightnessControl.exe` in a standalone static-CRT C++23 executable with a Windows 11 Mica Fluent UI, `Uninstall.exe`, Start Menu/Desktop shortcuts, and Windows Installed Apps registration.

## Requirements

- Windows 11 (SDK `10.0.26100.0` or compatible Windows 11 SDK)
- Visual Studio 2022 / Build Tools (`MSVC 19.44+` with C++23 support)
- CMake `3.28+`

## Build & Test

```powershell
# Configure
cmake --preset vs2022

# Build (Release or Debug)
cmake --build --preset release
cmake --build --preset debug

# Run unit tests
ctest --preset release
ctest --preset debug
```

Outputs:
- Standalone installer: `build\Release\BrightnessControlSetup.exe`
- Portable application binary: `build\Release\BrightnessControl.exe`

## Installer

Run `BrightnessControlSetup.exe` for the interactive Windows 11 Mica installer (installs per-user to `%LOCALAPPDATA%\Programs\BrightnessControl` with no UAC prompt, writes `Uninstall.exe`, registers with **Settings -> Apps -> Installed Apps**, and optionally creates shortcuts and enables **Start with Windows**).

Supported CLI flags for `BrightnessControlSetup.exe` (and `Uninstall.exe`):
- `--silent` or `/S`: Unattended install or uninstall without showing a window
- `--uninstall`: Run in uninstall mode
- `--dir <path>`: Custom installation directory
- `--no-autostart`: Do not enable Start with Windows
- `--no-shortcuts`: Do not create Start Menu or Desktop shortcuts
- `--desktop-shortcut`: Also create a Desktop shortcut
- `--no-launch`: Do not launch `BrightnessControl.exe` after installing
- `--no-register`: Skip registry entries and Windows Installed Apps registration

## Usage

- Launch `BrightnessControl.exe` to add the sun icon to the Windows 11 system tray.
- Pass `--show` (`BrightnessControl.exe --show`) to open the flyout immediately on launch (or bring an already-running instance's flyout to the foreground).
- **Mouse**: Click or drag any slider track, or scroll the mouse wheel over a monitor row (`±5%`).
- **Keyboard** (when flyout is open):
  - `Up` / `Down` / `Tab`: Move focus between controllable monitors
  - `Left` / `Right`: Adjust brightness by `±5%` (`±1%` with `Shift`)
  - `Home` / `End`: Set `0%` / `100%`
  - `R`: Refresh displays
  - `Esc`: Close flyout
- **Tray Context Menu**: Right-click the tray icon to show the flyout, refresh displays, toggle **Start with Windows**, or exit.

## Architecture

- `src/core/`: Pure C++23 core (`error`, `raii`, `brightness_math`, `monitor`, `ddc_backend`, `monitor_worker`, `autostart`) packaged into `brightness_core`.
- `src/ui/`: Windows 11 theme palette (`theme`), DPI-independent layout/hit-testing (`layout`), lightweight 32bpp GDI + `DrawThemeTextEx` renderer (`fluent_gdi_renderer`), supersampled tray icon (`tray_icon`), and acrylic flyout window (`flyout_window`).
- `src/installer/`: Self-extracting install/uninstall engine (`installer_engine`), Windows 11 Mica setup window (`installer_window`), and embedded `RCDATA` payload build (`BrightnessControlSetup`).
- `tests/`: Zero-dependency CTest suites (`brightness_core_tests`, `installer_tests`).
