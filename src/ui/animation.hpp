#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>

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

} // namespace brightness::ui
