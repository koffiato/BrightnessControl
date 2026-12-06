#pragma once

#include "core/monitor.hpp"
#include "core/raii.hpp"

#include <vector>

namespace brightness {

class DdcBackend final : public IMonitorBackend {
public:
    DdcBackend() = default;
    ~DdcBackend() override = default;

    DdcBackend(const DdcBackend&) = delete;
    DdcBackend& operator=(const DdcBackend&) = delete;
    DdcBackend(DdcBackend&&) = delete;
    DdcBackend& operator=(DdcBackend&&) = delete;

    [[nodiscard]] std::vector<MonitorInfo> Enumerate(std::stop_token stopToken = {}) override;
    [[nodiscard]] Result<void> SetBrightness(
        MonitorId id,
        int percent,
        std::stop_token stopToken = {}) override;

private:
    struct PhysicalEntry {
        MonitorInfo info;
        PhysicalMonitorHandle handle;
        DWORD physicalIndex = 0;
        bool useLowLevelVcp = false;
    };

    [[nodiscard]] bool ReacquireEntryHandle(PhysicalEntry& entry);

    std::vector<PhysicalEntry> m_entries;
};

} // namespace brightness
