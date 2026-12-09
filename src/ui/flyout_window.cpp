#include "ui/flyout_window.hpp"

#include "core/autostart.hpp"
#include "core/brightness_math.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace brightness::ui {

namespace {

[[nodiscard]] UINT QueryDpiForMonitorHandle(HMONITOR monitor) noexcept {
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (monitor != nullptr && SUCCEEDED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return std::max(dpiX, 96u);
    }
    return 96u;
}

[[nodiscard]] bool AreSystemAnimationsEnabled() noexcept {
    BOOL enabled = TRUE;
    if (::SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return enabled != FALSE;
    }
    return true;
}

} // namespace

FlyoutWindow::FlyoutWindow(std::unique_ptr<IMonitorBackend> backend) {
    m_theme = LoadSystemTheme();

    WorkerCallbacks callbacks;
    callbacks.onMonitorsRefreshed = [this](std::vector<MonitorInfo> monitors) {
        {
            std::lock_guard lock(m_pendingMutex);
            m_pendingMonitors = std::move(monitors);
            m_hasPendingMonitors = true;
        }
        const HWND hwnd = m_callbackHwnd.load(std::memory_order_acquire);
        if (hwnd != nullptr) {
            ::PostMessageW(hwnd, WM_APP_MONITORS_READY, 0, 0);
        }
    };
    callbacks.onBrightnessApplied = [this](MonitorId id, Result<void> result) {
        const HWND hwnd = m_callbackHwnd.load(std::memory_order_acquire);
        if (!result && hwnd != nullptr) {
            ::PostMessageW(hwnd, WM_APP_BRIGHTNESS_RESULT, static_cast<WPARAM>(id), 0);
        }
    };

    m_worker = std::make_unique<MonitorWorker>(std::move(backend), std::move(callbacks));
}

FlyoutWindow::~FlyoutWindow() {
    m_callbackHwnd.store(nullptr, std::memory_order_release);
    if (m_worker) {
        m_worker->Stop();
        m_worker.reset();
    }
    m_trayIcon.Remove();
}

bool FlyoutWindow::Create(HINSTANCE instance) {
    m_taskbarCreatedMsg = ::RegisterWindowMessageW(L"TaskbarCreated");
    m_showExistingMsg = ::RegisterWindowMessageW(kShowMessageName);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &FlyoutWindow::StaticWndProc;
    wc.hInstance = instance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClassName;

    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    UpdateLayout();

    const POINT origin{0, 0};
    HMONITOR primaryMon = ::MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    m_dpi = QueryDpiForMonitorHandle(primaryMon);

    const int pxW = ToPx(m_layout.width);
    const int pxH = ToPx(m_layout.height);

    m_hwnd = ::CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kWindowClassName,
        L"BrightnessControl",
        WS_POPUP | WS_CAPTION | WS_THICKFRAME,
        0,
        0,
        pxW,
        pxH,
        nullptr,
        nullptr,
        instance,
        this);
    if (m_hwnd == nullptr) {
        return false;
    }
    m_callbackHwnd.store(m_hwnd, std::memory_order_release);

    ApplyDwmAttributes();
    ::SetWindowPos(
        m_hwnd,
        nullptr,
        0,
        0,
        0,
        0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    (void)m_hidListener.Register(m_hwnd);
    m_trayIcon.Add(m_hwnd, WM_APP_TRAY, m_dpi, m_theme.isDarkTaskbar);
    m_worker->RequestRefresh();
    return true;
}

