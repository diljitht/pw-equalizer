# pw-equalizer

A simple 15-band equalizer for PipeWire, with a window, a terminal interface, a
tray icon and a command line.

It is an independent project inspired by
[JamesDSP](https://github.com/Audio4Linux/JDSP4Linux), and does one thing:
equalize what you hear. If you need more than an equalizer (bass boost,
convolver, virtual surround, per-application rules and so on), use
[JamesDSP](https://github.com/Audio4Linux/JDSP4Linux) instead.

## Features

* 15 bands from 25 Hz to 16 kHz, -12 to +12 dB
* Built-in presets, and your own
* A minimum phase filter, and a limiter that keeps boosts from clipping
* A live visualizer behind the equalizer curve
* Follows your default output, without changing it

## Install

On Arch Linux, build the package:

    git clone https://github.com/diljitht/pw-equalizer.git
    cd pw-equalizer/packaging
    makepkg -si

Elsewhere, install the [dependencies](#dependencies), download the source of the
[latest release](https://github.com/diljitht/pw-equalizer/releases/latest) and
run:

    cmake -B build -G Ninja
    cmake --build build
    ctest --test-dir build
    cmake --install build --prefix ~/.local

The window and tray icon are built by default. To leave them out, and with them
the need for GTK 3 and libappindicator, configure with `-DPWEQ_GUI=OFF`. The
terminal interface and command line stay.

## Dependencies

Package names are those of Arch Linux; `pkg-config` names are given to help find
them elsewhere.

**To run any part of it** (daemon, terminal interface, command line):

| Package | `pkg-config` name | Used for |
|---|---|---|
| `pipewire`, `libpipewire` | `libpipewire-0.3` | audio |
| `wireplumber` 0.5 or newer | | putting the equalizer in front of your output |
| `fftw` | `fftw3`, `fftw3f` (double and single precision) | filter and visualizer |
| `glib2` 2.74 or newer | `glib-2.0`, `gio-unix-2.0` | main loop, settings |
| `json-glib` | `json-glib-1.0` | talking to the daemon |
| `ncurses`, with wide characters | `ncursesw` | terminal interface |
| `glibc`, `gcc-libs` | | C and C++ runtime |

The terminal interface is always built and needs nothing beyond this table. It
wants a UTF-8 terminal with mouse support; 24-bit colour is used when
`COLORTERM` says it is there, and 256 colours otherwise.

**For the window and tray icon** (not needed with `-DPWEQ_GUI=OFF`):

| Package | `pkg-config` name | Used for |
|---|---|---|
| `gtk3` | `gtk+-3.0` | window and menus |
| `cairo`, `pango` | come with `gtk+-3.0` | graph and its labels |
| `libappindicator` | `appindicator3-0.1`, or the Ayatana fork, `ayatana-appindicator3-0.1` | tray icon |

The tray icon also needs a panel that shows status notifier items.

**To build:** a C++20 compiler (`gcc`), `cmake` 3.20 or newer, `ninja` and
`pkgconf`, plus the development files of the libraries above where your
distribution packages them separately. `makepkg` also needs `git` and the
`base-devel` group.

## Use

    pw-equalizer             # terminal interface
    pw-equalizer -w          # window (also what the application launcher opens)
    pw-equalizer -t          # tray icon
    pw-equalizer -d          # daemon only, no interface

A background daemon does the audio. The three interfaces start it if needed,
stay in step with each other, and leave it running when closed. To stop the
equalizer, use `pw-equalizer --quit`.

The equalizer inserts itself in front of whichever output is the default and
follows it when that changes. Your default device is not touched. Run only one
system-wide equalizer at a time, or the audio is equalized twice. If PipeWire is
restarted, the equalizer reconnects by itself.

To start it with your session, either enable the systemd user service:

    pw-equalizer --quit                        # if it is running already
    systemctl --user enable --now pw-equalizer

or have your compositor run `pw-equalizer -d`. For the tray icon, have the
compositor run `pw-equalizer -t`; this works alongside the service, as the
interfaces start the equalizer through systemd when the service is enabled.

The window and the terminal interface are the same screen, in the Dracula
colours: a live audio visualiser with the equalizer curve over it, and 15
sliders. They take the same keys and mouse actions. Values are written with their
units (dB, Hz) where there is room, which in a terminal means 140 columns or
more. The terminal needs at least 80×20.

| Action | Keyboard | Mouse |
|---|---|---|
| Select a band | Left / Right (`h` / `l`), Home / End | click its slider |
| Change a band | Up / Down (0.1 dB), PgUp / PgDn (1 dB) | click or drag, scroll (0.5 dB) |
| Set a band to 0 dB | `0` | drag or scroll it |
| Equalizer on, off | `e` | click its check box |
| Presets | `p`, then arrows and Enter | click the preset box, then a preset |
| Save, delete a preset | `s`, `x` | click the button |
| Visualizer on, off | `v` | click the check box |
| List of shortcuts | `?` | click "Shortcuts" |
| Close | `q`, Esc | close the window or terminal |

The tray menu shows whether the equalizer is enabled (click to switch), lists the
presets, and opens the window.

## Command line

Installing also adds a man page (`man pw-equalizer`) and completion of options,
presets and bands for bash, zsh and fish. Bash needs the `bash-completion`
package.

Everything can also be done without an interface. Options are carried out in the
order given.

    pw-equalizer --status                 # enabled, preset, gains
    pw-equalizer --enable | --disable | --toggle
    pw-equalizer --list-presets
    pw-equalizer --preset "Deep Bass"
    pw-equalizer --gains 3,3,6,8,9,7,6,6,5,8,4,4,8,10,8
    pw-equalizer --file my-eq.txt         # 15 gains, or a preset .conf
    pw-equalizer --band 1k=-2.5 --band 16k=4
    pw-equalizer --zero 63
    pw-equalizer --save "My preset"
    pw-equalizer --delete "My preset"
    pw-equalizer --visualizer off         # on | off
    pw-equalizer --quit                   # stop the equalizer

Gains are in dB, from -12 to 12, for 25, 40, 63, 100, 160, 250, 400, 630, 1k,
1.6k, 2.5k, 4k, 6.3k, 10k and 16k Hz. In a file they may be separated by commas,
spaces or new lines, and `#` starts a comment.

Most terminals let you hold Shift to select text while a program uses the mouse.

## Settings and presets

* Current settings: `~/.config/pw-equalizer/equalizer.conf`
* Your presets: `~/.config/pw-equalizer/presets/*.conf`

A preset holds the 15 band gains. Loading one does not switch the equalizer on
or off.

## Good to know

* Programs that record the default output's monitor hear the audio before
  equalization.

## License

GPL-3.0-or-later (see `LICENSE`). The equalizer's signal processing is ported
from libjamesdsp by James Fung, and the built-in presets come from JDSP4Linux by
ThePBone. This project is not affiliated with or endorsed by either.

This project is not part of or endorsed by PipeWire.
