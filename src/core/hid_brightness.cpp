#include "core/hid_brightness.hpp"

extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <algorithm>
#include <cstddef>
#include <limits>

namespace brightness {

namespace {

constexpr UINT kMaxRawInputBytes = 1024u * 1024u;
constexpr UINT kMaxPreparsedDataBytes = 1024u * 1024u;
constexpr DWORD kMaxHidReportsPerBatch = 1024u;
constexpr ULONG kMaxUsageListLength = 4096u;

} // namespace

BrightnessKeyState ParseConsumerBrightnessUsages(
    std::span<const std::uint16_t> usages) noexcept {
    BrightnessKeyState state;
    for (const std::uint16_t usage : usages) {
        if (usage == kHidUsageDisplayBrightnessInc) {
            state.upPressed = true;
        } else if (usage == kHidUsageDisplayBrightnessDec) {
            state.downPressed = true;
        }
    }
    return state;
}

KeyTransition BrightnessKeyTracker::UpdateActiveDirection(BrightnessKeyDirection preferred) noexcept {
    const BrightnessKeyDirection oldDir = m_activeDir;

    if (m_deviceStates.empty()) {
        m_activeDir = BrightnessKeyDirection::None;
    } else if (preferred != BrightnessKeyDirection::None) {
        m_activeDir = preferred;
    } else {
        bool stillHeld = false;
        BrightnessKeyDirection fallback = BrightnessKeyDirection::None;
        for (const auto& [id, dir] : m_deviceStates) {
            (void)id;
            if (dir == oldDir) {
                stillHeld = true;
                break;
            }
            if (fallback == BrightnessKeyDirection::None && dir != BrightnessKeyDirection::None) {
                fallback = dir;
            }
        }
        if (!stillHeld) {
            m_activeDir = fallback;
        }
    }

    if (m_activeDir == oldDir) {
        return KeyTransition::Unchanged;
    }
    if (m_activeDir == BrightnessKeyDirection::Up) {
        return KeyTransition::PressedUp;
    }
    if (m_activeDir == BrightnessKeyDirection::Down) {
        return KeyTransition::PressedDown;
    }
    return KeyTransition::Released;
}

KeyTransition BrightnessKeyTracker::OnReport(std::uintptr_t deviceId, BrightnessKeyState state) {
    BrightnessKeyDirection newDir = BrightnessKeyDirection::None;
    if (state.upPressed && !state.downPressed) {
        newDir = BrightnessKeyDirection::Up;
    } else if (state.downPressed && !state.upPressed) {
        newDir = BrightnessKeyDirection::Down;
    }

    if (newDir == BrightnessKeyDirection::None) {
        m_deviceStates.erase(deviceId);
        return UpdateActiveDirection(BrightnessKeyDirection::None);
    }

    m_deviceStates[deviceId] = newDir;
    return UpdateActiveDirection(newDir);
}

HidInputBatchResult BrightnessKeyTracker::OnReports(
    std::uintptr_t deviceId,
    std::span<const BrightnessKeyState> states) {
    HidInputBatchResult batch;
    for (const BrightnessKeyState& state : states) {
        const KeyTransition tr = OnReport(deviceId, state);
        if (tr == KeyTransition::PressedUp) {
            ++batch.stepCount;
            batch.finalTransition = KeyTransition::PressedUp;
        } else if (tr == KeyTransition::PressedDown) {
            --batch.stepCount;
            batch.finalTransition = KeyTransition::PressedDown;
        } else if (tr == KeyTransition::Released) {
            batch.finalTransition = KeyTransition::Released;
        }
    }
    if (m_activeDir == BrightnessKeyDirection::None &&
        batch.finalTransition != KeyTransition::Unchanged) {
        batch.finalTransition = KeyTransition::Released;
    }
    return batch;
}

KeyTransition BrightnessKeyTracker::OnDeviceRemoved(std::uintptr_t deviceId) {
    if (m_deviceStates.erase(deviceId) == 0) {
        return KeyTransition::Unchanged;
    }
    return UpdateActiveDirection(BrightnessKeyDirection::None);
}

BrightnessKeyDirection BrightnessKeyTracker::ActiveDirection() const noexcept {
    return m_activeDir;
}

void BrightnessKeyTracker::Reset() noexcept {
    m_deviceStates.clear();
    m_activeDir = BrightnessKeyDirection::None;
}

HidBrightnessListener::~HidBrightnessListener() {
    Unregister();
}

bool HidBrightnessListener::Register(HWND hwnd) {
    if (hwnd == nullptr) {
        return false;
    }

    RAWINPUTDEVICE rid{};
    rid.usUsagePage = kHidUsagePageConsumer;
    rid.usUsage = kHidUsageConsumerControl;
    rid.dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    rid.hwndTarget = hwnd;

    if (!::RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        return false;
    }

    m_hwnd = hwnd;
    m_registered = true;
    return true;
}

void HidBrightnessListener::Unregister() noexcept {
    if (m_registered) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = kHidUsagePageConsumer;
        rid.usUsage = kHidUsageConsumerControl;
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
        ::RegisterRawInputDevices(&rid, 1, sizeof(rid));
        m_registered = false;
    }
    m_hwnd = nullptr;
    m_tracker.Reset();
    m_preparsedCache.clear();
}