LRESULT CALLBACK FlyoutWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    FlyoutWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<FlyoutWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self != nullptr) {
            self->m_hwnd = hwnd;
            self->m_callbackHwnd.store(hwnd, std::memory_order_release);
        }
    } else {
        self = reinterpret_cast<FlyoutWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self != nullptr) {
        try {
            return self->HandleMessage(msg, wParam, lParam);
        } catch (...) {
            return 0;
        }
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT FlyoutWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg != 0 && msg == m_taskbarCreatedMsg) {
        m_trayIcon.Recreate();
        return 0;
    }
    if (msg != 0 && msg == m_showExistingMsg) {
        ShowFlyout();
        return 0;
    }

    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam == TRUE) {
            return 0;
        }
        break;

    case WM_NCHITTEST:
        return HTCLIENT;

    case WM_NCACTIVATE: {
        const LRESULT res = ::DefWindowProcW(m_hwnd, msg, TRUE, static_cast<LPARAM>(-1));
        if (::IsWindowVisible(m_hwnd)) {
            ::InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return res;
    }

    case WM_NCPAINT:
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = ::BeginPaint(m_hwnd, &ps);
        RECT rc{};
        ::GetClientRect(m_hwnd, &rc);
        const UINT pxW = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 1));
        const UINT pxH = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 1));

        UiRenderState state;
        state.monitors = m_monitors;
        state.layout = &m_layout;
        state.theme = &m_theme;
        state.isLoading = m_isLoading;
        state.linkDisplays = m_linkDisplays;
        state.hovered = m_hovered;
        state.pressed = m_pressed;
        state.draggingMonitor = m_draggingMonitor;
        state.focusedMonitor = m_focusedMonitor;
        state.showKeyboardFocus = m_showKeyboardFocus;
        state.contentOpacity = m_anim.Opacity();
        m_lastRenderedOpacity = state.contentOpacity;

        m_renderer.Paint(hdc, m_hwnd, pxW, pxH, static_cast<float>(m_dpi), state);
        ::EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_THEMECHANGED:
        m_renderer.ReleaseBuffers();
        if (::IsWindowVisible(m_hwnd)) {
            Render();
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            m_lastDeactivateTick = ::GetTickCount64();
            HideFlyout();
        }
        return 0;

    case WM_APP_TRAY:
        HandleTrayMessage(wParam, lParam);
        return 0;

    case WM_APP_MONITORS_READY: {
        std::vector<MonitorInfo> updated;
        bool hasData = false;
        {
            std::lock_guard lock(m_pendingMutex);
            if (m_hasPendingMonitors) {
                updated = std::move(m_pendingMonitors);
                m_hasPendingMonitors = false;
                hasData = true;
            }
        }
        if (!hasData) {
            return 0;
        }

        // Preserve optimistic brightness while actively dragging a slider.
        if (m_draggingMonitor && *m_draggingMonitor < m_monitors.size()) {
            const MonitorInfo& dragged = m_monitors[*m_draggingMonitor];
            for (auto& mon : updated) {
                if (mon.id == dragged.id ||
                    (!mon.deviceName.empty() && mon.deviceName == dragged.deviceName)) {
                    if (mon.ddcSupported) {
                        mon.brightnessPercent = dragged.brightnessPercent;
                    }
                    break;
                }
            }
        }

        m_monitors = std::move(updated);
        m_isLoading = false;

        if (!m_focusedMonitor || *m_focusedMonitor >= m_monitors.size() ||
            !m_monitors[*m_focusedMonitor].ddcSupported) {
            m_focusedMonitor = FirstControllableMonitor();
        }

        UpdateLayout();
        SyncTrayState();
        if (::IsWindowVisible(m_hwnd)) {
            PositionAndResizeFlyout();
            Render();
        }
        return 0;
    }

    case WM_APP_BRIGHTNESS_RESULT: {
        const auto now = std::chrono::steady_clock::now();
        if (m_worker && (now - m_lastErrorRefreshTime) >= std::chrono::seconds{2}) {
            m_lastErrorRefreshTime = now;
            m_worker->RequestRefresh();
        }
        return 0;
    }

    case WM_MOUSEMOVE:
        OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSELEAVE:
        m_trackingMouseLeave = false;
        if (!m_draggingMonitor) {
            m_hovered = {};
            if (::GetCapture() != m_hwnd) {
                m_pressed = {};
            }
            Render();
            if (m_osdMode && ::IsWindowVisible(m_hwnd)) {
                ::SetTimer(m_hwnd, kOsdHideTimerId, kOsdAutoHideMs, nullptr);
            }
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (m_draggingMonitor || m_pressed.kind != HitTargetKind::None) {
            m_draggingMonitor.reset();
            m_pressed = {};
            if (::IsWindowVisible(m_hwnd)) {
                Render();
            }
        }
        return 0;

    case WM_LBUTTONDOWN:
        OnLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_LBUTTONUP:
        OnLButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSEWHEEL:
        OnMouseWheel(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;

    case WM_KEYDOWN:
        OnKeyDown(wParam);
        return 0;

    case WM_INPUT: {
        const HidInputBatchResult batch = m_hidListener.HandleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
        if (batch.stepCount != 0) {
            HandleHardwareBrightnessStep(batch.stepCount * 5);
        }
        if (m_hidListener.ActiveDirection() != BrightnessKeyDirection::None) {
            if (batch.finalTransition == KeyTransition::PressedUp ||
                batch.finalTransition == KeyTransition::PressedDown) {
                m_keyRepeatInitial = true;
                ::SetTimer(m_hwnd, kKeyRepeatTimerId, kKeyRepeatInitialDelayMs, nullptr);
            }
        } else {
            ::KillTimer(m_hwnd, kKeyRepeatTimerId);
            m_keyRepeatInitial = false;
        }
        if (GET_RAWINPUT_CODE_WPARAM(wParam) == RIM_INPUT) {
            return ::DefWindowProcW(m_hwnd, msg, wParam, lParam);
        }
        return 0;
    }

    case WM_INPUT_DEVICE_CHANGE:
        if (m_hidListener.HandleDeviceChange(wParam, reinterpret_cast<HANDLE>(lParam)) == KeyTransition::Released) {
            ::KillTimer(m_hwnd, kKeyRepeatTimerId);
            m_keyRepeatInitial = false;
        }
        return 0;

    case WM_TIMER:
        if (wParam == kKeyRepeatTimerId) {
            if (m_keyRepeatInitial) {
                m_keyRepeatInitial = false;
                ::SetTimer(m_hwnd, kKeyRepeatTimerId, kKeyRepeatIntervalMs, nullptr);
            }
            const auto dir = m_hidListener.ActiveDirection();
            if (dir == BrightnessKeyDirection::Up) {
                HandleHardwareBrightnessStep(5);
            } else if (dir == BrightnessKeyDirection::Down) {
                HandleHardwareBrightnessStep(-5);
            } else {
                ::KillTimer(m_hwnd, kKeyRepeatTimerId);
                m_keyRepeatInitial = false;
            }
            return 0;
        }
        if (wParam == kOsdHideTimerId) {
            ::KillTimer(m_hwnd, kOsdHideTimerId);
            if (m_osdMode && !m_draggingMonitor && m_hovered.kind == HitTargetKind::None) {
                HideFlyout();
            }
            return 0;
        }
        if (wParam == kAnimTimerId) {
            const bool active = m_anim.Tick(FlyoutAnimation::Clock::now());
            if (m_anim.GetPhase() == FlyoutAnimation::Phase::Hidden) {
                FinishHide();
            } else {
                ApplyAnimationStep();
                if (!active) {
                    ::KillTimer(m_hwnd, kAnimTimerId);
                }
            }
            return 0;
        }
        break;

    case WM_SETTINGCHANGE:
        if (lParam != 0) {
            const auto* param = reinterpret_cast<const wchar_t*>(lParam);
            if (::_wcsicmp(param, L"ImmersiveColorSet") != 0 &&
                ::_wcsicmp(param, L"WindowsThemeElement") != 0) {
                return 0;
            }
        }
        m_theme = LoadSystemTheme();
        EnableDarkModeMenus();
        ApplyDwmAttributes();
        m_trayIcon.UpdateThemeAndDpi(m_dpi, m_theme.isDarkTaskbar);
        if (::IsWindowVisible(m_hwnd)) {
            Render();
        }
        return 0;

    case WM_DPICHANGED: {
        m_dpi = std::max<UINT>(HIWORD(wParam), 96u);
        m_trayIcon.UpdateThemeAndDpi(m_dpi, m_theme.isDarkTaskbar);
        PositionAndResizeFlyout();
        if (::IsWindowVisible(m_hwnd)) {
            Render();
        }
        return 0;
    }

    case WM_DISPLAYCHANGE:
        if (m_worker) {
            m_worker->RequestRefresh();
        }
        return 0;

    case WM_POWERBROADCAST:
        if (wParam == PBT_APMRESUMEAUTOMATIC && m_worker) {
            m_worker->RequestRefresh();
        }
        return TRUE;

    case WM_DESTROY:
        m_callbackHwnd.store(nullptr, std::memory_order_release);
        ::KillTimer(m_hwnd, kKeyRepeatTimerId);
        ::KillTimer(m_hwnd, kOsdHideTimerId);
        ::KillTimer(m_hwnd, kAnimTimerId);
        m_hidListener.Unregister();
        if (m_worker) {
            m_worker->Stop();
            m_worker.reset();
        }
        m_renderer.ReleaseBuffers();
        m_trayIcon.Remove();
        m_hwnd = nullptr;
        ::PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return ::DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

void FlyoutWindow::ApplyDwmAttributes() {
    if (m_hwnd == nullptr) {
        return;
    }

    const BOOL darkMode = m_theme.isDarkApp ? TRUE : FALSE;
    ::DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    const DWM_WINDOW_CORNER_PREFERENCE cornerPref = DWMWCP_ROUND;
    ::DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    const DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_MAINWINDOW;
    ::DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));

    const MARGINS margins{-1, -1, -1, -1};
    ::DwmExtendFrameIntoClientArea(m_hwnd, &margins);
}

