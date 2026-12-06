#pragma once

#include "core/error.hpp"
#include "core/monitor.hpp"
#include "ui/layout.hpp"
#include "ui/theme.hpp"

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstddef>
#include <optional>
#include <span>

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
};

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer() = default;

    D2DRenderer(const D2DRenderer&) = delete;
    D2DRenderer& operator=(const D2DRenderer&) = delete;
    D2DRenderer(D2DRenderer&&) = delete;
    D2DRenderer& operator=(D2DRenderer&&) = delete;

    [[nodiscard]] Result<void> Initialize(HWND hwnd, UINT pixelWidth, UINT pixelHeight, float dpi);
    [[nodiscard]] Result<void> Resize(UINT pixelWidth, UINT pixelHeight, float dpi);
    [[nodiscard]] Result<void> Render(const UiRenderState& state);

private:
    [[nodiscard]] Result<void> CreateDeviceResources();
    [[nodiscard]] Result<void> CreateTextResources();
    [[nodiscard]] Result<void> CreateTargetBitmap();
    void ReleaseDeviceResources() noexcept;
    [[nodiscard]] Result<void> RenderFrame(const UiRenderState& state);

    HWND m_hwnd = nullptr;
    UINT m_pixelWidth = 1;
    UINT m_pixelHeight = 1;
    float m_dpi = 96.0f;

    Microsoft::WRL::ComPtr<ID3D11Device> m_d3dDevice;
    Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device> m_d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_d2dContext;
    Microsoft::WRL::ComPtr<IDCompositionDevice> m_dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_dcompVisual;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_targetBitmap;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;

    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwriteFactory;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_titleFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_nameFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_percentFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_statusFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_iconFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_smallIconFormat;
};

} // namespace brightness::ui
