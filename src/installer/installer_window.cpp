#include "installer/installer_window.hpp"

#include "core/raii.hpp"
#include "installer_resource.h"
#include "version.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <utility>
#include <vector>

namespace brightness::installer {

namespace {

[[nodiscard]] UINT QueryDpiForMonitorHandle(HMONITOR monitor) noexcept {
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (monitor != nullptr && SUCCEEDED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return std::max(dpiX, 96u);
    }
    return 96u;
}

[[nodiscard]] D2D1_COLOR_F ToD2D(ui::ColorF c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

[[nodiscard]] D2D1_RECT_F ToD2D(const ui::RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

[[nodiscard]] D2D1_ROUNDED_RECT ToRounded(const ui::RectF& r, float radius) noexcept {
    return D2D1::RoundedRect(ToD2D(r), radius, radius);
}

} // namespace

InstallerWindow::InstallerWindow(InstallerArgs args)
    : m_args(std::move(args)) {
    m_installDir = ResolveInstallDir(m_args);
    m_isUpgrade = IsAlreadyInstalled(m_installDir);
    m_theme = ui::LoadSystemTheme();
}

InstallerWindow::~InstallerWindow() {
    StopWorker();
}

void InstallerWindow::StopWorker() noexcept {
    if (m_workerThread.joinable()) {
        m_workerThread.request_stop();
        m_workerThread.join();
    }
}

bool InstallerWindow::CreateAndShow(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &InstallerWindow::StaticWndProc;
    wc.hInstance = instance;
    wc.hIcon = ::LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = ::LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClassName;

    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        ::MessageBoxW(
            nullptr,
            L"BrightnessControl Setup could not register its window class.",
            L"BrightnessControl Setup",
            MB_OK | MB_ICONERROR);
        return false;
    }

    POINT cursorPt{};
    ::GetCursorPos(&cursorPt);
    HMONITOR mon = ::MonitorFromPoint(cursorPt, MONITOR_DEFAULTTOPRIMARY);
    m_dpi = QueryDpiForMonitorHandle(mon);

    ComputeLayout();

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP;

    const int clientW = ToPx(m_layout.width);
    const int clientH = ToPx(m_layout.height);
    RECT windowRect{0, 0, clientW, clientH};
    ::AdjustWindowRectExForDpi(&windowRect, style, FALSE, exStyle, m_dpi);

    const int winW = windowRect.right - windowRect.left;
    const int winH = windowRect.bottom - windowRect.top;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!::GetMonitorInfoW(mon, &mi)) {
        mi.rcWork = RECT{0, 0, 1920, 1040};
    }

    const int posX = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - winW) / 2;
    const int posY = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - winH) / 2;

    const wchar_t* windowTitle = m_args.uninstallMode
                                     ? L"BrightnessControl Uninstall"
                                     : L"BrightnessControl Setup";

    m_hwnd = ::CreateWindowExW(
        exStyle,
        kWindowClassName,
        windowTitle,
        style,
        posX,
        posY,
        winW,
        winH,
        nullptr,
        nullptr,
        instance,
        this);
    if (m_hwnd == nullptr) {
        ::MessageBoxW(
            nullptr,
            L"BrightnessControl Setup could not create its window.",
            L"BrightnessControl Setup",
            MB_OK | MB_ICONERROR);
        return false;
    }

    ApplyDwmAttributes();

    UINT initW = static_cast<UINT>(std::max(clientW, 1));
    UINT initH = static_cast<UINT>(std::max(clientH, 1));
    RECT actualClient{};
    if (::GetClientRect(m_hwnd, &actualClient)) {
        initW = static_cast<UINT>(std::max<LONG>(actualClient.right - actualClient.left, 1));
        initH = static_cast<UINT>(std::max<LONG>(actualClient.bottom - actualClient.top, 1));
    }

    if (auto res = InitializeGraphics(initW, initH); !res) {
        const std::wstring errMsg = res.error().message;
        ::DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
        const std::wstring msgText = std::format(
            L"BrightnessControl Setup could not initialize graphics.\n\n{}",
            errMsg);
        ::MessageBoxW(
            nullptr,
            msgText.c_str(),
            L"BrightnessControl Setup",
            MB_OK | MB_ICONERROR);
        return false;
    }

    m_graphicsInitialized = true;
    m_shouldQuitOnDestroy = true;
    Render();
    ::ShowWindow(m_hwnd, SW_SHOW);
    ::UpdateWindow(m_hwnd);
    return true;
}