void FlyoutWindow::UpdateLayout() {
    const std::size_t controllable = static_cast<std::size_t>(std::ranges::count_if(
        m_monitors,
        [](const MonitorInfo& m) { return m.ddcSupported; }));
    if (controllable < 2) {
        m_linkDisplays = false;
    }
    m_layout = ComputeFlyoutLayout(m_monitors.size(), controllable, m_isLoading);
}

void FlyoutWindow::ComputeAnchorGeometry() {
    if (m_hwnd == nullptr) {
        return;
    }

    UpdateLayout();

    const std::optional<RECT> trayRect = m_trayIcon.GetRect();
    HMONITOR targetMonitor = nullptr;
    if (trayRect) {
        targetMonitor = ::MonitorFromRect(&*trayRect, MONITOR_DEFAULTTONEAREST);
    } else {
        POINT pt{};
        ::GetCursorPos(&pt);
        targetMonitor = ::MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    }

    m_dpi = QueryDpiForMonitorHandle(targetMonitor);

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!::GetMonitorInfoW(targetMonitor, &mi)) {
        mi.rcWork = RECT{0, 0, 1920, 1040};
        mi.rcMonitor = RECT{0, 0, 1920, 1080};
    }

    const int pxW = ToPx(m_layout.width);
    const int pxH = ToPx(m_layout.height);
    const int margin = ToPx(12.0f);

    int x = mi.rcWork.right - pxW - margin;
    int y = mi.rcWork.bottom - pxH - margin;

    if (trayRect) {
        const int iconCenterX = (trayRect->left + trayRect->right) / 2;
        x = iconCenterX - pxW / 2;
    }

    // Clamp horizontally inside work area.
    const int minX = mi.rcWork.left + margin;
    const int maxX = std::max(minX, static_cast<int>(mi.rcWork.right) - pxW - margin);
    x = std::clamp(x, minX, maxX);

    // Handle top-aligned taskbar vs bottom-aligned taskbar.
    if (mi.rcWork.top > mi.rcMonitor.top) {
        y = mi.rcWork.top + margin;
        m_slideSign = -1.0f;
    } else {
        y = mi.rcWork.bottom - pxH - margin;
        m_slideSign = 1.0f;
    }
    const int minY = mi.rcWork.top + margin;
    const int maxY = std::max(minY, static_cast<int>(mi.rcWork.bottom) - pxH - margin);
    y = std::clamp(y, minY, maxY);

    m_anchorX = x;
    m_anchorY = y;
    m_anchorW = pxW;
    m_anchorH = pxH;
}

