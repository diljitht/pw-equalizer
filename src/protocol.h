// SPDX-License-Identifier: GPL-3.0-or-later
// The daemon and its front ends exchange one JSON object per line.
#pragma once

#include "dsp.h"

#include <functional>
#include <memory>
#include <string>

#include <json-glib/json-glib.h>

namespace protocol {

std::string runtimePath(const char *name);   // $XDG_RUNTIME_DIR/pw-equalizer-<name>

// Owning handle of a JSON object
using Object = std::shared_ptr<JsonObject>;
Object object();
Object parse(const std::string &line);       // empty object if it is not one
std::string write(const Object &object);     // one line, with the newline

std::string text(const Object &object, const char *key);
int number(const Object &object, const char *key, int fallback = 0);
bool flag(const Object &object, const char *key);

// The settings that differ between the two, or all of them without `before`
Object toJson(const dsp::Params &params, const dsp::Params *before = nullptr);
// Overlays the keys present in the object on top of params.
void apply(JsonObject *object, dsp::Params &params);

// A non-blocking stream of lines over a socket, driven by the GLib main loop.
// Writes are buffered, so a front end that stops reading cannot stall anyone.
class Lines {
public:
    // onClose is called once, when the other side goes away.
    Lines(int fd, std::function<void(const std::string &)> onLine,
          std::function<void()> onClose);
    ~Lines();
    Lines(const Lines &) = delete;

    void send(const std::string &data);
    bool idle() const { return out.empty(); } // nothing waiting to be written
    bool flush(int timeoutMs);               // false if data is still waiting
    bool receive(int timeoutMs);             // handle input now; false once closed
    bool closed() const { return isClosed; }

private:
    void writeSome();
    void close();

    int fd;
    std::function<void(const std::string &)> onLine;
    std::function<void()> onClose;
    std::string in, out;
    unsigned readSource = 0, writeSource = 0;
    bool isClosed = false;
    // lets a callback destroy this object
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

} // namespace protocol
