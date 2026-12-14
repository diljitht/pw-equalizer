// SPDX-License-Identifier: GPL-3.0-or-later
// A front end's connection to the daemon.
#pragma once

#include "protocol.h"

#include <vector>

class Client {
public:
    struct Preset {
        std::string name;
        bool own = false;                    // saved by the user, not built in
    };
    struct State {
        dsp::Params params;
        std::string preset;                  // empty: custom
        std::string status;
        std::vector<Preset> presets;
    };

    // Any of these may be left unset.
    std::function<void()> onUpdate;
    std::function<void()> onSpectrum;        // new visualiser levels
    std::function<void(const std::string &)> onError;
    std::function<void()> onRaise;
    std::function<void()> onLost;            // the daemon went away

    bool connect(int timeoutMs = 500);
    // Connects, starting the daemon first if there is none.
    bool start(const std::vector<std::string> &daemonArgs = {});
    // Blocks until the daemon has answered; returns its error, if any.
    std::string wait(int timeoutMs = 5000);

    const State &state() const { return current; }
    const dsp::Levels &spectrum() const { return levels; }
    // Call with true while the levels can be seen; they only arrive if the
    // visualizer is also switched on.
    void watchSpectrum(bool visible);
    const Preset *preset(const std::string &name) const;

    // Edits the settings and sends what changed.
    void change(const std::function<void(dsp::Params &)> &edit);
    void setGain(int band, double db);
    void loadPreset(const std::string &name);
    void savePreset(const std::string &name);
    void deletePreset(const std::string &name);
    void toggle();
    void raise();
    void quitDaemon();

private:
    bool connectSoon();                      // waits for a daemon just started
    void request(const char *command, const protocol::Object &message = protocol::object());
    void read(const std::string &line);
    void syncSpectrum();

    std::unique_ptr<protocol::Lines> lines;
    State current;
    dsp::Levels levels{};
    bool visible = false, watching = false;
    int sent = 0, acked = -1;
    std::string error;
};
