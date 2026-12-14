// SPDX-License-Identifier: GPL-3.0-or-later
#include "client.h"

#include <cstring>

#include <glib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

bool Client::connect(int timeoutMs)
{
    const std::string path = protocol::runtimePath("daemon.sock");
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path))
        return false;
    std::strcpy(address.sun_path, path.c_str());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || ::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        if (fd >= 0)
            ::close(fd);
        return false;
    }
    lines = std::make_unique<protocol::Lines>(
        fd, [this](const std::string &line) { read(line); },
        [this] {
            if (onLost)
                onLost();
        });
    acked = -1;
    wait(timeoutMs);                         // the initial state
    return true;
}

// Starts the daemon through systemd, if the user has enabled the service: then
// there is one daemon, whichever of the two asks for it first.
static bool startService()
{
    auto run = [](const char *verb) {
        const char *argv[] = {"systemctl", "--user", "--quiet", verb, "pw-equalizer.service",
                              nullptr};
        int status = 0;
        return g_spawn_sync(nullptr, const_cast<char **>(argv), nullptr,
                            GSpawnFlags(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL
                                        | G_SPAWN_STDERR_TO_DEV_NULL),
                            nullptr, nullptr, nullptr, nullptr, &status, nullptr)
               && g_spawn_check_wait_status(status, nullptr);
    };
    return run("is-enabled") && run("start");
}

bool Client::connectSoon()
{
    for (int i = 0; i < 100; i++) {
        g_usleep(50000);
        if (connect())
            return true;
    }
    return false;
}

bool Client::start(const std::vector<std::string> &daemonArgs)
{
    if (connect())
        return true;
    // the service takes no arguments
    if (daemonArgs.empty() && startService() && connectSoon())
        return true;
    char *self = g_file_read_link("/proc/self/exe", nullptr);
    if (!self)
        return false;
    std::vector<std::string> args = {self, "--daemon", "--foreground"};
    g_free(self);
    args.insert(args.end(), daemonArgs.begin(), daemonArgs.end());
    std::vector<char *> argv;
    for (std::string &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);

    const bool spawned = g_spawn_async(
        nullptr, argv.data(), nullptr,
        GSpawnFlags(G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
        [](gpointer) { setsid(); },          // survive the terminal that started it
        nullptr, nullptr, nullptr);
    return spawned && connectSoon();
}

std::string Client::wait(int timeoutMs)
{
    const gint64 end = g_get_monotonic_time() + gint64(timeoutMs) * 1000;
    while (lines && acked < sent && g_get_monotonic_time() < end && lines->receive(50)) {
    }
    return acked < sent ? "The daemon did not answer." : error;
}

const Client::Preset *Client::preset(const std::string &name) const
{
    for (const Preset &p : current.presets)
        if (p.name == name)
            return &p;
    return nullptr;
}

void Client::request(const char *command, const protocol::Object &message)
{
    if (!lines)
        return;
    error.clear();
    json_object_set_string_member(message.get(), "cmd", command);
    json_object_set_int_member(message.get(), "seq", ++sent);
    lines->send(protocol::write(message));
}

static protocol::Object named(const std::string &name)
{
    protocol::Object o = protocol::object();
    json_object_set_string_member(o.get(), "name", name.c_str());
    return o;
}

void Client::change(const std::function<void(dsp::Params &)> &edit)
{
    const dsp::Params before = current.params;
    edit(current.params);                    // show it before the daemon confirms
    const protocol::Object changes = protocol::toJson(current.params, &before);
    if (!json_object_get_size(changes.get()))
        return;
    const protocol::Object message = protocol::object();
    json_object_set_object_member(message.get(), "params", json_object_ref(changes.get()));
    request("set", message);
    syncSpectrum();
}

void Client::setGain(int band, double db)
{
    if (current.params.gains[band] != db)
        current.preset.clear();
    change([=](dsp::Params &p) { p.gains[band] = db; });
}

void Client::loadPreset(const std::string &name) { request("preset", named(name)); }
void Client::savePreset(const std::string &name) { request("save", named(name)); }
void Client::deletePreset(const std::string &name) { request("delete", named(name)); }
void Client::toggle() { request("toggle"); }
void Client::watchSpectrum(bool on)
{
    visible = on;
    syncSpectrum();
}
void Client::syncSpectrum()
{
    const bool on = visible && current.params.visualizer;
    if (on == watching)
        return;
    watching = on;
    levels = {};
    const protocol::Object message = protocol::object();
    json_object_set_boolean_member(message.get(), "on", on);
    request("spectrum", message);
}
void Client::raise() { request("raise"); }
void Client::quitDaemon()
{
    request("quit");
    if (!lines)
        return;
    lines->flush(1000);
    // until it hangs up, so that a new one can be started straight away
    for (int i = 0; i < 40 && lines->receive(50); i++) {
    }
}

void Client::read(const std::string &line)
{
    const protocol::Object m = protocol::parse(line);
    if (json_object_has_member(m.get(), "spectrum")) {
        JsonArray *bars = json_object_get_array_member(m.get(), "spectrum");
        if (bars && json_array_get_length(bars) == dsp::kBars) {
            for (int i = 0; i < dsp::kBars; i++)
                levels[i] = json_array_get_int_element(bars, i) / 100.0f;
            if (onSpectrum)
                onSpectrum();
        }
    } else if (json_object_has_member(m.get(), "error")) {
        error = protocol::text(m, "error");
        if (onError)
            onError(error);
    } else if (json_object_has_member(m.get(), "raise")) {
        if (onRaise)
            onRaise();
    } else if (json_object_has_member(m.get(), "params")) {
        acked = protocol::number(m, "ack");
        current.status = protocol::text(m, "status");
        current.presets.clear();
        JsonArray *presets = json_object_get_array_member(m.get(), "presets");
        for (guint i = 0; presets && i < json_array_get_length(presets); i++) {
            JsonObject *o = json_array_get_object_element(presets, i);
            current.presets.push_back({json_object_get_string_member(o, "name"),
                                       bool(json_object_get_boolean_member(o, "own"))});
        }
        // Skip settings older than changes we have made since.
        if (acked >= sent) {
            current.preset = protocol::text(m, "preset");
            protocol::apply(json_object_get_object_member(m.get(), "params"), current.params);
        }
        syncSpectrum();
        if (onUpdate)
            onUpdate();
    }
}
