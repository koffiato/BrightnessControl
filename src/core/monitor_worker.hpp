#pragma once

#include "core/monitor.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <vector>

namespace brightness {

struct WorkerCallbacks {
    std::function<void(std::vector<MonitorInfo>)> onMonitorsRefreshed;
    std::function<void(MonitorId, Result<void>)> onBrightnessApplied;
};

class MonitorWorker {
public:
    MonitorWorker(
        std::unique_ptr<IMonitorBackend> backend,
        WorkerCallbacks callbacks,
        std::chrono::milliseconds throttleInterval = std::chrono::milliseconds{40});

    ~MonitorWorker();

    MonitorWorker(const MonitorWorker&) = delete;
    MonitorWorker& operator=(const MonitorWorker&) = delete;
    MonitorWorker(MonitorWorker&&) = delete;
    MonitorWorker& operator=(MonitorWorker&&) = delete;

    void RequestRefresh();
    void SetBrightness(MonitorId id, int percent);
    void Stop();

private:
    using Clock = std::chrono::steady_clock;

    void Run(std::stop_token stopToken);

    std::unique_ptr<IMonitorBackend> m_backend;
    WorkerCallbacks m_callbacks;
    std::chrono::milliseconds m_throttleInterval;

    std::mutex m_mutex;
    std::condition_variable_any m_cv;
    bool m_refreshRequested = false;
    std::unordered_map<MonitorId, int> m_pendingTargets;
    std::unordered_map<MonitorId, Clock::time_point> m_lastWriteTimes;

    // Declare thread last so it starts after all state is initialized and joins first.
    std::jthread m_thread;
};

} // namespace brightness
