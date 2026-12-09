#include "core/brightness_math.hpp"
#include "core/hid_brightness.hpp"
#include "core/monitor.hpp"
#include "core/monitor_worker.hpp"
#include "core/raii.hpp"
#include "ui/animation.hpp"
#include "ui/layout.hpp"
#include "ui/theme.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

int g_failed = 0;

void ExpectImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "  [FAIL] line " << line << ": " << expr << '\n';
        ++g_failed;
    }
}

void ExpectNearImpl(float actual, float expected, float eps, const char* expr, int line) {
    if (std::fabs(actual - expected) > eps) {
        std::cerr << "  [FAIL] line " << line << ": " << expr
                  << " (actual=" << actual << ", expected=" << expected << ")\n";
        ++g_failed;
    }
}

#define EXPECT_TRUE(expr) ExpectImpl(static_cast<bool>(expr), #expr, __LINE__)
#define EXPECT_EQ(a, b) ExpectImpl((a) == (b), #a " == " #b, __LINE__)
#define EXPECT_NEAR(a, b, eps) ExpectNearImpl((a), (b), (eps), #a " ~= " #b, __LINE__)

void TestBrightnessMath() {
    using namespace brightness::math;

    EXPECT_EQ(ClampPercent(-10), 0);
    EXPECT_EQ(ClampPercent(0), 0);
    EXPECT_EQ(ClampPercent(42), 42);
    EXPECT_EQ(ClampPercent(100), 100);
    EXPECT_EQ(ClampPercent(150), 100);

    // Round-trip 0..100 for standard 0..100 hardware range
    for (int p = 0; p <= 100; ++p) {
        const auto hw = PercentToHardware(p, 0, 100);
        EXPECT_EQ(HardwareToPercent(hw, 0, 100), p);
    }

    // Non-zero minimum range [20, 80]
    EXPECT_EQ(PercentToHardware(0, 20, 80), 20u);
    EXPECT_EQ(PercentToHardware(50, 20, 80), 50u);
    EXPECT_EQ(PercentToHardware(100, 20, 80), 80u);
    EXPECT_EQ(HardwareToPercent(10, 20, 80), 0);
    EXPECT_EQ(HardwareToPercent(50, 20, 80), 50);
    EXPECT_EQ(HardwareToPercent(95, 20, 80), 100);

    // Wide range [0, 255]
    EXPECT_EQ(PercentToHardware(0, 0, 255), 0u);
    EXPECT_EQ(PercentToHardware(100, 0, 255), 255u);
    EXPECT_EQ(HardwareToPercent(128, 0, 255), 50);

    // Degenerate ranges (min >= max)
    EXPECT_EQ(PercentToHardware(50, 10, 10), 10u);
    EXPECT_EQ(PercentToHardware(50, 20, 10), 20u);
    EXPECT_EQ(HardwareToPercent(10, 10, 10), 0);
    EXPECT_EQ(HardwareToPercent(15, 20, 10), 0);

    // Stepping
    EXPECT_EQ(StepPercent(98, 5), 100);
    EXPECT_EQ(StepPercent(2, -5), 0);
    EXPECT_EQ(StepPercent(50, -5), 45);
}

void TestThemeAccentPalette() {
    using namespace brightness::ui;

    // 8 entries * 4 bytes = 32 bytes
    // [1] = Light2 (0x99, 0xEB, 0xFF), [4] = Dark1 (0x00, 0x5A, 0x9E)
    constexpr std::array<std::uint8_t, 32> kPalette = {
        0xC0, 0xF4, 0xFF, 0xFF, // 0: Light3
        0x99, 0xEB, 0xFF, 0xFF, // 1: Light2 (used in dark mode)
        0x4C, 0xD2, 0xFF, 0xFF, // 2: Light1
        0x00, 0x78, 0xD4, 0xFF, // 3: Base
        0x00, 0x5A, 0x9E, 0xFF, // 4: Dark1 (used in light mode)
        0x00, 0x45, 0x78, 0xFF, // 5: Dark2
        0x00, 0x2B, 0x4D, 0xFF, // 6: Dark3
        0x00, 0x00, 0x00, 0xFF, // 7: Unused
    };

    const ColorF darkAccent = ParseAccentPalette(kPalette, true);
    EXPECT_NEAR(darkAccent.r, 0x99 / 255.0f, 0.002f);
    EXPECT_NEAR(darkAccent.g, 0xEB / 255.0f, 0.002f);
    EXPECT_NEAR(darkAccent.b, 0xFF / 255.0f, 0.002f);
    EXPECT_NEAR(darkAccent.a, 1.0f, 0.001f);

    const ColorF lightAccent = ParseAccentPalette(kPalette, false);
    EXPECT_NEAR(lightAccent.r, 0x00 / 255.0f, 0.002f);
    EXPECT_NEAR(lightAccent.g, 0x5A / 255.0f, 0.002f);
    EXPECT_NEAR(lightAccent.b, 0x9E / 255.0f, 0.002f);
    EXPECT_NEAR(lightAccent.a, 1.0f, 0.001f);

    // Fallback when span is too short or empty
    const std::array<std::uint8_t, 8> kShort = {1, 2, 3, 4, 5, 6, 7, 8};
    const ColorF fallbackDark = ParseAccentPalette({}, true);
    EXPECT_NEAR(fallbackDark.r, 0x60 / 255.0f, 0.002f);
    EXPECT_NEAR(fallbackDark.g, 0xCD / 255.0f, 0.002f);
    EXPECT_NEAR(fallbackDark.b, 0xFF / 255.0f, 0.002f);

    const ColorF fallbackLight = ParseAccentPalette(kShort, false);
    EXPECT_NEAR(fallbackLight.r, 0x00 / 255.0f, 0.002f);
    EXPECT_NEAR(fallbackLight.g, 0x5F / 255.0f, 0.002f);
    EXPECT_NEAR(fallbackLight.b, 0xB8 / 255.0f, 0.002f);
}

