#include "ui/fluent_gdi_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace brightness::ui {

namespace {

[[nodiscard]] std::uint8_t ClampByte(float v) noexcept {
    const int iv = static_cast<int>(v + 0.5f);
    return static_cast<std::uint8_t>(std::clamp(iv, 0, 255));
}

[[nodiscard]] HFONT CreateScaledFont(
    const wchar_t* face,
    float dipSize,
    int weight,
    float dpi) noexcept {
    const int pixelHeight = -static_cast<int>(std::lround(dipSize * dpi / 96.0f));
    return ::CreateFontW(
        pixelHeight,
        0,
        0,
        0,
        weight,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        face);
}

[[nodiscard]] bool CreateTopDownDib(
    HDC refDc,
    UINT width,
    UINT height,
    HDC& outDc,
    HBITMAP& outBmp,
    HGDIOBJ& outOldBmp,
    std::uint8_t*& outBits) noexcept {
    outDc = ::CreateCompatibleDC(refDc);
    if (outDc == nullptr) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(height); // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* rawBits = nullptr;
    outBmp = ::CreateDIBSection(outDc, &bmi, DIB_RGB_COLORS, &rawBits, nullptr, 0);
    if (outBmp == nullptr || rawBits == nullptr) {
        if (outBmp != nullptr) {
            ::DeleteObject(outBmp);
            outBmp = nullptr;
        }
        ::DeleteDC(outDc);
        outDc = nullptr;
        return false;
    }

    outOldBmp = ::SelectObject(outDc, outBmp);
    outBits = static_cast<std::uint8_t*>(rawBits);
    return true;
}

void DestroyDibSurface(HDC& dc, HBITMAP& bmp, HGDIOBJ& oldBmp, std::uint8_t*& bits) noexcept {
    if (dc != nullptr) {
        if (oldBmp != nullptr) {
            ::SelectObject(dc, oldBmp);
            oldBmp = nullptr;
        }
        if (bmp != nullptr) {
            ::DeleteObject(bmp);
            bmp = nullptr;
        }
        ::DeleteDC(dc);
        dc = nullptr;
    } else if (bmp != nullptr) {
        ::DeleteObject(bmp);
        bmp = nullptr;
    }
    bits = nullptr;
}

} // namespace

FluentGdiRenderer::~FluentGdiRenderer() {
    ReleaseBuffers();
}

void FluentGdiRenderer::ReleaseFonts() noexcept {
    auto del = [](HFONT& f) {
        if (f != nullptr) {
            ::DeleteObject(f);
            f = nullptr;
        }
    };
    del(m_titleFont);
    del(m_nameFont);
    del(m_percentFont);
    del(m_statusFont);
    del(m_iconFont);
    del(m_smallIconFont);
    m_fontDpi = 0.0f;
}

void FluentGdiRenderer::ReleaseBuffers() noexcept {
    DestroyDibSurface(m_canvasDc, m_canvasBitmap, m_canvasOldBmp, m_canvasBits);
    DestroyDibSurface(m_textDc, m_textBitmap, m_textOldBmp, m_textBits);
    if (m_themeHandle != nullptr) {
        ::CloseThemeData(m_themeHandle);
        m_themeHandle = nullptr;
    }
    m_themeHwnd = nullptr;
    m_width = 0;
    m_height = 0;
    ReleaseFonts();
}

bool FluentGdiRenderer::EnsureFonts(float dpi) {
    if (m_fontDpi == dpi && m_titleFont != nullptr) {
        return true;
    }
    ReleaseFonts();

    m_titleFont = CreateScaledFont(L"Segoe UI Variable Text", 15.0f, FW_SEMIBOLD, dpi);
    m_nameFont = CreateScaledFont(L"Segoe UI Variable Text", 13.5f, FW_NORMAL, dpi);
    m_percentFont = CreateScaledFont(L"Segoe UI Variable Text", 13.0f, FW_SEMIBOLD, dpi);
    m_statusFont = CreateScaledFont(L"Segoe UI Variable Text", 12.5f, FW_NORMAL, dpi);
    m_iconFont = CreateScaledFont(L"Segoe Fluent Icons", 15.0f, FW_NORMAL, dpi);
    m_smallIconFont = CreateScaledFont(L"Segoe Fluent Icons", 14.0f, FW_NORMAL, dpi);
    m_fontDpi = dpi;

    return m_titleFont != nullptr && m_nameFont != nullptr && m_percentFont != nullptr &&
           m_statusFont != nullptr && m_iconFont != nullptr && m_smallIconFont != nullptr;
}

