// SPDX-License-Identifier: GPL-3.0-or-later
// Owns the equalizer, its settings and presets. Has no user interface.
#pragma once

#include "engine.h"
#include "protocol.h"

#include <map>

#include <glib.h>

class Daemon {
public:
    Daemon(const Engine::Options &options, GMainLoop *loop);
    ~Daemon();

    bool listen();

private:
    struct Peer {
        std::unique_ptr<protocol::Lines> lines;
        int seen = 0;                        // last request received
        bool spectrum = false;               // wants the visualiser levels
    };

    void accept();
    void handle(Peer &peer, const protocol::Object &message);
    std::string loadPreset(const std::string &name); // returns an error or nothing
    std::string savePreset(std::string name);
    std::string deletePreset(const std::string &name);
    void changed();
    void startEngine();
    void engineChanged();
    void sendState(Peer &peer);
    void broadcast();
    void watchSpectrum();
    bool sendSpectrum();                     // false once nobody wants it

    GMainLoop *loop;
    Engine::Options options;
    dsp::Params params;
    std::unique_ptr<Engine> engine;
    std::unique_ptr<dsp::Analyser> analyser;
    dsp::Levels levels{};
    uint64_t heard = 0;                      // audio seen so far
    int64_t heardAt = 0;
    bool silenceSent = false;
    std::map<int, Peer> peers;
    int nextPeer = 0;
    std::string selected;                    // preset last loaded or saved
    int server = -1;
    unsigned serverSource = 0, applySource = 0, saveSource = 0, spectrumSource = 0;
    unsigned retrySource = 0;
};
