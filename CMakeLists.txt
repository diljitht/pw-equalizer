cmake_minimum_required(VERSION 3.20)
project(pw-equalizer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(PWEQ_GUI "Build the window and the tray icon (needs GTK 3)" ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
pkg_check_modules(FFTW REQUIRED IMPORTED_TARGET fftw3 fftw3f)
pkg_check_modules(CURSES REQUIRED IMPORTED_TARGET ncursesw)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0 gio-unix-2.0 json-glib-1.0)
if(PWEQ_GUI)
    pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk+-3.0)
    # Either flavour of the tray icon library
    pkg_check_modules(AYATANA QUIET IMPORTED_TARGET ayatana-appindicator3-0.1)
    if(AYATANA_FOUND)
        set(INDICATOR PkgConfig::AYATANA)
    else()
        pkg_check_modules(APPINDICATOR REQUIRED IMPORTED_TARGET appindicator3-0.1)
        set(INDICATOR PkgConfig::APPINDICATOR)
    endif()
endif()
include(GNUInstallDirs)

add_library(dsp STATIC src/dsp.cpp)
target_link_libraries(dsp PUBLIC PkgConfig::FFTW)

add_executable(pw-equalizer
    src/main.cpp src/cli.cpp src/daemon.cpp src/client.cpp src/protocol.cpp src/config.cpp
    src/engine.cpp src/tui.cpp src/canvas.cpp)
target_link_libraries(pw-equalizer PRIVATE dsp PkgConfig::PIPEWIRE PkgConfig::CURSES
    PkgConfig::GLIB)
if(PWEQ_GUI)
    target_sources(pw-equalizer PRIVATE src/window.cpp src/tray.cpp)
    target_link_libraries(pw-equalizer PRIVATE PkgConfig::GTK ${INDICATOR})
    target_compile_definitions(pw-equalizer PRIVATE PWEQ_GUI)
    if(AYATANA_FOUND)
        target_compile_definitions(pw-equalizer PRIVATE PWEQ_AYATANA)
    endif()
endif()
target_compile_definitions(pw-equalizer PRIVATE PWEQ_VERSION="${PROJECT_VERSION}")
target_compile_options(pw-equalizer PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

enable_testing()
add_executable(test_dsp tests/test_dsp.cpp)
target_link_libraries(test_dsp PRIVATE dsp)
add_test(NAME dsp COMMAND test_dsp)

install(TARGETS pw-equalizer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# A systemd user service, naming the program where it is being installed to
set(PWEQ_SYSTEMD_USER_DIR share/systemd/user CACHE STRING
    "Where the systemd user service goes, under the prefix")
install(CODE "
    set(PWEQ_BINARY \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/pw-equalizer\")
    configure_file(\"${CMAKE_CURRENT_SOURCE_DIR}/data/pw-equalizer.service.in\"
        \"${CMAKE_CURRENT_BINARY_DIR}/pw-equalizer.service\" @ONLY)")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/pw-equalizer.service
    DESTINATION ${PWEQ_SYSTEMD_USER_DIR})

# The man page and shell completions, which only offer what was built
if(PWEQ_GUI)
    set(BASH_GUI "-w --window -t --tray ")
    set(ZSH_GUI [=[    '(-w --window)'{-w,--window}'[open the window]' \
    '(-t --tray)'{-t,--tray}'[show a tray icon]' \
]=])
    set(FISH_GUI [=[complete -c pw-equalizer -s w -l window -d 'Open the window'
complete -c pw-equalizer -s t -l tray -d 'Show a tray icon'
]=])
    set(MAN_GUI [=[.TP
.BR \-w ", " \-\-window
Open the window.
.TP
.BR \-t ", " \-\-tray
Show a tray icon.
]=])
    set(MAN_KEYS " and the window")
endif()
foreach(file pw-equalizer.1 completions/pw-equalizer.bash completions/_pw-equalizer
        completions/pw-equalizer.fish)
    configure_file(data/${file}.in ${file} @ONLY)
endforeach()
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/pw-equalizer.1
    DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/completions/pw-equalizer.bash
    DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions RENAME pw-equalizer)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/completions/_pw-equalizer
    DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/completions/pw-equalizer.fish
    DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)
if(PWEQ_GUI)                                 # both are for the window
    install(FILES data/pw-equalizer.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES data/pw-equalizer.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
endif()
