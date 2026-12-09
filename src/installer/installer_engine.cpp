#include "installer/installer_engine.hpp"

#include "core/autostart.hpp"
#include "core/raii.hpp"
#include "installer_resource.h"
#include "version.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <format>
#include <system_error>
#include <vector>

namespace brightness::installer {

namespace {

constexpr wchar_t kAppDisplayName[] = L"BrightnessControl";
constexpr wchar_t kAppVersion[] = APP_VERSION_WSTR;
constexpr wchar_t kAppExeName[] = L"BrightnessControl.exe";
constexpr wchar_t kUninstallerExeName[] = L"Uninstall.exe";
constexpr wchar_t kFlyoutWindowClass[] = L"BrightnessControlFlyoutClass";
constexpr wchar_t kUninstallSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\BrightnessControl";

struct CoTaskMemDeleter {
    void operator()(wchar_t* ptr) const noexcept {
        if (ptr != nullptr) {
            ::CoTaskMemFree(ptr);
        }
    }
};
using UniqueCoTaskWStr = std::unique_ptr<wchar_t, CoTaskMemDeleter>;

[[nodiscard]] bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::filesystem::path GetKnownFolderPath(const KNOWNFOLDERID& folderId) {
    wchar_t* raw = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &raw)) && raw != nullptr) {
        UniqueCoTaskWStr guard(raw);
        return std::filesystem::path(guard.get());
    }
    return {};
}

[[nodiscard]] std::filesystem::path GetCurrentModulePath() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            return std::filesystem::path(std::wstring_view(buf.data(), len));
        }
        if (buf.size() >= 32768) {
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

[[nodiscard]] bool PathsEqual(const std::filesystem::path& a, const std::filesystem::path& b) noexcept {
    try {
        std::error_code ec;
        if (std::filesystem::exists(a, ec) && std::filesystem::exists(b, ec)) {
            if (std::filesystem::equivalent(a, b, ec)) {
                return true;
            }
        }
        return EqualsIgnoreCase(a.lexically_normal().native(), b.lexically_normal().native());
    } catch (...) {
        return false;
    }
}

[[nodiscard]] bool IsPathInsideDir(const std::filesystem::path& filePath, const std::filesystem::path& dirPath) noexcept {
    std::error_code ec;
    const auto normFile = std::filesystem::weakly_canonical(filePath, ec);
    const auto normDir = std::filesystem::weakly_canonical(dirPath, ec);
    if (ec) {
        return PathsEqual(filePath.parent_path(), dirPath);
    }
    return PathsEqual(normFile.parent_path(), normDir);
}

void ReportProgress(const ProgressCallback& cb, int percent, std::wstring_view status) {
    if (cb) {
        cb(InstallProgress{percent, std::wstring{status}});
    }
}

[[nodiscard]] Result<void> WriteRegString(HKEY key, const wchar_t* name, std::wstring_view value) {
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LSTATUS st = ::RegSetValueExW(
        key,
        name,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(value.data()),
        bytes);
    if (st != ERROR_SUCCESS) {
        return std::unexpected(FromWin32(static_cast<DWORD>(st), L"Failed to write registry string"));
    }
    return {};
}

[[nodiscard]] Result<void> WriteRegDword(HKEY key, const wchar_t* name, DWORD value) {
    const LSTATUS st = ::RegSetValueExW(
        key,
        name,
        0,
        REG_DWORD,
        reinterpret_cast<const BYTE*>(&value),
        sizeof(DWORD));
    if (st != ERROR_SUCCESS) {
        return std::unexpected(FromWin32(static_cast<DWORD>(st), L"Failed to write registry DWORD"));
    }
    return {};
}

[[nodiscard]] std::wstring StripTrailingSeparators(std::wstring path) {
    while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) {
        if (path.size() == 3 && path[1] == L':') {
            break;
        }
        path.pop_back();
    }
    return path;
}

