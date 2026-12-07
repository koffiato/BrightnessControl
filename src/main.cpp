#include "core/ddc_backend.hpp"
#include "core/raii.hpp"
#include "ui/flyout_window.hpp"
#include "ui/theme.hpp"

#include <windows.h>
#include <shellapi.h>

#include <memory>

namespace {

struct StartupFlags {
    bool standalone = false;
    bool show = false;
};

[[nodiscard]] StartupFlags ParseStartupFlags() noexcept {
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return {};
    }

    struct ArgvGuard {
        LPWSTR* ptr;
        ~ArgvGuard() { ::LocalFree(ptr); }
    } guard{argv};

    StartupFlags flags;
    for (int i = 1; i < argc; ++i) {
        if (::_wcsicmp(argv[i], L"--standalone") == 0) {
            flags.standalone = true;
        } else if (::_wcsicmp(argv[i], L"--show") == 0) {
            flags.show = true;
        }
    }
    return flags;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    try {
        const StartupFlags flags = ParseStartupFlags();

        brightness::UniqueHandle instanceMutex;
        if (!flags.standalone) {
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
            ::MessageBoxW(
                nullptr,
                L"BrightnessControl could not initialize its window.",
                L"BrightnessControl",
                MB_OK | MB_ICONERROR);
            return 1;
        }

        if (flags.show) {
            flyout.ShowFlyout();
        }

        MSG msg{};
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        return static_cast<int>(msg.wParam);
    } catch (...) {
        ::MessageBoxW(
            nullptr,
            L"BrightnessControl encountered an unexpected error.",
            L"BrightnessControl",
            MB_OK | MB_ICONERROR);
        return 1;
    }
}
