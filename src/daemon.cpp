// SPDX-License-Identifier: GPL-3.0-or-later
#include "daemon.h"

#include "config.h"
#include "presets.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glib-unix.h>
#include <glib/gstdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static std::string settingsPath() { return config::dir() + "/equalizer.conf"; }

static const BuiltinPreset *builtin(const std::string &name)
{
    for (const auto &p : kBuiltinPresets)
        if (g_ascii_strcasecmp(name.c_str(), p.name) == 0)
            return &p;
    return nullptr;
}

// The preset to show as current: the one last used, else a matching built-in.
static std::string matching(const dsp::Params &params)
{
    for (const auto &p : kBuiltinPresets) {
        bool same = true;
        for (int i = 0; i < dsp::kBands; i++)
            same = same && std::fabs(p.gains[i] - params.gains[i]) < 0.01;
        if (same)
            return p.name;
    }
    return {};
}

static std::string casefold(const std::string &s)
{
    char *folded = g_utf8_casefold(s.c_str(), -1);
    const std::string result = folded;
    g_free(folded);
    return result;
}

Daemon::Daemon(const Engine::Options &options, GMainLoop *loop) : loop(loop), options(options)
{
    if (!config::load(settingsPath(), params))
        config::save(settingsPath(), params);
    // show a saved preset as current if the settings still match it
    for (const std::string &name : config::userPresets()) {
        std::array<double, dsp::kBands> gains;
        if (config::loadGains(config::presetPath(name), gains) && gains == params.gains) {
            selected = name;
            break;
        }
    }
    startEngine();                           // no FFT is being planned after this
    analyser = std::make_unique<dsp::Analyser>();
}

void Daemon::startEngine()
{
    engine = std::make_unique<Engine>(options, [this] {
        // from the PipeWire thread: hand over to the main loop
        g_idle_add_once([](gpointer self) { static_cast<Daemon *>(self)->engineChanged(); }, this);
    });
    engine->apply(params);
}

// A lost connection (PipeWire restarting, or not yet up) is tried again.
void Daemon::engineChanged()
{
    if (!retrySource && engine->state().status == Engine::Status::Error) {
        retrySource = g_timeout_add_seconds(
            2,
            [](gpointer self) -> gboolean {
                auto *d = static_cast<Daemon *>(self);
                d->retrySource = 0;
                d->engine.reset();
                d->heard = 0;
                d->startEngine();
                d->broadcast();
                return G_SOURCE_REMOVE;
            },
            this);
    }
    broadcast();
}

Daemon::~Daemon()
{
    engine.reset();
    config::save(settingsPath(), params);
    for (unsigned source : {serverSource, applySource, saveSource, spectrumSource, retrySource})
        if (source)
            g_source_remove(source);
    if (server >= 0)
        ::close(server);                     // no newcomers while we leave
    peers.clear();
}

bool Daemon::listen()
{
    const std::string path = protocol::runtimePath("daemon.sock");
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path))
        return false;
    std::strcpy(address.sun_path, path.c_str());
    g_unlink(path.c_str());                  // we hold the lock, so it is stale
    server = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const mode_t old = umask(077);
    const bool ok = server >= 0
                    && ::bind(server, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0
                    && ::listen(server, 16) == 0;
    umask(old);
    if (ok) {
        serverSource = g_unix_fd_add(
            server, G_IO_IN,
            [](int, GIOCondition, gpointer self) -> gboolean {
                static_cast<Daemon *>(self)->accept();
                return G_SOURCE_CONTINUE;
            },
            this);
    }
    return ok;
}

void Daemon::accept()
{
    const int fd = ::accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0)
        return;
    const int id = nextPeer++;
    Peer &peer = peers[id];
    peer.lines = std::make_unique<protocol::Lines>(
        fd,
        [this, id](const std::string &line) {
            if (const auto it = peers.find(id); it != peers.end())
                handle(it->second, protocol::parse(line));
        },
        [this, id] { peers.erase(id); });
    sendState(peer);
}

void Daemon::handle(Peer &peer, const protocol::Object &message)
{
    const std::string command = protocol::text(message, "cmd");
    const std::string name = protocol::text(message, "name");
    peer.seen = protocol::number(message, "seq", peer.seen);

    std::string error;
    if (command == "set" && json_object_has_member(message.get(), "params")) {
        dsp::Params next = params;
        protocol::apply(json_object_get_object_member(message.get(), "params"), next);
        if (next.gains != params.gains)
            selected.clear();
        params = next;
        changed();
    } else if (command == "toggle") {
        params.master = !params.master;
        changed();
    } else if (command == "preset") {
        error = loadPreset(name);
    } else if (command == "save") {
        error = savePreset(name);
    } else if (command == "delete") {
        error = deletePreset(name);
    } else if (command == "spectrum") {
        peer.spectrum = protocol::flag(message, "on");
        if (peer.spectrum)
            watchSpectrum();
    } else if (command == "raise") {
        const protocol::Object m = protocol::object();
        json_object_set_boolean_member(m.get(), "raise", TRUE);
        for (auto &[id, other] : peers)
            other.lines->send(protocol::write(m));
    } else if (command == "quit") {
        g_main_loop_quit(loop);
        return;
    }
    if (!error.empty()) {
        const protocol::Object m = protocol::object();
        json_object_set_string_member(m.get(), "error", error.c_str());
        peer.lines->send(protocol::write(m));
    }
    broadcast();
}

