#pragma once

#include <windows.h>

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace brightness {

struct Error {
    std::uint32_t code{};
    std::wstring message;
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] Error FromWin32(DWORD err, std::wstring_view context);
[[nodiscard]] Error FromHResult(HRESULT hr, std::wstring_view context);

} // namespace brightness