void TestFlyoutLayoutAndHitTesting() {
    using namespace brightness::ui;

    const auto emptyLoading = ComputeFlyoutLayout(0, 0, true);
    EXPECT_EQ(emptyLoading.rows.size(), std::size_t{0});
    EXPECT_TRUE(!emptyLoading.showLinkButton);
    EXPECT_TRUE(emptyLoading.height > 100.0f);

    const auto emptyIdle = ComputeFlyoutLayout(0, 0, false);
    EXPECT_EQ(emptyIdle.rows.size(), std::size_t{0});
    EXPECT_TRUE(!emptyIdle.showLinkButton);

    const auto oneMon = ComputeFlyoutLayout(1, 1, false);
    EXPECT_EQ(oneMon.rows.size(), std::size_t{1});
    EXPECT_TRUE(!oneMon.showLinkButton);

    const auto twoMonOneCtrl = ComputeFlyoutLayout(2, 1, false);
    EXPECT_EQ(twoMonOneCtrl.rows.size(), std::size_t{2});
    EXPECT_TRUE(!twoMonOneCtrl.showLinkButton);

    const auto threeMon = ComputeFlyoutLayout(3, 2, false);
    EXPECT_EQ(threeMon.rows.size(), std::size_t{3});
    EXPECT_TRUE(threeMon.showLinkButton);
    EXPECT_TRUE(threeMon.height > twoMonOneCtrl.height);

    // Hit test Refresh button
    const float refreshCx = (threeMon.refreshButtonRect.left + threeMon.refreshButtonRect.right) * 0.5f;
    const float refreshCy = (threeMon.refreshButtonRect.top + threeMon.refreshButtonRect.bottom) * 0.5f;
    EXPECT_EQ(HitTestLayout(threeMon, refreshCx, refreshCy), (HitTestResult{HitTargetKind::RefreshButton, 0}));

    // Hit test Link button
    const float linkCx = (threeMon.linkButtonRect.left + threeMon.linkButtonRect.right) * 0.5f;
    const float linkCy = (threeMon.linkButtonRect.top + threeMon.linkButtonRect.bottom) * 0.5f;
    EXPECT_EQ(HitTestLayout(threeMon, linkCx, linkCy), (HitTestResult{HitTargetKind::LinkButton, 0}));

    // Hit test slider and row on monitor index 1
    const auto& row1 = threeMon.rows[1];
    const float trackMidX = (row1.trackRect.left + row1.trackRect.right) * 0.5f;
    const float trackMidY = (row1.trackRect.top + row1.trackRect.bottom) * 0.5f;
    EXPECT_EQ(HitTestLayout(threeMon, trackMidX, trackMidY), (HitTestResult{HitTargetKind::Slider, 1}));

    const float nameCx = (row1.nameRect.left + row1.nameRect.right) * 0.5f;
    const float nameCy = (row1.nameRect.top + row1.nameRect.bottom) * 0.5f;
    EXPECT_EQ(HitTestLayout(threeMon, nameCx, nameCy), (HitTestResult{HitTargetKind::MonitorRow, 1}));

    // Outside bounds
    EXPECT_EQ(HitTestLayout(threeMon, -5.0f, -5.0f), (HitTestResult{HitTargetKind::None, 0}));

    // Slider coordinate conversions
    EXPECT_EQ(SliderXToPercent(row1.trackRect, row1.trackRect.left - 50.0f), 0);
    EXPECT_EQ(SliderXToPercent(row1.trackRect, row1.trackRect.left), 0);
    EXPECT_EQ(SliderXToPercent(row1.trackRect, trackMidX), 50);
    EXPECT_EQ(SliderXToPercent(row1.trackRect, row1.trackRect.right), 100);
    EXPECT_EQ(SliderXToPercent(row1.trackRect, row1.trackRect.right + 50.0f), 100);

    EXPECT_NEAR(PercentToSliderX(row1.trackRect, 0), row1.trackRect.left, 0.01f);
    EXPECT_NEAR(PercentToSliderX(row1.trackRect, 50), trackMidX, 0.01f);
    EXPECT_NEAR(PercentToSliderX(row1.trackRect, 100), row1.trackRect.right, 0.01f);
}

