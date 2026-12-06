#include "core/ddc_backend.hpp"

#include "core/brightness_math.hpp"

#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <format>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace brightness {

namespace {

constexpr BYTE kVcpLuminanceCode = 0x10;
constexpr auto kVesaI2cSettleDelay = std::chrono::milliseconds{45};
constexpr auto kRetryBackoffDelay = std::chrono::milliseconds{60};
constexpr auto kWriteSwitchDelay = std::chrono::milliseconds{40};
constexpr auto kWriteRetryDelay = std::chrono::milliseconds{50};
constexpr DWORD kMaxPhysicalMonitorsPerHMonitor = 32;
constexpr UINT32 kMaxDisplayConfigPaths = 256;
constexpr UINT32 kMaxDisplayConfigModes = 1024;

[[nodiscard]] std::wstring TrimWide(std::wstring_view text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\0')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\0')) {
        text.remove_suffix(1);
    }
    return std::wstring{text};
}

template <std::size_t N>
[[nodiscard]] std::wstring TrimFixedWide(const wchar_t (&buffer)[N]) {
    const std::wstring_view raw{buffer, N};
    const std::size_t nulPos = raw.find(L'\0');
    return TrimWide(nulPos == std::wstring_view::npos ? raw : raw.substr(0, nulPos));
}

[[nodiscard]] bool IsGenericMonitorDescription(std::wstring_view desc) noexcept {
    return desc.empty() ||
           desc == L"Generic PnP Monitor" ||
           desc == L"Generic Non-PnP Monitor";
}

[[nodiscard]] std::unordered_map<std::wstring, std::wstring> QueryEdidDisplayNames() {
    std::unordered_map<std::wstring, std::wstring> names;

    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG status = ERROR_GEN_FAILURE;

    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        status = ::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
        if (status != ERROR_SUCCESS ||
            pathCount == 0 ||
            modeCount == 0 ||
            pathCount > kMaxDisplayConfigPaths ||
            modeCount > kMaxDisplayConfigModes) {
            return names;
        }

        paths.resize(pathCount);
        modes.resize(modeCount);

        status = ::QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS,
            &pathCount,
            paths.data(),
            &modeCount,
            modes.data(),
            nullptr);
        if (status == ERROR_SUCCESS) {
            paths.resize(pathCount);
            break;
        }
        if (status != ERROR_INSUFFICIENT_BUFFER) {
            return names;
        }
    }

    if (status != ERROR_SUCCESS) {
        return names;
    }

    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
        sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sourceName.header.size = sizeof(sourceName);
        sourceName.header.adapterId = path.sourceInfo.adapterId;
        sourceName.header.id = path.sourceInfo.id;

        if (::DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS) {
            continue;
        }

        DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
        targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        targetName.header.size = sizeof(targetName);
        targetName.header.adapterId = path.targetInfo.adapterId;
        targetName.header.id = path.targetInfo.id;

        if (::DisplayConfigGetDeviceInfo(&targetName.header) != ERROR_SUCCESS) {
            continue;
        }

        const std::wstring gdiName = TrimFixedWide(sourceName.viewGdiDeviceName);
        const std::wstring friendlyName = TrimFixedWide(targetName.monitorFriendlyDeviceName);
        if (!gdiName.empty() && !friendlyName.empty()) {
            names.try_emplace(gdiName, friendlyName);
        }
    }

    return names;
}

struct EnumContext {
    std::vector<HMONITOR> monitors;
};

BOOL CALLBACK CollectMonitorCallback(HMONITOR hMonitor, HDC, LPRECT, LPARAM lParam) noexcept {
    auto* ctx = reinterpret_cast<EnumContext*>(lParam);
    if (ctx != nullptr && hMonitor != nullptr) {
        try {
            ctx->monitors.push_back(hMonitor);
        } catch (...) {
            return FALSE;
        }
    }
    return TRUE;
}

