// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/dsp.h"
#include "../src/presets.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static int failures = 0;

static void check(bool ok, const char *what, double value)
{
    std::printf("%-4s %s (%g)\n", ok ? "ok" : "FAIL", what, value);
    failures += !ok;
}

static double magnitudeDb(const std::vector<float> &h, double f, double fs)
{
    std::complex<double> sum = 0;
    for (size_t n = 0; n < h.size(); n++)
        sum += double(h[n]) * std::polar(1.0, -2 * M_PI * f * double(n) / fs);
    return 20 * std::log10(std::abs(sum));
}

// Feed stereo audio through the processor in random block sizes
static std::vector<float> run(dsp::Processor &p, const std::vector<float> &in)
{
    std::vector<float> l(in.size()), r(in.size());
    std::mt19937 rng(7);
    for (size_t at = 0; at < in.size();) {
        const size_t n = std::min<size_t>(1 + rng() % 1500, in.size() - at);
        const float *src[2] = {&in[at], &in[at]};
        float *dst[2] = {&l[at], &r[at]};
        p.process(src, dst, n);
        at += n;
    }
    return l;
}

int main()
{
    const double fs = 48000;
    dsp::Params params;
    for (const auto &preset : kBuiltinPresets)
        if (std::string(preset.name) == "Movie")
            params.gains = preset.gains;

    // Filters follow the slider values at the band frequencies
    const auto fir = dsp::minimumPhaseFir(dsp::Curve(params.gains), fs);
    double worst = 0;
    for (int i = 0; i < dsp::kBands; i++)
        worst = std::max(worst, std::fabs(magnitudeDb(fir, dsp::kFreqs[i], fs) - params.gains[i]));
    check(worst < 0.5, "FIR response error at band centres, dB", worst);

    // Partitioned convolution equals direct convolution (low level: limiter idle)
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> noise(-0.02f, 0.02f);
    std::vector<float> in(40000);
    for (auto &x : in)
        x = noise(rng);

    dsp::Processor processor;
    processor.publish(dsp::design(params, fs));
    const auto out = run(processor, in);
    double error = 0;
    for (size_t n = 0; n < in.size(); n++) {
        double direct = 0;
        for (size_t k = 0; k <= n && k < fir.size(); k++)
            direct += double(fir[k]) * in[n - k];
        error = std::max(error, std::fabs(direct - out[n]));
    }
    check(error < 1e-5, "partitioned vs direct convolution, max error", error);

    // Limiter holds loud material under the ceiling
    std::vector<float> loud(48000);
    for (size_t n = 0; n < loud.size(); n++)
        loud[n] = float(0.9 * std::sin(2 * M_PI * 160 * n / fs));
    {
        dsp::Processor proc;
        proc.publish(dsp::design(params, fs));
        float peak = 0;
        bool finite = true;
        for (float y : run(proc, loud)) {
            peak = std::max(peak, std::fabs(y));
            finite = finite && std::isfinite(y);
        }
        check(finite && peak <= std::pow(10.0, -0.09 / 20) + 1e-5 && peak > 0.9,
              "limited peak", peak);
    }

    // Master off is a bit exact bypass
    dsp::Params off = params;
    off.master = false;
    dsp::Processor bypass;
    bypass.publish(dsp::design(off, fs));
    check(run(bypass, loud) == loud, "bypass is bit exact", 0);

    // Changing settings mid-stream does not click
    dsp::Params flat;
    dsp::Processor switching;
    switching.publish(dsp::design(flat, fs));
    std::vector<float> tone(24000), heard;
    for (size_t n = 0; n < tone.size(); n++)
        tone[n] = float(0.1 * std::sin(2 * M_PI * 1000 * n / fs));
    for (size_t at = 0; at < tone.size(); at += 480) {
        if (at == 12000)
            switching.publish(dsp::design(params, fs));
        std::vector<float> a(480), b(480);
        const float *src[2] = {&tone[at], &tone[at]};
        float *dst[2] = {a.data(), b.data()};
        switching.process(src, dst, 480);
        heard.insert(heard.end(), a.begin(), a.end());
    }
    double step = 0;
    for (size_t n = 1; n < heard.size(); n++)
        step = std::max(step, std::fabs(double(heard[n]) - heard[n - 1]));
    // a clean 1 kHz sine at +5 dB moves at most 0.0233 per sample
    check(step < 0.03, "largest sample step across a preset change", step);

    // A broken sample does not stay in the filter or the limiter
    std::vector<float> broken(48000, 0.1f);
    broken[100] = INFINITY;
    broken[200] = NAN;
    dsp::Processor hardened;
    hardened.publish(dsp::design(params, fs));
    const auto after = run(hardened, broken);
    check(std::all_of(after.begin(), after.end(), [](float y) { return std::isfinite(y); })
              && std::fabs(after.back()) > 0.01, "recovers from infinite and NaN input", after.back());

    // After reset() nothing of the earlier audio comes back out
    switching.reset();
    const std::vector<float> silence(2000, 0.f);
    check(run(switching, silence) == silence, "no leftover audio after reset", 0);

    return failures ? 1 : 0;
}
