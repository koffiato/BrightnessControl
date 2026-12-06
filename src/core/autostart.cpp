#include "core/autostart.hpp"

#include "core/raii.hpp"

#include <windows.h>

#include <format>
#include <string>
#include <vector>

namespace brightness {

namespace {

constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kValueName[] = L"BrightnessControl";

[[nodiscard]] Result<std::filesystem::path> GetCurrentExecutablePath() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD len = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) {
            return std::unexpected(FromWin32(::GetLastError(), L"Failed to query executable path"));
        }
        if (len < buffer.size() - 1) {
            return std::filesystem::path(std::wstring(buffer.data(), len));
        }
        if (buffer.size() >= 32768) {
            return std::unexpected(Error{ERROR_FILENAME_EXCED_RANGE, L"Executable path exceeds maximum length"});
        }
        buffer.resize(buffer.size() * 2);
    }
}

} // namespace

bool IsAutostartEnabled() {
    UniqueRegKey key;
    const LSTATUS status = ::RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, KEY_QUERY_VALUE, key.Put());
    if (status != ERROR_SUCCESS) {
        return false;
    }

    DWORD type = 0;
    DWORD size = 0;
    const LSTATUS qStatus = ::RegQueryValueExW(key.Get(), kValueName, nullptr, &type, nullptr, &size);
    return qStatus == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
}

Result<void> SetAutostartForPath(const std::filesystem::path& exePath, bool enable) {
    UniqueRegKey key;
    const LSTATUS openStatus = ::RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kRunSubKey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        key.Put(),
        nullptr);
    if (openStatus != ERROR_SUCCESS) {
        return std::unexpected(FromWin32(static_cast<DWORD>(openStatus), L"Failed to open Run registry key"));
    }

    if (!enable) {
        const LSTATUS delStatus = ::RegDeleteValueW(key.Get(), kValueName);
        if (delStatus != ERROR_SUCCESS && delStatus != ERROR_FILE_NOT_FOUND) {
            return std::unexpected(FromWin32(static_cast<DWORD>(delStatus), L"Failed to remove autostart entry"));
        }
        return {};
    }

    const std::wstring command = std::format(L"\"{}\"", exePath.native());
    const DWORD byteSize = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
    const LSTATUS setStatus = ::RegSetValueExW(
        key.Get(),
        kValueName,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(command.c_str()),
        byteSize);
    if (setStatus != ERROR_SUCCESS) {
        return std::unexpected(FromWin32(static_cast<DWORD>(setStatus), L"Failed to write autostart entry"));
    }

    return {};
}

Result<void> SetAutostartEnabled(bool enable) {
    if (!enable) {
        return SetAutostartForPath({}, false);
    }

    auto exePath = GetCurrentExecutablePath();
    if (!exePath) {
        return std::unexpected(std::move(exePath.error()));
    }
    return SetAutostartForPath(*exePath, true);
}

} // namespace brightness
