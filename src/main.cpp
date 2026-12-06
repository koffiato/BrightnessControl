#include "core/ddc_backend.hpp"
#include "core/raii.hpp"
#include "ui/flyout_window.hpp"
#include "ui/theme.hpp"

#include <windows.h>

#include <cstring>
#include <memory>

namespace {

[[nodiscard]] bool HasFlag(const wchar_t* cmdLine, const wchar_t* flag) noexcept {
    return cmdLine != nullptr && ::wcsstr(cmdLine, flag) != nullptr;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    brightness::UniqueHandle instanceMutex;
    if (!HasFlag(lpCmdLine, L"--standalone")) {
        instanceMutex.Reset(
            ::CreateMutexW(nullptr, TRUE, L"Local\\BrightnessControl.SingleInstance"));
        if (::GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND existing = ::FindWindowW(brightness::ui::FlyoutWindow::kWindowClassName, nullptr);
                existing != nullptr) {
                const UINT showMsg = ::RegisterWindowMessageW(brightness::ui::FlyoutWindow::kShowMessageName);
                if (showMsg != 0) {
                    ::PostMessageW(existing, showMsg, 0, 0);
                }
            }
            return 0;
        }
    }

    brightness::ui::EnableDarkModeMenus();

    brightness::ui::FlyoutWindow flyout(std::make_unique<brightness::DdcBackend>());
    if (!flyout.Create(hInstance)) {
        return 1;
    }

    if (HasFlag(lpCmdLine, L"--show")) {
        flyout.ShowFlyout();
    }

    MSG msg{};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}
