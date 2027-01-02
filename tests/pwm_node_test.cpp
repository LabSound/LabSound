// pwm_node_test.cpp
//
// CTest coverage for LabSound's two-input PWMNode. Uses LabSound's built-in
// AnalyserNode (RealtimeAnalyser FFT) to verify:
//  1. without a modulator, PWM is a pass-through of the carrier;
//  2. with a modulator, the PWM output carries the characteristic amplitude
//     modulation sidebands at fc +/- fm around the carrier.
#include "LabSound/LabSound.h"
#include "LabSound/core/AnalyserNode.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioDevice.h"
#include "LabSound/core/AudioNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/PWMNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;

namespace {

int g_failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

constexpr int kSampleRate = 48000;
constexpr int kFftSize = 2048;

struct SpectrumResult {
    std::vector<float> db;  // frequencyBinCount() bins
    std::vector<float> timeDomain;
    double peakHz = 0.0;
    double peakDb = -1000.0;
    double atHz(double hz) const {
        const double binHz = double(kSampleRate) / double(kFftSize);
        const int bin = int(std::llround(hz / binHz));
        if (bin < 0 || bin >= int(db.size()))
            return -1000.0;
        return double(db[size_t(bin)]);
    }
};

using SpectrumPtr = std::shared_ptr<SpectrumResult>;

SpectrumPtr RenderPwmSpectrum(bool withModulator, float carrierHz,
                              float carrierAmp, float modHz, float modAmp,
                              int frames = 8192) {
    auto ctx = std::make_shared<AudioContext>(true, false);
    AudioStreamConfig input{};
    AudioStreamConfig output;
    output.device_index = 0;
    output.desired_channels = 1;
    output.desired_samplerate = float(kSampleRate);
    auto dest = std::make_shared<AudioDestinationNode>(
        *ctx, std::make_unique<AudioDevice_Null>(input, output));
    ctx->setDestinationNode(dest);

    auto carrier = std::make_shared<OscillatorNode>(*ctx);
    carrier->setType(SINE);
    carrier->frequency()->setValue(carrierHz);
    carrier->frequency()->resetSmoothedValue();
    carrier->amplitude()->setValue(carrierAmp);
    carrier->amplitude()->resetSmoothedValue();
    carrier->start(0.0f);

    std::shared_ptr<OscillatorNode> modulator;
    if (withModulator) {
        modulator = std::make_shared<OscillatorNode>(*ctx);
        modulator->setType(SINE);
        modulator->frequency()->setValue(modHz);
        modulator->frequency()->resetSmoothedValue();
        modulator->amplitude()->setValue(modAmp);
        modulator->amplitude()->resetSmoothedValue();
        modulator->start(0.0f);
    }

    auto pwm = std::make_shared<PWMNode>(*ctx);
    auto analyser = std::make_shared<AnalyserNode>(*ctx, kFftSize);
    analyser->setSmoothingTimeConstant(0.0);
    analyser->setMinDecibels(-120.0);
    ctx->connect(pwm, carrier, 0, 0);
    if (modulator)
        ctx->connect(pwm, modulator, 1, 0);
    ctx->connect(analyser, pwm, 0, 0);
    ctx->connect(dest, analyser, 0, 0);

    auto scratch = std::make_shared<AudioBus>(1, AudioNode::ProcessingSizeInFrames);
    dest->offlineRender(scratch.get(), frames);

    auto out = std::make_shared<SpectrumResult>();
    out->db.resize(analyser->frequencyBinCount(), -120.0f);
    analyser->getFloatFrequencyData(out->db);
    out->timeDomain.resize(kFftSize);
    analyser->getFloatTimeDomainData(out->timeDomain);
    int peakBin = 0;
    for (int i = 1; i < int(out->db.size()); ++i) {
        if (out->db[size_t(i)] > out->db[size_t(peakBin)])
            peakBin = i;
    }
    out->peakDb = out->db[size_t(peakBin)];
    out->peakHz = double(peakBin) * double(kSampleRate) / double(kFftSize);

    // Keep nodes alive until after offlineRender and analysis.
    if (modulator) (void)modulator;
    return out;
}

}  // namespace

