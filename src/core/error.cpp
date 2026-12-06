#include "core/error.hpp"

#include <format>

namespace brightness {

namespace {

[[nodiscard]] std::wstring FormatSystemError(DWORD code) {
    LPWSTR buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                        FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = ::FormatMessageW(
        flags,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer),
        0,
        nullptr);

    if (len == 0 || buffer == nullptr) {
        if (buffer != nullptr) {
            ::LocalFree(buffer);
        }
        return std::format(L"Error 0x{:08X}", static_cast<std::uint32_t>(code));
    }

    std::wstring result(buffer, len);
    ::LocalFree(buffer);

    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n' || result.back() == L' ')) {
        result.pop_back();
    }
    return result;
}

} // namespace

Error FromWin32(DWORD err, std::wstring_view context) {
    const std::wstring sysMsg = FormatSystemError(err);
    return Error{
        .code = static_cast<std::uint32_t>(err),
        .message = context.empty() ? sysMsg : std::format(L"{}: {} ({})", context, sysMsg, err),
    };
}

Error FromHResult(HRESULT hr, std::wstring_view context) {
    const std::wstring sysMsg = FormatSystemError(static_cast<DWORD>(hr));
    return Error{
        .code = static_cast<std::uint32_t>(hr),
        .message = context.empty()
                       ? sysMsg
                       : std::format(L"{}: {} (0x{:08X})", context, sysMsg, static_cast<std::uint32_t>(hr)),
    };
}

} // namespace brightness
