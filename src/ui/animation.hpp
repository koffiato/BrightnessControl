#pragma once

#include "core/monitor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <span>
#include <string>

namespace brightness::ui {

[[nodiscard]] constexpr float EaseOutCubic(float t) noexcept {
    const float c = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - c;
    return 1.0f - inv * inv * inv;
}

[[nodiscard]] constexpr float EaseInCubic(float t) noexcept {
    const float c = std::clamp(t, 0.0f, 1.0f);
    return c * c * c;
}

class FlyoutAnimation {
public:
    using Clock = std::chrono::steady_clock;

    enum class Phase {
        Hidden,
        Opening,
        Open,
        Closing,
    };

    static constexpr auto kOpenDuration = std::chrono::milliseconds{180};
    static constexpr auto kCloseDuration = std::chrono::milliseconds{120};
    static constexpr auto kMinReversedDuration = std::chrono::milliseconds{60};

    void StartOpen(Clock::time_point now, float startOffsetDip, bool animationsEnabled) noexcept {
        if (!animationsEnabled) {
            m_phase = Phase::Open;
            m_offsetDip = 0.0f;
            m_opacity = 1.0f;
            return;
        }
        if (m_phase == Phase::Open) {
            return;
        }

        if (m_phase == Phase::Hidden) {
            m_startOffsetDip = startOffsetDip;
            m_startOpacity = 0.0f;
            m_offsetDip = startOffsetDip;
            m_opacity = 0.0f;
            m_duration = kOpenDuration;
        } else {
            m_startOffsetDip = m_offsetDip;
            m_startOpacity = m_opacity;
            const float remaining = std::clamp(1.0f - m_opacity, 0.0f, 1.0f);
            const auto scaledMs = static_cast<long long>(
                std::lround(static_cast<double>(kOpenDuration.count()) * remaining));
            m_duration = std::max(kMinReversedDuration, std::chrono::milliseconds{scaledMs});
        }

        m_endOffsetDip = 0.0f;
        m_endOpacity = 1.0f;
        m_startTime = now;
        m_phase = Phase::Opening;
    }

    void StartClose(Clock::time_point now, float endOffsetDip, bool animationsEnabled) noexcept {
        if (!animationsEnabled) {
            m_phase = Phase::Hidden;
            m_offsetDip = endOffsetDip;
            m_opacity = 0.0f;
            return;
        }
        if (m_phase == Phase::Hidden || m_phase == Phase::Closing) {
            return;
        }

        m_startOffsetDip = m_offsetDip;
        m_startOpacity = m_opacity;
        m_endOffsetDip = endOffsetDip;
        m_endOpacity = 0.0f;

        const float remaining = std::clamp(m_opacity, 0.0f, 1.0f);
        const auto scaledMs = static_cast<long long>(
            std::lround(static_cast<double>(kCloseDuration.count()) * remaining));
        m_duration = std::max(kMinReversedDuration, std::chrono::milliseconds{scaledMs});

        m_startTime = now;
        m_phase = Phase::Closing;
    }

    bool Tick(Clock::time_point now) noexcept {
        if (m_phase != Phase::Opening && m_phase != Phase::Closing) {
            return false;
        }

        const auto elapsedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_startTime).count();
        const auto durationNs = std::chrono::duration_cast<std::chrono::nanoseconds>(m_duration).count();
        const float rawT = durationNs > 0
                               ? static_cast<float>(static_cast<double>(elapsedNs) / static_cast<double>(durationNs))
                               : 1.0f;
        const float t = std::clamp(rawT, 0.0f, 1.0f);
        const float eased = (m_phase == Phase::Opening) ? EaseOutCubic(t) : EaseInCubic(t);

        m_offsetDip = m_startOffsetDip + (m_endOffsetDip - m_startOffsetDip) * eased;
        m_opacity = m_startOpacity + (m_endOpacity - m_startOpacity) * eased;

