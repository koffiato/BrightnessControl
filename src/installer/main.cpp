#include "core/raii.hpp"
#include "installer/installer_engine.hpp"
#include "installer/installer_window.hpp"
#include "ui/theme.hpp"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] brightness::installer::InstallerArgs ParseProcessCommandLine() {
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr || argc <= 0) {
        return {};
    }

    const std::filesystem::path exePath(argv[0]);
    const std::wstring exeName = exePath.filename().native();

    std::vector<std::wstring_view> argViews;
    argViews.reserve(static_cast<std::size_t>(argc - 1));
    for (int i = 1; i < argc; ++i) {
        argViews.emplace_back(argv[i]);
    }

    auto parsed = brightness::installer::ParseInstallerArgs(argViews, exeName);
    if (parsed.uninstallMode && !parsed.customInstallDir &&
        ::_wcsicmp(exeName.c_str(), L"Uninstall.exe") == 0 && exePath.has_parent_path()) {
        parsed.customInstallDir = exePath.parent_path();
    }
    ::LocalFree(argv);
    return parsed;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    bool silent = false;
    try {
        brightness::ComScope com;
        const auto opts = ParseProcessCommandLine();
        silent = opts.silent;

        if (opts.silent) {
            if (opts.uninstallMode) {
                return brightness::installer::RunUninstall(opts) ? 0 : 1;
            }
            return brightness::installer::RunInstall(opts) ? 0 : 1;
        }

        brightness::ui::EnableDarkModeMenus();
        brightness::installer::InstallerWindow window(opts);
        if (!window.CreateAndShow(hInstance)) {
            return 1;
        }

        MSG msg{};
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        if (window.ShouldSelfDeleteOnExit()) {
            brightness::installer::ScheduleSelfDeleteIfNeeded(window.InstallDir());
        }

        return static_cast<int>(msg.wParam);
    } catch (...) {
        if (!silent) {
            ::MessageBoxW(
                nullptr,
                L"BrightnessControl Setup encountered an unexpected error.",
                L"BrightnessControl Setup",
                MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