[[nodiscard]] Result<void> RegisterUninstallEntry(
    const std::filesystem::path& installDir,
    const std::filesystem::path& appExe,
    const std::filesystem::path& uninstallExe,
    DWORD estimatedKb) {
    UniqueRegKey key;
    const LSTATUS st = ::RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kUninstallSubKey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        key.Put(),
        nullptr);
    if (st != ERROR_SUCCESS) {
        return std::unexpected(FromWin32(static_cast<DWORD>(st), L"Failed to create Uninstall registry key"));
    }

    const std::wstring cleanDir = StripTrailingSeparators(installDir.native());
    const std::wstring iconSpec = std::format(L"{},0", appExe.native());
    const std::wstring uninstallCmd = FormatUninstallCommand(uninstallExe, installDir, false);
    const std::wstring quietCmd = FormatUninstallCommand(uninstallExe, installDir, true);

    if (auto r = WriteRegString(key.Get(), L"DisplayName", kAppDisplayName); !r) { return r; }
    if (auto r = WriteRegString(key.Get(), L"DisplayVersion", kAppVersion); !r) { return r; }
    if (auto r = WriteRegString(key.Get(), L"Publisher", kAppDisplayName); !r) { return r; }
    if (auto r = WriteRegString(key.Get(), L"DisplayIcon", iconSpec); !r) { return r; }
    if (auto r = WriteRegString(key.Get(), L"InstallLocation", cleanDir); !r) { return r; }
    if (auto r = WriteRegString(key.Get(), L"UninstallString", uninstallCmd); !r) { return r; }
    if (auto r = WriteRegString(key.Get(), L"QuietUninstallString", quietCmd); !r) { return r; }
    if (auto r = WriteRegDword(key.Get(), L"NoModify", 1); !r) { return r; }
    if (auto r = WriteRegDword(key.Get(), L"NoRepair", 1); !r) { return r; }
    if (auto r = WriteRegDword(key.Get(), L"EstimatedSize", estimatedKb); !r) { return r; }

    return {};
}

void RemoveShortcutIfExists(const KNOWNFOLDERID& folderId, std::wstring_view lnkName) noexcept {
    const auto dir = GetKnownFolderPath(folderId);
    if (dir.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(dir / lnkName, ec);
}

void ScheduleSelfDelete(const std::filesystem::path& selfExe, const std::filesystem::path& installDir) noexcept {
    std::vector<wchar_t> sysBuf(MAX_PATH);
    for (;;) {
        const UINT len = ::GetSystemDirectoryW(sysBuf.data(), static_cast<UINT>(sysBuf.size()));
        if (len == 0) {
            return;
        }
        if (len < sysBuf.size()) {
            sysBuf.resize(len);
            break;
        }
        sysBuf.resize(len);
    }

    const std::filesystem::path systemDir(std::wstring_view(sysBuf.data(), sysBuf.size()));
    const std::filesystem::path cmdPath = systemDir / L"cmd.exe";
    const std::wstring cleanInstallDir = StripTrailingSeparators(installDir.native());

    ::SetEnvironmentVariableW(L"BC_SELF_EXE", selfExe.c_str());
    ::SetEnvironmentVariableW(L"BC_INSTALL_DIR", cleanInstallDir.c_str());

    std::wstring cmdLine =
        L"cmd.exe /d /v:on /c \"for /l %i in (1,1,20) do "
        L"(del /f /q \"!BC_SELF_EXE!\" >nul 2>&1 & "
        L"if not exist \"!BC_SELF_EXE!\" (rmdir \"!BC_INSTALL_DIR!\" >nul 2>&1 & exit /b 0) & "
        L"ping -n 2 127.0.0.1 >nul)\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (::CreateProcessW(
            cmdPath.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            systemDir.c_str(),
            &si,
            &pi)) {
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
    }

    ::SetEnvironmentVariableW(L"BC_SELF_EXE", nullptr);
    ::SetEnvironmentVariableW(L"BC_INSTALL_DIR", nullptr);
}

} // namespace

InstallerArgs ParseInstallerArgs(
    std::span<const std::wstring_view> args,
    std::wstring_view exeFileName) {
    InstallerArgs result;

    if (EqualsIgnoreCase(exeFileName, kUninstallerExeName)) {
        result.uninstallMode = true;
    }

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::wstring_view arg = args[i];
        if (EqualsIgnoreCase(arg, L"--uninstall")) {
            result.uninstallMode = true;
        } else if (EqualsIgnoreCase(arg, L"--silent") || EqualsIgnoreCase(arg, L"/S")) {
            result.silent = true;
        } else if (EqualsIgnoreCase(arg, L"--no-autostart")) {
            result.enableAutostart = false;
        } else if (EqualsIgnoreCase(arg, L"--no-shortcuts")) {
            result.createStartMenuShortcut = false;
            result.createDesktopShortcut = false;
        } else if (EqualsIgnoreCase(arg, L"--desktop-shortcut")) {
            result.createDesktopShortcut = true;
        } else if (EqualsIgnoreCase(arg, L"--no-launch")) {
            result.launchAfterInstall = false;
        } else if (EqualsIgnoreCase(arg, L"--no-register")) {
            result.registerWithWindows = false;
        } else if (EqualsIgnoreCase(arg, L"--dir") && (i + 1) < args.size()) {
            const std::wstring_view dir = args[++i];
            if (!dir.empty()) {
                result.customInstallDir = std::filesystem::path(dir);
            }
        }
    }

    return result;
}

