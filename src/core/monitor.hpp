#pragma once

#include "core/error.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace brightness {

using MonitorId = std::uint32_t;

struct MonitorInfo {
    MonitorId id{};
    std::wstring name;
    std::wstring deviceName;
    bool isPrimary = false;
    bool ddcSupported = false;
    int brightnessPercent = 0;
    std::uint32_t minBrightness = 0;
    std::uint32_t maxBrightness = 100;
    std::wstring statusText;
};

class IMonitorBackend {
public:
    virtual ~IMonitorBackend() = default;

    [[nodiscard]] virtual std::vector<MonitorInfo> Enumerate() = 0;
    [[nodiscard]] virtual Result<void> SetBrightness(MonitorId id, int percent) = 0;
};

} // namespace brightness
