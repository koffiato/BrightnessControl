#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace brightness {

inline constexpr std::uint16_t kHidUsagePageConsumer = 0x000C;
inline constexpr std::uint16_t kHidUsageConsumerControl = 0x0001;
inline constexpr std::uint16_t kHidUsageDisplayBrightnessInc = 0x006F;
inline constexpr std::uint16_t kHidUsageDisplayBrightnessDec = 0x0070;

enum class BrightnessKeyDirection {
    None,
    Up,
    Down,
};

struct BrightnessKeyState {
    bool upPressed = false;
    bool downPressed = false;
};

enum class KeyTransition {
    Unchanged,
    PressedUp,
    PressedDown,
    Released,
};

struct HidInputBatchResult {
    int stepCount = 0;
    KeyTransition finalTransition = KeyTransition::Unchanged;
};

[[nodiscard]] BrightnessKeyState ParseConsumerBrightnessUsages(
    std::span<const std::uint16_t> usages) noexcept;

class BrightnessKeyTracker {
public:
    KeyTransition OnReport(std::uintptr_t deviceId, BrightnessKeyState state);
    HidInputBatchResult OnReports(std::uintptr_t deviceId, std::span<const BrightnessKeyState> states);
    KeyTransition OnDeviceRemoved(std::uintptr_t deviceId);

    [[nodiscard]] BrightnessKeyDirection ActiveDirection() const noexcept;
    void Reset() noexcept;

private:
    KeyTransition UpdateActiveDirection(BrightnessKeyDirection preferred) noexcept;

    std::unordered_map<std::uintptr_t, BrightnessKeyDirection> m_deviceStates;
    BrightnessKeyDirection m_activeDir = BrightnessKeyDirection::None;
};

class HidBrightnessListener {
public:
    HidBrightnessListener() = default;
    ~HidBrightnessListener();

    HidBrightnessListener(const HidBrightnessListener&) = delete;
    HidBrightnessListener& operator=(const HidBrightnessListener&) = delete;
    HidBrightnessListener(HidBrightnessListener&&) = delete;
    HidBrightnessListener& operator=(HidBrightnessListener&&) = delete;

    [[nodiscard]] bool Register(HWND hwnd);
    void Unregister() noexcept;

    [[nodiscard]] HidInputBatchResult HandleRawInput(HRAWINPUT rawInput);
    [[nodiscard]] KeyTransition HandleDeviceChange(WPARAM wParam, HANDLE hDevice);
    [[nodiscard]] BrightnessKeyDirection ActiveDirection() const noexcept;

private:
    const std::vector<std::byte>* GetOrLoadPreparsedData(HANDLE hDevice);

    HWND m_hwnd = nullptr;
    bool m_registered = false;
    BrightnessKeyTracker m_tracker;
    std::vector<std::byte> m_rawBuffer;
    std::vector<std::uint16_t> m_usageBuffer;
    std::vector<BrightnessKeyState> m_batchBuffer;
    std::unordered_map<HANDLE, std::vector<std::byte>> m_preparsedCache;
};

} // namespace brightness
