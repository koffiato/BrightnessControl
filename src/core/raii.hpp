#pragma once

#include <windows.h>
#include <objbase.h>
#include <physicalmonitorenumerationapi.h>

#include <utility>

namespace brightness {

template <typename HandleT, auto Closer, HandleT InvalidValue = nullptr>
class UniqueResource {
public:
    UniqueResource() noexcept = default;
    explicit UniqueResource(HandleT handle) noexcept : m_handle(handle) {}

    ~UniqueResource() noexcept {
        Reset();
    }

    UniqueResource(const UniqueResource&) = delete;
    UniqueResource& operator=(const UniqueResource&) = delete;

    UniqueResource(UniqueResource&& other) noexcept
        : m_handle(std::exchange(other.m_handle, InvalidValue)) {}

    UniqueResource& operator=(UniqueResource&& other) noexcept {
        if (this != &other) {
            Reset();
            m_handle = std::exchange(other.m_handle, InvalidValue);
        }
        return *this;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return m_handle != InvalidValue;
    }

    [[nodiscard]] HandleT Get() const noexcept {
        return m_handle;
    }

    [[nodiscard]] HandleT* Put() noexcept {
        Reset();
        return &m_handle;
    }

    [[nodiscard]] HandleT Release() noexcept {
        return std::exchange(m_handle, InvalidValue);
    }

    void Reset(HandleT newHandle = InvalidValue) noexcept {
        if (m_handle != InvalidValue) {
            Closer(m_handle);
        }
        m_handle = newHandle;
    }

private:
    HandleT m_handle = InvalidValue;
};

inline void CloseKernelHandle(HANDLE h) noexcept {
    ::CloseHandle(h);
}

inline void CloseIconHandle(HICON h) noexcept {
    ::DestroyIcon(h);
}

inline void CloseMenuHandle(HMENU h) noexcept {
    ::DestroyMenu(h);
}

inline void CloseBitmapHandle(HBITMAP h) noexcept {
    ::DeleteObject(h);
}

inline void CloseDcHandle(HDC h) noexcept {
    ::DeleteDC(h);
}

inline void CloseRegKeyHandle(HKEY h) noexcept {
    ::RegCloseKey(h);
}

inline void ClosePhysicalMonitor(HANDLE h) noexcept {
    ::DestroyPhysicalMonitor(h);
}

using UniqueHandle = UniqueResource<HANDLE, CloseKernelHandle>;
using UniqueHIcon = UniqueResource<HICON, CloseIconHandle>;
using UniqueHMenu = UniqueResource<HMENU, CloseMenuHandle>;
using UniqueHBitmap = UniqueResource<HBITMAP, CloseBitmapHandle>;
using UniqueHdc = UniqueResource<HDC, CloseDcHandle>;
using UniqueRegKey = UniqueResource<HKEY, CloseRegKeyHandle>;
using PhysicalMonitorHandle = UniqueResource<HANDLE, ClosePhysicalMonitor>;

class ComScope {
public:
    ComScope() noexcept {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        m_initialized = SUCCEEDED(hr);
        m_hr = hr;
    }

    ~ComScope() noexcept {
        if (m_initialized) {
            ::CoUninitialize();
        }
    }

    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    ComScope(ComScope&&) = delete;
    ComScope& operator=(ComScope&&) = delete;

    [[nodiscard]] HRESULT Result() const noexcept { return m_hr; }
    [[nodiscard]] bool Succeeded() const noexcept { return m_initialized; }

private:
    HRESULT m_hr = E_FAIL;
    bool m_initialized = false;
};

} // namespace brightness
