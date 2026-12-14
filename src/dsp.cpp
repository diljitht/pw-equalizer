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

Curve::Curve(const std::array<double, kBands> &gains, int interpolation)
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

    if (interpolation == 0) {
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
        return;
    }

    // Modified Akima with quadratically extrapolated end slopes
    std::array<double, N + 3> m{};           // m[i + 2] is the slope of segment i
    for (int i = 0; i < N - 1; i++)
        m[i + 2] = slope(i);
    m[1] = 2 * m[2] - m[3];
    m[0] = 2 * m[1] - m[2];
    m[N + 1] = 2 * m[N] - m[N - 1];
    m[N + 2] = 2 * m[N + 1] - m[N];
    for (int i = 0; i < N; i++) {
        const double mm2 = m[i], mm1 = m[i + 1], mi = m[i + 2], mp1 = m[i + 3];
        const double w1 = std::fabs(mp1 - mi) + std::fabs(mp1 + mi) * 0.5;
        const double w2 = std::fabs(mm1 - mm2) + std::fabs(mm1 + mm2) * 0.5;
        s[i] = (w1 + w2) < DBL_EPSILON ? 0 : (w1 * mm1 + w2 * mi) / (w1 + w2);
    }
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

// High shelf of order 2L, one state variable section per pole pair
static void shelf(double fs, double fc, int order, double gain, Coeffs &c)
{
    if (std::fabs(gain) < 8 * DBL_EPSILON)
        return;
    const double dw = M_PI * (fc / fs - 0.5);
    const double gb = std::pow(10.0, M_SQRT1_2 * gain / 20);
    const double g = std::pow(10.0, gain / 20);
    const double gr = (g * g - gb * gb) / (gb * gb - 1);
    const double ratOrd = std::pow(gr, 1.0 / order);
    const double nt = std::tan(dw), nt2 = nt * nt;
    const double st = std::sin(dw), ct = std::cos(dw);
    const double ratRo = std::pow(gr, 1.0 / (2 * order));
    const double g1 = std::pow(g, 1.0 / order), g2 = std::pow(g, 2.0 / order);
    for (int i = 0; i < order / 2; i++) {
        const double si = std::sin((2 * i + 1) * M_PI / (2.0 * order));
        const double den = nt2 + ratOrd - 2 * ratRo * nt * si;
        c.sections[c.nSections++] = {
            float(2 - 2 * (nt2 - ratOrd) / den),
            float((ratRo * ct) / (ratRo * ct - si * st)),
            float((ratOrd + g2 * nt2 - 2 * g1 * ratRo * nt * si) / den),
            float((ratRo * ct - g1 * si * st) / (ratRo * ct - si * st)),
        };
    }
}

std::unique_ptr<Coeffs> design(const Params &p, double fs)
{
    auto c = std::make_unique<Coeffs>();
    c->master = p.master;
    c->eq = p.eq;
    c->iir = p.filterType > 0;
    c->postGain = float(std::pow(10.0, std::clamp(p.postGain, -15.0, 15.0) / 20));
    c->threshold = float(std::pow(10.0, std::min(p.limThreshold, -0.09) / 20));
    c->release = float(std::exp(-1000.0 / (std::max(p.limRelease, 1.5) * std::round(fs))));

    if (c->iir) {
        const int order = 2 + 2 * std::clamp(p.filterType, 1, 5);
        c->iirGain = float(std::pow(10.0, std::clamp(p.gains[0], -64.0, 64.0) / 20));
        for (int i = 0; i < kBands - 1; i++) {
            const double fc = i ? (kFreqs[i + 1] + kFreqs[i]) * 0.5 : kFreqs[i];
            const double step = std::clamp(p.gains[i + 1], -64.0, 64.0)
                                - std::clamp(p.gains[i], -64.0, 64.0);
            shelf(fs, fc, order, step, *c);
        }
    }

    // The FIR is always built so that switching modes keeps a valid convolver.
    const std::vector<float> ir = minimumPhaseFir(Curve(p.gains, p.interpolation), fs);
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
    float z1[kMaxSections]{}, z2[kMaxSections]{};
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
        for (int i = 0; i < 2; i++) {
            std::copy_n(channels[i].tail, kPart, channels[i].fadeTail);
            if (current->iir != previous->iir || current->nSections != previous->nSections) {
                std::fill_n(channels[i].z1, kMaxSections, 0.f);
                std::fill_n(channels[i].z2, kMaxSections, 0.f);
            }
        }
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

        float x[2] = {in[0][n], in[1][n]};
        float y[2] = {x[0], x[1]};

        for (int i = 0; i < 2; i++)
            channels[i].input.v[kPart + pos] = x[i];

        if (current) {
            const Coeffs &c = *current;
            for (int i = 0; i < 2; i++) {
                Channel &ch = channels[i];
                if (!c.eq)
                    continue;
                if (c.iir) {
                    float v = x[i];
                    for (int s = 0; s < c.nSections; s++) {
                        const Biquad &q = c.sections[s];
                        const float t = v - ch.z1[s] - ch.z2[s];
                        v = q.d0 * t + q.d1 * ch.z1[s] + ch.z2[s];
                        ch.z2[s] += q.c2 * ch.z1[s];
                        ch.z1[s] += q.c1 * t;
                    }
                    y[i] = v * c.iirGain;
                } else {
                    const float *newestSample = &ch.input.v[kPart + pos];
                    float acc = ch.tail[pos];
                    for (int k = 0; k < kPart; k++)
                        acc += c.head[k] * newestSample[-k];
                    if (previous && !previous->iir && previous->eq) {
                        float old = ch.fadeTail[pos];
                        for (int k = 0; k < kPart; k++)
                            old += previous->head[k] * newestSample[-k];
                        const float mix = float(pos + 1) / kPart;
                        acc = old + mix * (acc - old);
                    }
                    y[i] = acc;
                }
            }

            if (c.master) {
                // Post gain and stereo-linked limiter
                const float l = y[0] * c.postGain, r = y[1] * c.postGain;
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

} // namespace dsp