bool FluentGdiRenderer::EnsureResources(HWND hwnd, UINT pixelWidth, UINT pixelHeight, float dpi) {
    const UINT w = std::max(pixelWidth, 1u);
    const UINT h = std::max(pixelHeight, 1u);
    const float safeDpi = std::max(dpi, 96.0f);
    m_scale = safeDpi / 96.0f;

    if (m_themeHwnd != hwnd) {
        if (m_themeHandle != nullptr) {
            ::CloseThemeData(m_themeHandle);
            m_themeHandle = nullptr;
        }
        m_themeHwnd = hwnd;
        if (hwnd != nullptr) {
            m_themeHandle = ::OpenThemeData(hwnd, L"Window");
        }
    }

    if (!EnsureFonts(safeDpi)) {
        return false;
    }

    if (m_width == w && m_height == h &&
        m_canvasDc != nullptr && m_textDc != nullptr &&
        m_canvasBits != nullptr && m_textBits != nullptr) {
        return true;
    }

    DestroyDibSurface(m_canvasDc, m_canvasBitmap, m_canvasOldBmp, m_canvasBits);
    DestroyDibSurface(m_textDc, m_textBitmap, m_textOldBmp, m_textBits);

    HDC screenDc = ::GetDC(nullptr);
    const bool okCanvas = CreateTopDownDib(screenDc, w, h, m_canvasDc, m_canvasBitmap, m_canvasOldBmp, m_canvasBits);
    const bool okText = okCanvas && CreateTopDownDib(screenDc, w, h, m_textDc, m_textBitmap, m_textOldBmp, m_textBits);
    ::ReleaseDC(nullptr, screenDc);

    if (!okCanvas || !okText) {
        ReleaseBuffers();
        return false;
    }

    m_width = w;
    m_height = h;
    return true;
}

void FluentGdiRenderer::BlendPremultipliedPixel(int px, int py, float r, float g, float b, float a) noexcept {
    if (px < 0 || py < 0 || px >= static_cast<int>(m_width) || py >= static_cast<int>(m_height) || a <= 0.0f) {
        return;
    }

    const std::size_t idx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(m_width) +
                             static_cast<std::size_t>(px)) *
                            4;
    std::uint8_t* dst = m_canvasBits + idx;

    const float invA = 1.0f - std::clamp(a, 0.0f, 1.0f);
    dst[0] = ClampByte(b * 255.0f + static_cast<float>(dst[0]) * invA);
    dst[1] = ClampByte(g * 255.0f + static_cast<float>(dst[1]) * invA);
    dst[2] = ClampByte(r * 255.0f + static_cast<float>(dst[2]) * invA);
    dst[3] = ClampByte(a * 255.0f + static_cast<float>(dst[3]) * invA);
}

void FluentGdiRenderer::FillRect(const RectF& rectDip, ColorF color) noexcept {
    color.a *= m_opacity;
    if (color.a <= 0.0f) {
        return;
    }
    const int x0 = std::max(0, static_cast<int>(std::floor(rectDip.left * m_scale)));
    const int y0 = std::max(0, static_cast<int>(std::floor(rectDip.top * m_scale)));
    const int x1 = std::min(static_cast<int>(m_width), static_cast<int>(std::ceil(rectDip.right * m_scale)));
    const int y1 = std::min(static_cast<int>(m_height), static_cast<int>(std::ceil(rectDip.bottom * m_scale)));

    const float left = rectDip.left * m_scale;
    const float top = rectDip.top * m_scale;
    const float right = rectDip.right * m_scale;
    const float bottom = rectDip.bottom * m_scale;

    for (int py = y0; py < y1; ++py) {
        const float covY = std::clamp(std::min(static_cast<float>(py + 1), bottom) - std::max(static_cast<float>(py), top), 0.0f, 1.0f);
        if (covY <= 0.0f) {
            continue;
        }
        for (int px = x0; px < x1; ++px) {
            const float covX = std::clamp(std::min(static_cast<float>(px + 1), right) - std::max(static_cast<float>(px), left), 0.0f, 1.0f);
            const float a = color.a * covX * covY;
            if (a > 0.0f) {
                BlendPremultipliedPixel(px, py, color.r * a, color.g * a, color.b * a, a);
            }
        }
    }
}

