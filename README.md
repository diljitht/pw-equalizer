# pw-equalizer

A standalone 15-band equalizer for PipeWire, built from the equalizer in
[JamesDSP](https://github.com/Audio4Linux/JDSP4Linux): same built-in presets,
same filters (minimum phase FIR or IIR 4th to 12th order), same limiter.

## Install

On Arch Linux:

    git clone https://github.com/diljitht/pw-equalizer.git
    cd pw-equalizer/packaging
    makepkg -si

Elsewhere, you need GTK 3, json-glib, libappindicator (or the Ayatana fork),
PipeWire with WirePlumber 0.5 or newer, FFTW, ncurses, CMake and Ninja:

    cmake -B build -G Ninja
    cmake --build build
    ctest --test-dir build
    cmake --install build --prefix ~/.local

## Use

Quit JamesDSP first, otherwise audio is equalized twice.

    pw-equalizer             # terminal interface
    pw-equalizer -w          # window (also what the application launcher opens)
    pw-equalizer -t          # tray icon
    pw-equalizer -d          # daemon only, no interface

A background daemon does the audio. The three interfaces start it if needed,
stay in step with each other, and leave it running when closed. To stop the
equalizer, use `pw-equalizer --quit`.

The equalizer inserts itself in front of whichever output is the default and
follows it when that changes. Your default device is not touched.

To start it with your session, have your compositor run `pw-equalizer -d`, or
`pw-equalizer -t` if you want the tray icon.

    pw-equalizer --preset "Deep Bass"    # load a preset
    pw-equalizer --toggle                # bypass / enable, handy as a keybind

The terminal interface mirrors the window, in the Dracula colours, and works with
the keyboard or the mouse. It needs a terminal of at least 80×20.

| Action | Keyboard | Mouse |
|---|---|---|
| Select a band | Left / Right, Home / End | click its slider |
| Change a band | Up / Down (0.1 dB), PgUp / PgDn (1 dB), `0` | click or drag, scroll (0.5 dB) |
| Presets | `p`, then arrows and Enter | click the preset box, then a preset |
| Bypass, equalizer on/off | space, `e` | click the check boxes |
| Filter type, curve | `f`, `i` | click (right click goes back) |
| Post gain, limiter, release | `g`/`G`, `t`/`T`, `r`/`R` | click `-` / `+`, or scroll |
| Save, delete a preset | `s`, `x` | click the button |
| Close, stop the equalizer | `q`, `Q` | click the button |

Most terminals let you hold Shift to select text while a program uses the mouse.

## Settings and presets

* On first run the equalizer settings are copied from
  `~/.config/jamesdsp/audio.conf`. JamesDSP's files are never written.
* Current settings: `~/.config/pw-equalizer/equalizer.conf`.
* Your presets: `~/.config/pw-equalizer/presets/*.conf`, in JamesDSP's format.
  Presets in `~/.config/jamesdsp/presets` are listed too. Only their equalizer,
  limiter and post gain settings are read.

## Differences from JamesDSP

* Equalizer, limiter and post gain only.
* No per-device preset rules, and no per-application exclusion list.
* With Akima interpolation above 48 kHz sample rate, the curve stays flat past
  24 kHz instead of being extrapolated.
* Because it is a PipeWire "smart filter", programs that record the default
  output's monitor hear the audio before equalization.

## License

GPL-3.0-or-later (see `LICENSE`). The DSP and preset values are ported from
libjamesdsp by James Fung and JDSP4Linux by ThePBone.