class MockMonitorBackend final : public brightness::IMonitorBackend {
public:
    struct WriteRecord {
        brightness::MonitorId id;
        int percent;
    };

    std::vector<brightness::MonitorInfo> Enumerate(std::stop_token = {}) override {
        ++enumerateCalls;
        if (throwOnEnumerate.load()) {
            throw std::runtime_error("Simulated enumeration failure");
        }
        return {
            brightness::MonitorInfo{
                .id = 1,
                .name = L"Dell U2723QE",
                .deviceName = L"\\\\.\\DISPLAY1",
                .isPrimary = true,
                .ddcSupported = true,
                .brightnessPercent = 50,
            },
            brightness::MonitorInfo{
                .id = 2,
                .name = L"LG UltraFine",
                .deviceName = L"\\\\.\\DISPLAY2",
                .isPrimary = false,
                .ddcSupported = true,
                .brightnessPercent = 70,
            },
        };
    }

    brightness::Result<void> SetBrightness(
        brightness::MonitorId id,
        int percent,
        std::stop_token stopToken = {}) override {
        if (writeWaitDuration.count() > 0) {
            std::unique_lock waitLock(mutex);
            std::condition_variable_any waitCv;
            (void)waitCv.wait_for(waitLock, stopToken, writeWaitDuration, [&] {
                return stopToken.stop_requested();
            });
            if (stopToken.stop_requested()) {
                return std::unexpected(brightness::Error{ERROR_OPERATION_ABORTED, L"Cancelled"});
            }
        }
        if (throwOnWrite.load()) {
            throw std::runtime_error("Simulated write exception");
        }
        if (failWrites.load()) {
            return std::unexpected(brightness::Error{ERROR_GEN_FAILURE, L"Simulated I2C failure"});
        }
        std::lock_guard lock(mutex);
        writes.push_back({id, percent});
        lastByMonitor[id] = percent;
        return {};
    }

    std::atomic<bool> failWrites{false};
    std::atomic<bool> throwOnEnumerate{false};
    std::atomic<bool> throwOnWrite{false};
    std::chrono::milliseconds writeWaitDuration{0};
    std::atomic<int> enumerateCalls{0};
    std::mutex mutex;
    std::vector<WriteRecord> writes;
    std::array<int, 4> lastByMonitor{};
};

