// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine.h"

#include <algorithm>
#include <cstring>
#include <set>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

struct Engine::Impl {
    Options options;
    std::function<void()> onChange;

    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_registry *registry = nullptr;
    pw_stream *capture = nullptr;            // the sink applications play into
    pw_stream *playback = nullptr;           // equalized audio to the device
    spa_hook coreListener{}, registryListener{}, captureListener{}, playbackListener{};

    // guarded by the thread loop lock
    dsp::Params params;
    double rate = 48000;
    Status status = Status::Connecting;
    std::string message;
    std::set<uint32_t> jamesdspNodes;

    dsp::Processor processor;
    // what was last played, for the visualiser; written by the audio thread
    std::array<std::atomic<float>, dsp::kWindow> ring{};
    std::atomic<uint64_t> written{0};

    void rebuild() { processor.publish(dsp::design(params, rate)); }

    void changed()
    {
        if (onChange)
            onChange();
    }

    void fail(const std::string &why)
    {
        status = Status::Error;
        message = why;
        changed();
    }
};

namespace {

void onCoreError(void *data, uint32_t id, int, int res, const char *message)
{
    auto *d = static_cast<Engine::Impl *>(data);
    if (id == PW_ID_CORE && res == -EPIPE)
        d->fail("Lost the connection to PipeWire");
    else
        pw_log_warn("error on object %u: %s", id, message);
}

void onGlobal(void *data, uint32_t id, uint32_t, const char *type, uint32_t,
              const spa_dict *props)
{
    auto *d = static_cast<Engine::Impl *>(data);
    if (!props || std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0)
        return;
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    if (name && std::strstr(name, "jamesdsp")) {
        d->jamesdspNodes.insert(id);
        d->changed();
    }
}

void onGlobalRemove(void *data, uint32_t id)
{
    auto *d = static_cast<Engine::Impl *>(data);
    if (d->jamesdspNodes.erase(id))
        d->changed();
}

void onStateChanged(void *data, pw_stream_state, pw_stream_state state, const char *error)
{
    auto *d = static_cast<Engine::Impl *>(data);
    if (state == PW_STREAM_STATE_ERROR) {
        d->fail(error ? error : "Audio stream failed");
    } else if (state == PW_STREAM_STATE_PAUSED || state == PW_STREAM_STATE_STREAMING) {
        if (state == PW_STREAM_STATE_PAUSED)
            d->processor.reset();
        if (d->status == Engine::Status::Connecting) {
            d->status = Engine::Status::Ready;
            d->changed();
        }
    }
}

void onParamChanged(void *data, uint32_t id, const spa_pod *param)
{
    auto *d = static_cast<Engine::Impl *>(data);
    if (id != SPA_PARAM_Format || !param)
        return;
    spa_audio_info_raw info{};
    if (spa_format_audio_raw_parse(param, &info) < 0 || !info.rate)
        return;
    if (double(info.rate) != d->rate) {
        d->rate = info.rate;
        d->rebuild();
        d->changed();
    }
}

void onCaptureProcess(void *data)
{
    pw_stream_trigger_process(static_cast<Engine::Impl *>(data)->playback);
}

void onPlaybackProcess(void *data)
{
    auto *d = static_cast<Engine::Impl *>(data);

    pw_buffer *in = nullptr;
    while (pw_buffer *next = pw_stream_dequeue_buffer(d->capture)) {
        if (in)
            pw_stream_queue_buffer(d->capture, in);
        in = next;
    }
    pw_buffer *out = pw_stream_dequeue_buffer(d->playback);

    if (in && out && in->buffer->n_datas >= 2 && out->buffer->n_datas >= 2) {
        const float *src[2];
        float *dst[2];
        uint32_t frames = UINT32_MAX;
        for (int i = 0; i < 2; i++) {
            const spa_data &s = in->buffer->datas[i];
            spa_data &t = out->buffer->datas[i];
            if (!s.data || !t.data)
                frames = 0;
            const uint32_t offset = std::min(s.chunk->offset, s.maxsize);
            const uint32_t size = std::min(s.chunk->size, s.maxsize - offset);
            src[i] = reinterpret_cast<const float *>(static_cast<const char *>(s.data) + offset);
            dst[i] = static_cast<float *>(t.data);
            frames = std::min({frames, uint32_t(size / sizeof(float)),
                               uint32_t(t.maxsize / sizeof(float))});
        }
        if (frames) {
            d->processor.process(src, dst, frames);
            uint64_t at = d->written.load(std::memory_order_relaxed);
            for (uint32_t n = 0; n < frames; n++, at++)
                d->ring[at % dsp::kWindow].store((dst[0][n] + dst[1][n]) / 2,
                                                 std::memory_order_relaxed);
            d->written.store(at, std::memory_order_release);
        }
        for (int i = 0; i < 2; i++) {
            spa_chunk *chunk = out->buffer->datas[i].chunk;
            chunk->offset = 0;
            chunk->stride = sizeof(float);
            chunk->size = frames * sizeof(float);
        }
    }
    if (in)
        pw_stream_queue_buffer(d->capture, in);
    if (out)
        pw_stream_queue_buffer(d->playback, out);
}

pw_core_events makeCoreEvents()
{
    pw_core_events e{};
    e.version = PW_VERSION_CORE_EVENTS;
    e.error = onCoreError;
    return e;
}

pw_registry_events makeRegistryEvents()
{
    pw_registry_events e{};
    e.version = PW_VERSION_REGISTRY_EVENTS;
    e.global = onGlobal;
    e.global_remove = onGlobalRemove;
    return e;
}

pw_stream_events makeStreamEvents(void (*process)(void *))
{
    pw_stream_events e{};
    e.version = PW_VERSION_STREAM_EVENTS;
    e.state_changed = onStateChanged;
    e.param_changed = onParamChanged;
    e.process = process;
    return e;
}

const pw_core_events coreEvents = makeCoreEvents();
const pw_registry_events registryEvents = makeRegistryEvents();
const pw_stream_events captureEvents = makeStreamEvents(onCaptureProcess);
const pw_stream_events playbackEvents = makeStreamEvents(onPlaybackProcess);

int connect(pw_stream *stream, pw_direction direction, pw_stream_flags flags)
{
    uint8_t buffer[1024];
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32P;
    info.channels = 2;                       // rate left open: follow the graph
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    const spa_pod *params[1] = {
        spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};
    return pw_stream_connect(stream, direction, PW_ID_ANY, flags, params, 1);
}

} // namespace