LRESULT CALLBACK InstallerWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    InstallerWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<InstallerWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self != nullptr) {
            self->m_hwnd = hwnd;
        }
    } else {
        self = reinterpret_cast<InstallerWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

LRESULT InstallerWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        ::BeginPaint(m_hwnd, &ps);
        ::EndPaint(m_hwnd, &ps);
        Render();
        return 0;
    }

    case WM_CLOSE:
        if (m_state == UiState::Running) {
            return 0;
        }
        ::DestroyWindow(m_hwnd);
        return 0;

    case WM_APP_PROGRESS: {
        Render();
        return 0;
    }

    case WM_APP_COMPLETE: {
        std::optional<Result<void>> completion;
        {
            std::lock_guard lock(m_workerMutex);
            completion = std::move(m_pendingCompletion);
            m_pendingCompletion.reset();
        }
        if (completion) {
            if (*completion) {
                m_state = UiState::Succeeded;
                {
                    std::lock_guard lock(m_workerMutex);
                    m_progress.percent = 100;
                }
                m_resultMessage = m_args.uninstallMode
                                      ? L"BrightnessControl has been removed from your PC."
                                      : L"BrightnessControl is installed and ready.";
                m_focused = HitKind::PrimaryButton;
            } else {
                m_state = UiState::Failed;
                m_resultMessage = completion->error().message;
                m_focused = HitKind::SecondaryButton;
            }
        }
        Render();
        return 0;
    }

    case WM_MOUSEMOVE:
        OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_MOUSELEAVE:
        m_trackingMouseLeave = false;
        m_hovered = HitKind::None;
        if (::GetCapture() != m_hwnd) {
            m_pressed = HitKind::None;
        }
        Render();
        return 0;

    case WM_CAPTURECHANGED:
        if (m_pressed != HitKind::None) {
            m_pressed = HitKind::None;
            Render();
        }
        return 0;

    case WM_LBUTTONDOWN:
        OnLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_LBUTTONUP:
        OnLButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_KEYDOWN:
        OnKeyDown(wParam);
        return 0;

    case WM_SETTINGCHANGE:
        m_theme = ui::LoadSystemTheme();
        ui::EnableDarkModeMenus();
        ApplyDwmAttributes();
        if (m_graphicsInitialized) {
            Render();
        }
        return 0;

    case WM_DPICHANGED: {
        m_dpi = std::max<UINT>(HIWORD(wParam), 96u);
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested != nullptr) {
            ::SetWindowPos(
                m_hwnd,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (m_graphicsInitialized) {
            RECT clientRc{};
            ::GetClientRect(m_hwnd, &clientRc);
            (void)ResizeGraphics(
                static_cast<UINT>(std::max<LONG>(clientRc.right - clientRc.left, 1)),
                static_cast<UINT>(std::max<LONG>(clientRc.bottom - clientRc.top, 1)));
            Render();
        }
        return 0;
    }

    case WM_DESTROY:
        StopWorker();
        m_graphicsInitialized = false;
        ReleaseDeviceResources();
        m_hwnd = nullptr;
        if (m_shouldQuitOnDestroy) {
            ::PostQuitMessage(0);
        }
        return 0;

    default:
        break;
    }

    return ::DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

void InstallerWindow::ApplyDwmAttributes() {
    if (m_hwnd == nullptr) {
        return;
    }

    const MARGINS margins{-1, -1, -1, -1};
    ::DwmExtendFrameIntoClientArea(m_hwnd, &margins);

    const BOOL darkMode = m_theme.isDarkApp ? TRUE : FALSE;
    ::DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    const DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_MAINWINDOW;
    ::DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
}