[[nodiscard]] bool InterruptibleSleep(
    std::chrono::milliseconds duration,
    const std::stop_token& stopToken) {
    if (stopToken.stop_requested()) {
        return true;
    }
    if (!stopToken.stop_possible()) {
        // Detached unit-test calls without a worker stop_source fall through safely.
        std::mutex dummyMutex;
        std::unique_lock lock(dummyMutex);
        std::condition_variable cv;
        cv.wait_for(lock, duration);
        return false;
    }
    std::mutex mutex;
    std::unique_lock lock(mutex);
    std::condition_variable_any cv;
    return cv.wait_for(lock, stopToken, duration, [&] { return stopToken.stop_requested(); });
}

[[nodiscard]] bool QueryBrightnessWithRetry(
    HANDLE h,
    DWORD& minB,
    DWORD& curB,
    DWORD& maxB,
    bool& useLowLevelVcp,
    const std::stop_token& stopToken) {
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (stopToken.stop_requested()) {
            return false;
        }
        if (::GetMonitorBrightness(h, &minB, &curB, &maxB) && maxB > minB) {
            useLowLevelVcp = false;
            return true;
        }

        // VESA DDC/CI requires an I2C settle pause between consecutive bus queries.
        if (InterruptibleSleep(kVesaI2cSettleDelay, stopToken)) {
            return false;
        }

        MC_VCP_CODE_TYPE vcpType{};
        DWORD curVcp = 0;
        DWORD maxVcp = 0;
        if (::GetVCPFeatureAndVCPFeatureReply(h, kVcpLuminanceCode, &vcpType, &curVcp, &maxVcp) && maxVcp > 0) {
            minB = 0;
            curB = curVcp;
            maxB = maxVcp;
            useLowLevelVcp = true;
            return true;
        }

        if (attempt + 1 < 3 && InterruptibleSleep(kRetryBackoffDelay, stopToken)) {
            return false;
        }
    }
    return false;
}

[[nodiscard]] bool TryWrite(
    HANDLE h,
    int clampedPercent,
    std::uint32_t& minBrightness,
    std::uint32_t& maxBrightness,
    bool& useLowLevelVcp,
    DWORD& outLastErr,
    const std::stop_token& stopToken) {
    if (stopToken.stop_requested()) {
        outLastErr = ERROR_OPERATION_ABORTED;
        return false;
    }
    if (h == INVALID_HANDLE_VALUE) {
        outLastErr = ERROR_INVALID_HANDLE;
        return false;
    }

    DWORD hwVal = math::PercentToHardware(clampedPercent, minBrightness, maxBrightness);
    if (!useLowLevelVcp) {
        if (::SetMonitorBrightness(h, hwVal)) {
            return true;
        }
        outLastErr = ::GetLastError();

        if (InterruptibleSleep(kWriteSwitchDelay, stopToken)) {
            outLastErr = ERROR_OPERATION_ABORTED;
            return false;
        }

        MC_VCP_CODE_TYPE vcpType{};
        DWORD curVcp = 0;
        DWORD maxVcp = 0;
        if (::GetVCPFeatureAndVCPFeatureReply(h, kVcpLuminanceCode, &vcpType, &curVcp, &maxVcp) && maxVcp > 0) {
            minBrightness = 0;
            maxBrightness = maxVcp;
            hwVal = math::PercentToHardware(clampedPercent, minBrightness, maxBrightness);
        }

        if (::SetVCPFeature(h, kVcpLuminanceCode, hwVal)) {
            useLowLevelVcp = true;
            return true;
        }
        outLastErr = ::GetLastError();
    } else {
        if (::SetVCPFeature(h, kVcpLuminanceCode, hwVal)) {
            return true;
        }
        outLastErr = ::GetLastError();

        if (InterruptibleSleep(kWriteSwitchDelay, stopToken)) {
            outLastErr = ERROR_OPERATION_ABORTED;
            return false;
        }

        DWORD minHl = 0;
        DWORD curHl = 0;
        DWORD maxHl = 0;
        if (::GetMonitorBrightness(h, &minHl, &curHl, &maxHl) && maxHl > minHl) {
            minBrightness = minHl;
            maxBrightness = maxHl;
            hwVal = math::PercentToHardware(clampedPercent, minBrightness, maxBrightness);
        }

        if (::SetMonitorBrightness(h, hwVal)) {
            useLowLevelVcp = false;
            return true;
        }
        outLastErr = ::GetLastError();
    }
    return false;
}

} // namespace

