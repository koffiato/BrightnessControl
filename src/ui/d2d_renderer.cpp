#include "ui/d2d_renderer.hpp"

#include <algorithm>
#include <format>

namespace brightness::ui {

namespace {

[[nodiscard]] D2D1_COLOR_F ToD2D(ColorF c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

[[nodiscard]] D2D1_RECT_F ToD2D(const RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

[[nodiscard]] D2D1_ROUNDED_RECT ToRoundedRect(const RectF& r, float radius) noexcept {
    return D2D1::RoundedRect(ToD2D(r), radius, radius);
}

} // namespace

Result<void> D2DRenderer::Initialize(HWND hwnd, UINT pixelWidth, UINT pixelHeight, float dpi) {
    m_hwnd = hwnd;
    m_pixelWidth = std::max(pixelWidth, 1u);
    m_pixelHeight = std::max(pixelHeight, 1u);
    m_dpi = std::max(dpi, 96.0f);

    if (auto res = CreateTextResources(); !res) {
        return res;
    }
    return CreateDeviceResources();
}

Result<void> D2DRenderer::CreateTextResources() {
    if (!m_dwriteFactory) {
        const HRESULT hr = ::DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf()));
        if (FAILED(hr)) {
            return std::unexpected(FromHResult(hr, L"Failed to create DirectWrite factory"));
        }
    }

    auto makeFormat = [&](const wchar_t* family,
                          DWRITE_FONT_WEIGHT weight,
                          float size,
                          DWRITE_TEXT_ALIGNMENT textAlign,
                          DWRITE_PARAGRAPH_ALIGNMENT paraAlign,
                          bool ellipsis,
                          Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) -> Result<void> {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
        const HRESULT hr = m_dwriteFactory->CreateTextFormat(
            family,
            nullptr,
            weight,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            size,
            L"en-US",
            &fmt);
        if (FAILED(hr)) {
            return std::unexpected(FromHResult(hr, L"Failed to create DirectWrite text format"));
        }

        fmt->SetTextAlignment(textAlign);
        fmt->SetParagraphAlignment(paraAlign);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        if (ellipsis) {
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsisSign;
            if (SUCCEEDED(m_dwriteFactory->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsisSign))) {
                DWRITE_TRIMMING trimming{};
                trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                fmt->SetTrimming(&trimming, ellipsisSign.Get());
            }
        }

        out = std::move(fmt);
        return {};
    };

    if (auto r = makeFormat(
            L"Segoe UI Variable Text",
            DWRITE_FONT_WEIGHT_SEMI_BOLD,
            15.0f,
            DWRITE_TEXT_ALIGNMENT_LEADING,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            false,
            m_titleFormat);
        !r) {
        return r;
    }
    if (auto r = makeFormat(
            L"Segoe UI Variable Text",
            DWRITE_FONT_WEIGHT_NORMAL,
            13.5f,
            DWRITE_TEXT_ALIGNMENT_LEADING,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            true,
            m_nameFormat);
        !r) {
        return r;
    }
    if (auto r = makeFormat(
            L"Segoe UI Variable Text",
            DWRITE_FONT_WEIGHT_SEMI_BOLD,
            13.0f,
            DWRITE_TEXT_ALIGNMENT_TRAILING,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            false,
            m_percentFormat);
        !r) {
        return r;
    }
    if (auto r = makeFormat(
            L"Segoe UI Variable Text",
            DWRITE_FONT_WEIGHT_NORMAL,
            12.5f,
            DWRITE_TEXT_ALIGNMENT_CENTER,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            false,
            m_statusFormat);
        !r) {
        return r;
    }
    if (auto r = makeFormat(
            L"Segoe Fluent Icons",
            DWRITE_FONT_WEIGHT_NORMAL,
            15.0f,
            DWRITE_TEXT_ALIGNMENT_CENTER,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            false,
            m_iconFormat);
        !r) {
        return r;
    }
    if (auto r = makeFormat(
            L"Segoe Fluent Icons",
            DWRITE_FONT_WEIGHT_NORMAL,
            14.0f,
            DWRITE_TEXT_ALIGNMENT_CENTER,
            DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
            false,
            m_smallIconFormat);
        !r) {
        return r;
    }

    return {};
}

