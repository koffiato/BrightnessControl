#pragma once

#include "core/raii.hpp"

#include <windows.h>
#include <shellapi.h>

#include <optional>
#include <string>
#include <string_view>

namespace brightness::ui {

enum TrayMenuCommand : UINT {
    IDM_SHOW = 1001,
    IDM_REFRESH = 1002,
    IDM_AUTOSTART = 1003,
    IDM_EXIT = 1004,
};

[[nodiscard]] UniqueHIcon CreateSunIcon(
    int sizePx,
    bool lightColor,
    float brightnessRatio = 1.0f,
    float rotationRad = 0.0f);

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;
    TrayIcon(TrayIcon&&) = delete;
    TrayIcon& operator=(TrayIcon&&) = delete;

    bool Add(HWND hwnd, UINT callbackMsg, UINT dpi, bool isDarkTaskbar);
    void UpdateThemeAndDpi(UINT dpi, bool isDarkTaskbar);
    void UpdateVisual(float brightnessRatio, float rotationRad);
    void UpdateTooltip(std::wstring_view tooltip);
    void UpdateState(float brightnessRatio, float rotationRad, std::wstring_view tooltip);
    void Recreate();
    void Remove() noexcept;

    [[nodiscard]] std::optional<RECT> GetRect() const noexcept;
    [[nodiscard]] UINT ShowContextMenu(HWND owner, bool autostartEnabled) const;

private:
    static constexpr UINT kTrayIconId = 1;

    void ApplyIconIdentity(NOTIFYICONDATAW& nid) const noexcept;
    void ApplyTooltip(NOTIFYICONDATAW& nid) const noexcept;
    [[nodiscard]] UniqueHIcon BuildCurrentIcon() const;

    HWND m_hwnd = nullptr;
    UINT m_callbackMsg = 0;
    UINT m_dpi = 96;
    bool m_isDarkTaskbar = true;
    bool m_added = false;
    bool m_useGuid = true;
    float m_brightnessRatio = 1.0f;
    float m_rotationRad = 0.0f;
    std::wstring m_tooltip = L"BrightnessControl";
    UniqueHIcon m_icon;
};

} // namespace brightness::ui