void TestMonitorWorkerCoalescing() {
    auto backend = std::make_unique<MockMonitorBackend>();
    MockMonitorBackend* backendPtr = backend.get();

    std::mutex cbMutex;
    std::condition_variable cbCv;
    std::vector<brightness::MonitorInfo> refreshedMonitors;
    bool refreshed = false;
    int lastAppliedMon1 = -1;
    int lastAppliedMon2 = -1;
    std::atomic<int> appliedCount{0};

    brightness::WorkerCallbacks callbacks;
    callbacks.onMonitorsRefreshed = [&](std::vector<brightness::MonitorInfo> monitors) {
        {
            std::lock_guard lock(cbMutex);
            refreshedMonitors = std::move(monitors);
            refreshed = true;
        }
        cbCv.notify_all();
    };
    callbacks.onBrightnessApplied = [&](brightness::MonitorId id, brightness::Result<void> res) {
        EXPECT_TRUE(res.has_value());
        {
            std::lock_guard lock(cbMutex);
            if (id == 1) {
                lastAppliedMon1 = backendPtr->lastByMonitor[1];
            } else if (id == 2) {
                lastAppliedMon2 = backendPtr->lastByMonitor[2];
            }
            ++appliedCount;
        }
        cbCv.notify_all();
    };

    {
        brightness::MonitorWorker worker(
            std::move(backend),
            std::move(callbacks),
            std::chrono::milliseconds{25});

        worker.RequestRefresh();
        {
            std::unique_lock lock(cbMutex);
            const bool ok = cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return refreshed; });
            EXPECT_TRUE(ok);
        }
        EXPECT_EQ(backendPtr->enumerateCalls.load(), 1);
        EXPECT_EQ(refreshedMonitors.size(), std::size_t{2});

        // Rapid burst of 50 updates on monitor 1 + 10 updates on monitor 2
        for (int i = 1; i <= 50; ++i) {
            worker.SetBrightness(1, i);
        }
        for (int i = 10; i <= 100; i += 10) {
            worker.SetBrightness(2, i);
        }

        // Wait until the final values (50 for monitor 1, 100 for monitor 2) arrive
        {
            std::unique_lock lock(cbMutex);
            const bool ok = cbCv.wait_for(lock, std::chrono::seconds{2}, [&] {
                return lastAppliedMon1 == 50 && lastAppliedMon2 == 100;
            });
            EXPECT_TRUE(ok);
        }

        // Coalescing should dramatically reduce total I2C writes compared to 60 calls
        std::size_t totalWrites = 0;
        {
            std::lock_guard lock(backendPtr->mutex);
            totalWrites = backendPtr->writes.size();
            EXPECT_EQ(backendPtr->lastByMonitor[1], 50);
            EXPECT_EQ(backendPtr->lastByMonitor[2], 100);
        }
        EXPECT_TRUE(totalWrites < 20);
        EXPECT_TRUE(appliedCount.load() >= 2);
    }
    // Worker destructor must join cleanly without deadlock
}

void TestMonitorWorkerRefreshThenWrite() {
    auto backend = std::make_unique<MockMonitorBackend>();
    MockMonitorBackend* backendPtr = backend.get();

    std::mutex cbMutex;
    std::condition_variable cbCv;
    int refreshCallbacks = 0;
    int lastAppliedMon1 = -1;

    brightness::WorkerCallbacks callbacks;
    callbacks.onMonitorsRefreshed = [&](std::vector<brightness::MonitorInfo>) {
        {
            std::lock_guard lock(cbMutex);
            ++refreshCallbacks;
        }
        cbCv.notify_all();
    };
    callbacks.onBrightnessApplied = [&](brightness::MonitorId id, brightness::Result<void> res) {
        EXPECT_TRUE(res.has_value());
        if (id == 1) {
            std::lock_guard lock(cbMutex);
            lastAppliedMon1 = backendPtr->lastByMonitor[1];
            cbCv.notify_all();
        }
    };

    brightness::MonitorWorker worker(
        std::move(backend),
        std::move(callbacks),
        std::chrono::milliseconds{10});

    // Back-to-back refresh requests followed by brightness write
    worker.RequestRefresh();
    worker.RequestRefresh();
    {
        std::unique_lock lock(cbMutex);
        const bool ok = cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return refreshCallbacks >= 1; });
        EXPECT_TRUE(ok);
    }

    worker.SetBrightness(1, 77);
    {
        std::unique_lock lock(cbMutex);
        const bool ok = cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return lastAppliedMon1 == 77; });
        EXPECT_TRUE(ok);
    }
    EXPECT_EQ(backendPtr->lastByMonitor[1], 77);
}

void TestPhysicalMonitorZeroHandle() {
    brightness::PhysicalMonitorHandle empty;
    EXPECT_TRUE(!empty);

    // dxva2.dll returns 0x0 (nullptr) for the first physical monitor handle.
    brightness::PhysicalMonitorHandle zeroHandle(nullptr);
    EXPECT_TRUE(static_cast<bool>(zeroHandle));
    EXPECT_EQ(zeroHandle.Get(), static_cast<HANDLE>(nullptr));

    brightness::PhysicalMonitorHandle moved(std::move(zeroHandle));
    EXPECT_TRUE(!zeroHandle);
    EXPECT_TRUE(static_cast<bool>(moved));
    EXPECT_EQ(moved.Get(), static_cast<HANDLE>(nullptr));

    (void)moved.Release();
    EXPECT_TRUE(!moved);
}

