cmake_minimum_required(VERSION 3.16)
set(LUMEN_VERSION "1.0.0" CACHE STRING "Lumen version")
project(Lumen VERSION ${LUMEN_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

option(LUMEN_USE_LAYERSHELLQT "Anchor tray popovers with LayerShellQt when available" ON)
option(LUMEN_USE_WAYLAND "Build the Wayland gamma-control backend when libwayland-client is present" ON)
option(LUMEN_USE_X11 "Build X11 gamma-ramp and key-grab backends when libX11/libXrandr are present" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(GNUInstallDirs)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets DBus Network)
find_package(PkgConfig REQUIRED)

if(LUMEN_USE_WAYLAND)
    pkg_check_modules(WAYLAND_CLIENT IMPORTED_TARGET wayland-client)
endif()
if(LUMEN_USE_X11)
    pkg_check_modules(X11 IMPORTED_TARGET x11 xrandr)
endif()
if(LUMEN_USE_LAYERSHELLQT AND WAYLAND_CLIENT_FOUND)
    find_package(LayerShellQt QUIET)
endif()

set(LUMEN_SOURCES
    Sources/Linux/app_controller.cpp
    Sources/Linux/app_controller.h
    Sources/Linux/display_backend.h
    Sources/Linux/display_common.cpp
    Sources/Linux/display_hyprland.cpp
    Sources/Linux/display_hyprland.h
    Sources/Linux/filter_core.cpp
    Sources/Linux/filter_core.h
    Sources/Linux/geoclue_location.cpp
    Sources/Linux/geoclue_location.h
    Sources/Linux/global_hotkey.cpp
    Sources/Linux/global_hotkey.h
    Sources/Linux/grayscale_controller.cpp
    Sources/Linux/grayscale_controller.h
    Sources/Linux/hyprland_shader.cpp
    Sources/Linux/hyprland_shader.h
    Sources/Linux/keyboard_dimmer.cpp
    Sources/Linux/keyboard_dimmer.h
    Sources/Linux/lumen_paths.cpp
    Sources/Linux/lumen_paths.h
    Sources/Linux/main.cpp
    Sources/Linux/notifier.cpp
    Sources/Linux/notifier.h
    Sources/Linux/original_store.cpp
    Sources/Linux/original_store.h
    Sources/Linux/popover.cpp
    Sources/Linux/popover.h
    Sources/Linux/selftest.cpp
    Sources/Linux/selftest.h
    Sources/Linux/theme.cpp
    Sources/Linux/theme.h
    Sources/Linux/wayland_probe.cpp
    Sources/Linux/wayland_probe.h
)

if(LUMEN_USE_WAYLAND AND WAYLAND_CLIENT_FOUND)
    list(APPEND WAYLAND_SOURCES
        Sources/Linux/display_wayland.cpp
        Sources/Linux/display_wayland.h
        Sources/Linux/protocol/wlr-gamma-control-client-protocol.h
        Sources/Linux/protocol/wlr-gamma-control-protocol.c
    )
endif()

if(LUMEN_USE_X11 AND X11_FOUND)
    list(APPEND LUMEN_SOURCES
        Sources/Linux/display_x11.cpp
        Sources/Linux/display_x11.h
    )
endif()

add_executable(Lumen ${LUMEN_SOURCES} ${WAYLAND_SOURCES})
target_include_directories(Lumen PRIVATE Sources/Linux)
target_compile_definitions(Lumen PRIVATE LUMEN_VERSION="${PROJECT_VERSION}")
target_link_libraries(Lumen PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::DBus Qt6::Network)

if(LUMEN_USE_WAYLAND AND WAYLAND_CLIENT_FOUND)
    target_compile_definitions(Lumen PRIVATE LUMEN_HAVE_WAYLAND=1)
    target_link_libraries(Lumen PRIVATE PkgConfig::WAYLAND_CLIENT)
else()
    message(STATUS "libwayland-client not found: Wayland gamma-control backend disabled")
endif()

if(LUMEN_USE_LAYERSHELLQT AND WAYLAND_CLIENT_FOUND AND LayerShellQt_FOUND)
    target_compile_definitions(Lumen PRIVATE LUMEN_HAVE_LAYERSHELLQT=1)
    target_link_libraries(Lumen PRIVATE LayerShellQt::Interface)
else()
    message(STATUS "LayerShellQt unavailable: tray popovers fall back to a regular frameless window on Wayland")
endif()

if(LUMEN_USE_X11 AND X11_FOUND)
    target_compile_definitions(Lumen PRIVATE LUMEN_HAVE_X11=1)
    target_link_libraries(Lumen PRIVATE PkgConfig::X11)
else()
    message(STATUS "libX11/libXrandr not found: X11 gamma and key-grab backends disabled")
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(Lumen PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS Lumen RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES Resources/lumen.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES Resources/lumen.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES Resources/com.lumen.filter.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES README.md LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/Lumen)
