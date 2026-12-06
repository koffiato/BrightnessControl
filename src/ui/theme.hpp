#pragma once

#include <cstdint>
#include <span>

namespace brightness::ui {

struct ColorF {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct ThemePalette {
    bool isDarkApp = true;
    bool isDarkTaskbar = true;

    ColorF textPrimary;
    ColorF textSecondary;
    ColorF textDisabled;

    ColorF accent;
    ColorF accentHover;
    ColorF accentPressed;

    ColorF trackInactive;
    ColorF thumbFill;
    ColorF thumbBorder;
    ColorF thumbInner;

    ColorF buttonHover;
    ColorF buttonPressed;
    ColorF divider;
    ColorF focusRing;
};

[[nodiscard]] ColorF ParseAccentPalette(std::span<const std::uint8_t> bytes, bool isDark) noexcept;
[[nodiscard]] ThemePalette LoadSystemTheme();
void EnableDarkModeMenus() noexcept;

} // namespace brightness::ui