void TestHidBrightnessParsingAndTracking() {
    using namespace brightness;

    {
        const std::array<std::uint16_t, 0> empty{};
        const auto s = ParseConsumerBrightnessUsages(empty);
        EXPECT_TRUE(!s.upPressed && !s.downPressed);
    }
    {
        const std::array<std::uint16_t, 2> unrelated{0x00E9, 0x00EA}; // Volume Up / Down
        const auto s = ParseConsumerBrightnessUsages(unrelated);
        EXPECT_TRUE(!s.upPressed && !s.downPressed);
    }
    {
        const std::array<std::uint16_t, 2> inc{0x00E9, kHidUsageDisplayBrightnessInc};
        const auto s = ParseConsumerBrightnessUsages(inc);
        EXPECT_TRUE(s.upPressed && !s.downPressed);
    }
    {
        const std::array<std::uint16_t, 1> dec{kHidUsageDisplayBrightnessDec};
        const auto s = ParseConsumerBrightnessUsages(dec);
        EXPECT_TRUE(!s.upPressed && s.downPressed);
    }
    {
        const std::array<std::uint16_t, 2> both{kHidUsageDisplayBrightnessInc, kHidUsageDisplayBrightnessDec};
        const auto s = ParseConsumerBrightnessUsages(both);
        EXPECT_TRUE(s.upPressed && s.downPressed);
    }

    BrightnessKeyTracker tracker;
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::None);

    // Press Up on device 1
    EXPECT_EQ(tracker.OnReport(1, {true, false}), KeyTransition::PressedUp);
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::Up);

    // Duplicate hold report -> Unchanged
    EXPECT_EQ(tracker.OnReport(1, {true, false}), KeyTransition::Unchanged);
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::Up);

    // Switch to Down on device 1
    EXPECT_EQ(tracker.OnReport(1, {false, true}), KeyTransition::PressedDown);
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::Down);

    // Hold Up on device 2 while device 1 still holds Down -> switches to Up
    EXPECT_EQ(tracker.OnReport(2, {true, false}), KeyTransition::PressedUp);
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::Up);

    // Release device 2 -> falls back to device 1 (Down)
    EXPECT_EQ(tracker.OnReport(2, {false, false}), KeyTransition::PressedDown);
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::Down);

    // Disconnect device 1 while held -> Released
    EXPECT_EQ(tracker.OnDeviceRemoved(1), KeyTransition::Released);
    EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::None);

    // Removing unknown device -> Unchanged
    EXPECT_EQ(tracker.OnDeviceRemoved(99), KeyTransition::Unchanged);

    // Batched press+release in a single packet must not leave a phantom held direction
    tracker.Reset();
    {
        const std::array<BrightnessKeyState, 2> pressAndRelease{{{true, false}, {false, false}}};
        const auto batch = tracker.OnReports(1, pressAndRelease);
        EXPECT_EQ(batch.stepCount, 1);
        EXPECT_EQ(batch.finalTransition, KeyTransition::Released);
        EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::None);
    }

    // Batched multi-tap in a single packet accumulates every step cleanly
    {
        const std::array<BrightnessKeyState, 4> twoTaps{
            {{true, false}, {false, false}, {true, false}, {false, false}}};
        const auto batch = tracker.OnReports(1, twoTaps);
        EXPECT_EQ(batch.stepCount, 2);
        EXPECT_EQ(batch.finalTransition, KeyTransition::Released);
        EXPECT_EQ(tracker.ActiveDirection(), BrightnessKeyDirection::None);
    }
}

