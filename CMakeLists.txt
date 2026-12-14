cmake_minimum_required(VERSION 3.20)
project(pw-equalizer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Network)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
pkg_check_modules(FFTW REQUIRED IMPORTED_TARGET fftw3 fftw3f)
include(GNUInstallDirs)

add_library(dsp STATIC src/dsp.cpp)
target_link_libraries(dsp PUBLIC PkgConfig::FFTW)

add_executable(pw-equalizer src/main.cpp src/window.cpp src/config.cpp src/engine.cpp)
set_target_properties(pw-equalizer PROPERTIES AUTOMOC ON)
target_link_libraries(pw-equalizer PRIVATE dsp Qt6::Widgets Qt6::Network PkgConfig::PIPEWIRE)
target_compile_options(pw-equalizer PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

enable_testing()
add_executable(test_dsp tests/test_dsp.cpp)
target_link_libraries(test_dsp PRIVATE dsp)
add_test(NAME dsp COMMAND test_dsp)

install(TARGETS pw-equalizer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/pw-equalizer.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
