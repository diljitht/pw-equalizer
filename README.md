# pw-equalizer

A standalone 15-band equalizer for PipeWire, built from the equalizer in
[JamesDSP](https://github.com/Audio4Linux/JDSP4Linux): same built-in presets,
same filters (minimum phase FIR or IIR 4th to 12th order), same limiter.

## Install

On Arch Linux:

    git clone https://github.com/diljitht/pw-equalizer.git
    cd pw-equalizer/packaging
    makepkg -si

Elsewhere, you need Qt 6, PipeWire with WirePlumber 0.5 or newer, FFTW, CMake
and Ninja:

    cmake -B build -G Ninja
    cmake --build build
    ctest --test-dir build
    cmake --install build --prefix ~/.local

## Use

Quit JamesDSP first, otherwise audio is equalized twice. Then run `pw-equalizer`.
It inserts itself in front of whichever output is the default and follows it
when it changes. Your default device is not touched.

Closing the window keeps it running in the tray. To start it with your session,
have your compositor run `pw-equalizer --hidden`.

    pw-equalizer --preset "Deep Bass"    # load a preset
    pw-equalizer --toggle                # bypass / enable, handy as a keybind
    pw-equalizer --quit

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