void TestFlyoutAnimation() {
    using namespace brightness::ui;
    using Clock = FlyoutAnimation::Clock;

    // Easing curves
    EXPECT_NEAR(EaseOutCubic(-0.5f), 0.0f, 0.001f);
    EXPECT_NEAR(EaseOutCubic(0.0f), 0.0f, 0.001f);
    EXPECT_TRUE(EaseOutCubic(0.5f) > 0.5f);
    EXPECT_NEAR(EaseOutCubic(1.0f), 1.0f, 0.001f);
    EXPECT_NEAR(EaseOutCubic(1.5f), 1.0f, 0.001f);

    EXPECT_NEAR(EaseInCubic(-0.5f), 0.0f, 0.001f);
    EXPECT_NEAR(EaseInCubic(0.0f), 0.0f, 0.001f);
    EXPECT_TRUE(EaseInCubic(0.5f) < 0.5f);
    EXPECT_NEAR(EaseInCubic(1.0f), 1.0f, 0.001f);
    EXPECT_NEAR(EaseInCubic(1.5f), 1.0f, 0.001f);

    const auto t0 = Clock::now();
    FlyoutAnimation anim;
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Hidden);
    EXPECT_TRUE(!anim.IsAnimating());

    // Opening lifecycle (18 -> 0 DIPs, 0 -> 1 opacity)
    anim.StartOpen(t0, 18.0f, true);
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Opening);
    EXPECT_TRUE(anim.IsAnimating());
    EXPECT_NEAR(anim.OffsetDip(), 18.0f, 0.01f);
    EXPECT_NEAR(anim.Opacity(), 0.0f, 0.01f);

    EXPECT_TRUE(anim.Tick(t0 + std::chrono::milliseconds{90}));
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Opening);
    EXPECT_TRUE(anim.OffsetDip() > 0.0f && anim.OffsetDip() < 9.0f);
    EXPECT_TRUE(anim.Opacity() > 0.5f && anim.Opacity() < 1.0f);

    EXPECT_TRUE(!anim.Tick(t0 + FlyoutAnimation::kOpenDuration));
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Open);
    EXPECT_TRUE(!anim.IsAnimating());
    EXPECT_NEAR(anim.OffsetDip(), 0.0f, 0.001f);
    EXPECT_NEAR(anim.Opacity(), 1.0f, 0.001f);

    // Closing lifecycle (0 -> 14 DIPs, 1 -> 0 opacity)
    const auto tClose = t0 + std::chrono::milliseconds{300};
    anim.StartClose(tClose, 14.0f, true);
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Closing);
    EXPECT_TRUE(anim.IsAnimating());
    EXPECT_NEAR(anim.OffsetDip(), 0.0f, 0.001f);
    EXPECT_NEAR(anim.Opacity(), 1.0f, 0.001f);

    EXPECT_TRUE(anim.Tick(tClose + std::chrono::milliseconds{60}));
    const float midCloseOffset = anim.OffsetDip();
    const float midCloseOpacity = anim.Opacity();
    EXPECT_TRUE(midCloseOffset > 0.0f && midCloseOffset < 14.0f);
    EXPECT_TRUE(midCloseOpacity > 0.0f && midCloseOpacity < 1.0f);

    // Mid-close reversal back to open preserves current offset and opacity
    const auto tRevOpen = tClose + std::chrono::milliseconds{60};
    anim.StartOpen(tRevOpen, 18.0f, true);
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Opening);
    EXPECT_NEAR(anim.OffsetDip(), midCloseOffset, 0.001f);
    EXPECT_NEAR(anim.Opacity(), midCloseOpacity, 0.001f);

    // Finish reversed open then test mid-open reversal to close
    EXPECT_TRUE(!anim.Tick(tRevOpen + FlyoutAnimation::kOpenDuration));
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Open);

    const auto tOpen2 = tRevOpen + std::chrono::milliseconds{300};
    anim.ForceHidden();
    anim.StartOpen(tOpen2, 18.0f, true);
    EXPECT_TRUE(anim.Tick(tOpen2 + std::chrono::milliseconds{50}));
    const float midOpenOffset = anim.OffsetDip();
    const float midOpenOpacity = anim.Opacity();
    anim.StartClose(tOpen2 + std::chrono::milliseconds{50}, 14.0f, true);
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Closing);
    EXPECT_NEAR(anim.OffsetDip(), midOpenOffset, 0.001f);
    EXPECT_NEAR(anim.Opacity(), midOpenOpacity, 0.001f);

    EXPECT_TRUE(!anim.Tick(tOpen2 + std::chrono::milliseconds{50} + FlyoutAnimation::kCloseDuration));
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Hidden);
    EXPECT_NEAR(anim.OffsetDip(), 14.0f, 0.001f);
    EXPECT_NEAR(anim.Opacity(), 0.0f, 0.001f);

    // Reduced-motion instantaneous transitions
    anim.StartOpen(tOpen2, 18.0f, false);
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Open);
    EXPECT_TRUE(!anim.IsAnimating());
    EXPECT_NEAR(anim.OffsetDip(), 0.0f, 0.001f);
    EXPECT_NEAR(anim.Opacity(), 1.0f, 0.001f);

    anim.StartClose(tOpen2, 14.0f, false);
    EXPECT_EQ(anim.GetPhase(), FlyoutAnimation::Phase::Hidden);
    EXPECT_TRUE(!anim.IsAnimating());
    EXPECT_NEAR(anim.Opacity(), 0.0f, 0.001f);
}

