#pragma once

#include "core/error.hpp"

namespace brightness {

[[nodiscard]] bool IsAutostartEnabled();
[[nodiscard]] Result<void> SetAutostartEnabled(bool enable);

} // namespace brightness
