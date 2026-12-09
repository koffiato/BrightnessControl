#include "core/monitor_worker.hpp"

#include "core/brightness_math.hpp"

#include <optional>
#include <utility>

namespace brightness {

MonitorWorker::MonitorWorker(
    std::unique_ptr<IMonitorBackend> backend,
    WorkerCallbacks callbacks,
    std::chrono::milliseconds throttleInterval)
    : m_backend(std::move(backend)),
      m_callbacks(std::move(callbacks)),
      m_throttleInterval(throttleInterval),
      m_thread([this](std::stop_token st) { Run(std::move(st)); }) {}

MonitorWorker::~MonitorWorker() {
    Stop();
}

void MonitorWorker::RequestRefresh() {
    {
        std::lock_guard lock(m_mutex);
        m_refreshRequested = true;
    }
    m_cv.notify_one();
}

void MonitorWorker::SetBrightness(MonitorId id, int percent) {
    const int clamped = math::ClampPercent(percent);
    {
        std::lock_guard lock(m_mutex);
        m_pendingTargets[id] = clamped;
    }
    m_cv.notify_one();
}

void MonitorWorker::Stop() {
    if (m_thread.joinable()) {
        m_thread.request_stop();
        m_cv.notify_all();
        m_thread.join();
    }
}

void MonitorWorker::Run(std::stop_token stopToken) {
    while (!stopToken.stop_requested()) {
        bool doRefresh = false;
        std::vector<std::pair<MonitorId, int>> readyWrites;
        std::optional<Clock::time_point> nextWakeDeadline;

        {
            std::unique_lock lock(m_mutex);

            auto hasImmediateWork = [this]() -> bool {
                if (m_refreshRequested) {
                    return true;
                }
                const auto now = Clock::now();
                for (const auto& [id, target] : m_pendingTargets) {
                    (void)target;
                    const auto lastIt = m_lastWriteTimes.find(id);
                    if (lastIt == m_lastWriteTimes.end() || (now - lastIt->second) >= m_throttleInterval) {
                        return true;
                    }
                }
                return false;
            };

            const auto computeDeadline = [this]() -> std::optional<Clock::time_point> {
                if (m_pendingTargets.empty()) {
                    return std::nullopt;
                }
                std::optional<Clock::time_point> earliest;
                for (const auto& [id, target] : m_pendingTargets) {
                    (void)target;
                    if (const auto lastIt = m_lastWriteTimes.find(id); lastIt != m_lastWriteTimes.end()) {
                        const auto due = lastIt->second + m_throttleInterval;
                        if (!earliest || due < *earliest) {
                            earliest = due;
                        }
                    }
                }
                return earliest;
            };

            while (!stopToken.stop_requested() && !hasImmediateWork()) {
                nextWakeDeadline = computeDeadline();
                if (nextWakeDeadline) {
                    m_cv.wait_until(lock, stopToken, *nextWakeDeadline, hasImmediateWork);
                } else {
                    m_cv.wait(lock, stopToken, [this]() {
                        return m_refreshRequested || !m_pendingTargets.empty();
                    });
                }
            }

            if (stopToken.stop_requested()) {
                break;
            }

            if (m_refreshRequested) {
                m_refreshRequested = false;
                m_pendingTargets.clear();
                m_lastWriteTimes.clear();
                doRefresh = true;
            } else {
                const auto now = Clock::now();
                for (auto it = m_pendingTargets.begin(); it != m_pendingTargets.end();) {
                    const auto lastIt = m_lastWriteTimes.find(it->first);
                    if (lastIt == m_lastWriteTimes.end() || (now - lastIt->second) >= m_throttleInterval) {
                        readyWrites.emplace_back(it->first, it->second);
                        it = m_pendingTargets.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }

        if (doRefresh && m_backend) {
            std::vector<MonitorInfo> monitors;
            try {
                monitors = m_backend->Enumerate(stopToken);
            } catch (...) {
                monitors.clear();
            }
            if (!stopToken.stop_requested() && m_callbacks.onMonitorsRefreshed) {
                try {
                    m_callbacks.onMonitorsRefreshed(std::move(monitors));
                } catch (...) {
                }
            }
        }

        for (const auto& [id, percent] : readyWrites) {
            if (stopToken.stop_requested() || !m_backend) {
                break;
            }
            Result<void> res;
            try {
                res = m_backend->SetBrightness(id, percent, stopToken);
            } catch (...) {
                res = std::unexpected(Error{
                    ERROR_GEN_FAILURE,
                    L"Unexpected error while setting monitor brightness"});
            }
            {
                std::lock_guard lock(m_mutex);
                m_lastWriteTimes[id] = Clock::now();
            }
            if (!stopToken.stop_requested() && m_callbacks.onBrightnessApplied) {
                try {
                    m_callbacks.onBrightnessApplied(id, std::move(res));
                } catch (...) {
                }
            }
        }
    }
}

} // namespace brightness
