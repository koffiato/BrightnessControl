#include "core/ddc_backend.hpp"

#include "core/brightness_math.hpp"

#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <string_view>
#include <thread>
#include <unordered_map>

namespace brightness {

namespace {

constexpr BYTE kVcpLuminanceCode = 0x10;
constexpr auto kVesaI2cSettleDelay = std::chrono::milliseconds{45};
constexpr auto kRetryBackoffDelay = std::chrono::milliseconds{60};
constexpr auto kWriteSwitchDelay = std::chrono::milliseconds{40};
constexpr auto kWriteRetryDelay = std::chrono::milliseconds{50};

[[nodiscard]] std::wstring TrimWide(std::wstring_view text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\0')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\0')) {
        text.remove_suffix(1);
    }
    return std::wstring{text};
}

[[nodiscard]] bool IsGenericMonitorDescription(std::wstring_view desc) noexcept {
    return desc.empty() ||
           desc == L"Generic PnP Monitor" ||
           desc == L"Generic Non-PnP Monitor";
}

[[nodiscard]] std::unordered_map<std::wstring, std::wstring> QueryEdidDisplayNames() {
    std::unordered_map<std::wstring, std::wstring> names;

    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    LONG status = ::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
    if (status != ERROR_SUCCESS || pathCount == 0) {
        return names;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);

    for (int attempt = 0; attempt < 3; ++attempt) {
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
        if (status == ERROR_INSUFFICIENT_BUFFER) {
            paths.resize(pathCount);
            modes.resize(modeCount);
            continue;
        }
        return names;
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

        const std::wstring gdiName = TrimWide(sourceName.viewGdiDeviceName);
        const std::wstring friendlyName = TrimWide(targetName.monitorFriendlyDeviceName);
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
        ctx->monitors.push_back(hMonitor);
    }
    return TRUE;
}

[[nodiscard]] bool QueryBrightnessWithRetry(
    HANDLE h,
    DWORD& minB,
    DWORD& curB,
    DWORD& maxB,
    bool& useLowLevelVcp) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (::GetMonitorBrightness(h, &minB, &curB, &maxB) && maxB > minB) {
            useLowLevelVcp = false;
            return true;
        }

        // VESA DDC/CI requires an I2C settle pause between consecutive bus queries.
        std::this_thread::sleep_for(kVesaI2cSettleDelay);

        DWORD curVcp = 0;
        DWORD maxVcp = 0;
        if (::GetVCPFeatureAndVCPFeatureReply(h, kVcpLuminanceCode, nullptr, &curVcp, &maxVcp) && maxVcp > 0) {
            minB = 0;
            curB = curVcp;
            maxB = maxVcp;
            useLowLevelVcp = true;
            return true;
        }

        if (attempt + 1 < 3) {
            std::this_thread::sleep_for(kRetryBackoffDelay);
        }
    }
    return false;
}

[[nodiscard]] bool TryWrite(HANDLE h, DWORD hwVal, bool& useLowLevelVcp) {
    if (!useLowLevelVcp) {
        if (::SetMonitorBrightness(h, hwVal)) {
            return true;
        }
        std::this_thread::sleep_for(kWriteSwitchDelay);
        if (::SetVCPFeature(h, kVcpLuminanceCode, hwVal)) {
            useLowLevelVcp = true;
            return true;
        }
    } else {
        if (::SetVCPFeature(h, kVcpLuminanceCode, hwVal)) {
            return true;
        }
        std::this_thread::sleep_for(kWriteSwitchDelay);
        if (::SetMonitorBrightness(h, hwVal)) {
            useLowLevelVcp = false;
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<MonitorInfo> DdcBackend::Enumerate() {
    m_entries.clear();

    const auto edidNames = QueryEdidDisplayNames();

    EnumContext enumCtx;
    ::EnumDisplayMonitors(nullptr, nullptr, CollectMonitorCallback, reinterpret_cast<LPARAM>(&enumCtx));

    MonitorId nextId = 1;
    std::vector<MonitorInfo> result;

    for (HMONITOR hMon : enumCtx.monitors) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (!::GetMonitorInfoW(hMon, &mi)) {
            continue;
        }

        const std::wstring deviceName = TrimWide(mi.szDevice);
        const bool isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

        DWORD physCount = 0;
        if (!::GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &physCount) || physCount == 0) {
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
            ownedHandles.emplace_back(physMonitors[i].hPhysicalMonitor);
        }

        for (DWORD i = 0; i < physCount; ++i) {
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
            const std::wstring physDesc = TrimWide(physMonitors[i].szPhysicalMonitorDescription);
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
            if (QueryBrightnessWithRetry(entry.handle.Get(), minB, curB, maxB, entry.useLowLevelVcp)) {
                entry.info.ddcSupported = true;
                entry.info.minBrightness = minB;
                entry.info.maxBrightness = maxB;
                entry.info.brightnessPercent = math::HardwareToPercent(curB, minB, maxB);
            } else {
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
        if (TrimWide(mi.szDevice) != entry.info.deviceName) {
            continue;
        }

        DWORD physCount = 0;
        if (!::GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &physCount) ||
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
            ownedHandles.emplace_back(physMonitors[i].hPhysicalMonitor);
        }

        entry.handle = std::move(ownedHandles[entry.physicalIndex]);
        return static_cast<bool>(entry.handle);
    }

    return false;
}

Result<void> DdcBackend::SetBrightness(MonitorId id, int percent) {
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
    const DWORD hwVal = math::PercentToHardware(clamped, it->info.minBrightness, it->info.maxBrightness);

    bool ok = TryWrite(it->handle.Get(), hwVal, it->useLowLevelVcp);
    if (!ok) {
        std::this_thread::sleep_for(kWriteRetryDelay);
        ok = TryWrite(it->handle.Get(), hwVal, it->useLowLevelVcp);
    }
    if (!ok && ReacquireEntryHandle(*it)) {
        std::this_thread::sleep_for(kVesaI2cSettleDelay);
        ok = TryWrite(it->handle.Get(), hwVal, it->useLowLevelVcp);
    }

    if (!ok) {
        return std::unexpected(FromWin32(::GetLastError(), L"Failed to set monitor brightness"));
    }

    it->info.brightnessPercent = clamped;
    return {};
}

} // namespace brightness