void FluentGdiRenderer::FillRoundedRect(const RectF& rectDip, float radiusDip, ColorF color) noexcept {
    color.a *= m_opacity;
    if (color.a <= 0.0f) {
        return;
    }
    const float left = rectDip.left * m_scale;
    const float top = rectDip.top * m_scale;
    const float right = rectDip.right * m_scale;
    const float bottom = rectDip.bottom * m_scale;
    const float hx = (right - left) * 0.5f;
    const float hy = (bottom - top) * 0.5f;
    if (hx <= 0.0f || hy <= 0.0f) {
        return;
    }

    const float cx = (left + right) * 0.5f;
    const float cy = (top + bottom) * 0.5f;
    const float r = std::min({radiusDip * m_scale, hx, hy});
    const float ix = hx - r;
    const float iy = hy - r;

    const int x0 = std::max(0, static_cast<int>(std::floor(left - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(top - 1.0f)));
    const int x1 = std::min(static_cast<int>(m_width), static_cast<int>(std::ceil(right + 1.0f)));
    const int y1 = std::min(static_cast<int>(m_height), static_cast<int>(std::ceil(bottom + 1.0f)));

    for (int py = y0; py < y1; ++py) {
        const float qy = std::abs(static_cast<float>(py) + 0.5f - cy) - iy;
        const float maxQy = std::max(qy, 0.0f);
        for (int px = x0; px < x1; ++px) {
            const float qx = std::abs(static_cast<float>(px) + 0.5f - cx) - ix;
            const float maxQx = std::max(qx, 0.0f);
            const float dist = std::sqrt(maxQx * maxQx + maxQy * maxQy) + std::min(std::max(qx, qy), 0.0f) - r;
            const float cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
            if (cov > 0.0f) {
                const float a = color.a * cov;
                BlendPremultipliedPixel(px, py, color.r * a, color.g * a, color.b * a, a);
            }
        }
    }
}

void FluentGdiRenderer::DrawRoundedRect(const RectF& rectDip, float radiusDip, float strokeDip, ColorF color) noexcept {
    color.a *= m_opacity;
    if (color.a <= 0.0f) {
        return;
    }
    const float left = rectDip.left * m_scale;
    const float top = rectDip.top * m_scale;
    const float right = rectDip.right * m_scale;
    const float bottom = rectDip.bottom * m_scale;
    const float hx = (right - left) * 0.5f;
    const float hy = (bottom - top) * 0.5f;
    if (hx <= 0.0f || hy <= 0.0f) {
        return;
    }

    const float cx = (left + right) * 0.5f;
    const float cy = (top + bottom) * 0.5f;
    const float r = std::min({radiusDip * m_scale, hx, hy});
    const float ix = hx - r;
    const float iy = hy - r;
    const float halfS = std::max(0.5f, strokeDip * m_scale * 0.5f);

    const int x0 = std::max(0, static_cast<int>(std::floor(left - halfS - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(top - halfS - 1.0f)));
    const int x1 = std::min(static_cast<int>(m_width), static_cast<int>(std::ceil(right + halfS + 1.0f)));
    const int y1 = std::min(static_cast<int>(m_height), static_cast<int>(std::ceil(bottom + halfS + 1.0f)));

    for (int py = y0; py < y1; ++py) {
        const float qy = std::abs(static_cast<float>(py) + 0.5f - cy) - iy;
        const float maxQy = std::max(qy, 0.0f);
        for (int px = x0; px < x1; ++px) {
            const float qx = std::abs(static_cast<float>(px) + 0.5f - cx) - ix;
            const float maxQx = std::max(qx, 0.0f);
            const float dist = std::sqrt(maxQx * maxQx + maxQy * maxQy) + std::min(std::max(qx, qy), 0.0f) - r;
            const float cov = std::clamp(0.5f - (std::abs(dist) - halfS), 0.0f, 1.0f);
            if (cov > 0.0f) {
                const float a = color.a * cov;
                BlendPremultipliedPixel(px, py, color.r * a, color.g * a, color.b * a, a);
            }
        }
    }
}

void FluentGdiRenderer::FillCircle(float cxDip, float cyDip, float radiusDip, ColorF color) noexcept {
    color.a *= m_opacity;
    if (color.a <= 0.0f) {
        return;
    }
    const float cx = cxDip * m_scale;
    const float cy = cyDip * m_scale;
    const float r = radiusDip * m_scale;

    const int x0 = std::max(0, static_cast<int>(std::floor(cx - r - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - r - 1.0f)));
    const int x1 = std::min(static_cast<int>(m_width), static_cast<int>(std::ceil(cx + r + 1.0f)));
    const int y1 = std::min(static_cast<int>(m_height), static_cast<int>(std::ceil(cy + r + 1.0f)));

    for (int py = y0; py < y1; ++py) {
        const float dy = static_cast<float>(py) + 0.5f - cy;
        for (int px = x0; px < x1; ++px) {
            const float dx = static_cast<float>(px) + 0.5f - cx;
            const float dist = std::sqrt(dx * dx + dy * dy) - r;
            const float cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
            if (cov > 0.0f) {
                const float a = color.a * cov;
                BlendPremultipliedPixel(px, py, color.r * a, color.g * a, color.b * a, a);
            }
        }
    }
}

void FluentGdiRenderer::DrawCircle(float cxDip, float cyDip, float radiusDip, float strokeDip, ColorF color) noexcept {
    color.a *= m_opacity;
    if (color.a <= 0.0f) {
        return;
    }
    const float cx = cxDip * m_scale;
    const float cy = cyDip * m_scale;
    const float r = radiusDip * m_scale;
    const float halfS = std::max(0.5f, strokeDip * m_scale * 0.5f);

    const int x0 = std::max(0, static_cast<int>(std::floor(cx - r - halfS - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - r - halfS - 1.0f)));
    const int x1 = std::min(static_cast<int>(m_width), static_cast<int>(std::ceil(cx + r + halfS + 1.0f)));
    const int y1 = std::min(static_cast<int>(m_height), static_cast<int>(std::ceil(cy + r + halfS + 1.0f)));

    for (int py = y0; py < y1; ++py) {
        const float dy = static_cast<float>(py) + 0.5f - cy;
        for (int px = x0; px < x1; ++px) {
            const float dx = static_cast<float>(px) + 0.5f - cx;
            const float dist = std::sqrt(dx * dx + dy * dy) - r;
            const float cov = std::clamp(0.5f - (std::abs(dist) - halfS), 0.0f, 1.0f);
            if (cov > 0.0f) {
                const float a = color.a * cov;
                BlendPremultipliedPixel(px, py, color.r * a, color.g * a, color.b * a, a);
            }
        }
    }
}

void FluentGdiRenderer::DrawTextAlpha(
    std::wstring_view text,
    HFONT font,
    const RectF& rectDip,
    ColorF color,
    UINT dtFlags) noexcept {
    color.a *= m_opacity;
    if (text.empty() || font == nullptr || m_textDc == nullptr || m_textBits == nullptr || color.a <= 0.0f) {
        return;
    }

    RECT pxRect{
        std::clamp(static_cast<int>(std::floor(rectDip.left * m_scale)), 0, static_cast<int>(m_width)),
        std::clamp(static_cast<int>(std::floor(rectDip.top * m_scale)), 0, static_cast<int>(m_height)),
        std::clamp(static_cast<int>(std::ceil(rectDip.right * m_scale)), 0, static_cast<int>(m_width)),
        std::clamp(static_cast<int>(std::ceil(rectDip.bottom * m_scale)), 0, static_cast<int>(m_height)),
    };
    if (pxRect.right <= pxRect.left || pxRect.bottom <= pxRect.top) {
        return;
    }

    auto clearTextRect = [&]() noexcept {
        const std::size_t rowBytes = static_cast<std::size_t>(pxRect.right - pxRect.left) * 4;
        for (int y = pxRect.top; y < pxRect.bottom; ++y) {
            const std::size_t offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) +
                                        static_cast<std::size_t>(pxRect.left)) *
                                       4;
            std::memset(m_textBits + offset, 0, rowBytes);
        }
    };
    clearTextRect();

    const HGDIOBJ oldFont = ::SelectObject(m_textDc, font);
    const std::uint8_t cr = ClampByte(color.r * 255.0f);
    const std::uint8_t cg = ClampByte(color.g * 255.0f);
    const std::uint8_t cb = ClampByte(color.b * 255.0f);

    bool drewThemed = false;
    if (m_themeHandle != nullptr) {
        DTTOPTS opts{};
        opts.dwSize = sizeof(opts);
        opts.dwFlags = DTT_COMPOSITED | DTT_TEXTCOLOR;
        opts.crText = RGB(cr, cg, cb);

        RECT drawRect = pxRect;
        const HRESULT hr = ::DrawThemeTextEx(
            m_themeHandle,
            m_textDc,
            0,
            0,
            text.data(),
            static_cast<int>(text.size()),
            dtFlags,
            &drawRect,
            &opts);
        if (SUCCEEDED(hr)) {
            ::GdiFlush();
            ::SelectObject(m_textDc, oldFont);

            const float alphaScale = std::clamp(color.a, 0.0f, 1.0f);
            for (int y = pxRect.top; y < pxRect.bottom; ++y) {
                const std::size_t base = static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width);
                for (int x = pxRect.left; x < pxRect.right; ++x) {
                    const std::size_t idx = (base + static_cast<std::size_t>(x)) * 4;
                    const std::uint8_t srcA = m_textBits[idx + 3];
                    if (srcA == 0) {
                        continue;
                    }
                    const float sb = (static_cast<float>(m_textBits[idx + 0]) / 255.0f) * alphaScale;
                    const float sg = (static_cast<float>(m_textBits[idx + 1]) / 255.0f) * alphaScale;
                    const float sr = (static_cast<float>(m_textBits[idx + 2]) / 255.0f) * alphaScale;
                    const float sa = (static_cast<float>(srcA) / 255.0f) * alphaScale;
                    BlendPremultipliedPixel(x, y, sr, sg, sb, sa);
                }
            }
            drewThemed = true;
        } else {
            clearTextRect();
        }
    }

    if (!drewThemed) {
        ::SetBkMode(m_textDc, TRANSPARENT);
        ::SetTextColor(m_textDc, RGB(255, 255, 255));
        RECT drawRect = pxRect;
        ::DrawTextW(m_textDc, text.data(), static_cast<int>(text.size()), &drawRect, dtFlags);
        ::GdiFlush();
        ::SelectObject(m_textDc, oldFont);

        for (int y = pxRect.top; y < pxRect.bottom; ++y) {
            const std::size_t base = static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width);
            for (int x = pxRect.left; x < pxRect.right; ++x) {
                const std::size_t idx = (base + static_cast<std::size_t>(x)) * 4;
                const std::uint8_t maxChan = std::max({m_textBits[idx + 0], m_textBits[idx + 1], m_textBits[idx + 2]});
                if (maxChan == 0) {
                    continue;
                }
                const float a = (static_cast<float>(maxChan) / 255.0f) * color.a;
                BlendPremultipliedPixel(x, y, color.r * a, color.g * a, color.b * a, a);
            }
        }
    }
}

