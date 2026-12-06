#include "ui/theme.hpp"

#include "core/raii.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <vector>

namespace brightness::ui {

namespace {

constexpr wchar_t kPersonalizeSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kAccentSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
constexpr wchar_t kDwmSubKey[] = L"Software\\Microsoft\\Windows\\DWM";

[[nodiscard]] constexpr ColorF MakeRgb(std::uint8_t r, std::uint8_t g, std::uint8_t b, float a = 1.0f) noexcept {
    return ColorF{
        static_cast<float>(r) / 255.0f,
        static_cast<float>(g) / 255.0f,
        static_cast<float>(b) / 255.0f,
        a,
    };
}

[[nodiscard]] ColorF ScaleColor(ColorF c, float factor) noexcept {
    return ColorF{
        std::clamp(c.r * factor, 0.0f, 1.0f),
        std::clamp(c.g * factor, 0.0f, 1.0f),
        std::clamp(c.b * factor, 0.0f, 1.0f),
        c.a,
    };
}

[[nodiscard]] bool ReadRegistryDword(HKEY root, const wchar_t* subKey, const wchar_t* valueName, DWORD& outValue) noexcept {
    UniqueRegKey key;
    if (::RegOpenKeyExW(root, subKey, 0, KEY_QUERY_VALUE, key.Put()) != ERROR_SUCCESS) {
        return false;
    }

    DWORD type = 0;
    DWORD size = sizeof(DWORD);
    const LSTATUS status = ::RegQueryValueExW(
        key.Get(),
        valueName,
        nullptr,
        &type,
        reinterpret_cast<BYTE*>(&outValue),
        &size);
    return status == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(DWORD);
}

[[nodiscard]] std::vector<std::uint8_t> ReadRegistryBinary(
    HKEY root,
    const wchar_t* subKey,
    const wchar_t* valueName) {
    UniqueRegKey key;
    if (::RegOpenKeyExW(root, subKey, 0, KEY_QUERY_VALUE, key.Put()) != ERROR_SUCCESS) {
        return {};
    }

    DWORD type = 0;
    DWORD size = 0;
    if (::RegQueryValueExW(key.Get(), valueName, nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
        type != REG_BINARY || size == 0) {
        return {};
    }

    std::vector<std::uint8_t> data(size);
    if (::RegQueryValueExW(key.Get(), valueName, nullptr, &type, data.data(), &size) != ERROR_SUCCESS) {
        return {};
    }
    data.resize(size);
    return data;
}

} // namespace

ColorF ParseAccentPalette(std::span<const std::uint8_t> bytes, bool isDark) noexcept {
    // Windows 11 AccentPalette stores 8 RGBA entries (32 bytes):
    // [0]=Light3, [1]=Light2, [2]=Light1, [3]=Base, [4]=Dark1, [5]=Dark2, [6]=Dark3, [7]=Unused
    if (bytes.size() < 32) {
        return isDark ? MakeRgb(0x60, 0xCD, 0xFF) : MakeRgb(0x00, 0x5F, 0xB8);
    }

    const std::size_t entryIndex = isDark ? 1 : 4;
    const std::size_t offset = entryIndex * 4;
    return MakeRgb(bytes[offset], bytes[offset + 1], bytes[offset + 2], 1.0f);
}

ThemePalette LoadSystemTheme() {
    DWORD appsLight = 0;
    const bool hasAppsLight = ReadRegistryDword(HKEY_CURRENT_USER, kPersonalizeSubKey, L"AppsUseLightTheme", appsLight);
    const bool isDarkApp = hasAppsLight ? (appsLight == 0) : true;

    DWORD systemLight = 0;
    const bool hasSystemLight = ReadRegistryDword(HKEY_CURRENT_USER, kPersonalizeSubKey, L"SystemUsesLightTheme", systemLight);
    const bool isDarkTaskbar = hasSystemLight ? (systemLight == 0) : isDarkApp;

    const auto accentBytes = ReadRegistryBinary(HKEY_CURRENT_USER, kAccentSubKey, L"AccentPalette");
    ColorF accent = ParseAccentPalette(accentBytes, isDarkApp);

    if (accentBytes.size() < 32) {
        DWORD dwmAccent = 0;
        if (ReadRegistryDword(HKEY_CURRENT_USER, kDwmSubKey, L"AccentColor", dwmAccent)) {
            const auto r = static_cast<std::uint8_t>(dwmAccent & 0xFF);
            const auto g = static_cast<std::uint8_t>((dwmAccent >> 8) & 0xFF);
            const auto b = static_cast<std::uint8_t>((dwmAccent >> 16) & 0xFF);
            accent = MakeRgb(r, g, b, 1.0f);
        }
    }

    ThemePalette palette;
    palette.isDarkApp = isDarkApp;
    palette.isDarkTaskbar = isDarkTaskbar;
    palette.accent = accent;
    palette.accentHover = isDarkApp ? ScaleColor(accent, 1.08f) : ScaleColor(accent, 0.90f);
    palette.accentPressed = isDarkApp ? ScaleColor(accent, 0.88f) : ScaleColor(accent, 0.80f);
    palette.thumbInner = accent;

    if (isDarkApp) {
        palette.textPrimary = MakeRgb(0xFF, 0xFF, 0xFF, 1.0f);
        palette.textSecondary = MakeRgb(0xFF, 0xFF, 0xFF, 0.72f);
        palette.textDisabled = MakeRgb(0xFF, 0xFF, 0xFF, 0.38f);
        palette.trackInactive = MakeRgb(0xFF, 0xFF, 0xFF, 0.24f);
        palette.thumbFill = MakeRgb(0x45, 0x45, 0x45, 1.0f);
        palette.thumbBorder = MakeRgb(0xFF, 0xFF, 0xFF, 0.14f);
        palette.buttonHover = MakeRgb(0xFF, 0xFF, 0xFF, 0.08f);
        palette.buttonPressed = MakeRgb(0xFF, 0xFF, 0xFF, 0.05f);
        palette.divider = MakeRgb(0xFF, 0xFF, 0xFF, 0.09f);
        palette.focusRing = MakeRgb(0xFF, 0xFF, 0xFF, 0.70f);
    } else {
        palette.textPrimary = MakeRgb(0x1A, 0x1A, 0x1A, 1.0f);
        palette.textSecondary = MakeRgb(0x1A, 0x1A, 0x1A, 0.65f);
        palette.textDisabled = MakeRgb(0x1A, 0x1A, 0x1A, 0.36f);
        palette.trackInactive = MakeRgb(0x00, 0x00, 0x00, 0.22f);
        palette.thumbFill = MakeRgb(0xFF, 0xFF, 0xFF, 1.0f);
        palette.thumbBorder = MakeRgb(0x00, 0x00, 0x00, 0.12f);
        palette.buttonHover = MakeRgb(0x00, 0x00, 0x00, 0.05f);
        palette.buttonPressed = MakeRgb(0x00, 0x00, 0x00, 0.08f);
        palette.divider = MakeRgb(0x00, 0x00, 0x00, 0.08f);
        palette.focusRing = MakeRgb(0x1A, 0x1A, 0x1A, 0.70f);
    }

    return palette;
}

void EnableDarkModeMenus() noexcept {
    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) {
        return;
    }
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(
        ::GetProcAddress(ntdll, "RtlGetVersion"));
    if (rtlGetVersion == nullptr) {
        return;
    }
    OSVERSIONINFOW ver{};
    ver.dwOSVersionInfoSize = sizeof(ver);
    const bool supportedBuild =
        rtlGetVersion(&ver) == 0 &&
        (ver.dwMajorVersion > 10 ||
         (ver.dwMajorVersion == 10 && ver.dwBuildNumber >= 17763));
    if (!supportedBuild) {
        return;
    }

    HMODULE uxtheme = ::GetModuleHandleW(L"uxtheme.dll");
    if (uxtheme == nullptr) {
        uxtheme = ::LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (uxtheme == nullptr) {
        return;
    }

    enum class PreferredAppMode : int {
        Default = 0,
        AllowDark = 1,
    };

    using SetPreferredAppModeFn = int(WINAPI*)(PreferredAppMode);
    using FlushMenuThemesFn = void(WINAPI*)();

    // Undocumented uxtheme.dll ordinals 135 & 136 used on Windows 10/11 for dark Win32 popup menus.
    auto setPreferredAppMode = reinterpret_cast<SetPreferredAppModeFn>(
        ::GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    auto flushMenuThemes = reinterpret_cast<FlushMenuThemesFn>(
        ::GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));

    if (setPreferredAppMode != nullptr) {
        setPreferredAppMode(PreferredAppMode::AllowDark);
    }
    if (flushMenuThemes != nullptr) {
        flushMenuThemes();
    }
}

} // namespace brightness::ui
