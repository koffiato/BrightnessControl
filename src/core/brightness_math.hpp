#pragma once

#include <algorithm>
#include <cstdint>

namespace brightness::math {

[[nodiscard]] constexpr int ClampPercent(int value) noexcept {
    return std::clamp(value, 0, 100);
}

[[nodiscard]] constexpr std::uint32_t PercentToHardware(
    int percent,
    std::uint32_t minVal,
    std::uint32_t maxVal) noexcept {
    if (maxVal <= minVal) {
        return minVal;
    }
    const std::uint64_t clamped = static_cast<std::uint64_t>(ClampPercent(percent));
    const std::uint64_t span = static_cast<std::uint64_t>(maxVal - minVal);
    return minVal + static_cast<std::uint32_t>((clamped * span + 50ULL) / 100ULL);
}

[[nodiscard]] constexpr int HardwareToPercent(
    std::uint32_t hwVal,
    std::uint32_t minVal,
    std::uint32_t maxVal) noexcept {
    if (maxVal <= minVal) {
        return 0;
    }
    if (hwVal <= minVal) {
        return 0;
    }
    if (hwVal >= maxVal) {
        return 100;
    }
    const std::uint64_t offset = static_cast<std::uint64_t>(hwVal - minVal);
    const std::uint64_t span = static_cast<std::uint64_t>(maxVal - minVal);
    const auto pct = static_cast<int>((offset * 100ULL + span / 2ULL) / span);
    return ClampPercent(pct);
}

[[nodiscard]] constexpr int StepPercent(int current, int delta) noexcept {
    return ClampPercent(current + delta);
}

} // namespace brightness::math