void FluentGdiRenderer::Paint(
    HDC targetDc,
    HWND hwnd,
    UINT pixelWidth,
    UINT pixelHeight,
    float dpi,
    const UiRenderState& state) {
    if (targetDc == nullptr || state.layout == nullptr || state.theme == nullptr) {
        return;
    }

    if (!EnsureResources(hwnd, pixelWidth, pixelHeight, dpi)) {
        return;
    }

    const FlyoutLayout& layout = *state.layout;
    const ThemePalette& theme = *state.theme;
    m_opacity = std::clamp(state.contentOpacity, 0.0f, 1.0f);

    // Clear to transparent black so Windows 11 DWM Mica backdrop shows through.
    std::memset(m_canvasBits, 0, static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height) * 4);
    if (m_opacity <= 0.0f) {
        ::BitBlt(targetDc, 0, 0, static_cast<int>(m_width), static_cast<int>(m_height), m_canvasDc, 0, 0, SRCCOPY);
        return;
    }

    // Header title
    DrawTextAlpha(
        L"Brightness",
        m_titleFont,
        layout.headerTitleRect,
        theme.textPrimary,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    auto drawIconButton = [&](const RectF& rect, wchar_t glyph, HitTargetKind kind, bool activeToggle) {
        const bool isPressed = state.pressed.kind == kind;
        const bool isHovered = state.hovered.kind == kind;

        ColorF glyphColor = theme.textSecondary;
        if (activeToggle) {
            FillRoundedRect(rect, 6.0f, isPressed ? theme.accentPressed : (isHovered ? theme.accentHover : theme.accent));
            glyphColor = theme.isDarkApp ? ColorF{0.0f, 0.0f, 0.0f, 1.0f} : ColorF{1.0f, 1.0f, 1.0f, 1.0f};
        } else if (isPressed) {
            FillRoundedRect(rect, 6.0f, theme.buttonPressed);
        } else if (isHovered) {
            FillRoundedRect(rect, 6.0f, theme.buttonHover);
        }

        const wchar_t glyphStr[2] = {glyph, L'\0'};
        DrawTextAlpha(
            std::wstring_view(glyphStr, 1),
            m_smallIconFont,
            rect,
            glyphColor,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    };

    if (layout.showLinkButton) {
        drawIconButton(layout.linkButtonRect, L'\uE71B', HitTargetKind::LinkButton, state.linkDisplays);
    }
    drawIconButton(layout.refreshButtonRect, L'\uE72C', HitTargetKind::RefreshButton, false);

    // Subtle divider
    FillRect(layout.dividerRect, theme.divider);

    if (state.monitors.empty()) {
        if (state.isLoading) {
            DrawTextAlpha(
                L"Detecting displays...",
                m_statusFont,
                layout.emptyStateRect,
                theme.textSecondary,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else {
            RectF iconRect = layout.emptyStateRect;
            iconRect.top += 10.0f;
            iconRect.bottom = iconRect.top + 28.0f;
            DrawTextAlpha(
                L"\uE7F4",
                m_iconFont,
                iconRect,
                theme.textSecondary,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            RectF msgRect = layout.emptyStateRect;
            msgRect.top = iconRect.bottom + 2.0f;
            msgRect.bottom = msgRect.top + 24.0f;
            DrawTextAlpha(
                L"No displays detected",
                m_statusFont,
                msgRect,
                theme.textSecondary,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            RectF hintRect = layout.emptyStateRect;
            hintRect.top = msgRect.bottom;
            DrawTextAlpha(
                L"Click refresh to scan again",
                m_statusFont,
                hintRect,
                theme.textDisabled,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    } else {
        const std::size_t count = std::min(state.monitors.size(), layout.rows.size());
        for (std::size_t i = 0; i < count; ++i) {
            const MonitorInfo& mon = state.monitors[i];
            const MonitorRowLayout& row = layout.rows[i];

            if (state.showKeyboardFocus && state.focusedMonitor == i) {
                DrawRoundedRect(row.rowRect, 8.0f, 1.5f, theme.focusRing);
            }

            DrawTextAlpha(
                L"\uE7F4",
                m_iconFont,
                row.iconRect,
                mon.ddcSupported ? theme.textSecondary : theme.textDisabled,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            DrawTextAlpha(
                mon.name,
                m_nameFont,
                row.nameRect,
                mon.ddcSupported ? theme.textPrimary : theme.textDisabled,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (mon.ddcSupported) {
                const std::wstring pctText = std::format(L"{}%", mon.brightnessPercent);
                DrawTextAlpha(
                    pctText,
                    m_percentFont,
                    row.percentRect,
                    theme.textPrimary,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

                const float trackRadius = FlyoutLayout::kTrackHeight * 0.5f;
                const float thumbX = PercentToSliderX(row.trackRect, mon.brightnessPercent);
                const float thumbY = (row.trackRect.top + row.trackRect.bottom) * 0.5f;

                FillRoundedRect(row.trackRect, trackRadius, theme.trackInactive);

                RectF activeTrack = row.trackRect;
                activeTrack.right = std::clamp(thumbX, row.trackRect.left, row.trackRect.right);
                if (activeTrack.Width() > 0.5f) {
                    FillRoundedRect(activeTrack, trackRadius, theme.accent);
                }

                const bool isDragging = state.draggingMonitor == i;
                const bool isPressed = isDragging || (state.pressed.kind == HitTargetKind::Slider && state.pressed.monitorIndex == i);
                const bool isHovered = (state.hovered.kind == HitTargetKind::Slider && state.hovered.monitorIndex == i);

                FillCircle(thumbX, thumbY, FlyoutLayout::kThumbRadius, theme.thumbFill);
                DrawCircle(thumbX, thumbY, FlyoutLayout::kThumbRadius, 1.0f, theme.thumbBorder);

                const float innerRadius = isPressed ? 4.5f : (isHovered ? 6.8f : 5.5f);
                FillCircle(
                    thumbX,
                    thumbY,
                    innerRadius,
                    isPressed ? theme.accentPressed : (isHovered ? theme.accentHover : theme.thumbInner));
            } else {
                const std::wstring_view status = mon.statusText.empty()
                                                     ? std::wstring_view{L"DDC/CI not supported"}
                                                     : std::wstring_view{mon.statusText};
                DrawTextAlpha(
                    status,
                    m_statusFont,
                    row.sliderHitRect,
                    theme.textDisabled,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }

    ::BitBlt(targetDc, 0, 0, static_cast<int>(m_width), static_cast<int>(m_height), m_canvasDc, 0, 0, SRCCOPY);
}

} // namespace brightness::ui