Result<void> D2DRenderer::CreateDeviceResources() {
    ReleaseDeviceResources();

    const UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    HRESULT hr = ::D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        createFlags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &m_d3dDevice,
        nullptr,
        nullptr);
    if (FAILED(hr)) {
        hr = ::D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            createFlags,
            featureLevels,
            ARRAYSIZE(featureLevels),
            D3D11_SDK_VERSION,
            &m_d3dDevice,
            nullptr,
            nullptr);
        if (FAILED(hr)) {
            return std::unexpected(FromHResult(hr, L"Failed to create D3D11 device"));
        }
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to query IDXGIDevice"));
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter> dxgiAdapter;
    hr = dxgiDevice->GetAdapter(&dxgiAdapter);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to query DXGI adapter"));
    }

    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory;
    hr = dxgiAdapter->GetParent(IID_PPV_ARGS(&dxgiFactory));
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to query IDXGIFactory2"));
    }

    if (!m_d2dFactory) {
        hr = ::D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1),
            nullptr,
            reinterpret_cast<void**>(m_d2dFactory.GetAddressOf()));
        if (FAILED(hr)) {
            return std::unexpected(FromHResult(hr, L"Failed to create Direct2D factory"));
        }
    }

    hr = m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create Direct2D device"));
    }

    hr = m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create Direct2D device context"));
    }

    // Grayscale AA is required for premultiplied alpha transparency on DirectComposition.
    m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_d2dContext->SetDpi(m_dpi, m_dpi);

    hr = m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &m_brush);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create Direct2D solid brush"));
    }

    DXGI_SWAP_CHAIN_DESC1 swapDesc{};
    swapDesc.Width = m_pixelWidth;
    swapDesc.Height = m_pixelHeight;
    swapDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    swapDesc.SampleDesc.Count = 1;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = 2;
    swapDesc.Scaling = DXGI_SCALING_STRETCH;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    swapDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    hr = dxgiFactory->CreateSwapChainForComposition(m_d3dDevice.Get(), &swapDesc, nullptr, &m_swapChain);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create composition swap chain"));
    }

    hr = ::DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&m_dcompDevice));
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create DirectComposition device"));
    }

    hr = m_dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcompTarget);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create DirectComposition target"));
    }

    hr = m_dcompDevice->CreateVisual(&m_dcompVisual);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create DirectComposition visual"));
    }

    hr = m_dcompVisual->SetContent(m_swapChain.Get());
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to bind swap chain to visual"));
    }

    hr = m_dcompTarget->SetRoot(m_dcompVisual.Get());
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to set DirectComposition root visual"));
    }

    hr = m_dcompDevice->Commit();
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to commit DirectComposition tree"));
    }

    return CreateTargetBitmap();
}

Result<void> D2DRenderer::CreateTargetBitmap() {
    if (!m_swapChain || !m_d2dContext) {
        return std::unexpected(Error{static_cast<std::uint32_t>(E_UNEXPECTED), L"Renderer not initialized"});
    }

    Microsoft::WRL::ComPtr<IDXGISurface> dxgiSurface;
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&dxgiSurface));
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to get swap chain backbuffer"));
    }

    const D2D1_BITMAP_PROPERTIES1 bitmapProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi,
        m_dpi);

    hr = m_d2dContext->CreateBitmapFromDxgiSurface(dxgiSurface.Get(), &bitmapProps, &m_targetBitmap);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create Direct2D target bitmap"));
    }

    m_d2dContext->SetTarget(m_targetBitmap.Get());
    return {};
}

void D2DRenderer::ReleaseDeviceResources() noexcept {
    if (m_d2dContext) {
        m_d2dContext->SetTarget(nullptr);
    }
    m_targetBitmap.Reset();
    m_brush.Reset();
    m_swapChain.Reset();
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();
    m_d2dContext.Reset();
    m_d2dDevice.Reset();
    m_d3dDevice.Reset();
}

Result<void> D2DRenderer::Resize(UINT pixelWidth, UINT pixelHeight, float dpi) {
    const UINT newW = std::max(pixelWidth, 1u);
    const UINT newH = std::max(pixelHeight, 1u);
    const float newDpi = std::max(dpi, 96.0f);

    if (newW == m_pixelWidth && newH == m_pixelHeight && newDpi == m_dpi && m_targetBitmap) {
        return {};
    }

    m_pixelWidth = newW;
    m_pixelHeight = newH;
    m_dpi = newDpi;

    if (!m_swapChain || !m_d2dContext) {
        return CreateDeviceResources();
    }

    // Release target bitmap and unbind target before ResizeBuffers.
    m_d2dContext->SetTarget(nullptr);
    m_targetBitmap.Reset();

    const HRESULT hr = m_swapChain->ResizeBuffers(2, m_pixelWidth, m_pixelHeight, DXGI_FORMAT_UNKNOWN, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return CreateDeviceResources();
    }
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to resize swap chain"));
    }

    m_d2dContext->SetDpi(m_dpi, m_dpi);
    return CreateTargetBitmap();
}

