// SPDX-License-Identifier: GPL-3.0-or-later
// PipeWire virtual sink that runs the equalizer.
#pragma once

#include "dsp.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class Engine {
public:
    struct Options {
        std::string name = "pw-equalizer";
        // false: a plain sink you select yourself, playing to `target`
        bool smart = true;
        std::string target;
    };
    enum class Status { Connecting, Ready, Error };
    struct State {
        Status status;
        std::string message;
        double sampleRate;
        bool jamesdspRunning;
    };

    // onChange is called from the PipeWire thread.
    Engine(const Options &options, std::function<void()> onChange);
    ~Engine();

    void apply(const dsp::Params &params);
    // Copies the latest output (mono); the count grows while audio flows.
    uint64_t recent(std::array<float, dsp::kWindow> &samples) const;
    State state() const;

    struct Impl;

private:
    std::unique_ptr<Impl> d;
};
