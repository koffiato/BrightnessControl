#pragma once

#include "core/error.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace brightness::installer {

struct InstallerArgs {
    bool uninstallMode = false;
    bool silent = false;
    bool createStartMenuShortcut = true;
    bool createDesktopShortcut = false;
    bool enableAutostart = true;
    bool launchAfterInstall = true;
    bool registerWithWindows = true;
    std::optional<std::filesystem::path> customInstallDir;
};

struct InstallProgress {
    int percent = 0;
    std::wstring status;
};

using ProgressCallback = std::function<void(const InstallProgress&)>;

[[nodiscard]] InstallerArgs ParseInstallerArgs(
    std::span<const std::wstring_view> args,
    std::wstring_view exeFileName);

[[nodiscard]] std::filesystem::path DefaultInstallDir();
[[nodiscard]] std::filesystem::path ResolveInstallDir(const InstallerArgs& args);
[[nodiscard]] bool IsAlreadyInstalled(const std::filesystem::path& installDir);
[[nodiscard]] std::wstring FormatUninstallCommand(
    const std::filesystem::path& uninstallExe,
    const std::filesystem::path& installDir,
    bool silent);

[[nodiscard]] Result<std::span<const std::byte>> ExtractEmbeddedPayload();
[[nodiscard]] Result<void> WritePayloadToFile(
    std::span<const std::byte> data,
    const std::filesystem::path& targetPath);

[[nodiscard]] Result<void> CreateShortcut(
    const std::filesystem::path& lnkPath,
    const std::filesystem::path& targetExe,
    std::wstring_view description);

void StopRunningAppInstance();
void ScheduleSelfDeleteIfNeeded(const std::filesystem::path& installDir) noexcept;

[[nodiscard]] Result<std::filesystem::path> RunInstall(
    const InstallerArgs& opts,
    const ProgressCallback& onProgress = {});

[[nodiscard]] Result<void> RunUninstall(
    const InstallerArgs& opts,
    const ProgressCallback& onProgress = {},
    bool deferSelfDelete = false);

} // namespace brightness::installer
