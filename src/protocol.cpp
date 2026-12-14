// SPDX-License-Identifier: GPL-3.0-or-later
#include "protocol.h"

#include <algorithm>
#include <cerrno>

#include <glib-unix.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace protocol {

std::string runtimePath(const char *name)
{
    return std::string(g_get_user_runtime_dir()) + "/pw-equalizer-" + name;
}

static Object own(JsonObject *o) { return Object(o, json_object_unref); }

Object object() { return own(json_object_new()); }

Object parse(const std::string &line)
{
    JsonNode *node = json_from_string(line.c_str(), nullptr);
    Object o = node && JSON_NODE_HOLDS_OBJECT(node) ? own(json_node_dup_object(node))
                                                    : object();
    if (node)
        json_node_unref(node);
    return o;
}

std::string write(const Object &o)
{
    JsonNode *node = json_node_init_object(json_node_alloc(), o.get());
    char *s = json_to_string(node, FALSE);
    std::string line = std::string(s) + '\n';
    g_free(s);
    json_node_unref(node);
    return line;
}

std::string text(const Object &o, const char *key)
{
    return json_object_get_string_member_with_default(o.get(), key, "");
}

int number(const Object &o, const char *key, int fallback)
{
    return int(json_object_get_int_member_with_default(o.get(), key, fallback));
}

bool flag(const Object &o, const char *key)
{
    return json_object_get_boolean_member_with_default(o.get(), key, FALSE);
}

Object toJson(const dsp::Params &p, const dsp::Params *b)
{
    Object o = object();
    JsonObject *j = o.get();
    if (!b || b->master != p.master)
        json_object_set_boolean_member(j, "master", p.master);
    if (!b || b->eq != p.eq)
        json_object_set_boolean_member(j, "eq", p.eq);
    if (!b || b->filterType != p.filterType)
        json_object_set_int_member(j, "filterType", p.filterType);
    if (!b || b->interpolation != p.interpolation)
        json_object_set_int_member(j, "interpolation", p.interpolation);
    if (!b || b->limThreshold != p.limThreshold)
        json_object_set_double_member(j, "limThreshold", p.limThreshold);
    if (!b || b->limRelease != p.limRelease)
        json_object_set_double_member(j, "limRelease", p.limRelease);
    if (!b || b->postGain != p.postGain)
        json_object_set_double_member(j, "postGain", p.postGain);
    if (!b || b->gains != p.gains) {
        JsonArray *gains = json_array_new();
        for (double g : p.gains)
            json_array_add_double_element(gains, g);
        json_object_set_array_member(j, "gains", gains);
    }
    return o;
}

void apply(JsonObject *j, dsp::Params &p)
{
    auto has = [j](const char *key) { return json_object_has_member(j, key); };
    auto real = [j](const char *key) { return json_object_get_double_member(j, key); };
    if (has("master"))
        p.master = json_object_get_boolean_member(j, "master");
    if (has("eq"))
        p.eq = json_object_get_boolean_member(j, "eq");
    if (has("filterType"))
        p.filterType = std::clamp(int(json_object_get_int_member(j, "filterType")), 0, 5);
    if (has("interpolation"))
        p.interpolation = std::clamp(int(json_object_get_int_member(j, "interpolation")), 0, 1);
    if (has("limThreshold"))
        p.limThreshold = real("limThreshold");
    if (has("limRelease"))
        p.limRelease = real("limRelease");
    if (has("postGain"))
        p.postGain = real("postGain");
    if (has("gains")) {
        JsonArray *gains = json_object_get_array_member(j, "gains");
        if (gains && json_array_get_length(gains) == dsp::kBands)
            for (int i = 0; i < dsp::kBands; i++)
                p.gains[i] = json_array_get_double_element(gains, i);
    }
}

Lines::Lines(int fd, std::function<void(const std::string &)> onLine,
             std::function<void()> onClose)
    : fd(fd), onLine(std::move(onLine)), onClose(std::move(onClose))
{
    g_unix_set_fd_nonblocking(fd, TRUE, nullptr);
    readSource = g_unix_fd_add(
        fd, GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR),
        [](int, GIOCondition, gpointer self) -> gboolean {
            auto *lines = static_cast<Lines *>(self);
            const std::weak_ptr<bool> alive = lines->alive;
            lines->receive(0);
            return !alive.expired() && lines->readSource ? G_SOURCE_CONTINUE
                                                         : G_SOURCE_REMOVE;
        },
        this);
}

Lines::~Lines()
{
    if (readSource)
        g_source_remove(readSource);
    if (writeSource)
        g_source_remove(writeSource);
    ::close(fd);
}

void Lines::close()
{
    if (isClosed)
        return;
    isClosed = true;
    out.clear();
    if (writeSource)
        g_source_remove(writeSource);
    writeSource = 0;
    if (readSource)
        g_source_remove(readSource);
    readSource = 0;
    if (onClose)
        onClose();                           // may destroy this object
}

bool Lines::receive(int timeoutMs)
{
    if (isClosed)
        return false;
    pollfd p{fd, POLLIN, 0};
    if (::poll(&p, 1, timeoutMs) <= 0)
        return true;

    bool ended = false;
    char buffer[4096];
    for (;;) {
        const ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
        if (n > 0) {
            in.append(buffer, n);
            if (in.size() > (1u << 20)) {    // nobody sends lines that long
                ended = true;
                break;
            }
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            ended = n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK);
            break;
        }
    }

    const std::weak_ptr<bool> watch = alive;
    for (size_t end; (end = in.find('\n')) != std::string::npos;) {
        const std::string line = in.substr(0, end);
        in.erase(0, end + 1);
        onLine(line);
        if (watch.expired())
            return false;
    }
    if (!ended)
        return true;
    close();
    return false;
}

void Lines::writeSome()
{
    while (!out.empty()) {
        const ssize_t n = ::send(fd, out.data(), out.size(), MSG_NOSIGNAL);
        if (n > 0)
            out.erase(0, n);
        else if (errno != EINTR) {
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                out.clear();                 // the read side will notice the loss
            break;
        }
    }
}

void Lines::send(const std::string &data)
{
    if (isClosed)
        return;
    if (out.size() > (1u << 20))             // hopelessly behind
        return;
    out += data;
    writeSome();
    if (!out.empty() && !writeSource) {
        writeSource = g_unix_fd_add(
            fd, G_IO_OUT,
            [](int, GIOCondition, gpointer self) -> gboolean {
                auto *lines = static_cast<Lines *>(self);
                lines->writeSome();
                if (!lines->out.empty())
                    return G_SOURCE_CONTINUE;
                lines->writeSource = 0;
                return G_SOURCE_REMOVE;
            },
            this);
    }
}

bool Lines::flush(int timeoutMs)
{
    pollfd p{fd, POLLOUT, 0};
    while (!out.empty() && ::poll(&p, 1, timeoutMs) > 0)
        writeSome();
    return out.empty();
}

} // namespace protocol
