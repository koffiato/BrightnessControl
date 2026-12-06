#include "ui/tray_icon.hpp"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace brightness::ui {

namespace {

// Stable GUID for this tray icon across taskbar restarts.
constexpr GUID kTrayIconGuid = {
    0x7A3E4C91,
    0x5F2B,
    0x4D8C,
    {0x9E, 0x63, 0x1B, 0x8F, 0x4E, 0x20, 0xA9, 0xC4},
};

[[nodiscard]] float DistanceToSegment(float px, float py, float ax, float ay, float bx, float by) noexcept {
    const float vx = bx - ax;
    const float vy = by - ay;
    const float wx = px - ax;
    const float wy = py - ay;
    const float lenSq = vx * vx + vy * vy;
    const float t = lenSq > 0.0f ? std::clamp((wx * vx + wy * vy) / lenSq, 0.0f, 1.0f) : 0.0f;
    const float dx = px - (ax + t * vx);
    const float dy = py - (ay + t * vy);
    return std::sqrt(dx * dx + dy * dy);
}

[[nodiscard]] float SmoothCoverage(float signedDist, float aaWidth) noexcept {
    return std::clamp(0.5f - signedDist / aaWidth, 0.0f, 1.0f);
}

} // namespace

UniqueHIcon CreateSunIcon(int sizePx, bool lightColor) {
    const int size = std::max(sizePx, 16);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* rawBits = nullptr;
    HDC screenDc = ::GetDC(nullptr);
    UniqueHBitmap colorBitmap(::CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &rawBits, nullptr, 0));
    ::ReleaseDC(nullptr, screenDc);

    if (!colorBitmap || rawBits == nullptr) {
        return {};
    }

    auto* pixels = static_cast<std::uint8_t*>(rawBits);
    const std::uint8_t rgb = lightColor ? 255 : 26;

    const float half = static_cast<float>(size) * 0.5f;
    const float ringCenterR = half * 0.38f;
    const float ringHalfThickness = std::max(0.85f, half * 0.095f);
    const float rayInnerR = half * 0.62f;
    const float rayOuterR = half * 0.88f;
    const float rayHalfThickness = std::max(0.75f, half * 0.082f);
    const float aaWidth = 0.35f;

    constexpr int kSubSamples = 4;
    constexpr float kInvSub = 1.0f / static_cast<float>(kSubSamples);
    constexpr float kInvTotalSamples = 1.0f / static_cast<float>(kSubSamples * kSubSamples);

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float alphaSum = 0.0f;

            for (int sy = 0; sy < kSubSamples; ++sy) {
                for (int sx = 0; sx < kSubSamples; ++sx) {
                    const float px = static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) * kInvSub;
                    const float py = static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) * kInvSub;

                    const float dx = px - half;
                    const float dy = py - half;
                    const float distCenter = std::sqrt(dx * dx + dy * dy);

                    // Hollow center ring
                    float minSignedDist = std::abs(distCenter - ringCenterR) - ringHalfThickness;

                    // 8 radial rays
                    for (int k = 0; k < 8; ++k) {
                        const float angle = static_cast<float>(k) * (std::numbers::pi_v<float> / 4.0f);
                        const float cosA = std::cos(angle);
                        const float sinA = std::sin(angle);
                        const float ax = half + rayInnerR * cosA;
                        const float ay = half + rayInnerR * sinA;
                        const float bx = half + rayOuterR * cosA;
                        const float by = half + rayOuterR * sinA;
                        const float rayDist = DistanceToSegment(px, py, ax, ay, bx, by) - rayHalfThickness;
                        minSignedDist = std::min(minSignedDist, rayDist);
                    }

                    alphaSum += SmoothCoverage(minSignedDist, aaWidth);
                }
            }

            const float alpha = std::clamp(alphaSum * kInvTotalSamples, 0.0f, 1.0f);
            const auto aByte = static_cast<std::uint8_t>(std::lround(alpha * 255.0f));
            const auto premul = static_cast<std::uint8_t>(std::lround(static_cast<float>(rgb) * alpha));

            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) +
                                     static_cast<std::size_t>(x)) *
                                    4;
            pixels[idx + 0] = premul; // B
            pixels[idx + 1] = premul; // G
            pixels[idx + 2] = premul; // R
            pixels[idx + 3] = aByte;  // A
        }
    }

    const int maskStride = ((size + 15) / 16) * 2;
    std::vector<std::uint8_t> maskBits(static_cast<std::size_t>(maskStride) * static_cast<std::size_t>(size), 0);
    UniqueHBitmap maskBitmap(::CreateBitmap(size, size, 1, 1, maskBits.data()));
    if (!maskBitmap) {
        return {};
    }

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBitmap.Get();
    ii.hbmColor = colorBitmap.Get();
    return UniqueHIcon(::CreateIconIndirect(&ii));
}