Engine::Engine(const Options &options, std::function<void()> onChange)
    : d(std::make_unique<Impl>())
{
    d->options = options;
    d->onChange = std::move(onChange);
    pw_init(nullptr, nullptr);

    d->loop = pw_thread_loop_new("pw-equalizer", nullptr);
    d->context = pw_context_new(pw_thread_loop_get_loop(d->loop), nullptr, 0);
    pw_thread_loop_lock(d->loop);
    pw_thread_loop_start(d->loop);

    d->core = pw_context_connect(d->context, nullptr, 0);
    if (!d->core) {
        d->fail("Cannot connect to PipeWire");
        pw_thread_loop_unlock(d->loop);
        return;
    }
    pw_core_add_listener(d->core, &d->coreListener, &coreEvents, d.get());
    d->registry = pw_core_get_registry(d->core, PW_VERSION_REGISTRY, 0);
    pw_registry_add_listener(d->registry, &d->registryListener, &registryEvents, d.get());

    const char *name = d->options.name.c_str();
    const std::string outputName = d->options.name + ".output";

    pw_properties *in = pw_properties_new(
        PW_KEY_MEDIA_CLASS, "Audio/Sink",
        PW_KEY_NODE_NAME, name,
        PW_KEY_NODE_DESCRIPTION, "PipeWire Equalizer",
        PW_KEY_NODE_GROUP, name,
        PW_KEY_NODE_LINK_GROUP, name,
        PW_KEY_NODE_VIRTUAL, "true",
        nullptr);
    if (d->options.smart) {
        // WirePlumber puts "smart" filters in front of the default device.
        pw_properties_set(in, "filter.smart", "true");
        pw_properties_set(in, "filter.smart.name", name);
    }
    pw_properties *out = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_NODE_NAME, outputName.c_str(),
        PW_KEY_NODE_DESCRIPTION, "PipeWire Equalizer output",
        PW_KEY_NODE_GROUP, name,
        PW_KEY_NODE_LINK_GROUP, name,
        PW_KEY_NODE_PASSIVE, "true",
        nullptr);
    if (!d->options.target.empty())
        pw_properties_set(out, PW_KEY_TARGET_OBJECT, d->options.target.c_str());

    d->capture = pw_stream_new(d->core, "PipeWire Equalizer", in);
    d->playback = pw_stream_new(d->core, "PipeWire Equalizer output", out);
    pw_stream_add_listener(d->capture, &d->captureListener, &captureEvents, d.get());
    pw_stream_add_listener(d->playback, &d->playbackListener, &playbackEvents, d.get());

    const auto flags = pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS
                                       | PW_STREAM_FLAG_RT_PROCESS);
    d->rebuild();
    // As in PipeWire's loopback module: the output comes first so it exists when
    // the input starts triggering it, and the input is asynchronous.
    if (connect(d->playback, PW_DIRECTION_OUTPUT,
                pw_stream_flags(flags | PW_STREAM_FLAG_TRIGGER)) < 0
        || connect(d->capture, PW_DIRECTION_INPUT,
                   pw_stream_flags(flags | PW_STREAM_FLAG_ASYNC)) < 0)
        d->fail("Cannot create the audio streams");

    pw_thread_loop_unlock(d->loop);
}

Engine::~Engine()
{
    pw_thread_loop_stop(d->loop);
    if (d->playback)
        pw_stream_destroy(d->playback);
    if (d->capture)
        pw_stream_destroy(d->capture);
    if (d->registry)
        pw_proxy_destroy(reinterpret_cast<pw_proxy *>(d->registry));
    if (d->core)
        pw_core_disconnect(d->core);
    pw_context_destroy(d->context);
    pw_thread_loop_destroy(d->loop);
    pw_deinit();
}

void Engine::apply(const dsp::Params &params)
{
    pw_thread_loop_lock(d->loop);
    d->params = params;
    d->rebuild();
    pw_thread_loop_unlock(d->loop);
}

uint64_t Engine::recent(std::array<float, dsp::kWindow> &samples) const
{
    const uint64_t end = d->written.load(std::memory_order_acquire);
    for (int i = 0; i < dsp::kWindow; i++)
        samples[i] = d->ring[(end + i) % dsp::kWindow].load(std::memory_order_relaxed);
    return end;
}

Engine::State Engine::state() const
{
    pw_thread_loop_lock(d->loop);
    State s{d->status, d->message, d->rate, !d->jamesdspNodes.empty()};
    pw_thread_loop_unlock(d->loop);
    return s;
}