        if (t >= 1.0f) {
            m_offsetDip = m_endOffsetDip;
            m_opacity = m_endOpacity;
            m_phase = (m_phase == Phase::Opening) ? Phase::Open : Phase::Hidden;
            return false;
        }
        return true;
    }

    void ForceHidden() noexcept {
        m_phase = Phase::Hidden;
        m_offsetDip = 0.0f;
        m_opacity = 0.0f;
    }

    [[nodiscard]] Phase GetPhase() const noexcept { return m_phase; }
    [[nodiscard]] bool IsAnimating() const noexcept {
        return m_phase == Phase::Opening || m_phase == Phase::Closing;
    }
    [[nodiscard]] float OffsetDip() const noexcept { return m_offsetDip; }
    [[nodiscard]] float Opacity() const noexcept { return m_opacity; }

private:
    Phase m_phase = Phase::Hidden;
    Clock::time_point m_startTime{};
    std::chrono::milliseconds m_duration = kOpenDuration;
    float m_startOffsetDip = 0.0f;
    float m_endOffsetDip = 0.0f;
    float m_offsetDip = 0.0f;
    float m_startOpacity = 0.0f;
    float m_endOpacity = 0.0f;
    float m_opacity = 0.0f;
};

class TrayIconAnimation {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr auto kDuration = std::chrono::milliseconds{0};
    static constexpr float kStepRotationRad = std::numbers::pi_v<float> / 4.0f;

    void SnapTo(int percent) noexcept {
        const float b = static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
        m_initialized = true;
        m_brightness = b;
    }

    bool AnimateTo(Clock::time_point, int targetPercent, bool) noexcept {
        SnapTo(targetPercent);
        return false;
    }

    bool Tick(Clock::time_point) noexcept {
        return false;
    }

    [[nodiscard]] bool IsInitialized() const noexcept { return m_initialized; }
    [[nodiscard]] bool IsAnimating() const noexcept { return false; }
    [[nodiscard]] float BrightnessRatio() const noexcept { return m_brightness; }
    [[nodiscard]] float RotationRad() const noexcept { return 0.0f; }

private:
    bool m_initialized = false;
    float m_brightness = 1.0f;
};

[[nodiscard]] inline std::optional<int> ComputeTrayBrightnessPercent(
    std::span<const MonitorInfo> monitors) noexcept {
    int sum = 0;
    std::size_t count = 0;
    for (const auto& mon : monitors) {
        if (mon.ddcSupported) {
            sum += std::clamp(mon.brightnessPercent, 0, 100);
            ++count;
        }
    }
    if (count == 0) {
        return std::nullopt;
    }
    return static_cast<int>(std::lround(static_cast<double>(sum) / static_cast<double>(count)));
}

[[nodiscard]] inline std::wstring FormatTrayTooltip(std::span<const MonitorInfo> monitors) {
    const MonitorInfo* firstControllable = nullptr;
    std::size_t controllableCount = 0;
    bool allEqual = true;

    for (const auto& mon : monitors) {
        if (!mon.ddcSupported) {
            continue;
        }
        if (firstControllable == nullptr) {
            firstControllable = &mon;
        } else if (mon.brightnessPercent != firstControllable->brightnessPercent) {
            allEqual = false;
        }
        ++controllableCount;
    }

    if (controllableCount == 0 || firstControllable == nullptr) {
        return L"BrightnessControl";
    }
    if (controllableCount == 1 || allEqual) {
        return std::format(L"Brightness: {}%", std::clamp(firstControllable->brightnessPercent, 0, 100));
    }

    std::wstring joined;
    for (const auto& mon : monitors) {
        if (!mon.ddcSupported) {
            continue;
        }
        if (!joined.empty()) {
            joined.push_back(L'\n');
        }
        joined += std::format(L"{}: {}%", mon.name, std::clamp(mon.brightnessPercent, 0, 100));
    }

    if (joined.size() > 127) {
        const auto avg = ComputeTrayBrightnessPercent(monitors);
        return std::format(L"Brightness: {}%", avg.value_or(0));
    }
    return joined;
}

} // namespace brightness::ui