const std::vector<std::byte>* HidBrightnessListener::GetOrLoadPreparsedData(HANDLE hDevice) {
    if (hDevice == nullptr) {
        return nullptr;
    }

    if (const auto it = m_preparsedCache.find(hDevice); it != m_preparsedCache.end()) {
        return &it->second;
    }

    UINT ppSize = 0;
    if (::GetRawInputDeviceInfoW(hDevice, RIDI_PREPARSEDDATA, nullptr, &ppSize) == static_cast<UINT>(-1) ||
        ppSize == 0 ||
        ppSize > kMaxPreparsedDataBytes) {
        return nullptr;
    }

    std::vector<std::byte> ppData(ppSize);
    UINT copied = ppSize;
    const UINT res = ::GetRawInputDeviceInfoW(hDevice, RIDI_PREPARSEDDATA, ppData.data(), &copied);
    if (res == static_cast<UINT>(-1) || res == 0 || res > ppSize) {
        return nullptr;
    }
    ppData.resize(res);

    auto [insertedIt, ok] = m_preparsedCache.emplace(hDevice, std::move(ppData));
    (void)ok;
    return &insertedIt->second;
}

HidInputBatchResult HidBrightnessListener::HandleRawInput(HRAWINPUT rawInput) {
    if (rawInput == nullptr) {
        return {};
    }

    UINT size = 0;
    if (::GetRawInputData(rawInput, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 ||
        size < sizeof(RAWINPUTHEADER) ||
        size > kMaxRawInputBytes) {
        return {};
    }

    if (m_rawBuffer.size() < size) {
        m_rawBuffer.resize(size);
    }

    UINT copied = size;
    const UINT actual = ::GetRawInputData(rawInput, RID_INPUT, m_rawBuffer.data(), &copied, sizeof(RAWINPUTHEADER));
    if (actual == static_cast<UINT>(-1) ||
        actual < sizeof(RAWINPUTHEADER) ||
        actual > m_rawBuffer.size()) {
        return {};
    }

    const auto* raw = reinterpret_cast<const RAWINPUT*>(m_rawBuffer.data());
    if (raw->header.dwType != RIM_TYPEHID) {
        return {};
    }

    constexpr std::size_t kPayloadOffset = offsetof(RAWINPUT, data.hid.bRawData);
    if (actual < kPayloadOffset) {
        return {};
    }

    if (raw->data.hid.dwCount == 0 ||
        raw->data.hid.dwSizeHid == 0 ||
        raw->data.hid.dwCount > kMaxHidReportsPerBatch) {
        return {};
    }

    const std::size_t availBytes = static_cast<std::size_t>(actual) - kPayloadOffset;
    if (raw->data.hid.dwSizeHid > availBytes ||
        static_cast<std::size_t>(raw->data.hid.dwCount) >
            (availBytes / static_cast<std::size_t>(raw->data.hid.dwSizeHid))) {
        return {};
    }

    const auto* ppVec = GetOrLoadPreparsedData(raw->header.hDevice);
    if (ppVec == nullptr || ppVec->empty()) {
        return {};
    }

    auto preparsed = reinterpret_cast<PHIDP_PREPARSED_DATA>(const_cast<std::byte*>(ppVec->data()));
    const ULONG maxUsages = ::HidP_MaxUsageListLength(HidP_Input, kHidUsagePageConsumer, preparsed);
    if (maxUsages == 0 || maxUsages > kMaxUsageListLength) {
        return {};
    }

    if (m_usageBuffer.size() < maxUsages) {
        m_usageBuffer.resize(maxUsages);
    }

    m_batchBuffer.clear();
    m_batchBuffer.reserve(raw->data.hid.dwCount);
    const auto deviceId = reinterpret_cast<std::uintptr_t>(raw->header.hDevice);

    for (DWORD i = 0; i < raw->data.hid.dwCount; ++i) {
        const BYTE* reportBytes =
            raw->data.hid.bRawData + static_cast<std::size_t>(i) * static_cast<std::size_t>(raw->data.hid.dwSizeHid);
        ULONG usageCount = maxUsages;
        const NTSTATUS status = ::HidP_GetUsages(
            HidP_Input,
            kHidUsagePageConsumer,
            0,
            reinterpret_cast<PUSAGE>(m_usageBuffer.data()),
            &usageCount,
            preparsed,
            reinterpret_cast<PCHAR>(const_cast<BYTE*>(reportBytes)),
            raw->data.hid.dwSizeHid);

        if (status != HIDP_STATUS_SUCCESS) {
            continue;
        }

        const std::size_t safeCount = std::min<std::size_t>(usageCount, m_usageBuffer.size());
        m_batchBuffer.push_back(ParseConsumerBrightnessUsages(
            std::span<const std::uint16_t>(m_usageBuffer.data(), safeCount)));
    }

    return m_tracker.OnReports(deviceId, m_batchBuffer);
}

KeyTransition HidBrightnessListener::HandleDeviceChange(WPARAM wParam, HANDLE hDevice) {
    if (hDevice == nullptr) {
        return KeyTransition::Unchanged;
    }
    if (wParam == GIDC_ARRIVAL) {
        m_preparsedCache.erase(hDevice);
        return KeyTransition::Unchanged;
    }
    if (wParam == GIDC_REMOVAL) {
        m_preparsedCache.erase(hDevice);
        return m_tracker.OnDeviceRemoved(reinterpret_cast<std::uintptr_t>(hDevice));
    }
    return KeyTransition::Unchanged;
}

BrightnessKeyDirection HidBrightnessListener::ActiveDirection() const noexcept {
    return m_tracker.ActiveDirection();
}

} // namespace brightness