TrayIcon::~TrayIcon() {
    Remove();
}

void TrayIcon::RebuildIcon(UINT dpi, bool isDarkTaskbar) {
    m_dpi = std::max(dpi, 96u);
    m_isDarkTaskbar = isDarkTaskbar;
    const int iconPx = ::GetSystemMetricsForDpi(SM_CXSMICON, m_dpi);
    m_icon = CreateSunIcon(iconPx, m_isDarkTaskbar);
}

bool TrayIcon::Add(HWND hwnd, UINT callbackMsg, UINT dpi, bool isDarkTaskbar) {
    m_hwnd = hwnd;
    m_callbackMsg = callbackMsg;
    RebuildIcon(dpi, isDarkTaskbar);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP | NIF_GUID;
    nid.uCallbackMessage = m_callbackMsg;
    nid.hIcon = m_icon.Get();
    nid.guidItem = kTrayIconGuid;
    ::wcsncpy_s(nid.szTip, L"BrightnessControl", _TRUNCATE);

    if (!::Shell_NotifyIconW(NIM_ADD, &nid)) {
        // If a previous instance crashed and left a stale GUID registration, try deleting and re-adding once.
        ::Shell_NotifyIconW(NIM_DELETE, &nid);
        if (!::Shell_NotifyIconW(NIM_ADD, &nid)) {
            m_added = false;
            return false;
        }
    }

    nid.uVersion = NOTIFYICON_VERSION_4;
    ::Shell_NotifyIconW(NIM_SETVERSION, &nid);
    m_added = true;
    return true;
}

void TrayIcon::UpdateThemeAndDpi(UINT dpi, bool isDarkTaskbar) {
    RebuildIcon(dpi, isDarkTaskbar);
    if (!m_added || m_hwnd == nullptr) {
        return;
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uFlags = NIF_ICON | NIF_GUID;
    nid.hIcon = m_icon.Get();
    nid.guidItem = kTrayIconGuid;
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::Recreate() {
    if (m_hwnd != nullptr) {
        m_added = false;
        Add(m_hwnd, m_callbackMsg, m_dpi, m_isDarkTaskbar);
    }
}

void TrayIcon::Remove() noexcept {
    if (!m_added || m_hwnd == nullptr) {
        return;
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uFlags = NIF_GUID;
    nid.guidItem = kTrayIconGuid;
    ::Shell_NotifyIconW(NIM_DELETE, &nid);
    m_added = false;
}

std::optional<RECT> TrayIcon::GetRect() const noexcept {
    if (!m_added || m_hwnd == nullptr) {
        return std::nullopt;
    }

    NOTIFYICONIDENTIFIER nii{};
    nii.cbSize = sizeof(nii);
    nii.hWnd = m_hwnd;
    nii.guidItem = kTrayIconGuid;

    RECT rc{};
    if (SUCCEEDED(::Shell_NotifyIconGetRect(&nii, &rc))) {
        return rc;
    }
    return std::nullopt;
}

UINT TrayIcon::ShowContextMenu(HWND owner, bool autostartEnabled) const {
    UniqueHMenu menu(::CreatePopupMenu());
    if (!menu) {
        return 0;
    }

    ::AppendMenuW(menu.Get(), MF_STRING, IDM_SHOW, L"Show Brightness");
    ::SetMenuDefaultItem(menu.Get(), IDM_SHOW, FALSE);
    ::AppendMenuW(menu.Get(), MF_STRING, IDM_REFRESH, L"Refresh Displays");
    ::AppendMenuW(
        menu.Get(),
        MF_STRING | (autostartEnabled ? MF_CHECKED : MF_UNCHECKED),
        IDM_AUTOSTART,
        L"Start with Windows");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, IDM_EXIT, L"Exit");

    POINT pt{};
    ::GetCursorPos(&pt);

    ::SetForegroundWindow(owner);
    const UINT cmd = ::TrackPopupMenuEx(
        menu.Get(),
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
        pt.x,
        pt.y,
        owner,
        nullptr);
    ::PostMessageW(owner, WM_NULL, 0, 0);
    return cmd;
}

} // namespace brightness::ui
