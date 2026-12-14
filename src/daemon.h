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
    };

    void accept();
    void handle(Peer &peer, const protocol::Object &message);
    std::string loadPreset(const std::string &name); // returns an error or nothing
    std::string savePreset(const std::string &name);
    std::string deletePreset(const std::string &name);
    void changed();
    void sendState(Peer &peer);
    void broadcast();

    GMainLoop *loop;
    dsp::Params params;
    std::unique_ptr<Engine> engine;
    std::map<int, Peer> peers;
    int nextPeer = 0;
    std::string selected;                    // preset last loaded or saved
    int server = -1;
    unsigned serverSource = 0, applySource = 0, saveSource = 0;
};