std::filesystem::path DefaultInstallDir() {
    std::filesystem::path localAppData = GetKnownFolderPath(FOLDERID_LocalAppData);
    if (localAppData.empty()) {
        std::vector<wchar_t> buf(MAX_PATH);
        const DWORD len = ::GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), static_cast<DWORD>(buf.size()));
        if (len > 0 && len < buf.size()) {
            localAppData = std::filesystem::path(std::wstring_view(buf.data(), len));
        }
    }
    if (localAppData.empty()) {
        std::error_code ec;
        localAppData = std::filesystem::temp_directory_path(ec);
    }
    return localAppData / L"Programs" / kAppDisplayName;
}

std::filesystem::path ResolveInstallDir(const InstallerArgs& args) {
    if (args.customInstallDir && !args.customInstallDir->empty()) {
        return *args.customInstallDir;
    }
    return DefaultInstallDir();
}

bool IsAlreadyInstalled(const std::filesystem::path& installDir) {
    std::error_code ec;
    return std::filesystem::exists(installDir / kAppExeName, ec);
}

std::wstring FormatUninstallCommand(
    const std::filesystem::path& uninstallExe,
    const std::filesystem::path& installDir,
    bool silent) {
    const std::wstring cleanDir = StripTrailingSeparators(installDir.native());
    if (silent) {
        return std::format(L"\"{}\" --uninstall --silent --dir \"{}\"", uninstallExe.native(), cleanDir);
    }
    return std::format(L"\"{}\" --uninstall --dir \"{}\"", uninstallExe.native(), cleanDir);
}

Result<std::span<const std::byte>> ExtractEmbeddedPayload() {
    HRSRC resInfo = ::FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_APP_PAYLOAD), RT_RCDATA);
    if (resInfo == nullptr) {
        return std::unexpected(FromWin32(::GetLastError(), L"Embedded application payload not found"));
    }

    HGLOBAL resData = ::LoadResource(nullptr, resInfo);
    if (resData == nullptr) {
        return std::unexpected(FromWin32(::GetLastError(), L"Failed to load embedded payload"));
    }

    const void* ptr = ::LockResource(resData);
    const DWORD size = ::SizeofResource(nullptr, resInfo);
    if (ptr == nullptr || size < 64) {
        return std::unexpected(Error{ERROR_INVALID_DATA, L"Embedded payload is empty or invalid"});
    }

    const auto* bytes = static_cast<const std::byte*>(ptr);
    if (bytes[0] != std::byte{'M'} || bytes[1] != std::byte{'Z'}) {
        return std::unexpected(Error{ERROR_INVALID_DATA, L"Embedded payload is not a valid PE executable"});
    }

    return std::span<const std::byte>(bytes, size);
}

Result<void> WritePayloadToFile(
    std::span<const std::byte> data,
    const std::filesystem::path& targetPath) {
    std::error_code ec;
    if (targetPath.has_parent_path()) {
        std::filesystem::create_directories(targetPath.parent_path(), ec);
        if (ec) {
            return std::unexpected(Error{
                static_cast<std::uint32_t>(ec.value()),
                L"Failed to create installation directory"});
        }
    }

    std::filesystem::path tmpPath = targetPath;
    tmpPath += L".tmp";

    {
        const HANDLE rawFile = ::CreateFileW(
            tmpPath.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (rawFile == INVALID_HANDLE_VALUE) {
            return std::unexpected(FromWin32(::GetLastError(), L"Failed to create temporary output file"));
        }
        UniqueHandle file(rawFile);

        const std::byte* cursor = data.data();
        std::size_t remaining = data.size();
        while (remaining > 0) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1024u * 1024u));
            DWORD written = 0;
            if (!::WriteFile(file.Get(), cursor, chunk, &written, nullptr) || written == 0) {
                const DWORD err = ::GetLastError();
                file.Reset();
                std::filesystem::remove(tmpPath, ec);
                return std::unexpected(FromWin32(err, L"Failed to write installation file"));
            }
            cursor += written;
            remaining -= written;
        }

        ::FlushFileBuffers(file.Get());
    }

    if (!::MoveFileExW(
            tmpPath.c_str(),
            targetPath.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = ::GetLastError();
        std::filesystem::remove(tmpPath, ec);
        return std::unexpected(FromWin32(err, L"Failed to finalize installation file"));
    }

    return {};
}

