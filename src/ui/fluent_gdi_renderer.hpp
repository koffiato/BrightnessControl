#pragma once

#include "core/monitor.hpp"
#include "ui/layout.hpp"
#include "ui/theme.hpp"

#include <windows.h>
#include <uxtheme.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace brightness::ui {

struct UiRenderState {
    std::span<const MonitorInfo> monitors;
    const FlyoutLayout* layout = nullptr;
    const ThemePalette* theme = nullptr;
    bool isLoading = false;
    bool linkDisplays = false;
    HitTestResult hovered{};
    HitTestResult pressed{};
    std::optional<std::size_t> draggingMonitor;
    std::optional<std::size_t> focusedMonitor;
    bool showKeyboardFocus = false;
    float contentOpacity = 1.0f;
};

class FluentGdiRenderer {
public:
    FluentGdiRenderer() = default;
    ~FluentGdiRenderer();

    FluentGdiRenderer(const FluentGdiRenderer&) = delete;
    FluentGdiRenderer& operator=(const FluentGdiRenderer&) = delete;
    FluentGdiRenderer(FluentGdiRenderer&&) = delete;
    FluentGdiRenderer& operator=(FluentGdiRenderer&&) = delete;

    void Paint(
        HDC targetDc,
        HWND hwnd,
        UINT pixelWidth,
        UINT pixelHeight,
        float dpi,
        const UiRenderState& state);

    void ReleaseBuffers() noexcept;

private:
    bool EnsureResources(HWND hwnd, UINT pixelWidth, UINT pixelHeight, float dpi);
    bool EnsureFonts(float dpi);
    void ReleaseFonts() noexcept;

    void FillRect(const RectF& rectDip, ColorF color) noexcept;
    void FillRoundedRect(const RectF& rectDip, float radiusDip, ColorF color) noexcept;
    void DrawRoundedRect(const RectF& rectDip, float radiusDip, float strokeDip, ColorF color) noexcept;
    void FillCircle(float cxDip, float cyDip, float radiusDip, ColorF color) noexcept;
    void DrawCircle(float cxDip, float cyDip, float radiusDip, float strokeDip, ColorF color) noexcept;

    void DrawTextAlpha(
        std::wstring_view text,
        HFONT font,
        const RectF& rectDip,
        ColorF color,
        UINT dtFlags) noexcept;

    void BlendPremultipliedPixel(int px, int py, float r, float g, float b, float a) noexcept;

    UINT m_width = 0;
    UINT m_height = 0;
    float m_scale = 1.0f;
    float m_fontDpi = 0.0f;
    float m_opacity = 1.0f;

    HDC m_canvasDc = nullptr;
    HBITMAP m_canvasBitmap = nullptr;
    HGDIOBJ m_canvasOldBmp = nullptr;
    std::uint8_t* m_canvasBits = nullptr;

    HDC m_textDc = nullptr;
    HBITMAP m_textBitmap = nullptr;
    HGDIOBJ m_textOldBmp = nullptr;
    std::uint8_t* m_textBits = nullptr;

    HTHEME m_themeHandle = nullptr;
    HWND m_themeHwnd = nullptr;

    HFONT m_titleFont = nullptr;
    HFONT m_nameFont = nullptr;
    HFONT m_percentFont = nullptr;
    HFONT m_statusFont = nullptr;
    HFONT m_iconFont = nullptr;
    HFONT m_smallIconFont = nullptr;
};

} // namespace brightness::ui