void FlyoutWindow::PositionAndResizeFlyout() {
    if (m_hwnd == nullptr) {
        return;
    }

    ComputeAnchorGeometry();
    const int y = m_anchorY + ToPx(m_anim.OffsetDip());
    ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_anchorX, y, m_anchorW, m_anchorH, SWP_NOACTIVATE);
}

void FlyoutWindow::ApplyAnimationStep() {
    if (m_hwnd == nullptr) {
        return;
    }

    const int y = m_anchorY + ToPx(m_anim.OffsetDip());
    ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_anchorX, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (std::fabs(m_anim.Opacity() - m_lastRenderedOpacity) > 0.005f) {
        Render();
    }
}

void FlyoutWindow::FinishHide() {
    if (m_hwnd == nullptr) {
        return;
    }

    ::KillTimer(m_hwnd, kAnimTimerId);
    ::KillTimer(m_hwnd, kOsdHideTimerId);
    m_anim.ForceHidden();
    m_lastRenderedOpacity = -1.0f;
    ::ShowWindow(m_hwnd, SW_HIDE);
    m_renderer.ReleaseBuffers();
    ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

void FlyoutWindow::Render() {
    if (m_hwnd == nullptr || !::IsWindowVisible(m_hwnd)) {
        return;
    }

    ::InvalidateRect(m_hwnd, nullptr, FALSE);
    ::UpdateWindow(m_hwnd);
}

void FlyoutWindow::ShowFlyout() {
    if (m_hwnd == nullptr) {
        return;
    }

    m_osdMode = false;
    ::KillTimer(m_hwnd, kOsdHideTimerId);
    m_theme = LoadSystemTheme();
    ApplyDwmAttributes();
    m_showKeyboardFocus = false;

    const bool anyDdcSupported = std::ranges::any_of(
        m_monitors,
        [](const MonitorInfo& m) { return m.ddcSupported; });
    if (!m_isLoading && (m_monitors.empty() || !anyDdcSupported)) {
        m_isLoading = m_monitors.empty();
        if (m_worker) {
            m_worker->RequestRefresh();
        }
    }

    ComputeAnchorGeometry();
    m_anim.StartOpen(FlyoutAnimation::Clock::now(), m_slideSign * kOpenSlideDip, AreSystemAnimationsEnabled());
    m_lastRenderedOpacity = -1.0f;

    const int y = m_anchorY + ToPx(m_anim.OffsetDip());
    ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_anchorX, y, m_anchorW, m_anchorH, SWP_NOACTIVATE);
    ::ShowWindow(m_hwnd, SW_SHOW);
    ::InvalidateRect(m_hwnd, nullptr, FALSE);
    ::UpdateWindow(m_hwnd);
    ::SetForegroundWindow(m_hwnd);

    if (m_anim.IsAnimating()) {
        ::SetTimer(m_hwnd, kAnimTimerId, kAnimFrameMs, nullptr);
    } else {
        ::KillTimer(m_hwnd, kAnimTimerId);
    }
}

