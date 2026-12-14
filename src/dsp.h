// SPDX-License-Identifier: GPL-3.0-or-later
// Equalizer DSP ported from JamesDSP (libjamesdsp, (c) James Fung and contributors).
#pragma once

#include <array>
#include <atomic>
#include <complex>
#include <memory>
#include <vector>

namespace dsp {

constexpr int kBands = 15;
constexpr std::array<double, kBands> kFreqs = {25,   40,   63,   100,  160,  250,   400,  630,
                                               1000, 1600, 2500, 4000, 6300, 10000, 16000};
constexpr int kTaps = 8192;                  // FIR length, as in JamesDSP
constexpr int kPart = 128;                   // convolution partition size
constexpr int kParts = kTaps / kPart;
constexpr int kBins = kPart + 1;
constexpr int kMaxSections = (kBands - 1) * 6;

struct Params {
    bool master = true;                      // off: untouched passthrough
    bool eq = true;
    int filterType = 0;                      // 0: minimum phase FIR, 1..5: IIR order 4..12
    int interpolation = 0;                   // 0: PCHIP, 1: modified Akima
    std::array<double, kBands> gains{};      // dB
    double limThreshold = -0.09;             // dBFS
    double limRelease = 60;                  // ms
    double postGain = 0;                     // dB
};

// Interpolated EQ target curve, exactly as JamesDSP builds it.
class Curve {
public:
    Curve(const std::array<double, kBands> &gains, int interpolation);
    double at(double freq) const;            // dB

private:
    static constexpr int N = kBands + 2;
    std::array<double, N> x{}, y{}, s{};
};

std::vector<float> minimumPhaseFir(const Curve &curve, double sampleRate);

struct Biquad { float c1, c2, d0, d1; };

// Immutable filter description, built off the audio thread.
struct Coeffs {
    bool master = true, eq = true, iir = false;
    // FIR: direct-form head plus spectra of the remaining partitions
    std::array<float, kPart> head{};
    std::vector<std::complex<float>> tail;   // (kParts - 1) * kBins
    // IIR
    std::array<Biquad, kMaxSections> sections{};
    int nSections = 0;
    float iirGain = 1;
    float postGain = 1, threshold = 1, release = 0;
};

std::unique_ptr<Coeffs> design(const Params &params, double sampleRate);

// Real-time stereo processor. publish() and collect() belong to one control
// thread, process() to the audio thread.
class Processor {
public:
    Processor();
    ~Processor();
    Processor(const Processor &) = delete;

    void publish(std::unique_ptr<Coeffs> next);
    void collect();
    // Forget past audio, so it cannot leak into the next stream. Any thread.
    void reset() { flush = true; }
    void process(const float *const in[2], float *const out[2], size_t frames);

private:
    struct Channel;
    void adopt();
    void retire(const Coeffs *c);
    void finishBlock();
    void tailBlock(Channel &ch, const Coeffs &c, float *dst);

    std::atomic<const Coeffs *> pending{nullptr};
    std::atomic<bool> flush{false};
    std::array<std::atomic<const Coeffs *>, 4> retired{};
    const Coeffs *current = nullptr;
    const Coeffs *previous = nullptr;        // crossfading away from this one
    std::unique_ptr<Channel[]> channels;
    int pos = 0;                             // position inside the partition
    int newest = 0;                          // newest input spectrum
    float envelope = 0;                      // limiter state
};

} // namespace dsp
