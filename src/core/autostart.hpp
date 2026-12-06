#pragma once

#include "core/error.hpp"

#include <filesystem>

namespace brightness {

[[nodiscard]] bool IsAutostartEnabled();
[[nodiscard]] Result<void> SetAutostartEnabled(bool enable);
[[nodiscard]] Result<void> SetAutostartForPath(const std::filesystem::path& exePath, bool enable);

} // namespace brightness
