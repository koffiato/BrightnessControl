#pragma once

#include "installer/installer_engine.hpp"
#include "ui/layout.hpp"
#include "ui/theme.hpp"

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace brightness::installer {

class InstallerWindow {
public:
    static constexpr wchar_t kWindowClassName[] = L"BrightnessControlSetupWindowClass";

    explicit InstallerWindow(InstallerArgs args);
    ~InstallerWindow();

    InstallerWindow(const InstallerWindow&) = delete;
    InstallerWindow& operator=(const InstallerWindow&) = delete;
    InstallerWindow(InstallerWindow&&) = delete;
    InstallerWindow& operator=(InstallerWindow&&) = delete;

    [[nodiscard]] bool CreateAndShow(HINSTANCE instance);
    [[nodiscard]] bool ShouldSelfDeleteOnExit() const noexcept {
        return m_args.uninstallMode && m_state == UiState::Succeeded;
    }
    [[nodiscard]] const std::filesystem::path& InstallDir() const noexcept {
        return m_installDir;
    }

private:
    static constexpr UINT WM_APP_PROGRESS = WM_APP + 10;
    static constexpr UINT WM_APP_COMPLETE = WM_APP + 11;

    enum class UiState {
        Idle,
        Running,
        Succeeded,
        Failed,
    };

    enum class HitKind {
        None,
        Checkbox0,
        Checkbox1,
        Checkbox2,
        Checkbox3,
        PrimaryButton,
        SecondaryButton,
    };

    struct Layout {
        float width = 460.0f;
        float height = 390.0f;
        ui::RectF badgeRect;
        ui::RectF titleRect;
        ui::RectF versionRect;
        ui::RectF subtitleRect;
        ui::RectF cardRect;
        ui::RectF cardLabelRect;
        ui::RectF cardPathRect;
        std::array<ui::RectF, 4> checkboxRowRects;
        std::array<ui::RectF, 4> checkboxBoxRects;
        std::array<ui::RectF, 4> checkboxTextRects;
        ui::RectF uninstallSummaryRect;
        ui::RectF statusTextRect;
        ui::RectF progressTrackRect;
        ui::RectF bannerRect;
        ui::RectF secondaryButtonRect;
        ui::RectF primaryButtonRect;
    };

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplyDwmAttributes();
    void ComputeLayout();
    [[nodiscard]] Result<void> InitializeGraphics(UINT pixelWidth, UINT pixelHeight);
    [[nodiscard]] bool HasTextFormats() const noexcept;
    [[nodiscard]] Result<void> CreateTextFormats();
    [[nodiscard]] Result<void> CreateDeviceResources();
    [[nodiscard]] Result<void> CreateTargetBitmap();
    [[nodiscard]] Result<void> ResizeGraphics(UINT pixelWidth, UINT pixelHeight);
    void ReleaseDeviceResources() noexcept;
    void Render();
    void RenderFrame();

    [[nodiscard]] HitKind HitTest(float dipX, float dipY) const noexcept;
    void OnMouseMove(int pxX, int pxY);
    void OnLButtonDown(int pxX, int pxY);
    void OnLButtonUp(int pxX, int pxY);
    void OnKeyDown(WPARAM vk);
    void ActivateTarget(HitKind target);
    void StartOperation();
    void StopWorker() noexcept;

    [[nodiscard]] float ToDip(int px) const noexcept;
    [[nodiscard]] int ToPx(float dip) const noexcept;

    InstallerArgs m_args;
    std::filesystem::path m_installDir;
    bool m_isUpgrade = false;

    HWND m_hwnd = nullptr;
    bool m_graphicsInitialized = false;
    bool m_shouldQuitOnDestroy = false;
    UINT m_dpi = 96;
    ui::ThemePalette m_theme;
    Layout m_layout;
    UiState m_state = UiState::Idle;

    HitKind m_hovered = HitKind::None;
    HitKind m_pressed = HitKind::None;
    HitKind m_focused = HitKind::PrimaryButton;
    bool m_showFocusRing = false;
    bool m_trackingMouseLeave = false;

    std::mutex m_workerMutex;
    InstallProgress m_progress;
    std::wstring m_resultMessage;
    std::optional<Result<void>> m_pendingCompletion;
    std::jthread m_workerThread;

    UINT m_pixelWidth = 1;
    UINT m_pixelHeight = 1;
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
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_badgeTextFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_bodyFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_bodyBoldFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_captionFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_pathFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_buttonFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_iconFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_smallIconFormat;
};

} // namespace brightness::installer