Result<void> CreateShortcut(
    const std::filesystem::path& lnkPath,
    const std::filesystem::path& targetExe,
    std::wstring_view description) {
    std::error_code ec;
    if (lnkPath.has_parent_path()) {
        std::filesystem::create_directories(lnkPath.parent_path(), ec);
        if (ec) {
            return std::unexpected(Error{
                static_cast<std::uint32_t>(ec.value()),
                L"Failed to create shortcut directory"});
        }
    }

    Microsoft::WRL::ComPtr<IShellLinkW> shellLink;
    HRESULT hr = ::CoCreateInstance(
        CLSID_ShellLink,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&shellLink));
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to create IShellLinkW"));
    }

    const std::wstring descStr(description);
    const std::wstring workDir = targetExe.parent_path().native();

    shellLink->SetPath(targetExe.c_str());
    shellLink->SetWorkingDirectory(workDir.c_str());
    shellLink->SetDescription(descStr.c_str());
    shellLink->SetIconLocation(targetExe.c_str(), 0);

    Microsoft::WRL::ComPtr<IPersistFile> persistFile;
    hr = shellLink.As(&persistFile);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to query IPersistFile"));
    }

    hr = persistFile->Save(lnkPath.c_str(), TRUE);
    if (FAILED(hr)) {
        return std::unexpected(FromHResult(hr, L"Failed to save shortcut"));
    }

    return {};
}

void StopRunningAppInstance() {
    HWND hwnd = ::FindWindowW(kFlyoutWindowClass, nullptr);
    if (hwnd == nullptr) {
        return;
    }

    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    UniqueHandle processHandle;
    if (pid != 0) {
        processHandle.Reset(::OpenProcess(SYNCHRONIZE, FALSE, pid));
    }

    ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (processHandle) {
        ::WaitForSingleObject(processHandle.Get(), 5000);
    }
}

void ScheduleSelfDeleteIfNeeded(const std::filesystem::path& installDir) noexcept {
    const std::filesystem::path currentExe = GetCurrentModulePath();
    if (!currentExe.empty() && IsPathInsideDir(currentExe, installDir)) {
        ScheduleSelfDelete(currentExe, installDir);
    }
}