void InstallerWindow::ComputeLayout() {
    m_layout.width = 460.0f;
    m_layout.height = m_args.uninstallMode ? 285.0f : 390.0f;

    constexpr float kPad = 24.0f;
    const float right = m_layout.width - kPad;

    m_layout.badgeRect = {kPad, 20.0f, kPad + 42.0f, 62.0f};
    m_layout.titleRect = {kPad + 54.0f, 18.0f, right - 64.0f, 44.0f};
    m_layout.versionRect = {right - 56.0f, 22.0f, right, 42.0f};
    m_layout.subtitleRect = {kPad + 54.0f, 43.0f, right, 63.0f};

    m_layout.cardRect = {kPad, 80.0f, right, 136.0f};
    m_layout.cardLabelRect = {kPad + 14.0f, 88.0f, right - 14.0f, 108.0f};
    m_layout.cardPathRect = {kPad + 14.0f, 109.0f, right - 14.0f, 130.0f};

    if (!m_args.uninstallMode) {
        float y = 152.0f;
        for (std::size_t i = 0; i < 4; ++i) {
            m_layout.checkboxRowRects[i] = {kPad, y, right, y + 30.0f};
            m_layout.checkboxBoxRects[i] = {kPad, y + 6.0f, kPad + 18.0f, y + 24.0f};
            m_layout.checkboxTextRects[i] = {kPad + 28.0f, y, right, y + 30.0f};
            y += 32.0f;
        }
        m_layout.statusTextRect = {kPad, 286.0f, right, 308.0f};
        m_layout.progressTrackRect = {kPad, 312.0f, right, 318.0f};
        m_layout.bannerRect = {kPad, 286.0f, right, 322.0f};
    } else {
        m_layout.uninstallSummaryRect = {kPad, 148.0f, right, 198.0f};
        m_layout.statusTextRect = {kPad, 196.0f, right, 216.0f};
        m_layout.progressTrackRect = {kPad, 220.0f, right, 226.0f};
        m_layout.bannerRect = {kPad, 196.0f, right, 228.0f};
    }

    const float btnTop = m_layout.height - 54.0f;
    const float btnBottom = btnTop + 34.0f;
    const float btnW = 104.0f;
    const float gap = 10.0f;

    m_layout.primaryButtonRect = {right - btnW, btnTop, right, btnBottom};
    m_layout.secondaryButtonRect = {right - btnW * 2.0f - gap, btnTop, right - btnW - gap, btnBottom};
}

Result<void> InstallerWindow::InitializeGraphics(UINT pixelWidth, UINT pixelHeight) {
    m_pixelWidth = std::max(pixelWidth, 1u);
    m_pixelHeight = std::max(pixelHeight, 1u);

    if (auto res = CreateTextFormats(); !res) {
        return res;
    }
    return CreateDeviceResources();
}

Result<void> InstallerWindow::CreateTextFormats() {
    if (!m_dwriteFactory) {
        const HRESULT hr = ::DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf()));
        if (FAILED(hr)) {
            return std::unexpected(FromHResult(hr, L"Failed to create DirectWrite factory"));
        }
    }

    auto makeFmt = [&](const wchar_t* family,
                       DWRITE_FONT_WEIGHT weight,
                       float size,
                       DWRITE_TEXT_ALIGNMENT align,
                       DWRITE_WORD_WRAPPING wrap,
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
            return std::unexpected(FromHResult(hr, L"Failed to create text format"));
        }
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(wrap);
        if (ellipsis) {
            Microsoft::WRL::ComPtr<IDWriteInlineObject> sign;
            if (SUCCEEDED(m_dwriteFactory->CreateEllipsisTrimmingSign(fmt.Get(), &sign))) {
                DWRITE_TRIMMING trimming{};
                trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                fmt->SetTrimming(&trimming, sign.Get());
            }
        }
        out = std::move(fmt);
        return {};
    };

    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.0f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_titleFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_badgeTextFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 13.0f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP, false, m_bodyFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_bodyBoldFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_captionFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 12.5f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_NO_WRAP, true, m_pathFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_buttonFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 20.0f, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_iconFormat); !r) { return r; }
    if (auto r = makeFmt(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 12.0f, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_NO_WRAP, false, m_smallIconFormat); !r) { return r; }

    return {};
}

Result<void> InstallerWindow::CreateDeviceResources() {
    ReleaseDeviceResources();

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
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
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
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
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
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"IDXGIDevice query failed")); }

    Microsoft::WRL::ComPtr<IDXGIAdapter> dxgiAdapter;
    hr = dxgiDevice->GetAdapter(&dxgiAdapter);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"GetAdapter failed")); }

    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory;
    hr = dxgiAdapter->GetParent(IID_PPV_ARGS(&dxgiFactory));
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"IDXGIFactory2 query failed")); }

    if (!m_d2dFactory) {
        hr = ::D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1),
            nullptr,
            reinterpret_cast<void**>(m_d2dFactory.GetAddressOf()));
        if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"D2D1CreateFactory failed")); }
    }

    hr = m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateDevice failed")); }

    hr = m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateDeviceContext failed")); }

    m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_d2dContext->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));

    hr = m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &m_brush);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateSolidColorBrush failed")); }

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
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateSwapChainForComposition failed")); }

    hr = ::DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&m_dcompDevice));
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"DCompositionCreateDevice failed")); }

    hr = m_dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcompTarget);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateTargetForHwnd failed")); }

    hr = m_dcompDevice->CreateVisual(&m_dcompVisual);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateVisual failed")); }

    hr = m_dcompVisual->SetContent(m_swapChain.Get());
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"SetContent failed")); }

    hr = m_dcompTarget->SetRoot(m_dcompVisual.Get());
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"SetRoot failed")); }

    hr = m_dcompDevice->Commit();
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"Commit failed")); }

    return CreateTargetBitmap();
}