std::string Daemon::loadPreset(const std::string &name)
{
    // a preset holds the band gains only: it does not switch anything on or off
    if (const BuiltinPreset *p = builtin(name)) {
        params.gains = p->gains;
        selected = p->name;
        changed();
        return {};
    }
    // the exact name first, as two may differ only in case
    const std::vector<std::string> names = config::userPresets();
    auto found = std::find(names.begin(), names.end(), name);
    if (found == names.end())
        found = std::find_if(names.begin(), names.end(), [&](const std::string &user) {
            return casefold(user) == casefold(name);
        });
    if (found == names.end())
        return "No preset is called \"" + name + "\".";
    if (!config::loadGains(config::presetPath(*found), params.gains))
        return "That preset has no equalizer settings.";
    selected = *found;
    changed();
    return {};
}

std::string Daemon::savePreset(std::string name)
{
    const size_t first = name.find_first_not_of(' '), last = name.find_last_not_of(' ');
    name = first == std::string::npos ? "" : name.substr(first, last - first + 1);
    if (name.empty() || name.find('/') != std::string::npos || name[0] == '.'
        || !g_utf8_validate(name.c_str(), -1, nullptr))
        return "Preset names cannot be empty, contain / or start with a dot.";
    if (builtin(name))
        return "That is the name of a built-in preset.";
    const std::string path = config::presetDir() + "/" + name + ".conf";
    if (!config::save(path, params))
        return "Could not write " + path;
    selected = name;
    return {};
}

std::string Daemon::deletePreset(const std::string &name)
{
    if (builtin(name))
        return "Built-in presets cannot be deleted.";
    const std::string path = config::presetDir() + "/" + name + ".conf";
    if (name.find('/') != std::string::npos || g_unlink(path.c_str()) != 0)
        return "You have no preset called \"" + name + "\".";
    if (selected == name)
        selected.clear();
    return {};
}

void Daemon::changed()
{
    if (!applySource) {                      // coalesce slider drags
        applySource = g_timeout_add(
            30,
            [](gpointer self) -> gboolean {
                auto *d = static_cast<Daemon *>(self);
                d->applySource = 0;
                d->engine->apply(d->params);
                return G_SOURCE_REMOVE;
            },
            this);
    }
    if (!saveSource) {
        saveSource = g_timeout_add(
            500,
            [](gpointer self) -> gboolean {
                auto *d = static_cast<Daemon *>(self);
                d->saveSource = 0;
                config::save(settingsPath(), d->params);
                return G_SOURCE_REMOVE;
            },
            this);
    }
}

void Daemon::watchSpectrum()
{
    silenceSent = false;                     // tell the newcomer
    if (!spectrumSource) {
        spectrumSource = g_timeout_add(
            33,
            [](gpointer self) -> gboolean {
                auto *d = static_cast<Daemon *>(self);
                if (d->sendSpectrum())
                    return G_SOURCE_CONTINUE;
                d->spectrumSource = 0;
                return G_SOURCE_REMOVE;
            },
            this);
    }
}

bool Daemon::sendSpectrum()
{
    bool wanted = false;
    for (const auto &[id, peer] : peers)
        wanted = wanted || peer.spectrum;
    if (!wanted)
        return false;

    std::array<float, dsp::kWindow> samples;
    const uint64_t count = engine->recent(samples);
    const int64_t now = g_get_monotonic_time();
    if (count != heard) {
        heard = count;
        heardAt = now;
    }
    // audio arrives in blocks; only a longer gap means it has stopped
    dsp::Levels fresh{};
    if (heard && now - heardAt < 250000)
        analyser->analyse(samples, engine->state().sampleRate, fresh);
    bool silent = true;
    for (int i = 0; i < dsp::kBars; i++) {
        levels[i] = std::max(fresh[i], levels[i] - 0.05f); // bars fall gently
        levels[i] = std::max(levels[i], 0.f);
        silent = silent && levels[i] == 0;
    }
    if (silent && silenceSent)
        return true;
    silenceSent = silent;

    JsonArray *bars = json_array_new();
    for (float level : levels)
        json_array_add_int_element(bars, std::lround(level * 100));
    const protocol::Object m = protocol::object();
    json_object_set_array_member(m.get(), "spectrum", bars);
    const std::string line = protocol::write(m);
    for (auto &[id, peer] : peers)
        if (peer.spectrum && peer.lines->idle()) // skip anyone falling behind
            peer.lines->send(line);
    return true;
}

void Daemon::sendState(Peer &peer)
{
    if (!engine)
        return;
    const Engine::State s = engine->state();
    std::string status;
    if (s.status == Engine::Status::Error)
        status = "Error: " + s.message;
    else if (s.status == Engine::Status::Connecting)
        status = "Connecting to PipeWire…";
    else {
        char khz[32];
        g_ascii_formatd(khz, sizeof(khz), "%g", s.sampleRate / 1000);
        status = std::string("Active, ") + khz + " kHz";
    }

    JsonArray *presets = json_array_new();
    auto add = [presets](const std::string &name, bool own) {
        JsonObject *o = json_object_new();
        json_object_set_string_member(o, "name", name.c_str());
        json_object_set_boolean_member(o, "own", own);
        json_array_add_object_element(presets, o);
    };
    for (const auto &p : kBuiltinPresets)
        add(p.name, false);
    for (const std::string &name : config::userPresets())
        if (!builtin(name))
            add(name, true);

    const protocol::Object m = protocol::object();
    const protocol::Object settings = protocol::toJson(params);
    json_object_set_object_member(m.get(), "params", json_object_ref(settings.get()));
    json_object_set_string_member(m.get(), "preset",
                                  (selected.empty() ? matching(params) : selected).c_str());
    json_object_set_array_member(m.get(), "presets", presets);
    json_object_set_string_member(m.get(), "status", status.c_str());
    json_object_set_int_member(m.get(), "ack", peer.seen);
    peer.lines->send(protocol::write(m));
}

void Daemon::broadcast()
{
    for (auto &[id, peer] : peers)
        sendState(peer);
}