Result<std::filesystem::path> RunInstall(
    const InstallerArgs& opts,
    const ProgressCallback& onProgress) {
    const std::filesystem::path installDir = ResolveInstallDir(opts);
    const std::filesystem::path appExe = installDir / kAppExeName;
    const std::filesystem::path uninstallExe = installDir / kUninstallerExeName;

    ReportProgress(onProgress, 10, L"Closing running BrightnessControl instance...");
    StopRunningAppInstance();

    ReportProgress(onProgress, 25, L"Extracting BrightnessControl binary...");
    auto payload = ExtractEmbeddedPayload();
    if (!payload) {
        return std::unexpected(std::move(payload.error()));
    }

    ReportProgress(onProgress, 50, L"Installing BrightnessControl.exe...");
    if (auto writeRes = WritePayloadToFile(*payload, appExe); !writeRes) {
        return std::unexpected(std::move(writeRes.error()));
    }

    ReportProgress(onProgress, 65, L"Creating uninstaller...");
    const std::filesystem::path currentExe = GetCurrentModulePath();
    if (!currentExe.empty() && !PathsEqual(currentExe, uninstallExe)) {
        std::filesystem::path tmpUninstall = uninstallExe;
        tmpUninstall += L".tmp";
        if (!::CopyFileW(currentExe.c_str(), tmpUninstall.c_str(), FALSE)) {
            return std::unexpected(FromWin32(::GetLastError(), L"Failed to copy uninstaller"));
        }
        if (!::MoveFileExW(
                tmpUninstall.c_str(),
                uninstallExe.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD err = ::GetLastError();
            std::error_code rmEc;
            std::filesystem::remove(tmpUninstall, rmEc);
            return std::unexpected(FromWin32(err, L"Failed to finalize uninstaller"));
        }
    }

    ReportProgress(onProgress, 75, L"Creating shortcuts...");
    if (opts.createStartMenuShortcut) {
        const auto programsDir = GetKnownFolderPath(FOLDERID_Programs);
        if (!programsDir.empty()) {
            if (auto r = CreateShortcut(
                    programsDir / L"BrightnessControl.lnk",
                    appExe,
                    L"Control monitor brightness via DDC/CI");
                !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
    }
    if (opts.createDesktopShortcut) {
        const auto desktopDir = GetKnownFolderPath(FOLDERID_Desktop);
        if (!desktopDir.empty()) {
            if (auto r = CreateShortcut(
                    desktopDir / L"BrightnessControl.lnk",
                    appExe,
                    L"Control monitor brightness via DDC/CI");
                !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
    }

    ReportProgress(onProgress, 85, L"Configuring Windows settings...");
    if (opts.registerWithWindows) {
        if (auto r = SetAutostartForPath(appExe, opts.enableAutostart); !r) {
            return std::unexpected(std::move(r.error()));
        }

        std::error_code ec;
        const auto uninstSize = std::filesystem::file_size(uninstallExe, ec);
        const std::size_t totalBytes = payload->size() + (ec ? 0u : static_cast<std::size_t>(uninstSize));
        const DWORD estimatedKb = static_cast<DWORD>(std::max<std::size_t>(1u, (totalBytes + 1023u) / 1024u));
        if (auto r = RegisterUninstallEntry(installDir, appExe, uninstallExe, estimatedKb); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }

    if (opts.launchAfterInstall) {
        ReportProgress(onProgress, 95, L"Launching BrightnessControl...");
        ::ShellExecuteW(
            nullptr,
            L"open",
            appExe.c_str(),
            L"--show",
            installDir.c_str(),
            SW_SHOWNORMAL);
    }

    ReportProgress(onProgress, 100, L"Installation complete.");
    return appExe;
}

Result<void> RunUninstall(
    const InstallerArgs& opts,
    const ProgressCallback& onProgress,
    bool deferSelfDelete) {
    const std::filesystem::path installDir = ResolveInstallDir(opts);
    const std::filesystem::path appExe = installDir / kAppExeName;
    const std::filesystem::path uninstallExe = installDir / kUninstallerExeName;

    ReportProgress(onProgress, 15, L"Closing BrightnessControl...");
    StopRunningAppInstance();

    if (opts.registerWithWindows) {
        ReportProgress(onProgress, 35, L"Removing Windows registration...");
        (void)SetAutostartForPath({}, false);
        const LSTATUS delKey = ::RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallSubKey);
        if (delKey != ERROR_SUCCESS && delKey != ERROR_FILE_NOT_FOUND) {
            return std::unexpected(FromWin32(static_cast<DWORD>(delKey), L"Failed to remove Uninstall registry key"));
        }

        ReportProgress(onProgress, 55, L"Removing shortcuts...");
        RemoveShortcutIfExists(FOLDERID_Programs, L"BrightnessControl.lnk");
        RemoveShortcutIfExists(FOLDERID_Desktop, L"BrightnessControl.lnk");
    }

    ReportProgress(onProgress, 75, L"Removing installed files...");
    std::error_code ec;
    if (std::filesystem::exists(appExe, ec)) {
        if (!std::filesystem::remove(appExe, ec)) {
            return std::unexpected(Error{
                static_cast<std::uint32_t>(ec.value()),
                L"Failed to remove BrightnessControl.exe"});
        }
    }

    const std::filesystem::path currentExe = GetCurrentModulePath();
    if (!currentExe.empty() && IsPathInsideDir(currentExe, installDir)) {
        if (!deferSelfDelete) {
            ScheduleSelfDelete(currentExe, installDir);
        }
    } else {
        std::filesystem::remove(uninstallExe, ec);
        std::filesystem::remove(installDir, ec);
    }

    ReportProgress(onProgress, 100, L"Uninstallation complete.");
    return {};
}

} // namespace brightness::installer
