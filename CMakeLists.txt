cmake_minimum_required(VERSION 3.28)

project(BrightnessControl VERSION 1.1.2 LANGUAGES CXX)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/res/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h"
    @ONLY
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(BRIGHTNESS_BUILD_TESTS "Build unit tests for brightness_core" ON)

add_library(brightness_compile_options INTERFACE)
target_compile_features(brightness_compile_options INTERFACE cxx_std_23)
target_include_directories(brightness_compile_options INTERFACE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_compile_definitions(brightness_compile_options INTERFACE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A00000C
)
if(MSVC)
    target_compile_options(brightness_compile_options INTERFACE
        /W4
        /WX
        /permissive-
        /utf-8
        /Zc:__cplusplus
        /EHsc
        /guard:cf
        /external:anglebrackets
        /external:W0
        $<$<CONFIG:Release>:/O2>
    )
    target_link_options(brightness_compile_options INTERFACE
        /guard:cf
        /CETCOMPAT
    )
endif()

add_library(brightness_core STATIC
    src/core/error.hpp
    src/core/error.cpp
    src/core/raii.hpp
    src/core/brightness_math.hpp
    src/core/monitor.hpp
    src/core/ddc_backend.hpp
    src/core/ddc_backend.cpp
    src/core/monitor_worker.hpp
    src/core/monitor_worker.cpp
    src/core/autostart.hpp
    src/core/autostart.cpp
    src/core/hid_brightness.hpp
    src/core/hid_brightness.cpp
    src/ui/theme.hpp
    src/ui/theme.cpp
    src/ui/layout.hpp
    src/ui/layout.cpp
    src/ui/animation.hpp
)
target_include_directories(brightness_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(brightness_core PUBLIC
    brightness_compile_options
    dxva2
    user32
    advapi32
    hid
)

add_library(installer_engine STATIC
    src/installer/installer_engine.hpp
    src/installer/installer_engine.cpp
)
target_include_directories(installer_engine PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_include_directories(installer_engine PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/res"
)
target_link_libraries(installer_engine PUBLIC
    brightness_core
    shell32
    ole32
    uuid
    advapi32
    user32
)

add_executable(BrightnessControl WIN32
    src/main.cpp
    src/ui/fluent_gdi_renderer.hpp
    src/ui/fluent_gdi_renderer.cpp
    src/ui/tray_icon.hpp
    src/ui/tray_icon.cpp
    src/ui/flyout_window.hpp
    src/ui/flyout_window.cpp
    res/app.manifest
    res/app.rc
)
target_include_directories(BrightnessControl PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/res"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_link_libraries(BrightnessControl PRIVATE
    brightness_core
    user32
    gdi32
    shell32
    shcore
    dwmapi
    uxtheme
)

file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/installer_gen/$<CONFIG>/installer_payload.rc"
    CONTENT "IDR_APP_PAYLOAD RCDATA \"$<TARGET_FILE:BrightnessControl>\"\n"
)

add_executable(BrightnessControlSetup WIN32
    src/installer/main.cpp
    src/installer/installer_window.hpp
    src/installer/installer_window.cpp
    res/app.manifest
    res/installer.rc
)
add_dependencies(BrightnessControlSetup BrightnessControl)
set_source_files_properties(res/installer.rc PROPERTIES
    OBJECT_DEPENDS "$<TARGET_FILE:BrightnessControl>"
)
target_include_directories(BrightnessControlSetup PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/res"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${CMAKE_CURRENT_BINARY_DIR}/installer_gen/$<CONFIG>"
)
target_link_libraries(BrightnessControlSetup PRIVATE
    installer_engine
    brightness_core
    user32
    gdi32
    shell32
    shcore
    dwmapi
    ole32
    d3d11
    dxgi
    d2d1
    dwrite
    dcomp
)

include(CTest)
if(BRIGHTNESS_BUILD_TESTS AND BUILD_TESTING)
    add_executable(brightness_core_tests
        tests/core_tests.cpp
    )
    target_link_libraries(brightness_core_tests PRIVATE
        brightness_core
    )
    add_test(NAME brightness_core_tests COMMAND brightness_core_tests)

    add_executable(installer_tests
        tests/installer_tests.cpp
    )
    target_link_libraries(installer_tests PRIVATE
        installer_engine
    )
    add_test(NAME installer_tests COMMAND installer_tests)
endif()