Result<void> InstallerWindow::CreateTargetBitmap() {
    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"GetBuffer failed")); }

    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(m_dpi),
        static_cast<float>(m_dpi));

    hr = m_d2dContext->CreateBitmapFromDxgiSurface(surface.Get(), &props, &m_targetBitmap);
    if (FAILED(hr)) { return std::unexpected(FromHResult(hr, L"CreateBitmapFromDxgiSurface failed")); }

    m_d2dContext->SetTarget(m_targetBitmap.Get());
    return {};
}

Result<void> InstallerWindow::ResizeGraphics(UINT pixelWidth, UINT pixelHeight) {
    m_pixelWidth = std::max(pixelWidth, 1u);
    m_pixelHeight = std::max(pixelHeight, 1u);

    if (!m_swapChain || !m_d2dContext) {
        return CreateDeviceResources();
    }

    m_d2dContext->SetTarget(nullptr);
    m_targetBitmap.Reset();

    const HRESULT hr = m_swapChain->ResizeBuffers(2, m_pixelWidth, m_pixelHeight, DXGI_FORMAT_UNKNOWN, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return CreateDeviceResources();
    }
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"ResizeBuffers failed"));
    }

    m_d2dContext->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
    return CreateTargetBitmap();
}

void InstallerWindow::ReleaseDeviceResources() noexcept {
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

bool InstallerWindow::HasTextFormats() const noexcept {
    return m_titleFormat && m_badgeTextFormat && m_bodyFormat && m_bodyBoldFormat &&
           m_captionFormat && m_pathFormat && m_buttonFormat && m_iconFormat &&
           m_smallIconFormat;
}

void InstallerWindow::Render() {
    if (m_hwnd == nullptr || !m_graphicsInitialized) {
        return;
    }
    if (!HasTextFormats()) {
        if (!CreateTextFormats()) {
            return;
        }
    }
    if (!m_d2dContext || !m_swapChain || !m_targetBitmap || !m_brush) {
        if (!CreateDeviceResources()) {
            return;
        }
    }
    if (!HasTextFormats() || !m_d2dContext || !m_swapChain || !m_targetBitmap || !m_brush) {
        return;
    }
    RenderFrame();
}

void InstallerWindow::RenderFrame() {
    auto setColor = [&](ui::ColorF c) {
        m_brush->SetColor(ToD2D(c));
    };

    const ui::ColorF cardBg = m_theme.isDarkApp
                                  ? ui::ColorF{1.0f, 1.0f, 1.0f, 0.05f}
                                  : ui::ColorF{1.0f, 1.0f, 1.0f, 0.55f};
    const ui::ColorF cardBorder = m_theme.isDarkApp
                                      ? ui::ColorF{1.0f, 1.0f, 1.0f, 0.08f}
                                      : ui::ColorF{0.0f, 0.0f, 0.0f, 0.08f};
    const ui::ColorF accentText = m_theme.isDarkApp
                                      ? ui::ColorF{0.0f, 0.0f, 0.0f, 1.0f}
                                      : ui::ColorF{1.0f, 1.0f, 1.0f, 1.0f};

    m_d2dContext->BeginDraw();
    m_d2dContext->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // App badge
    setColor(m_theme.accent);
    m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.badgeRect, 10.0f), m_brush.Get());
    setColor(accentText);
    m_d2dContext->DrawText(L"\uE706", 1, m_iconFormat.Get(), ToD2D(m_layout.badgeRect), m_brush.Get());

    // Header title + version pill + subtitle
    const wchar_t* titleText = m_args.uninstallMode ? L"Uninstall BrightnessControl" : L"BrightnessControl";
    setColor(m_theme.textPrimary);
    m_d2dContext->DrawText(
        titleText,
        static_cast<UINT32>(wcslen(titleText)),
        m_titleFormat.Get(),
        ToD2D(m_layout.titleRect),
        m_brush.Get());

    setColor(cardBg);
    m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.versionRect, 10.0f), m_brush.Get());
    setColor(cardBorder);
    m_d2dContext->DrawRoundedRectangle(ToRounded(m_layout.versionRect, 10.0f), m_brush.Get(), 1.0f);
    setColor(m_theme.textSecondary);
    constexpr wchar_t kVersion[] = APP_VERSION_LABEL;
    m_d2dContext->DrawText(kVersion, ARRAYSIZE(kVersion) - 1, m_badgeTextFormat.Get(), ToD2D(m_layout.versionRect), m_brush.Get());

    const wchar_t* subtitle = m_args.uninstallMode
                                  ? L"Remove BrightnessControl from this PC"
                                  : L"Native Windows 11 DDC/CI monitor brightness control";
    setColor(m_theme.textSecondary);
    m_d2dContext->DrawText(
        subtitle,
        static_cast<UINT32>(wcslen(subtitle)),
        m_captionFormat.Get(),
        ToD2D(m_layout.subtitleRect),
        m_brush.Get());

    // Target location card
    setColor(cardBg);
    m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.cardRect, 8.0f), m_brush.Get());
    setColor(cardBorder);
    m_d2dContext->DrawRoundedRectangle(ToRounded(m_layout.cardRect, 8.0f), m_brush.Get(), 1.0f);

    const wchar_t* locLabel = m_args.uninstallMode ? L"Installed location" : L"Install location";
    setColor(m_theme.textSecondary);
    m_d2dContext->DrawText(
        locLabel,
        static_cast<UINT32>(wcslen(locLabel)),
        m_captionFormat.Get(),
        ToD2D(m_layout.cardLabelRect),
        m_brush.Get());

    const std::wstring dirStr = m_installDir.native();
    setColor(m_theme.textPrimary);
    m_d2dContext->DrawText(
        dirStr.c_str(),
        static_cast<UINT32>(dirStr.size()),
        m_pathFormat.Get(),
        ToD2D(m_layout.cardPathRect),
        m_brush.Get());

    if (!m_args.uninstallMode) {
        const std::array<const wchar_t*, 4> labels = {
            L"Start with Windows",
            L"Create Start Menu shortcut",
            L"Create Desktop shortcut",
            L"Launch BrightnessControl after install",
        };
        const std::array<bool, 4> checked = {
            m_args.enableAutostart,
            m_args.createStartMenuShortcut,
            m_args.createDesktopShortcut,
            m_args.launchAfterInstall,
        };
        const bool interactive = (m_state == UiState::Idle);

        for (std::size_t i = 0; i < 4; ++i) {
            const HitKind kind = static_cast<HitKind>(static_cast<int>(HitKind::Checkbox0) + static_cast<int>(i));
            const bool isHovered = interactive && (m_hovered == kind);
            const bool isPressed = interactive && (m_pressed == kind);

            if (isHovered || isPressed) {
                ui::RectF rowHighlight = m_layout.checkboxRowRects[i];
                rowHighlight.left -= 6.0f;
                rowHighlight.right += 6.0f;
                setColor(isPressed ? m_theme.buttonPressed : m_theme.buttonHover);
                m_d2dContext->FillRoundedRectangle(ToRounded(rowHighlight, 6.0f), m_brush.Get());
            }

            if (m_showFocusRing && interactive && m_focused == kind) {
                ui::RectF focusRect = m_layout.checkboxRowRects[i];
                focusRect.left -= 6.0f;
                focusRect.right += 6.0f;
                setColor(m_theme.focusRing);
                m_d2dContext->DrawRoundedRectangle(ToRounded(focusRect, 6.0f), m_brush.Get(), 1.25f);
            }

            const ui::RectF& box = m_layout.checkboxBoxRects[i];
            if (checked[i]) {
                setColor(interactive ? m_theme.accent : m_theme.textDisabled);
                m_d2dContext->FillRoundedRectangle(ToRounded(box, 4.0f), m_brush.Get());
                setColor(accentText);
                m_d2dContext->DrawText(L"\uE73E", 1, m_smallIconFormat.Get(), ToD2D(box), m_brush.Get());
            } else {
                setColor(interactive ? m_theme.textSecondary : m_theme.textDisabled);
                m_d2dContext->DrawRoundedRectangle(ToRounded(box, 4.0f), m_brush.Get(), 1.25f);
            }

            setColor(interactive ? m_theme.textPrimary : m_theme.textDisabled);
            m_d2dContext->DrawText(
                labels[i],
                static_cast<UINT32>(wcslen(labels[i])),
                m_bodyFormat.Get(),
                ToD2D(m_layout.checkboxTextRects[i]),
                m_brush.Get());
        }
    } else {
        setColor(m_theme.textSecondary);
        constexpr wchar_t kUninstallInfo[] =
            L"This will stop BrightnessControl, remove shortcuts and startup settings, and delete the application files.";
        m_d2dContext->DrawText(
            kUninstallInfo,
            ARRAYSIZE(kUninstallInfo) - 1,
            m_bodyFormat.Get(),
            ToD2D(m_layout.uninstallSummaryRect),
            m_brush.Get());
    }

    // Progress / result feedback
    if (m_state == UiState::Running) {
        InstallProgress prog;
        {
            std::lock_guard lock(m_workerMutex);
            prog = m_progress;
        }
        setColor(m_theme.textSecondary);
        m_d2dContext->DrawText(
            prog.status.c_str(),
            static_cast<UINT32>(prog.status.size()),
            m_captionFormat.Get(),
            ToD2D(m_layout.statusTextRect),
            m_brush.Get());

        setColor(m_theme.trackInactive);
        m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.progressTrackRect, 3.0f), m_brush.Get());

        const float frac = std::clamp(static_cast<float>(prog.percent) / 100.0f, 0.0f, 1.0f);
        if (frac > 0.0f) {
            ui::RectF fill = m_layout.progressTrackRect;
            fill.right = fill.left + fill.Width() * frac;
            setColor(m_theme.accent);
            m_d2dContext->FillRoundedRectangle(ToRounded(fill, 3.0f), m_brush.Get());
        }
    } else if (m_state == UiState::Succeeded || m_state == UiState::Failed) {
        const bool ok = (m_state == UiState::Succeeded);
        const ui::ColorF bannerBg = ok
                                        ? (m_theme.isDarkApp ? ui::ColorF{0.18f, 0.65f, 0.35f, 0.22f}
                                                             : ui::ColorF{0.10f, 0.55f, 0.25f, 0.14f})
                                        : (m_theme.isDarkApp ? ui::ColorF{0.85f, 0.22f, 0.22f, 0.22f}
                                                             : ui::ColorF{0.78f, 0.14f, 0.14f, 0.14f});
        setColor(bannerBg);
        m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.bannerRect, 6.0f), m_brush.Get());

        ui::RectF iconR = m_layout.bannerRect;
        iconR.left += 8.0f;
        iconR.right = iconR.left + 22.0f;
        setColor(ok ? m_theme.accent : ui::ColorF{0.95f, 0.40f, 0.40f, 1.0f});
        m_d2dContext->DrawText(ok ? L"\uE73E" : L"\uE783", 1, m_smallIconFormat.Get(), ToD2D(iconR), m_brush.Get());

        ui::RectF msgR = m_layout.bannerRect;
        msgR.left = iconR.right + 4.0f;
        msgR.right -= 8.0f;
        setColor(m_theme.textPrimary);
        m_d2dContext->DrawText(
            m_resultMessage.c_str(),
            static_cast<UINT32>(m_resultMessage.size()),
            m_captionFormat.Get(),
            ToD2D(msgR),
            m_brush.Get());
    }

    // Secondary button (Cancel / Close)
    {
        const bool enabled = (m_state != UiState::Running);
        const bool isHovered = enabled && (m_hovered == HitKind::SecondaryButton);
        const bool isPressed = enabled && (m_pressed == HitKind::SecondaryButton);
        const ui::ColorF bg = isPressed
                                  ? m_theme.buttonPressed
                                  : (isHovered ? m_theme.buttonHover : cardBg);
        setColor(bg);
        m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.secondaryButtonRect, 6.0f), m_brush.Get());
        setColor(cardBorder);
        m_d2dContext->DrawRoundedRectangle(ToRounded(m_layout.secondaryButtonRect, 6.0f), m_brush.Get(), 1.0f);

        if (m_showFocusRing && enabled && m_focused == HitKind::SecondaryButton) {
            setColor(m_theme.focusRing);
            m_d2dContext->DrawRoundedRectangle(ToRounded(m_layout.secondaryButtonRect, 6.0f), m_brush.Get(), 1.5f);
        }

        const wchar_t* secLabel = (m_state == UiState::Succeeded || m_state == UiState::Failed) ? L"Close" : L"Cancel";
        setColor(enabled ? m_theme.textPrimary : m_theme.textDisabled);
        m_d2dContext->DrawText(
            secLabel,
            static_cast<UINT32>(wcslen(secLabel)),
            m_buttonFormat.Get(),
            ToD2D(m_layout.secondaryButtonRect),
            m_brush.Get());
    }

    // Primary button (Install / Upgrade / Uninstall / Finish)
    {
        const bool enabled = (m_state == UiState::Idle || m_state == UiState::Succeeded);
        const bool isHovered = enabled && (m_hovered == HitKind::PrimaryButton);
        const bool isPressed = enabled && (m_pressed == HitKind::PrimaryButton);
        const ui::ColorF bg = !enabled
                                  ? m_theme.trackInactive
                                  : (isPressed ? m_theme.accentPressed : (isHovered ? m_theme.accentHover : m_theme.accent));
        setColor(bg);
        m_d2dContext->FillRoundedRectangle(ToRounded(m_layout.primaryButtonRect, 6.0f), m_brush.Get());

        if (m_showFocusRing && enabled && m_focused == HitKind::PrimaryButton) {
            setColor(m_theme.focusRing);
            m_d2dContext->DrawRoundedRectangle(ToRounded(m_layout.primaryButtonRect, 6.0f), m_brush.Get(), 1.5f);
        }

        const wchar_t* priLabel = L"Install";
        if (m_state == UiState::Succeeded) {
            priLabel = L"Finish";
        } else if (m_state == UiState::Running) {
            priLabel = m_args.uninstallMode ? L"Removing..." : L"Installing...";
        } else if (m_args.uninstallMode) {
            priLabel = L"Uninstall";
        } else if (m_isUpgrade) {
            priLabel = L"Upgrade";
        }

        setColor(enabled ? accentText : m_theme.textDisabled);
        m_d2dContext->DrawText(
            priLabel,
            static_cast<UINT32>(wcslen(priLabel)),
            m_buttonFormat.Get(),
            ToD2D(m_layout.primaryButtonRect),
            m_brush.Get());
    }

    const HRESULT endHr = m_d2dContext->EndDraw();
    if (endHr == D2DERR_RECREATE_TARGET) {
        if (CreateDeviceResources()) {
            ::InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    if (SUCCEEDED(endHr)) {
        const HRESULT presentHr = m_swapChain->Present(1, 0);
        if (presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_RESET) {
            if (CreateDeviceResources()) {
                ::InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
    }
}

InstallerWindow::HitKind InstallerWindow::HitTest(float dipX, float dipY) const noexcept {
    if (m_layout.primaryButtonRect.Contains(dipX, dipY)) {
        return HitKind::PrimaryButton;
    }
    if (m_layout.secondaryButtonRect.Contains(dipX, dipY)) {
        return HitKind::SecondaryButton;
    }
    if (!m_args.uninstallMode && m_state == UiState::Idle) {
        for (std::size_t i = 0; i < 4; ++i) {
            if (m_layout.checkboxRowRects[i].Contains(dipX, dipY)) {
                return static_cast<HitKind>(static_cast<int>(HitKind::Checkbox0) + static_cast<int>(i));
            }
        }
    }
    return HitKind::None;
}

void InstallerWindow::OnMouseMove(int pxX, int pxY) {
    if (!m_trackingMouseLeave) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = m_hwnd;
        if (::TrackMouseEvent(&tme)) {
            m_trackingMouseLeave = true;
        }
    }

    const HitKind hit = HitTest(ToDip(pxX), ToDip(pxY));
    if (hit != m_hovered) {
        m_hovered = hit;
        Render();
    }
}

void InstallerWindow::OnLButtonDown(int pxX, int pxY) {
    m_showFocusRing = false;
    m_pressed = HitTest(ToDip(pxX), ToDip(pxY));
    if (m_pressed != HitKind::None) {
        ::SetCapture(m_hwnd);
    }
    Render();
}

void InstallerWindow::OnLButtonUp(int pxX, int pxY) {
    const HitKind hit = HitTest(ToDip(pxX), ToDip(pxY));
    const HitKind wasPressed = m_pressed;
    m_pressed = HitKind::None;
    m_hovered = hit;

    if (::GetCapture() == m_hwnd) {
        ::ReleaseCapture();
    }

    if (hit != HitKind::None && hit == wasPressed) {
        ActivateTarget(hit);
    }
    if (m_hwnd != nullptr) {
        Render();
    }
}

void InstallerWindow::OnKeyDown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        if (m_state != UiState::Running) {
            ::DestroyWindow(m_hwnd);
        }
        return;
    }

    if (vk == VK_RETURN) {
        if (m_state == UiState::Idle || m_state == UiState::Succeeded) {
            ActivateTarget(HitKind::PrimaryButton);
            if (m_hwnd != nullptr) {
                Render();
            }
        } else if (m_state == UiState::Failed) {
            ::DestroyWindow(m_hwnd);
        }
        return;
    }

    std::vector<HitKind> order;
    if (m_state == UiState::Idle && !m_args.uninstallMode) {
        order = {
            HitKind::Checkbox0,
            HitKind::Checkbox1,
            HitKind::Checkbox2,
            HitKind::Checkbox3,
            HitKind::SecondaryButton,
            HitKind::PrimaryButton,
        };
    } else if (m_state == UiState::Idle || m_state == UiState::Succeeded) {
        order = {HitKind::SecondaryButton, HitKind::PrimaryButton};
    } else if (m_state == UiState::Failed) {
        order = {HitKind::SecondaryButton};
    }

    if (order.empty()) {
        return;
    }

    if (vk == VK_SPACE) {
        m_showFocusRing = true;
        ActivateTarget(m_focused);
        if (m_hwnd != nullptr) {
            Render();
        }
        return;
    }

    if (vk == VK_TAB || vk == VK_DOWN || vk == VK_UP) {
        m_showFocusRing = true;
        const bool backward = (vk == VK_UP) || (vk == VK_TAB && (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
        const auto it = std::ranges::find(order, m_focused);
        if (it == order.end()) {
            m_focused = order.front();
        } else {
            const auto idx = static_cast<std::ptrdiff_t>(std::distance(order.begin(), it));
            const auto count = static_cast<std::ptrdiff_t>(order.size());
            const auto next = (idx + (backward ? -1 : 1) + count) % count;
            m_focused = order[static_cast<std::size_t>(next)];
        }
        Render();
    }
}

void InstallerWindow::ActivateTarget(HitKind target) {
    switch (target) {
    case HitKind::Checkbox0:
        if (m_state == UiState::Idle) { m_args.enableAutostart = !m_args.enableAutostart; }
        break;
    case HitKind::Checkbox1:
        if (m_state == UiState::Idle) { m_args.createStartMenuShortcut = !m_args.createStartMenuShortcut; }
        break;
    case HitKind::Checkbox2:
        if (m_state == UiState::Idle) { m_args.createDesktopShortcut = !m_args.createDesktopShortcut; }
        break;
    case HitKind::Checkbox3:
        if (m_state == UiState::Idle) { m_args.launchAfterInstall = !m_args.launchAfterInstall; }
        break;
    case HitKind::SecondaryButton:
        if (m_state != UiState::Running) {
            ::DestroyWindow(m_hwnd);
        }
        break;
    case HitKind::PrimaryButton:
        if (m_state == UiState::Idle) {
            StartOperation();
        } else if (m_state == UiState::Succeeded) {
            ::DestroyWindow(m_hwnd);
        }
        break;
    case HitKind::None:
        break;
    }
}

void InstallerWindow::StartOperation() {
    StopWorker();
    m_state = UiState::Running;
    {
        std::lock_guard lock(m_workerMutex);
        m_progress = {0, m_args.uninstallMode ? L"Starting uninstallation..." : L"Starting installation..."};
        m_pendingCompletion.reset();
    }

    const InstallerArgs argsCopy = m_args;
    const HWND targetHwnd = m_hwnd;

    m_workerThread = std::jthread([this, argsCopy, targetHwnd](std::stop_token) {
        ComScope workerCom;

        auto progressCb = [this, targetHwnd](const InstallProgress& prog) {
            {
                std::lock_guard lock(m_workerMutex);
                m_progress = prog;
            }
            if (targetHwnd != nullptr) {
                ::PostMessageW(targetHwnd, WM_APP_PROGRESS, 0, 0);
            }
        };

        Result<void> opResult;
        try {
            if (argsCopy.uninstallMode) {
                opResult = RunUninstall(argsCopy, progressCb, /*deferSelfDelete=*/true);
            } else {
                auto installRes = RunInstall(argsCopy, progressCb);
                if (!installRes) {
                    opResult = std::unexpected(std::move(installRes.error()));
                }
            }
        } catch (...) {
            opResult = std::unexpected(Error{ERROR_GEN_FAILURE, L"An unexpected error occurred during setup."});
        }

        {
            std::lock_guard lock(m_workerMutex);
            m_pendingCompletion = std::move(opResult);
        }
        if (targetHwnd != nullptr) {
            ::PostMessageW(targetHwnd, WM_APP_COMPLETE, 0, 0);
        }
    });
}

float InstallerWindow::ToDip(int px) const noexcept {
    return static_cast<float>(px) * 96.0f / static_cast<float>(m_dpi);
}

int InstallerWindow::ToPx(float dip) const noexcept {
    return static_cast<int>(std::lround(dip * static_cast<float>(m_dpi) / 96.0f));
}

} // namespace brightness::installer