void FlyoutWindow::ShowFlyoutOsd() {
    if (m_hwnd == nullptr) {
        return;
    }

    const bool wasVisible = ::IsWindowVisible(m_hwnd) != FALSE;
    if (!wasVisible || m_anim.GetPhase() == FlyoutAnimation::Phase::Closing) {
        m_theme = LoadSystemTheme();
        ApplyDwmAttributes();
        m_showKeyboardFocus = false;
        m_osdMode = true;

        ComputeAnchorGeometry();
        m_anim.StartOpen(FlyoutAnimation::Clock::now(), m_slideSign * kOpenSlideDip, AreSystemAnimationsEnabled());
        m_lastRenderedOpacity = -1.0f;

        const int y = m_anchorY + ToPx(m_anim.OffsetDip());
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_anchorX, y, m_anchorW, m_anchorH, SWP_NOACTIVATE);
        if (!wasVisible) {
            ::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
            ::DefWindowProcW(m_hwnd, WM_NCACTIVATE, TRUE, static_cast<LPARAM>(-1));
        }
        ::InvalidateRect(m_hwnd, nullptr, FALSE);
        ::UpdateWindow(m_hwnd);

        if (m_anim.IsAnimating()) {
            ::SetTimer(m_hwnd, kAnimTimerId, kAnimFrameMs, nullptr);
        } else {
            ::KillTimer(m_hwnd, kAnimTimerId);
        }
    } else {
        Render();
    }

    if (m_osdMode) {
        ::SetTimer(m_hwnd, kOsdHideTimerId, kOsdAutoHideMs, nullptr);
    }
}

void FlyoutWindow::HideFlyout() {
    if (m_hwnd == nullptr) {
        return;
    }

    m_osdMode = false;
    ::KillTimer(m_hwnd, kOsdHideTimerId);
    if (m_draggingMonitor) {
        ::ReleaseCapture();
        m_draggingMonitor.reset();
    }
    m_hovered = {};
    m_pressed = {};
    m_showKeyboardFocus = false;

    if (!::IsWindowVisible(m_hwnd)) {
        FinishHide();
        return;
    }

    m_anim.StartClose(FlyoutAnimation::Clock::now(), m_slideSign * kCloseSlideDip, AreSystemAnimationsEnabled());
    if (!m_anim.IsAnimating()) {
        FinishHide();
    } else {
        ::SetTimer(m_hwnd, kAnimTimerId, kAnimFrameMs, nullptr);
    }
}

