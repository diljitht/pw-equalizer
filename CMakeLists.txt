cmake_minimum_required(VERSION 3.20)
project(pw-equalizer VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
pkg_check_modules(FFTW REQUIRED IMPORTED_TARGET fftw3 fftw3f)
pkg_check_modules(CURSES REQUIRED IMPORTED_TARGET ncursesw)
pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk+-3.0 gio-unix-2.0 json-glib-1.0)
# Either flavour of the tray icon library
pkg_check_modules(AYATANA IMPORTED_TARGET ayatana-appindicator3-0.1)
if(AYATANA_FOUND)
    set(INDICATOR PkgConfig::AYATANA)
else()
    pkg_check_modules(APPINDICATOR REQUIRED IMPORTED_TARGET appindicator3-0.1)
    set(INDICATOR PkgConfig::APPINDICATOR)
endif()
include(GNUInstallDirs)

add_library(dsp STATIC src/dsp.cpp)
target_link_libraries(dsp PUBLIC PkgConfig::FFTW)

add_executable(pw-equalizer
    src/main.cpp src/cli.cpp src/daemon.cpp src/client.cpp src/protocol.cpp src/config.cpp
    src/engine.cpp src/window.cpp src/tray.cpp src/tui.cpp src/canvas.cpp)
target_link_libraries(pw-equalizer PRIVATE dsp PkgConfig::PIPEWIRE PkgConfig::CURSES
    PkgConfig::GTK ${INDICATOR})
if(AYATANA_FOUND)
    target_compile_definitions(pw-equalizer PRIVATE PWEQ_AYATANA)
endif()
target_compile_definitions(pw-equalizer PRIVATE PWEQ_VERSION="${PROJECT_VERSION}")
target_compile_options(pw-equalizer PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

enable_testing()
add_executable(test_dsp tests/test_dsp.cpp)
target_link_libraries(test_dsp PRIVATE dsp)
add_test(NAME dsp COMMAND test_dsp)

install(TARGETS pw-equalizer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/pw-equalizer.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/pw-equalizer.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