std::vector<MonitorInfo> DdcBackend::Enumerate(std::stop_token stopToken) {
    m_entries.clear();

    const auto edidNames = QueryEdidDisplayNames();

    EnumContext enumCtx;
    ::EnumDisplayMonitors(nullptr, nullptr, CollectMonitorCallback, reinterpret_cast<LPARAM>(&enumCtx));

    MonitorId nextId = 1;
    std::vector<MonitorInfo> result;

    for (HMONITOR hMon : enumCtx.monitors) {
        if (stopToken.stop_requested()) {
            return result;
        }
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (!::GetMonitorInfoW(hMon, &mi)) {
            continue;
        }

        const std::wstring deviceName = TrimFixedWide(mi.szDevice);
        const bool isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

        DWORD physCount = 0;
        if (!::GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &physCount) ||
            physCount == 0 ||
            physCount > kMaxPhysicalMonitorsPerHMonitor) {
            continue;
        }

        std::vector<PHYSICAL_MONITOR> physMonitors(physCount);
        if (!::GetPhysicalMonitorsFromHMONITOR(hMon, physCount, physMonitors.data())) {
            continue;
        }

        // Immediately transfer ownership of every physical monitor handle into RAII wrappers.
        std::vector<PhysicalMonitorHandle> ownedHandles;
        ownedHandles.reserve(physCount);
        for (DWORD i = 0; i < physCount; ++i) {
            if (physMonitors[i].hPhysicalMonitor != INVALID_HANDLE_VALUE) {
                ownedHandles.emplace_back(physMonitors[i].hPhysicalMonitor);
            } else {
                ownedHandles.emplace_back();
            }
        }

        for (DWORD i = 0; i < physCount; ++i) {
            if (stopToken.stop_requested()) {
                return result;
            }
            PhysicalEntry entry;
            entry.handle = std::move(ownedHandles[i]);
            entry.physicalIndex = i;
            entry.info.id = nextId++;
            entry.info.deviceName = deviceName;
            entry.info.isPrimary = isPrimary;

            std::wstring resolvedName;
            if (const auto it = edidNames.find(deviceName); it != edidNames.end()) {
                resolvedName = it->second;
            }
            const std::wstring physDesc = TrimFixedWide(physMonitors[i].szPhysicalMonitorDescription);
            if (resolvedName.empty() && !IsGenericMonitorDescription(physDesc)) {
                resolvedName = physDesc;
            }
            if (resolvedName.empty()) {
                resolvedName = std::format(L"Display {}", entry.info.id);
            }
            if (physCount > 1) {
                resolvedName = std::format(L"{} ({})", resolvedName, i + 1);
            }
            entry.info.name = std::move(resolvedName);

            DWORD minB = 0;
            DWORD curB = 0;
            DWORD maxB = 0;
            if (entry.handle &&
                QueryBrightnessWithRetry(entry.handle.Get(), minB, curB, maxB, entry.useLowLevelVcp, stopToken)) {
                entry.info.ddcSupported = true;
                entry.info.minBrightness = minB;
                entry.info.maxBrightness = maxB;
                entry.info.brightnessPercent = math::HardwareToPercent(curB, minB, maxB);
            } else {
                if (stopToken.stop_requested()) {
                    return result;
                }
                entry.info.ddcSupported = false;
                entry.info.statusText = L"DDC/CI not supported";
            }

            result.push_back(entry.info);
            m_entries.push_back(std::move(entry));
        }
    }

    std::ranges::stable_sort(result, [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.isPrimary != b.isPrimary) {
            return a.isPrimary > b.isPrimary;
        }
        return a.id < b.id;
    });

    return result;
}