void FlyoutWindow::ToggleFlyout() {
    if (m_hwnd == nullptr) {
        return;
    }

    if (::IsWindowVisible(m_hwnd) && m_anim.GetPhase() != FlyoutAnimation::Phase::Closing) {
        HideFlyout();
    } else if ((::GetTickCount64() - m_lastDeactivateTick) > 200) {
        ShowFlyout();
    }
}

void FlyoutWindow::HandleTrayMessage(WPARAM, LPARAM lParam) {
    const UINT event = LOWORD(lParam);
    switch (event) {
    case NIN_SELECT:
    case NIN_KEYSELECT:
        ToggleFlyout();
        break;
    case WM_CONTEXTMENU:
        HandleContextMenu();
        break;
    default:
        break;
    }
}

void FlyoutWindow::HandleContextMenu() {
    if (m_hwnd == nullptr) {
        return;
    }

    const bool autostart = IsAutostartEnabled();
    const UINT cmd = m_trayIcon.ShowContextMenu(m_hwnd, autostart);
    switch (cmd) {
    case IDM_SHOW:
        ShowFlyout();
        break;
    case IDM_REFRESH:
        m_isLoading = true;
        if (m_worker) {
            m_worker->RequestRefresh();
        }
        if (::IsWindowVisible(m_hwnd)) {
            Render();
        }
        break;
    case IDM_AUTOSTART:
        (void)SetAutostartEnabled(!autostart);
        break;
    case IDM_EXIT:
        ::DestroyWindow(m_hwnd);
        break;
    default:
        break;
    }
}

void FlyoutWindow::OnMouseMove(int pxX, int pxY) {
    if (m_anim.GetPhase() == FlyoutAnimation::Phase::Closing) {
        return;
    }
    if (!m_trackingMouseLeave) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = m_hwnd;
        if (::TrackMouseEvent(&tme)) {
            m_trackingMouseLeave = true;
        }
    }

    const float dipX = ToDip(pxX);
    const float dipY = ToDip(pxY);

    if (m_draggingMonitor) {
        const std::size_t idx = *m_draggingMonitor;
        if (idx < m_monitors.size() && idx < m_layout.rows.size() && m_monitors[idx].ddcSupported) {
            const int pct = SliderXToPercent(m_layout.rows[idx].trackRect, dipX);
            ApplyBrightnessToMonitor(idx, pct);
            Render();
        }
        return;
    }

    const HitTestResult hit = HitTestLayout(m_layout, dipX, dipY);
    if (hit != m_hovered) {
        m_hovered = hit;
        if (m_osdMode) {
            if (m_hovered.kind != HitTargetKind::None) {
                ::KillTimer(m_hwnd, kOsdHideTimerId);
            } else {
                ::SetTimer(m_hwnd, kOsdHideTimerId, kOsdAutoHideMs, nullptr);
            }
        }
        Render();
    }
}

void FlyoutWindow::OnLButtonDown(int pxX, int pxY) {
    if (m_anim.GetPhase() == FlyoutAnimation::Phase::Closing) {
        return;
    }
    if (m_osdMode) {
        m_osdMode = false;
        ::KillTimer(m_hwnd, kOsdHideTimerId);
        ::SetForegroundWindow(m_hwnd);
    }

    const float dipX = ToDip(pxX);
    const float dipY = ToDip(pxY);

    m_showKeyboardFocus = false;
    const HitTestResult hit = HitTestLayout(m_layout, dipX, dipY);
    m_pressed = hit;

    if (hit.kind == HitTargetKind::Slider && hit.monitorIndex < m_monitors.size()) {
        if (m_monitors[hit.monitorIndex].ddcSupported) {
            m_draggingMonitor = hit.monitorIndex;
            m_focusedMonitor = hit.monitorIndex;
            ::SetCapture(m_hwnd);
            const int pct = SliderXToPercent(m_layout.rows[hit.monitorIndex].trackRect, dipX);
            ApplyBrightnessToMonitor(hit.monitorIndex, pct);
        }
    } else if (hit.kind == HitTargetKind::RefreshButton || hit.kind == HitTargetKind::LinkButton) {
        ::SetCapture(m_hwnd);
    }

    Render();
}