void TestTrayIconAnimationAndTooltip() {
    using namespace brightness::ui;
    using Clock = TrayIconAnimation::Clock;

    TrayIconAnimation trayAnim;
    EXPECT_TRUE(!trayAnim.IsInitialized());

    trayAnim.SnapTo(67);
    EXPECT_TRUE(trayAnim.IsInitialized());
    EXPECT_TRUE(!trayAnim.IsAnimating());
    EXPECT_NEAR(trayAnim.BrightnessRatio(), 0.67f, 0.001f);
    EXPECT_NEAR(trayAnim.RotationRad(), 0.0f, 0.001f);

    // Brightening snaps immediately to 0.80 with no animation delay
    const auto t0 = Clock::now();
    EXPECT_TRUE(!trayAnim.AnimateTo(t0, 80, true));
    EXPECT_TRUE(!trayAnim.IsAnimating());
    EXPECT_NEAR(trayAnim.BrightnessRatio(), 0.80f, 0.001f);
    EXPECT_NEAR(trayAnim.RotationRad(), 0.0f, 0.001f);
    EXPECT_TRUE(!trayAnim.Tick(t0 + TrayIconAnimation::kDuration));

    // Dimming snaps immediately to 0.30 with no animation delay
    const auto t1 = t0 + std::chrono::milliseconds{500};
    EXPECT_TRUE(!trayAnim.AnimateTo(t1, 30, true));
    EXPECT_TRUE(!trayAnim.IsAnimating());
    EXPECT_NEAR(trayAnim.BrightnessRatio(), 0.30f, 0.001f);
    EXPECT_NEAR(trayAnim.RotationRad(), 0.0f, 0.001f);
    EXPECT_TRUE(!trayAnim.Tick(t1 + TrayIconAnimation::kDuration));

    // Reduced motion also snaps immediately without animating
    EXPECT_TRUE(!trayAnim.AnimateTo(t1 + std::chrono::seconds{1}, 50, false));
    EXPECT_TRUE(!trayAnim.IsAnimating());
    EXPECT_NEAR(trayAnim.BrightnessRatio(), 0.50f, 0.001f);
    EXPECT_NEAR(trayAnim.RotationRad(), 0.0f, 0.001f);
    EXPECT_TRUE(!trayAnim.Tick(t1 + std::chrono::seconds{1}));

    // ComputeTrayBrightnessPercent & FormatTrayTooltip
    const std::vector<brightness::MonitorInfo> noMons{};
    EXPECT_TRUE(!ComputeTrayBrightnessPercent(noMons).has_value());
    EXPECT_EQ(FormatTrayTooltip(noMons), std::wstring{L"BrightnessControl"});

    const std::vector<brightness::MonitorInfo> oneMon{
        {.id = 1, .name = L"XWU-CBA", .ddcSupported = true, .brightnessPercent = 67},
        {.id = 2, .name = L"Unsupported", .ddcSupported = false, .brightnessPercent = 0},
    };
    EXPECT_EQ(ComputeTrayBrightnessPercent(oneMon).value_or(-1), 67);
    EXPECT_EQ(FormatTrayTooltip(oneMon), std::wstring{L"Brightness: 67%"});

    const std::vector<brightness::MonitorInfo> twoEqual{
        {.id = 1, .name = L"Dell", .ddcSupported = true, .brightnessPercent = 50},
        {.id = 2, .name = L"LG", .ddcSupported = true, .brightnessPercent = 50},
    };
    EXPECT_EQ(ComputeTrayBrightnessPercent(twoEqual).value_or(-1), 50);
    EXPECT_EQ(FormatTrayTooltip(twoEqual), std::wstring{L"Brightness: 50%"});

    const std::vector<brightness::MonitorInfo> twoDiff{
        {.id = 1, .name = L"Dell", .ddcSupported = true, .brightnessPercent = 40},
        {.id = 2, .name = L"LG", .ddcSupported = true, .brightnessPercent = 80},
    };
    EXPECT_EQ(ComputeTrayBrightnessPercent(twoDiff).value_or(-1), 60);
    EXPECT_EQ(FormatTrayTooltip(twoDiff), std::wstring{L"Dell: 40%\nLG: 80%"});

    // Tooltip exceeding 127 chars falls back cleanly to averaged summary
    const std::vector<brightness::MonitorInfo> longDiff{
        {.id = 1, .name = L"Very Long Primary External Display Model Name Alpha One Two Three", .ddcSupported = true, .brightnessPercent = 40},
        {.id = 2, .name = L"Very Long Secondary External Display Model Name Beta Four Five Six", .ddcSupported = true, .brightnessPercent = 80},
    };
    EXPECT_TRUE(FormatTrayTooltip(longDiff).size() <= 127);
    EXPECT_EQ(FormatTrayTooltip(longDiff), std::wstring{L"Brightness: 60%"});
}

