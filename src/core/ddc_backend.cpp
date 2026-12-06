#include "core/ddc_backend.hpp"

#include "core/brightness_math.hpp"

#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>

#include <algorithm>
#include <format>
#include <string_view>
#include <unordered_map>

namespace brightness {

namespace {

constexpr BYTE kVcpLuminanceCode = 0x10;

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
            if (::GetMonitorBrightness(entry.handle.Get(), &minB, &curB, &maxB) && maxB > minB) {
                entry.info.ddcSupported = true;
                entry.info.minBrightness = minB;
                entry.info.maxBrightness = maxB;
                entry.info.brightnessPercent = math::HardwareToPercent(curB, minB, maxB);
            } else {
                DWORD curVcp = 0;
                DWORD maxVcp = 0;
                if (::GetVCPFeatureAndVCPFeatureReply(
                        entry.handle.Get(),
                        kVcpLuminanceCode,
                        nullptr,
                        &curVcp,
                        &maxVcp) &&
                    maxVcp > 0) {
                    entry.useLowLevelVcp = true;
                    entry.info.ddcSupported = true;
                    entry.info.minBrightness = 0;
                    entry.info.maxBrightness = maxVcp;
                    entry.info.brightnessPercent = math::HardwareToPercent(curVcp, 0, maxVcp);
                } else {
                    entry.info.ddcSupported = false;
                    entry.info.statusText = L"DDC/CI not supported";
                }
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

    BOOL ok = FALSE;
    if (!it->useLowLevelVcp) {
        ok = ::SetMonitorBrightness(it->handle.Get(), hwVal);
        if (!ok) {
            // Fall back to low-level VCP 0x10 if high-level SetMonitorBrightness fails.
            if (::SetVCPFeature(it->handle.Get(), kVcpLuminanceCode, hwVal)) {
                it->useLowLevelVcp = true;
                ok = TRUE;
            }
        }
    } else {
        ok = ::SetVCPFeature(it->handle.Get(), kVcpLuminanceCode, hwVal);
    }

    if (!ok) {
        return std::unexpected(FromWin32(::GetLastError(), L"Failed to set monitor brightness"));
    }

    it->info.brightnessPercent = clamped;
    return {};
}

} // namespace brightness