void FlyoutWindow::OnLButtonUp(int pxX, int pxY) {
    const float dipX = ToDip(pxX);
    const float dipY = ToDip(pxY);

    const HitTestResult hit = HitTestLayout(m_layout, dipX, dipY);
    const HitTestResult wasPressed = m_pressed;
    m_draggingMonitor.reset();
    m_pressed = {};
    m_hovered = hit;

    if (::GetCapture() == m_hwnd) {
        ::ReleaseCapture();
    }

    if (wasPressed.kind == HitTargetKind::RefreshButton && hit.kind == HitTargetKind::RefreshButton) {
        m_isLoading = true;
        if (m_worker) {
            m_worker->RequestRefresh();
        }
    } else if (wasPressed.kind == HitTargetKind::LinkButton && hit.kind == HitTargetKind::LinkButton) {
        m_linkDisplays = !m_linkDisplays;
    }

    Render();
}

void FlyoutWindow::OnMouseWheel(int screenX, int screenY, short wheelDelta) {
    if (m_anim.GetPhase() == FlyoutAnimation::Phase::Closing) {
        return;
    }
    POINT pt{screenX, screenY};
    ::ScreenToClient(m_hwnd, &pt);

    const float dipX = ToDip(pt.x);
    const float dipY = ToDip(pt.y);
    const HitTestResult hit = HitTestLayout(m_layout, dipX, dipY);

    std::optional<std::size_t> targetIdx;
    if ((hit.kind == HitTargetKind::Slider || hit.kind == HitTargetKind::MonitorRow) &&
        hit.monitorIndex < m_monitors.size() &&
        m_monitors[hit.monitorIndex].ddcSupported) {
        targetIdx = hit.monitorIndex;
    } else if (m_focusedMonitor && *m_focusedMonitor < m_monitors.size() &&
               m_monitors[*m_focusedMonitor].ddcSupported) {
        targetIdx = m_focusedMonitor;
    } else {
        targetIdx = FirstControllableMonitor();
    }

    if (!targetIdx) {
        return;
    }

    const int steps = wheelDelta / WHEEL_DELTA;
    const int delta = (steps != 0 ? steps : (wheelDelta > 0 ? 1 : -1)) * 5;
    AdjustMonitorByDelta(*targetIdx, delta);
    Render();
}

void FlyoutWindow::OnKeyDown(WPARAM vk) {
    if (m_anim.GetPhase() == FlyoutAnimation::Phase::Closing) {
        return;
    }
    if (vk == VK_ESCAPE) {
        HideFlyout();
        return;
    }

    if (vk == 'R') {
        m_isLoading = true;
        if (m_worker) {
            m_worker->RequestRefresh();
        }
        Render();
        return;
    }

    auto moveFocus = [&](int dir) {
        std::vector<std::size_t> controllable;
        for (std::size_t i = 0; i < m_monitors.size(); ++i) {
            if (m_monitors[i].ddcSupported) {
                controllable.push_back(i);
            }
        }
        if (controllable.empty()) {
            return;
        }
        m_showKeyboardFocus = true;
        if (!m_focusedMonitor) {
            m_focusedMonitor = controllable.front();
            Render();
            return;
        }
        const auto it = std::ranges::find(controllable, *m_focusedMonitor);
        if (it == controllable.end()) {
            m_focusedMonitor = controllable.front();
        } else {
            const std::ptrdiff_t idx = std::distance(controllable.begin(), it);
            const std::ptrdiff_t count = static_cast<std::ptrdiff_t>(controllable.size());
            const std::ptrdiff_t next = (idx + dir + count) % count;
            m_focusedMonitor = controllable[static_cast<std::size_t>(next)];
        }
        Render();
    };

    if (vk == VK_UP) {
        moveFocus(-1);
        return;
    }
    if (vk == VK_DOWN || vk == VK_TAB) {
        const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
        moveFocus((vk == VK_TAB && shift) ? -1 : 1);
        return;
    }

    std::optional<std::size_t> active = m_focusedMonitor;
    if (!active || *active >= m_monitors.size() || !m_monitors[*active].ddcSupported) {
        active = FirstControllableMonitor();
    }
    if (!active) {
        return;
    }

    const int step = (::GetKeyState(VK_SHIFT) & 0x8000) != 0 ? 1 : 5;
    switch (vk) {
    case VK_LEFT:
        m_showKeyboardFocus = true;
        m_focusedMonitor = active;
        AdjustMonitorByDelta(*active, -step);
        Render();
        break;
    case VK_RIGHT:
        m_showKeyboardFocus = true;
        m_focusedMonitor = active;
        AdjustMonitorByDelta(*active, step);
        Render();
        break;
    case VK_HOME:
        m_showKeyboardFocus = true;
        m_focusedMonitor = active;
        ApplyBrightnessToMonitor(*active, 0);
        Render();
        break;
    case VK_END:
        m_showKeyboardFocus = true;
        m_focusedMonitor = active;
        ApplyBrightnessToMonitor(*active, 100);
        Render();
        break;
    default:
        break;
    }
}

