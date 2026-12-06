# BrightnessControl

A small Windows 11 system tray app for adjusting external monitor brightness over DDC/CI.

![BrightnessControl flyout](docs/screenshot.png)

## Features

- System tray flyout that matches your Windows 11 light/dark theme and accent color
- Separate sliders for each connected monitor, plus a button to link all sliders together
- Works with your keyboard's Brightness Up / Brightness Down keys (with a brief on-screen slider that doesn't steal focus)
- Very light on system resources
- Optional **Start with Windows** setting

## Install

Run `BrightnessControlSetup.exe` to install for your user account (no administrator prompt required). It adds a Start Menu shortcut and registers in **Windows Settings -> Apps -> Installed Apps** so you can uninstall it anytime.

If you prefer not to install it, you can run `BrightnessControl.exe` directly on its own.

> May require enabling DDC/CI in your monitor's on-screen menu.

## Controls

- **Tray icon**: Left-click the sun icon to show or hide the flyout. Right-click for **Refresh Displays**, **Start with Windows**, and **Exit**.
- **Brightness keys**: Press or hold your keyboard's Brightness Up / Brightness Down keys anytime to adjust brightness in `5%` steps.
- **Mouse**: Click or drag a slider, or scroll your mouse wheel over a monitor row (`±5%`).
- **Keyboard** (when the flyout is open):
  - `Up` / `Down` / `Tab`: Switch between monitors
  - `Left` / `Right`: Adjust brightness by `±5%` (hold `Shift` for `±1%`)
  - `Home` / `End`: Jump to `0%` or `100%`
  - `R`: Refresh displays
  - `Esc`: Close the flyout

## Building from source

Requires Windows 11, Visual Studio 2022 (or Build Tools), and CMake 3.28 or newer.

```powershell
cmake --preset vs2022
cmake --build --preset release
ctest --preset release
```

## License

MIT License, see [LICENSE](LICENSE).
AI tools were used in this project.