int main() {
    // 1) No modulator: PWM passes the carrier through unchanged.
    const float carrierHz = 2000.0f;
    const float carrierAmp = 0.6f;
    const float modHz = 200.0f;
    const float modAmp = 0.5f;
    SpectrumPtr carrierOnly =
        RenderPwmSpectrum(false, carrierHz, carrierAmp, modHz, modAmp);
    const double binHz = double(kSampleRate) / double(kFftSize);
    check(carrierOnly->db.size() == size_t(kFftSize / 2),
          "AnalyserNode frequency bin count is fftSize/2");
    check(std::fabs(carrierOnly->peakHz - carrierHz) <= binHz,
          "pass-through peak is at carrier frequency");
    check(carrierOnly->peakDb > -60.0,
          "pass-through carrier peak is audible");
    check(carrierOnly->atHz(carrierHz - modHz) < -80.0 &&
              carrierOnly->atHz(carrierHz + modHz) < -80.0,
          "pass-through has no modulation sidebands");
    // Time-domain pass-through: RMS of a 0.6 amplitude sine is ~0.424.
    double passRms = 0.0;
    for (float s : carrierOnly->timeDomain)
        passRms += double(s) * double(s);
    passRms = std::sqrt(passRms / double(carrierOnly->timeDomain.size()));
    check(std::fabs(passRms - double(carrierAmp) / std::sqrt(2.0)) < 0.02,
          "pass-through time-domain RMS matches carrier");

    // 2) With modulator: comparator PWM produces a strong carrier peak plus
    // symmetric sidebands at fc +/- fm (the modulation signature).
    SpectrumPtr modulated =
        RenderPwmSpectrum(true, carrierHz, carrierAmp, modHz, modAmp);
    check(std::fabs(modulated->peakHz - carrierHz) <= binHz,
          "modulated PWM peak remains near carrier");
    check(modulated->peakDb > -30.0,
          "modulated PWM carrier peak is strong");
    const double upper = modulated->atHz(carrierHz + modHz);
    const double lower = modulated->atHz(carrierHz - modHz);
    std::printf("PWM spectrum: carrier peak=%.2f Hz %.2f dB; "
                "fc+fm=%.2f dB; fc-fm=%.2f dB; pass-through sidebands %.2f/%.2f dB\n",
                modulated->peakHz, modulated->peakDb, upper, lower,
                carrierOnly->atHz(carrierHz + modHz),
                carrierOnly->atHz(carrierHz - modHz));
    // Compare relative to the carrier peak: Analyser FFT backends (Accelerate
    // vs kissfft) differ in absolute dB scaling, so only the relative
    // sideband-to-carrier signature is portable.
    check(upper > modulated->peakDb - 55.0 && lower > modulated->peakDb - 55.0,
          "PWM modulation sidebands present at fc +/- fm");
    check(upper > carrierOnly->atHz(carrierHz + modHz) + 20.0 &&
              lower > carrierOnly->atHz(carrierHz - modHz) + 20.0,
          "PWM sidebands exceed pass-through leakage by >20 dB");
    check(std::fabs(upper - lower) < 12.0,
          "PWM sidebands are reasonably symmetric");

    // Compare the modulated spectrum's sideband-to-carrier ratio as the
    // primary modulation signature (should be clearly above the analyzer
    // floor and well above the pass-through control).
    const double sidebandRatioDb = std::max(upper, lower) - modulated->peakDb;
    check(sidebandRatioDb > -45.0 && sidebandRatioDb < 0.0,
          "PWM sideband/carrier ratio is a measurable modulation signature");

    if (g_failures == 0) {
        std::printf("pwm_node_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "pwm_node_test: %d failure(s)\n", g_failures);
    return 1;
}