bool DdcBackend::ReacquireEntryHandle(PhysicalEntry& entry) {
    EnumContext enumCtx;
    ::EnumDisplayMonitors(nullptr, nullptr, CollectMonitorCallback, reinterpret_cast<LPARAM>(&enumCtx));

    for (HMONITOR hMon : enumCtx.monitors) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (!::GetMonitorInfoW(hMon, &mi)) {
            continue;
        }
        if (TrimFixedWide(mi.szDevice) != entry.info.deviceName) {
            continue;
        }

        DWORD physCount = 0;
        if (!::GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &physCount) ||
            physCount == 0 ||
            physCount > kMaxPhysicalMonitorsPerHMonitor ||
            physCount <= entry.physicalIndex) {
            continue;
        }

        std::vector<PHYSICAL_MONITOR> physMonitors(physCount);
        if (!::GetPhysicalMonitorsFromHMONITOR(hMon, physCount, physMonitors.data())) {
            continue;
        }

        std::vector<PhysicalMonitorHandle> ownedHandles;
        ownedHandles.reserve(physCount);
        for (DWORD i = 0; i < physCount; ++i) {
            if (physMonitors[i].hPhysicalMonitor != INVALID_HANDLE_VALUE) {
                ownedHandles.emplace_back(physMonitors[i].hPhysicalMonitor);
            } else {
                ownedHandles.emplace_back();
            }
        }

        entry.handle = std::move(ownedHandles[entry.physicalIndex]);
        return static_cast<bool>(entry.handle);
    }

    return false;
}

Result<void> DdcBackend::SetBrightness(MonitorId id, int percent, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return std::unexpected(Error{ERROR_OPERATION_ABORTED, L"Brightness update cancelled"});
    }

    const auto it = std::ranges::find_if(m_entries, [id](const PhysicalEntry& entry) {
        return entry.info.id == id;
    });
    if (it == m_entries.end()) {
        return std::unexpected(Error{ERROR_NOT_FOUND, L"Monitor handle not found"});
    }
    if (!it->info.ddcSupported || !it->handle) {
        return std::unexpected(Error{ERROR_NOT_SUPPORTED, L"DDC/CI brightness is not supported on this monitor"});
    }

    const int clamped = math::ClampPercent(percent);
    DWORD lastErr = ERROR_GEN_FAILURE;

    bool ok = TryWrite(
        it->handle.Get(),
        clamped,
        it->info.minBrightness,
        it->info.maxBrightness,
        it->useLowLevelVcp,
        lastErr,
        stopToken);
    if (!ok && !stopToken.stop_requested()) {
        if (!InterruptibleSleep(kWriteRetryDelay, stopToken)) {
            ok = TryWrite(
                it->handle.Get(),
                clamped,
                it->info.minBrightness,
                it->info.maxBrightness,
                it->useLowLevelVcp,
                lastErr,
                stopToken);
        } else {
            lastErr = ERROR_OPERATION_ABORTED;
        }
    }
    if (!ok && !stopToken.stop_requested() && ReacquireEntryHandle(*it)) {
        if (!InterruptibleSleep(kVesaI2cSettleDelay, stopToken)) {
            ok = TryWrite(
                it->handle.Get(),
                clamped,
                it->info.minBrightness,
                it->info.maxBrightness,
                it->useLowLevelVcp,
                lastErr,
                stopToken);
        } else {
            lastErr = ERROR_OPERATION_ABORTED;
        }
    }

    if (!ok) {
        return std::unexpected(FromWin32(
            lastErr != ERROR_SUCCESS ? lastErr : ERROR_GEN_FAILURE,
            L"Failed to set monitor brightness"));
    }

    it->info.brightnessPercent = clamped;
    return {};
}

} // namespace brightness
