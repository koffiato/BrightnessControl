# BrightnessControl

A lightweight, native Windows 11 system tray DDC/CI monitor brightness controller written in **C++23** using a **vanilla CMake** build system and zero third-party dependencies.

## Features

- **Native Windows 11 Fluent Flyout**: Borderless acrylic backdrop (`DWMSBT_TRANSIENTWINDOW`), rounded corners (`DWMWCP_ROUND`), DirectComposition + Direct2D 1.3 + DirectWrite 3 rendering (`Segoe UI Variable Text` & `Segoe Fluent Icons`).
- **Live System Theme & Accent**: Automatically adapts to Windows 11 Light/Dark mode (`AppsUseLightTheme`, `SystemUsesLightTheme`) and the user's Fluent `AccentPalette`, including dark-mode tray context menus and a dynamically rendered Per-Monitor DPI V2 monochrome sun tray icon.
- **DDC/CI Hardware Control**: Enumerates displays via `EnumDisplayMonitors`, resolves EDID friendly names with `QueryDisplayConfig`, and controls brightness via DXVA2 (`GetMonitorBrightness`/`SetMonitorBrightness`) with automatic low-level VCP `0x10` fallback.
- **Smooth Async Worker**: Dedicated `std::jthread` worker owns physical monitor handles and coalesces/throttles rapid slider drags (~40 ms) so I2C communication stays responsive without flooding monitors.
- **Multi-Monitor Support**: Independent sliders per display plus a **Link Displays** toggle button when 2 or more DDC/CI-capable monitors are present.
- **Start with Windows**: Optional autostart toggle stored in `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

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

The compiled binary is written to `build\Release\BrightnessControl.exe` (or `build\Debug\BrightnessControl.exe`).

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
- `src/ui/`: Windows 11 theme palette (`theme`), DPI-independent layout/hit-testing (`layout`), DirectComposition + Direct2D renderer (`d2d_renderer`), supersampled tray icon (`tray_icon`), and acrylic flyout window (`flyout_window`).
- `tests/`: Zero-dependency CTest suite (`brightness_core_tests`) covering brightness math, accent palette parsing, layout/hit-testing, and worker coalescing.
