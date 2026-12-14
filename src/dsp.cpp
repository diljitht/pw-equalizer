// SPDX-License-Identifier: GPL-3.0-or-later
// Equalizer DSP ported from JamesDSP (libjamesdsp, (c) James Fung and contributors).
#include "dsp.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <fftw3.h>

namespace dsp {

// ---------------------------------------------------------------- target curve

Curve::Curve(const std::array<double, kBands> &gains)
{
    x[0] = 0;
    for (int i = 0; i < kBands; i++) {
        x[i + 1] = kFreqs[i];
        y[i + 1] = std::clamp(gains[i], -64.0, 64.0);
    }
    x[N - 1] = 24000;
    y[0] = y[1];
    y[N - 1] = y[N - 2];

    auto slope = [&](int i) { return (y[i + 1] - y[i]) / (x[i + 1] - x[i]); };

    s[0] = slope(0);
    for (int k = 1; k < N - 1; k++) {
        const double h0 = x[k] - x[k - 1], h1 = x[k + 1] - x[k];
        const double d0 = slope(k - 1), d1 = slope(k);
        const double w1 = 2 * h1 + h0, w2 = h1 + 2 * h0;
        if (d0 * d1 <= 0)
            s[k] = 0;
        else
            s[k] = (w1 + w2) / (w1 / d0 + w2 / d1);
    }
    s[N - 1] = slope(N - 2);
}

double Curve::at(double f) const
{
    if (f >= x[N - 1])
        return y[N - 1];
    int it = std::upper_bound(x.begin(), x.end(), f) - x.begin();
    it = std::clamp(it, 1, N - 1);
    const double x0 = x[it - 1], dx = x[it] - x0;
    const double y0 = y[it - 1], y1 = y[it];
    const double t = (f - x0) / dx;
    return (1 - t) * (1 - t) * (y0 * (1 + 2 * t) + s[it - 1] * (f - x0))
           + t * t * (y1 * (3 - 2 * t) + dx * s[it] * (t - 1));
}

// ---------------------------------------------------------------- FFT plans

namespace {

static_assert(sizeof(std::complex<float>) == sizeof(fftwf_complex));

// Planned once; executing with other (equally aligned) arrays is thread safe.
struct PartFft {
    fftwf_plan forward, inverse;
    PartFft()
    {
        float *t = fftwf_alloc_real(2 * kPart);
        fftwf_complex *f = fftwf_alloc_complex(kBins);
        forward = fftwf_plan_dft_r2c_1d(2 * kPart, t, f, FFTW_MEASURE);
        inverse = fftwf_plan_dft_c2r_1d(2 * kPart, f, t, FFTW_MEASURE);
        fftwf_free(t);
        fftwf_free(f);
    }
};

const PartFft &partFft()
{
    static const PartFft plans;
    return plans;
}

struct alignas(64) Spectrum { std::complex<float> v[kBins]; };
struct alignas(64) Frame { float v[2 * kPart]; };

fftwf_complex *raw(Spectrum &s) { return reinterpret_cast<fftwf_complex *>(s.v); }

} // namespace

// ---------------------------------------------------------------- filter design

std::vector<float> minimumPhaseFir(const Curve &curve, double fs)
{
    constexpr int n = 2 * kTaps, half = kTaps;
    double *time = fftw_alloc_real(n);
    fftw_complex *freq = fftw_alloc_complex(half + 1);
    fftw_plan forward = fftw_plan_dft_r2c_1d(n, time, freq, FFTW_ESTIMATE);
    fftw_plan inverse = fftw_plan_dft_c2r_1d(n, freq, time, FFTW_ESTIMATE);

    // Real cepstrum of the log magnitude ...
    for (int i = 0; i <= half; i++) {
        const double db = std::max(curve.at(i * fs / n), -100.0);
        freq[i][0] = db / 20 * std::log(10.0);
        freq[i][1] = 0;
    }
    fftw_execute(inverse);
    // ... folded to make it causal ...
    for (int i = 0; i < n; i++) {
        const double w = (i == 0 || i == half) ? 1 : (i < half ? 2 : 0);
        time[i] *= w / n;
    }
    fftw_execute(forward);
    // ... gives the minimum phase spectrum.
    for (int i = 0; i <= half; i++) {
        const std::complex<double> h = std::exp(std::complex<double>(freq[i][0], freq[i][1]));
        freq[i][0] = h.real();
        freq[i][1] = h.imag();
    }
    fftw_execute(inverse);

    std::vector<float> ir(kTaps);
    for (int i = 0; i < kTaps; i++)
        ir[i] = float(time[i] / n);

    fftw_destroy_plan(forward);
    fftw_destroy_plan(inverse);
    fftw_free(time);
    fftw_free(freq);
    return ir;
}

std::unique_ptr<Coeffs> design(const Params &p, double fs)
{
    auto c = std::make_unique<Coeffs>();
    c->master = p.master;
    c->threshold = float(std::pow(10.0, kLimiterThreshold / 20));
    c->release = float(std::exp(-1000.0 / (kLimiterRelease * std::round(fs))));

    const std::vector<float> ir = minimumPhaseFir(Curve(p.gains), fs);
    std::copy_n(ir.begin(), kPart, c->head.begin());
    c->tail.resize((kParts - 1) * kBins);
    Frame frame;
    Spectrum spec;
    for (int k = 1; k < kParts; k++) {
        std::fill_n(frame.v, 2 * kPart, 0.f);
        std::copy_n(ir.begin() + k * kPart, kPart, frame.v);
        fftwf_execute_dft_r2c(partFft().forward, frame.v, raw(spec));
        for (int b = 0; b < kBins; b++)        // FFTW does not normalise
            c->tail[(k - 1) * kBins + b] = spec.v[b] / float(2 * kPart);
    }
    return c;
}

// ---------------------------------------------------------------- processor

struct Processor::Channel {
    Frame input{};                           // previous + current partition
    Spectrum history[kParts - 1]{};          // input spectra, ring buffer
    float tail[kPart]{};                     // tail output for this partition
    float fadeTail[kPart]{};                 // same, for the outgoing filter
};

Processor::Processor() : channels(std::make_unique<Channel[]>(2))
{
    partFft();                               // plan before the audio thread runs
}

Processor::~Processor()
{
    delete pending.load();
    delete current;
    delete previous;
    collect();
}

void Processor::publish(std::unique_ptr<Coeffs> next)
{
    collect();
    delete pending.exchange(next.release()); // never seen by the audio thread
}

void Processor::collect()
{
    for (auto &slot : retired)
        delete slot.exchange(nullptr);
}

void Processor::retire(const Coeffs *c)
{
    for (auto &slot : retired) {
        const Coeffs *empty = nullptr;
        if (slot.compare_exchange_strong(empty, c))
            return;
    }
}

void Processor::tailBlock(Channel &ch, const Coeffs &c, float *dst)
{
    Spectrum sum{};
    for (int k = 0; k < kParts - 1; k++) {
        const Spectrum &x = ch.history[(newest - k + (kParts - 1)) % (kParts - 1)];
        const std::complex<float> *h = &c.tail[k * kBins];
        for (int b = 0; b < kBins; b++) {    // no std::complex operator*: it is slow
            const float xr = x.v[b].real(), xi = x.v[b].imag();
            const float hr = h[b].real(), hi = h[b].imag();
            sum.v[b] += std::complex<float>(xr * hr - xi * hi, xr * hi + xi * hr);
        }
    }
    Frame out;
    fftwf_execute_dft_c2r(partFft().inverse, raw(sum), out.v);
    std::copy_n(out.v + kPart, kPart, dst);
}

void Processor::adopt()
{
    // Only between partitions, and only once the previous fade has finished.
    const Coeffs *next = pending.exchange(nullptr);
    if (!next)
        return;
    if (!current) {
        current = next;
    } else {
        previous = current;
        current = next;
        for (int i = 0; i < 2; i++)
            std::copy_n(channels[i].tail, kPart, channels[i].fadeTail);
    }
    for (int i = 0; i < 2; i++)
        tailBlock(channels[i], *current, channels[i].tail);
}

void Processor::finishBlock()
{
    newest = (newest + 1) % (kParts - 1);
    for (int i = 0; i < 2; i++) {
        Channel &ch = channels[i];
        fftwf_execute_dft_r2c(partFft().forward, ch.input.v, raw(ch.history[newest]));
        std::copy_n(ch.input.v + kPart, kPart, ch.input.v);
    }
    if (previous) {
        retire(previous);
        previous = nullptr;
    }
    if (current) {
        for (int i = 0; i < 2; i++)
            tailBlock(channels[i], *current, channels[i].tail);
    }
    pos = 0;
}

void Processor::process(const float *const in[2], float *const out[2], size_t frames)
{
    if (flush.exchange(false)) {
        for (int i = 0; i < 2; i++)
            channels[i] = Channel{};
        if (previous) {
            retire(previous);
            previous = nullptr;
        }
        pos = 0;
        envelope = 0;
    }
    if (!current)
        adopt();

    for (size_t n = 0; n < frames; n++) {
        if (pos == 0 && !previous && current)
            adopt();

        // an infinite or undefined sample would stick in the filter and limiter
        float x[2] = {in[0][n], in[1][n]};
        for (float &v : x)
            if (!std::isfinite(v))
                v = 0;
        float y[2] = {x[0], x[1]};

        for (int i = 0; i < 2; i++)
            channels[i].input.v[kPart + pos] = x[i];

        if (current) {
            const Coeffs &c = *current;
            for (int i = 0; i < 2; i++) {
                Channel &ch = channels[i];
                const float *newestSample = &ch.input.v[kPart + pos];
                float acc = ch.tail[pos];
                for (int k = 0; k < kPart; k++)
                    acc += c.head[k] * newestSample[-k];
                if (previous) {
                    float old = ch.fadeTail[pos];
                    for (int k = 0; k < kPart; k++)
                        old += previous->head[k] * newestSample[-k];
                    const float mix = float(pos + 1) / kPart;
                    acc = old + mix * (acc - old);
                }
                y[i] = acc;
            }

            if (c.master) {
                // Stereo-linked limiter
                const float l = y[0], r = y[1];
                const float peak = std::max({std::fabs(l), std::fabs(r), c.threshold});
                envelope = peak > envelope ? peak : peak + c.release * (envelope - peak);
                const float gr = c.threshold / envelope;
                y[0] = l * gr;
                y[1] = r * gr;
            } else {
                y[0] = x[0];
                y[1] = x[1];
                envelope = 0;
            }
        }

        out[0][n] = y[0];
        out[1][n] = y[1];

        if (++pos == kPart)
            finishBlock();
    }
}

struct Analyser::Impl {
    float *in = fftwf_alloc_real(kWindow);
    fftwf_complex *out = fftwf_alloc_complex(kWindow / 2 + 1);
    fftwf_plan plan = fftwf_plan_dft_r2c_1d(kWindow, in, out, FFTW_ESTIMATE);
    std::array<float, kWindow> hann{};
};

Analyser::Analyser() : d(std::make_unique<Impl>())
{
    for (int i = 0; i < kWindow; i++)
        d->hann[i] = float(0.5 - 0.5 * std::cos(2 * std::acos(-1.0) * i / kWindow));
}

Analyser::~Analyser()
{
    fftwf_destroy_plan(d->plan);
    fftwf_free(d->in);
    fftwf_free(d->out);
}

void Analyser::analyse(const std::array<float, kWindow> &samples, double sampleRate, Levels &out)
{
    for (int i = 0; i < kWindow; i++)
        d->in[i] = samples[i] * d->hann[i];
    fftwf_execute(d->plan);
    const int top = kWindow / 2;
    // magnitude as the amplitude of a sine that would produce it
    auto magnitude = [&](int k) {
        return std::hypot(d->out[k][0], d->out[k][1]) * 4.0 / kWindow;
    };
    for (int bar = 0; bar < kBars; bar++) {
        auto edge = [&](int i) { return 20 * std::pow(1000.0, i / double(kBars)); };
        const double lo = edge(bar) * kWindow / sampleRate, hi = edge(bar + 1) * kWindow / sampleRate;
        double peak = 0;
        if (std::floor(hi) > std::floor(lo)) {
            for (int k = int(lo) + 1; k <= int(hi) && k <= top; k++)
                peak = std::max(peak, magnitude(k));
        } else {                             // bars narrower than an FFT bin
            const double at = std::min((lo + hi) / 2, double(top - 1));
            const int k = int(at);
            peak = magnitude(k) + (at - k) * (magnitude(k + 1) - magnitude(k));
        }
        // +3 dB per octave, so that music looks level across the spectrum
        const double tilt = 3 * std::log2(std::sqrt(edge(bar) * edge(bar + 1)) / 1000);
        const double db = 20 * std::log10(peak + 1e-12) + tilt;
        out[bar] = float(std::clamp((db + 66) / 60, 0.0, 1.0));
    }
}

} // namespace dsp