Result<void> D2DRenderer::Render(const UiRenderState& state) {
    if (!m_d2dContext || !m_swapChain || !m_targetBitmap) {
        if (auto initRes = CreateDeviceResources(); !initRes) {
            return initRes;
        }
    }

    auto res = RenderFrame(state);
    if (!res &&
        (res.error().code == static_cast<std::uint32_t>(D2DERR_RECREATE_TARGET) ||
         res.error().code == static_cast<std::uint32_t>(DXGI_ERROR_DEVICE_REMOVED) ||
         res.error().code == static_cast<std::uint32_t>(DXGI_ERROR_DEVICE_RESET))) {
        if (auto recreateRes = CreateDeviceResources(); !recreateRes) {
            return recreateRes;
        }
        return RenderFrame(state);
    }
    return res;
}

Result<void> D2DRenderer::RenderFrame(const UiRenderState& state) {
    if (state.layout == nullptr || state.theme == nullptr) {
        return std::unexpected(Error{static_cast<std::uint32_t>(E_INVALIDARG), L"Invalid render state"});
    }

    const FlyoutLayout& layout = *state.layout;
    const ThemePalette& theme = *state.theme;

    auto setBrushColor = [&](ColorF color) {
        m_brush->SetColor(ToD2D(color));
    };

    m_d2dContext->BeginDraw();
    m_d2dContext->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // Header title
    setBrushColor(theme.textPrimary);
    constexpr wchar_t kTitle[] = L"Brightness";
    m_d2dContext->DrawText(
        kTitle,
        ARRAYSIZE(kTitle) - 1,
        m_titleFormat.Get(),
        ToD2D(layout.headerTitleRect),
        m_brush.Get());

    auto drawIconButton = [&](const RectF& rect, const wchar_t* glyph, HitTargetKind kind, bool activeToggle) {
        const bool isPressed = state.pressed.kind == kind;
        const bool isHovered = state.hovered.kind == kind;

        if (activeToggle) {
            setBrushColor(isPressed ? theme.accentPressed : (isHovered ? theme.accentHover : theme.accent));
            m_d2dContext->FillRoundedRectangle(ToRoundedRect(rect, 6.0f), m_brush.Get());
            setBrushColor(theme.isDarkApp ? ColorF{0.0f, 0.0f, 0.0f, 1.0f} : ColorF{1.0f, 1.0f, 1.0f, 1.0f});
        } else {
            if (isPressed) {
                setBrushColor(theme.buttonPressed);
                m_d2dContext->FillRoundedRectangle(ToRoundedRect(rect, 6.0f), m_brush.Get());
            } else if (isHovered) {
                setBrushColor(theme.buttonHover);
                m_d2dContext->FillRoundedRectangle(ToRoundedRect(rect, 6.0f), m_brush.Get());
            }
            setBrushColor(theme.textSecondary);
        }

        m_d2dContext->DrawText(
            glyph,
            1,
            m_smallIconFormat.Get(),
            ToD2D(rect),
            m_brush.Get());
    };

    if (layout.showLinkButton) {
        drawIconButton(layout.linkButtonRect, L"\uE71B", HitTargetKind::LinkButton, state.linkDisplays);
    }
    drawIconButton(layout.refreshButtonRect, L"\uE72C", HitTargetKind::RefreshButton, false);

    // Subtle divider
    setBrushColor(theme.divider);
    m_d2dContext->FillRectangle(ToD2D(layout.dividerRect), m_brush.Get());

    if (state.monitors.empty()) {
        if (state.isLoading) {
            setBrushColor(theme.textSecondary);
            constexpr wchar_t kLoading[] = L"Detecting displays...";
            m_d2dContext->DrawText(
                kLoading,
                ARRAYSIZE(kLoading) - 1,
                m_statusFormat.Get(),
                ToD2D(layout.emptyStateRect),
                m_brush.Get());
        } else {
            RectF iconRect = layout.emptyStateRect;
            iconRect.top += 10.0f;
            iconRect.bottom = iconRect.top + 28.0f;
            setBrushColor(theme.textSecondary);
            m_d2dContext->DrawText(L"\uE7F4", 1, m_iconFormat.Get(), ToD2D(iconRect), m_brush.Get());

            RectF msgRect = layout.emptyStateRect;
            msgRect.top = iconRect.bottom + 2.0f;
            msgRect.bottom = msgRect.top + 24.0f;
            constexpr wchar_t kNoDisplays[] = L"No displays detected";
            m_d2dContext->DrawText(
                kNoDisplays,
                ARRAYSIZE(kNoDisplays) - 1,
                m_statusFormat.Get(),
                ToD2D(msgRect),
                m_brush.Get());

            RectF hintRect = layout.emptyStateRect;
            hintRect.top = msgRect.bottom;
            setBrushColor(theme.textDisabled);
            constexpr wchar_t kHint[] = L"Click refresh to scan again";
            m_d2dContext->DrawText(
                kHint,
                ARRAYSIZE(kHint) - 1,
                m_statusFormat.Get(),
                ToD2D(hintRect),
                m_brush.Get());
        }
    } else {
        const std::size_t count = std::min(state.monitors.size(), layout.rows.size());
        for (std::size_t i = 0; i < count; ++i) {
            const MonitorInfo& mon = state.monitors[i];
            const MonitorRowLayout& row = layout.rows[i];

            if (state.showKeyboardFocus && state.focusedMonitor == i) {
                setBrushColor(theme.focusRing);
                m_d2dContext->DrawRoundedRectangle(ToRoundedRect(row.rowRect, 8.0f), m_brush.Get(), 1.5f);
            }

            setBrushColor(mon.ddcSupported ? theme.textSecondary : theme.textDisabled);
            m_d2dContext->DrawText(L"\uE7F4", 1, m_iconFormat.Get(), ToD2D(row.iconRect), m_brush.Get());

            setBrushColor(mon.ddcSupported ? theme.textPrimary : theme.textDisabled);
            m_d2dContext->DrawText(
                mon.name.c_str(),
                static_cast<UINT32>(mon.name.size()),
                m_nameFormat.Get(),
                ToD2D(row.nameRect),
                m_brush.Get());

            if (mon.ddcSupported) {
                const std::wstring pctText = std::format(L"{}%", mon.brightnessPercent);
                setBrushColor(theme.textPrimary);
                m_d2dContext->DrawText(
                    pctText.c_str(),
                    static_cast<UINT32>(pctText.size()),
                    m_percentFormat.Get(),
                    ToD2D(row.percentRect),
                    m_brush.Get());

                const float trackRadius = FlyoutLayout::kTrackHeight * 0.5f;
                const float thumbX = PercentToSliderX(row.trackRect, mon.brightnessPercent);
                const float thumbY = (row.trackRect.top + row.trackRect.bottom) * 0.5f;

                // Inactive track
                setBrushColor(theme.trackInactive);
                m_d2dContext->FillRoundedRectangle(ToRoundedRect(row.trackRect, trackRadius), m_brush.Get());

                // Active track
                RectF activeTrack = row.trackRect;
                activeTrack.right = std::clamp(thumbX, row.trackRect.left, row.trackRect.right);
                if (activeTrack.Width() > 0.5f) {
                    setBrushColor(theme.accent);
                    m_d2dContext->FillRoundedRectangle(ToRoundedRect(activeTrack, trackRadius), m_brush.Get());
                }

                // Fluent slider thumb
                const bool isDragging = state.draggingMonitor == i;
                const bool isPressed = isDragging || (state.pressed.kind == HitTargetKind::Slider && state.pressed.monitorIndex == i);
                const bool isHovered = (state.hovered.kind == HitTargetKind::Slider && state.hovered.monitorIndex == i);

                const D2D1_POINT_2F center = D2D1::Point2F(thumbX, thumbY);
                const D2D1_ELLIPSE outerThumb = D2D1::Ellipse(center, FlyoutLayout::kThumbRadius, FlyoutLayout::kThumbRadius);

                setBrushColor(theme.thumbFill);
                m_d2dContext->FillEllipse(outerThumb, m_brush.Get());

                setBrushColor(theme.thumbBorder);
                m_d2dContext->DrawEllipse(outerThumb, m_brush.Get(), 1.0f);

                const float innerRadius = isPressed ? 4.5f : (isHovered ? 6.8f : 5.5f);
                setBrushColor(isPressed ? theme.accentPressed : (isHovered ? theme.accentHover : theme.thumbInner));
                m_d2dContext->FillEllipse(D2D1::Ellipse(center, innerRadius, innerRadius), m_brush.Get());
            } else {
                setBrushColor(theme.textDisabled);
                const wchar_t* statusPtr = mon.statusText.empty() ? L"DDC/CI not supported" : mon.statusText.c_str();
                const UINT32 statusLen = mon.statusText.empty()
                                             ? static_cast<UINT32>(wcslen(L"DDC/CI not supported"))
                                             : static_cast<UINT32>(mon.statusText.size());
                m_d2dContext->DrawText(
                    statusPtr,
                    statusLen,
                    m_statusFormat.Get(),
                    ToD2D(row.sliderHitRect),
                    m_brush.Get());
            }
        }
    }

    const HRESULT endHr = m_d2dContext->EndDraw();
    if (FAILED(endHr)) {
        return std::unexpected(FromHResult(endHr, L"Direct2D EndDraw failed"));
    }

    const HRESULT presentHr = m_swapChain->Present(1, 0);
    if (FAILED(presentHr)) {
        return std::unexpected(FromHResult(presentHr, L"DXGI Present failed"));
    }

    return {};
}

} // namespace brightness::ui
