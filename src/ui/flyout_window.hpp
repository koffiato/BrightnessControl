#pragma once

#include "core/hid_brightness.hpp"
#include "core/monitor.hpp"
#include "core/monitor_worker.hpp"
#include "ui/animation.hpp"
#include "ui/fluent_gdi_renderer.hpp"
#include "ui/layout.hpp"
#include "ui/theme.hpp"
#include "ui/tray_icon.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace brightness::ui {

class FlyoutWindow {
public:
    static constexpr wchar_t kWindowClassName[] = L"BrightnessControlFlyoutClass";
    static constexpr wchar_t kShowMessageName[] = L"BrightnessControl.ShowFlyout";

    explicit FlyoutWindow(std::unique_ptr<IMonitorBackend> backend);
    ~FlyoutWindow();

    FlyoutWindow(const FlyoutWindow&) = delete;
    FlyoutWindow& operator=(const FlyoutWindow&) = delete;
    FlyoutWindow(FlyoutWindow&&) = delete;
    FlyoutWindow& operator=(FlyoutWindow&&) = delete;

    [[nodiscard]] bool Create(HINSTANCE instance);
    void ShowFlyout();
    void HideFlyout();
    void ToggleFlyout();

private:
    static constexpr UINT WM_APP_TRAY = WM_APP + 1;
    static constexpr UINT WM_APP_MONITORS_READY = WM_APP + 2;
    static constexpr UINT WM_APP_BRIGHTNESS_RESULT = WM_APP + 3;
    static constexpr UINT_PTR kKeyRepeatTimerId = 1;
    static constexpr UINT_PTR kOsdHideTimerId = 2;
    static constexpr UINT_PTR kAnimTimerId = 3;
    static constexpr UINT kKeyRepeatInitialDelayMs = 400;
    static constexpr UINT kKeyRepeatIntervalMs = 90;
    static constexpr UINT kOsdAutoHideMs = 2000;
    static constexpr UINT kAnimFrameMs = 10;
    static constexpr float kOpenSlideDip = 18.0f;
    static constexpr float kCloseSlideDip = 14.0f;

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplyDwmAttributes();
    void ComputeAnchorGeometry();
    void PositionAndResizeFlyout();
    void ApplyAnimationStep();
    void FinishHide();
    void UpdateLayout();
    void Render();
    void HandleTrayMessage(WPARAM wParam, LPARAM lParam);
    void HandleContextMenu();

    void OnMouseMove(int pxX, int pxY);
    void OnLButtonDown(int pxX, int pxY);
    void OnLButtonUp(int pxX, int pxY);
    void OnMouseWheel(int screenX, int screenY, short wheelDelta);
    void OnKeyDown(WPARAM vk);

    void ApplyBrightnessToMonitor(std::size_t index, int percent);
    void AdjustMonitorByDelta(std::size_t index, int delta);
    void HandleHardwareBrightnessStep(int delta);
    void ShowFlyoutOsd();
    void SyncTrayState();
    [[nodiscard]] std::optional<std::size_t> FirstControllableMonitor() const noexcept;
    [[nodiscard]] float ToDip(int px) const noexcept;
    [[nodiscard]] int ToPx(float dip) const noexcept;

    HWND m_hwnd = nullptr;
    std::atomic<HWND> m_callbackHwnd{nullptr};
    UINT m_dpi = 96;
    UINT m_taskbarCreatedMsg = 0;
    UINT m_showExistingMsg = 0;

    ThemePalette m_theme;
    FlyoutLayout m_layout;
    TrayIcon m_trayIcon;
    FluentGdiRenderer m_renderer;

    std::vector<MonitorInfo> m_monitors;
    bool m_isLoading = true;
    bool m_linkDisplays = false;
    std::chrono::steady_clock::time_point m_lastErrorRefreshTime{};

    HitTestResult m_hovered{};
    HitTestResult m_pressed{};
    std::optional<std::size_t> m_draggingMonitor;
    std::optional<std::size_t> m_focusedMonitor;
    bool m_showKeyboardFocus = false;
    bool m_trackingMouseLeave = false;
    bool m_osdMode = false;
    bool m_keyRepeatInitial = false;
    ULONGLONG m_lastDeactivateTick = 0;

    FlyoutAnimation m_anim;
    TrayIconAnimation m_trayAnim;
    int m_anchorX = 0;
    int m_anchorY = 0;
    int m_anchorW = 0;
    int m_anchorH = 0;
    float m_slideSign = 1.0f;
    float m_lastRenderedOpacity = -1.0f;

    HidBrightnessListener m_hidListener;

    std::mutex m_pendingMutex;
    std::vector<MonitorInfo> m_pendingMonitors;
    bool m_hasPendingMonitors = false;

    std::unique_ptr<MonitorWorker> m_worker;
};

} // namespace brightness::ui