void TestMonitorWorkerErrorAndCancellation() {
    // Error callback propagation
    {
        auto backend = std::make_unique<MockMonitorBackend>();
        backend->failWrites = true;

        std::mutex cbMutex;
        std::condition_variable cbCv;
        bool gotError = false;
        std::uint32_t errorCode = 0;

        brightness::WorkerCallbacks callbacks;
        callbacks.onBrightnessApplied = [&](brightness::MonitorId, brightness::Result<void> res) {
            if (!res) {
                std::lock_guard lock(cbMutex);
                gotError = true;
                errorCode = res.error().code;
                cbCv.notify_all();
            }
        };

        brightness::MonitorWorker worker(std::move(backend), std::move(callbacks), std::chrono::milliseconds{5});
        worker.SetBrightness(1, 45);

        std::unique_lock lock(cbMutex);
        EXPECT_TRUE(cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return gotError; }));
        EXPECT_EQ(errorCode, static_cast<std::uint32_t>(ERROR_GEN_FAILURE));
    }

    // Prompt Stop() cancellation during long backend wait
    {
        auto backend = std::make_unique<MockMonitorBackend>();
        backend->writeWaitDuration = std::chrono::milliseconds{2000};
        MockMonitorBackend* backendPtr = backend.get();

        brightness::MonitorWorker worker(std::move(backend), {}, std::chrono::milliseconds{5});
        worker.SetBrightness(1, 55);

        // Give the worker thread a moment to enter SetBrightness
        std::this_thread::sleep_for(std::chrono::milliseconds{30});
        const auto stopStart = std::chrono::steady_clock::now();
        worker.Stop();
        const auto elapsed = std::chrono::steady_clock::now() - stopStart;

        EXPECT_TRUE(elapsed < std::chrono::milliseconds{500});
        std::lock_guard lock(backendPtr->mutex);
        EXPECT_EQ(backendPtr->writes.size(), std::size_t{0});
    }
}

void TestMonitorWorkerExceptionRecovery() {
    auto backend = std::make_unique<MockMonitorBackend>();
    backend->throwOnEnumerate = true;
    MockMonitorBackend* backendPtr = backend.get();

    std::mutex cbMutex;
    std::condition_variable cbCv;
    int refreshCount = 0;
    std::size_t lastMonitorCount = 999;
    std::vector<brightness::Result<void>> writeResults;

    brightness::WorkerCallbacks callbacks;
    callbacks.onMonitorsRefreshed = [&](std::vector<brightness::MonitorInfo> monitors) {
        {
            std::lock_guard lock(cbMutex);
            lastMonitorCount = monitors.size();
            ++refreshCount;
        }
        cbCv.notify_all();
    };
    callbacks.onBrightnessApplied = [&](brightness::MonitorId, brightness::Result<void> res) {
        {
            std::lock_guard lock(cbMutex);
            writeResults.push_back(std::move(res));
        }
        cbCv.notify_all();
    };

    brightness::MonitorWorker worker(std::move(backend), std::move(callbacks), std::chrono::milliseconds{5});

    worker.RequestRefresh();
    {
        std::unique_lock lock(cbMutex);
        EXPECT_TRUE(cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return refreshCount == 1; }));
        EXPECT_EQ(lastMonitorCount, std::size_t{0});
    }

    backendPtr->throwOnEnumerate = false;
    backendPtr->throwOnWrite = true;
    worker.SetBrightness(1, 40);
    {
        std::unique_lock lock(cbMutex);
        EXPECT_TRUE(cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return writeResults.size() == std::size_t{1}; }));
        if (!writeResults.empty()) {
            EXPECT_TRUE(!writeResults[0].has_value());
            EXPECT_EQ(writeResults[0].error().code, static_cast<std::uint32_t>(ERROR_GEN_FAILURE));
        }
    }

    backendPtr->throwOnWrite = false;
    worker.SetBrightness(1, 65);
    {
        std::unique_lock lock(cbMutex);
        EXPECT_TRUE(cbCv.wait_for(lock, std::chrono::seconds{2}, [&] { return writeResults.size() == std::size_t{2}; }));
        if (writeResults.size() >= std::size_t{2}) {
            EXPECT_TRUE(writeResults[1].has_value());
        }
    }
    EXPECT_EQ(backendPtr->lastByMonitor[1], 65);
}

} // namespace

int main() {
    std::cout << "Running BrightnessControl core tests...\n";
    TestBrightnessMath();
    TestThemeAccentPalette();
    TestFlyoutLayoutAndHitTesting();
    TestMonitorWorkerCoalescing();
    TestMonitorWorkerRefreshThenWrite();
    TestPhysicalMonitorZeroHandle();
    TestHidBrightnessParsingAndTracking();
    TestFlyoutAnimation();
    TestTrayIconAnimationAndTooltip();
    TestMonitorWorkerErrorAndCancellation();
    TestMonitorWorkerExceptionRecovery();

    if (g_failed != 0) {
        std::cerr << g_failed << " assertion(s) failed.\n";
        return 1;
    }

    std::cout << "All BrightnessControl core tests passed.\n";
    return 0;
}