void FlyoutWindow::ApplyBrightnessToMonitor(std::size_t index, int percent) {
    if (index >= m_monitors.size() || !m_monitors[index].ddcSupported) {
        return;
    }

    bool anyChanged = false;
    const int clamped = math::ClampPercent(percent);
    if (m_linkDisplays) {
        for (auto& mon : m_monitors) {
            if (!mon.ddcSupported) {
                continue;
            }
            if (mon.brightnessPercent != clamped) {
                mon.brightnessPercent = clamped;
                anyChanged = true;
                if (m_worker) {
                    m_worker->SetBrightness(mon.id, clamped);
                }
            }
        }
    } else {
        auto& mon = m_monitors[index];
        if (mon.brightnessPercent != clamped) {
            mon.brightnessPercent = clamped;
            anyChanged = true;
            if (m_worker) {
                m_worker->SetBrightness(mon.id, clamped);
            }
        }
    }

    if (anyChanged) {
        SyncTrayState();
    }
}

void FlyoutWindow::AdjustMonitorByDelta(std::size_t index, int delta) {
    if (index >= m_monitors.size() || !m_monitors[index].ddcSupported) {
        return;
    }
    const int target = math::StepPercent(m_monitors[index].brightnessPercent, delta);
    ApplyBrightnessToMonitor(index, target);
}

void FlyoutWindow::HandleHardwareBrightnessStep(int delta) {
    const std::optional<std::size_t> firstCtrl = FirstControllableMonitor();
    if (!firstCtrl) {
        if (!m_isLoading && m_worker) {
            m_worker->RequestRefresh();
        }
        ShowFlyoutOsd();
        return;
    }

    if (::IsWindowVisible(m_hwnd) && !m_osdMode && m_showKeyboardFocus &&
        m_focusedMonitor && *m_focusedMonitor < m_monitors.size() &&
        m_monitors[*m_focusedMonitor].ddcSupported) {
        AdjustMonitorByDelta(*m_focusedMonitor, delta);
    } else if (m_linkDisplays) {
        AdjustMonitorByDelta(*firstCtrl, delta);
    } else {
        bool anyChanged = false;
        for (auto& mon : m_monitors) {
            if (!mon.ddcSupported) {
                continue;
            }
            const int target = math::StepPercent(mon.brightnessPercent, delta);
            if (mon.brightnessPercent != target) {
                mon.brightnessPercent = target;
                anyChanged = true;
                if (m_worker) {
                    m_worker->SetBrightness(mon.id, target);
                }
            }
        }
        if (anyChanged) {
            SyncTrayState();
        }
    }

    ShowFlyoutOsd();
}

void FlyoutWindow::SyncTrayState() {
    const std::wstring tooltip = FormatTrayTooltip(m_monitors);

    const auto pct = ComputeTrayBrightnessPercent(m_monitors);
    if (!pct || m_hwnd == nullptr) {
        m_trayIcon.UpdateTooltip(tooltip);
        return;
    }

    m_trayAnim.SnapTo(*pct);
    m_trayIcon.UpdateState(m_trayAnim.BrightnessRatio(), m_trayAnim.RotationRad(), tooltip);
}

std::optional<std::size_t> FlyoutWindow::FirstControllableMonitor() const noexcept {
    for (std::size_t i = 0; i < m_monitors.size(); ++i) {
        if (m_monitors[i].ddcSupported) {
            return i;
        }
    }
    return std::nullopt;
}

float FlyoutWindow::ToDip(int px) const noexcept {
    return static_cast<float>(px) * 96.0f / static_cast<float>(m_dpi);
}

int FlyoutWindow::ToPx(float dip) const noexcept {
    return static_cast<int>(std::lround(dip * static_cast<float>(m_dpi) / 96.0f));
}

} // namespace brightness::ui
