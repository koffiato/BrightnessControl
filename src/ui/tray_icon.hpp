#pragma once

#include "core/raii.hpp"

#include <windows.h>

#include <optional>

namespace brightness::ui {

enum TrayMenuCommand : UINT {
    IDM_SHOW = 1001,
    IDM_REFRESH = 1002,
    IDM_AUTOSTART = 1003,
    IDM_EXIT = 1004,
};

[[nodiscard]] UniqueHIcon CreateSunIcon(int sizePx, bool lightColor);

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
    void Recreate();
    void Remove() noexcept;

    [[nodiscard]] std::optional<RECT> GetRect() const noexcept;
    [[nodiscard]] UINT ShowContextMenu(HWND owner, bool autostartEnabled) const;

private:
    void RebuildIcon(UINT dpi, bool isDarkTaskbar);

    HWND m_hwnd = nullptr;
    UINT m_callbackMsg = 0;
    UINT m_dpi = 96;
    bool m_isDarkTaskbar = true;
    bool m_added = false;
    UniqueHIcon m_icon;
};

} // namespace brightness::ui
