// oscillator_node_oracle_test.cpp
//
// Oracle/unit tests for OscillatorNode (Oscillator_1_0), now a thin
// compatibility subclass of PolyBLEPNode:
//  - subclass/setting/type mapping equivalence with PolyBLEPNode waveforms,
//    including FAST_SINE -> SINE and SAWTOOTH -> RAMP;
//  - OscillatorType names/defaults/params/settings and NONE/custom-without-wave silence;
//  - band-limited waveform laws (fundamental/RMS/peak) and alias reduction
//    versus naive square/sawtooth;
//  - frequency/detune/amplitude/bias laws and extreme finite values;
//  - output -> frequency AudioParam FM with Bessel sideband expectation;
//  - start(when) timing, stop/restart, phase/frequency accuracy;
//  - bounded/no-NaN behavior.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/PolyBLEPNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;

class OscillatorOracleFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(type);
        osc.frequency()->setValue(frequency);
        osc.frequency()->resetSmoothedValue();
        osc.detune()->setValue(detune);
        osc.detune()->resetSmoothedValue();
        osc.amplitude()->setValue(amplitude);
        osc.amplitude()->resetSmoothedValue();
        osc.bias()->setValue(bias);
        osc.bias()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<OscillatorNode &>(node).start(startWhen);
    }

    OscillatorType type = SINE;
    float frequency = 440.0f;
    float detune = 0.0f;
    float amplitude = 0.5f;
    float bias = 0.0f;
    float startWhen = 0.0f;
    bool autoStart = true;
};

double MeanOf(const CapturedAudio & audio, int channel = 0)
{
    const float * data = audio.channelData(channel);
    double sum = 0.0;
    for (int i = 0; i < audio.frames && data; ++i)
        sum += data[i];
    return audio.frames > 0 ? sum / double(audio.frames) : 0.0;
}

double MaxAbsErrorAnalyticSine(const CapturedAudio & audio,
                               double hz,
                               double amp,
                               int sampleRate)
{
    const float * data = audio.channelData(0);
    const double omega = 2.0 * kPi * hz / double(sampleRate);
    double maxErr = 0.0;
    for (int i = 0; i < audio.frames && data; ++i)
    {
        const double expected = amp * std::sin(omega * double(i));
        maxErr = std::max(maxErr, std::fabs(double(data[i]) - expected));
    }
    return maxErr;
}

double PeakInRange(const CapturedAudio & audio, int begin, int end)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    double peak = 0.0;
    const float * data = audio.channelData(0);
    for (int i = start; i < stop && data; ++i)
        peak = std::max(peak, double(std::fabs(data[i])));
    return peak;
}

double BesselJ0(double x)
{
    double sum = 0.0, term = 1.0;
    for (int k = 0; k < 40; ++k)
    {
        if (k > 0)
        {
            const double t = x * 0.5 / double(k);
            term *= -t * t;
        }
        sum += term;
    }
    return sum;
}

double BesselJ1(double x)
{
    double sum = 0.0;
    double term = x * 0.5;
    for (int k = 0; k < 40; ++k)
    {
        if (k > 0)
        {
            const double t = x * 0.5 / double(k);
            term *= -t * t * double(k) / double(k + 1);
        }
        sum += term;
    }
    return sum;
}

static_assert(std::is_base_of<PolyBLEPNode, OscillatorNode>::value,
              "OscillatorNode must remain a PolyBLEPNode subclass");

class PolyBlepReferenceFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "PolyBLEP"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<PolyBLEPNode &>(node);
        osc.setType(type);
        osc.frequency()->setValue(frequency);
        osc.frequency()->resetSmoothedValue();
        osc.detune()->setValue(detune);
        osc.detune()->resetSmoothedValue();
        osc.amplitude()->setValue(amplitude);
        osc.amplitude()->resetSmoothedValue();
        osc.bias()->setValue(bias);
        osc.bias()->resetSmoothedValue();
    }
    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<PolyBLEPNode &>(node).start(0.0f);
    }

    PolyBLEPType type = PolyBLEPType::SINE;
    float frequency = 440.0f;
    float detune = 0.0f;
    float amplitude = 0.5f;
    float bias = 0.0f;
    bool autoStart = true;
};

PolyBLEPType ExpectedPolyBlepType(OscillatorType type)
{
    switch (type)
    {
    case SINE:
    case FAST_SINE:
        return PolyBLEPType::SINE;
    case SQUARE:
        return PolyBLEPType::SQUARE;
    case SAWTOOTH:
        return PolyBLEPType::RAMP;
    case FALLING_SAWTOOTH:
        return PolyBLEPType::FALLING_SAWTOOTH;
    case TRIANGLE:
        return PolyBLEPType::TRIANGLE;
    default:
        return PolyBLEPType::SINE;
    }
}

std::vector<float> NaiveAliasReference(OscillatorType type, double hz, double amp,
                                       int frames, int sr)
{
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    const double dt = hz / double(sr);
    double phase = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        double y = 0.0;
        if (type == SQUARE)
            y = (phase < 0.5) ? 1.0 : -1.0;
        else
            y = 1.0 - 2.0 * phase;
        out[static_cast<size_t>(i)] = static_cast<float>(amp * y);
        phase += dt;
        phase -= std::floor(phase);
    }
    return out;
}

class FmFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Oscillator"; }
    void createDefaultInputs(AudioNode &) override {}
    void pinDefaults(AudioNode & node) override
    {
        auto & car = static_cast<OscillatorNode &>(node);
        car.setType(SINE);
        car.frequency()->setValue(fc);
        car.frequency()->resetSmoothedValue();
        car.amplitude()->setValue(0.5f);
        car.amplitude()->resetSmoothedValue();
        car.start(0.0f);
        modulator = std::make_shared<OscillatorNode>(context());
        modulator->setType(SINE);
        modulator->frequency()->setValue(fm);
        modulator->frequency()->resetSmoothedValue();
        modulator->amplitude()->setValue(deviation);
        modulator->amplitude()->resetSmoothedValue();
        modulator->start(0.0f);
        context().connectParam(car.frequency(), modulator, 0);
    }
    void teardownGraph() override { modulator.reset(); }
    float fc = 480.0f * 48000.0f / 16384.0f;
    float fm = 32.0f * 48000.0f / 16384.0f;
    float deviation = 32.0f * 0.5f * 48000.0f / 16384.0f;
    std::shared_ptr<OscillatorNode> modulator;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Sine waveform analytic reference + tone laws.
    {
        OscillatorOracleFixture fixture;
        fixture.type = SINE;
        fixture.frequency = 1000.0f;
        fixture.amplitude = 0.5f;
        fixture.expect(fixture.setUp(), "sine oracle sets up");
        fixture.render(2048);
        fixture.expectCapturedFinite("sine finite");
        fixture.expect(MaxAbsErrorAnalyticSine(fixture.captured(), 1000.0, 0.5, 48000) < 0.01,
                       "sine matches analytic sine reference");
        fixture.expectCapturedPeakNear(0.5, 0.01, 0, "sine amplitude 0.5");
        fixture.expectCapturedRmsNear(0.5 / std::sqrt(2.0), 0.01, 0, "sine RMS");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // FastSine must be a full bipolar sine approximation (regression for the
    // phase-wrap that previously produced a unipolar hump).
    {
        OscillatorOracleFixture fixture;
        fixture.type = FAST_SINE;
        fixture.frequency = 440.0f;
        fixture.amplitude = 0.5f;
        fixture.expect(fixture.setUp(), "fast-sine oracle sets up");
        fixture.render(4096);
        fixture.expectCapturedFinite("fast-sine finite");
        fixture.expect(std::fabs(MeanOf(fixture.captured())) < 0.01,
                       "fast-sine is zero-mean bipolar");
        fixture.expect(MaxAbsErrorAnalyticSine(fixture.captured(), 440.0, 0.5, 48000) < 0.02,
                       "fast-sine approximates sine waveform");
        fixture.expectCapturedPeakNear(0.5, 0.02, 0, "fast-sine amplitude");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Square / Sawtooth / Falling Sawtooth / Triangle waveform laws.
    {
        OscillatorOracleFixture square;
        square.type = SQUARE;
        square.frequency = 1000.0f;
        square.amplitude = 0.5f;
        square.expect(square.setUp(), "square oracle sets up");
        square.render(4800);
        square.expectCapturedFinite("square finite");
        square.expectCapturedRmsNear(0.5, 0.03, 0, "square RMS ~ amplitude");
        square.expect(square.capturedPeak(0) <= 0.501 &&
                          square.capturedPeak(0) > 0.4,
                      "square peak bounded by band-limited amplitude");
        const float * sq = square.captured().channelData(0);
        const ToneMeasurement sqTone = MeasureTone(sq, 4800, 48000, 8192);
        square.expect(CheckToneFrequency(sqTone, 1000.0).passed, "square fundamental frequency");
        square.expect(CheckToneAmplitude(sqTone, 4.0 * 0.5 / kPi).passed,
                      "square fundamental amplitude 4A/pi");
        square.tearDown();
        totalFailures += square.failures();

        OscillatorOracleFixture saw;
        saw.type = SAWTOOTH;
        saw.frequency = 1000.0f;
        saw.amplitude = 0.5f;
        saw.expect(saw.setUp(), "saw oracle sets up");
        saw.render(4800);
        saw.expectCapturedFinite("saw finite");
        saw.expect(std::fabs(MeanOf(saw.captured())) < 0.02, "sawtooth zero mean");
        saw.expectCapturedRmsNear(0.5 / std::sqrt(3.0), 0.02, 0, "sawtooth RMS A/sqrt(3)");
        saw.expect(saw.capturedPeak(0) <= 0.501 && saw.capturedPeak(0) > 0.45,
                   "sawtooth peak bounded by band-limited amplitude");
        const ToneMeasurement sawTone =
            MeasureTone(saw.captured().channelData(0), 4800, 48000, 8192);
        saw.expect(CheckToneAmplitude(sawTone, 2.0 * 0.5 / kPi).passed,
                   "sawtooth fundamental amplitude 2A/pi");
        saw.tearDown();
        totalFailures += saw.failures();

        OscillatorOracleFixture falling;
        falling.type = FALLING_SAWTOOTH;
        falling.frequency = 1000.0f;
        falling.amplitude = 0.5f;
        falling.expect(falling.setUp(), "falling saw oracle sets up");
        falling.render(4800);
        falling.expectCapturedFinite("falling saw finite");
        falling.expect(std::fabs(MeanOf(falling.captured()) - (-0.5)) < 0.02,
                       "falling sawtooth mean is -amplitude");
        falling.expect(falling.capturedPeak(0) <= 1.01 &&
                           falling.capturedPeak(0) > 0.95,
                       "falling sawtooth spans 0 to -2A");
        falling.tearDown();
        totalFailures += falling.failures();

        OscillatorOracleFixture tri;
        tri.type = TRIANGLE;
        tri.frequency = 1000.0f;
        tri.amplitude = 0.5f;
        tri.expect(tri.setUp(), "triangle oracle sets up");
        tri.render(4800);
        tri.expectCapturedFinite("triangle finite");
        tri.expect(std::fabs(MeanOf(tri.captured())) < 0.01, "triangle zero mean");
        tri.expectCapturedRmsNear(0.5 / std::sqrt(3.0), 0.02, 0, "triangle RMS A/sqrt(3)");
        tri.expect(tri.capturedPeak(0) <= 0.501 && tri.capturedPeak(0) > 0.45,
                   "triangle peak bounded by band-limited amplitude");
        const ToneMeasurement triTone =
            MeasureTone(tri.captured().channelData(0), 4800, 48000, 8192);
        tri.expect(CheckToneAmplitude(triTone, 8.0 * 0.5 / (kPi * kPi)).passed,
                   "triangle fundamental amplitude 8A/pi^2");
        tri.tearDown();
        totalFailures += tri.failures();
    }

    // Oscillator-specific unit contract: every built-in OscillatorType renders
    // through the expected PolyBLEPNode waveform (including FAST_SINE -> SINE
    // and SAWTOOTH -> RAMP), with identical samples for the same parameters.
    {
        const OscillatorType types[] = {
            SINE, FAST_SINE, SQUARE, SAWTOOTH, FALLING_SAWTOOTH, TRIANGLE};
        for (OscillatorType type : types)
        {
            const std::string label = "type mapping " + std::to_string(int(type));
            OscillatorOracleFixture osc;
            osc.type = type;
            osc.frequency = 440.0f;
            osc.detune = 37.0f;
            osc.amplitude = 0.4f;
            osc.bias = -0.05f;
            osc.expect(osc.setUp(), label + " oscillator sets up");
            osc.render(1024);
            osc.expectCapturedFinite(label + " oscillator finite");

            PolyBlepReferenceFixture ref;
            ref.type = ExpectedPolyBlepType(type);
            ref.frequency = osc.frequency;
            ref.detune = osc.detune;
            ref.amplitude = osc.amplitude;
            ref.bias = osc.bias;
            ref.expect(ref.setUp(), label + " PolyBLEP reference sets up");
            ref.render(1024);
            ref.expectCapturedFinite(label + " PolyBLEP reference finite");

            const float * a = osc.captured().channelData(0);
            const float * b = ref.captured().channelData(0);
            double maxErr = 0.0;
            for (int n = 0; n < 1024 && a && b; ++n)
                maxErr = std::max(maxErr, std::fabs(double(a[n]) - double(b[n])));
            osc.expect(maxErr < 1e-6,
                       label + " matches mapped PolyBLEP output (err=" +
                           std::to_string(maxErr) + ")");
            osc.tearDown();
            ref.tearDown();
            totalFailures += osc.failures();
            totalFailures += ref.failures();
        }
    }

    // Band-limited square and sawtooth reduce alias peaks relative to naive
    // ideal waveforms (issue #195 regression).
    {
        const int frames = 16384;
        const int fftSize = 16384;
        const double hz = 5000.0;
        const double amp = 0.5;
        for (OscillatorType type : {SQUARE, SAWTOOTH})
        {
            OscillatorOracleFixture fixture;
            fixture.type = type;
            fixture.frequency = float(hz);
            fixture.amplitude = float(amp);
            const std::string label =
                type == SQUARE ? "square" : "sawtooth";
            fixture.expect(fixture.setUp(), label + " alias fixture sets up");
            fixture.render(frames);
            const std::vector<float> naive =
                NaiveAliasReference(type, hz, amp, frames, 48000);
            const AliasResult blepAlias = MeasureAlias(
                fixture.captured().channelData(0), frames, 48000, hz, 10, fftSize);
            const AliasResult naiveAlias =
                MeasureAlias(naive.data(), frames, 48000, hz, 10, fftSize);
            fixture.expect(blepAlias.valid && naiveAlias.valid,
                           label + " alias measurements valid");
            fixture.expect(blepAlias.aliasPeakDbRelative <
                               naiveAlias.aliasPeakDbRelative - 3.0,
                           label + " Oscillator band-limits aliasing (blep=" +
                               std::to_string(blepAlias.aliasPeakDbRelative) +
                               " naive=" + std::to_string(naiveAlias.aliasPeakDbRelative) +
                               ")");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // NONE and CUSTOM without an attached PeriodicWave render finite silence.
    for (OscillatorType type : {OSCILLATOR_NONE, CUSTOM})
    {
        OscillatorOracleFixture fixture;
        fixture.type = type;
        fixture.expect(fixture.setUp(), "silent oscillator type sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("silent oscillator finite");
        fixture.expectCapturedSilent(1e-7, "silent oscillator type is silent");
        fixture.expect(fixture.capturedPeak(0) <= 1.0, "silent oscillator bounded");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Frequency/detune/amplitude/bias laws.
    {
        OscillatorOracleFixture fUp;
        fUp.frequency = 440.0f;
        fUp.detune = 1200.0f;
        fUp.expect(fUp.setUp(), "detune +1200 sets up");
        fUp.render(4800);
        const ToneMeasurement up =
            MeasureTone(fUp.captured().channelData(0), 4800, 48000, 8192);
        fUp.expect(CheckToneFrequency(up, 880.0).passed, "+1200 cents doubles frequency");
        fUp.tearDown();
        totalFailures += fUp.failures();

        OscillatorOracleFixture fDown;
        fDown.frequency = 440.0f;
        fDown.detune = -1200.0f;
        fDown.expect(fDown.setUp(), "detune -1200 sets up");
        fDown.render(4800);
        const ToneMeasurement down =
            MeasureTone(fDown.captured().channelData(0), 4800, 48000, 8192);
        fDown.expect(CheckToneFrequency(down, 220.0).passed, "-1200 cents halves frequency");
        fDown.tearDown();
        totalFailures += fDown.failures();

        OscillatorOracleFixture ampBias;
        ampBias.frequency = 1000.0f;
        ampBias.amplitude = 0.25f;
        ampBias.bias = 0.25f;
        ampBias.expect(ampBias.setUp(), "bias fixture sets up");
        ampBias.render(4800);
        ampBias.expectCapturedFinite("bias finite");
        // Bias offsets signal; AC RMS still A/sqrt(2) and mean equals bias.
        const double biasMean = MeanOf(ampBias.captured());
        ampBias.expect(std::fabs(biasMean - 0.25) < 0.01,
                       "bias adds expected DC offset");
        const double expectedRms = std::sqrt(0.25 * 0.25 + (0.25 * 0.25) / 2.0);
        ampBias.expectCapturedRmsNear(expectedRms, 0.02, 0, "amplitude+bias RMS law");
        std::vector<float> centered(ampBias.captured().channels[0].size());
        for (size_t i = 0; i < centered.size(); ++i)
            centered[i] = ampBias.captured().channels[0][i] - static_cast<float>(biasMean);
        const ToneMeasurement ab = MeasureTone(centered, 48000, 8192);
        ampBias.expect(ab.valid && std::fabs(ab.frequencyHz - 1000.0) < 1.0,
                       "amplitude/bias preserve frequency: got " +
                           std::to_string(ab.frequencyHz));
        ampBias.tearDown();
        totalFailures += ampBias.failures();

        OscillatorOracleFixture zeroFreq;
        zeroFreq.frequency = 0.0f;
        zeroFreq.amplitude = 0.5f;
        zeroFreq.bias = 0.25f;
        zeroFreq.expect(zeroFreq.setUp(), "zero-frequency oscillator sets up");
        zeroFreq.render(512);
        zeroFreq.expectCapturedFinite("zero-frequency finite");
        zeroFreq.expectCapturedPeakNear(0.25, 1e-3, 0, "zero frequency equals bias");
        zeroFreq.tearDown();
        totalFailures += zeroFreq.failures();

        OscillatorOracleFixture extreme;
        extreme.frequency = 1.0e9f;
        extreme.detune = 4800.0f;
        extreme.amplitude = 100000.0f;
        extreme.bias = 100000.0f;
        extreme.expect(extreme.setUp(), "extreme oscillator sets up");
        extreme.render(512);
        extreme.expectCapturedFinite("extreme oscillator finite");
        extreme.tearDown();
        totalFailures += extreme.failures();
    }

    // Output -> frequency AudioParam FM: fc +/- fm sidebands with Bessel ratio.
    {
        const int fftSize = 16384;
        FmFixture fmFixture;
        fmFixture.expect(fmFixture.setUp(), "FM oracle sets up");
        fmFixture.render(fftSize);
        fmFixture.expectCapturedFinite("FM finite");
        const Spectrum spectrum =
            ComputeSpectrum(fmFixture.captured().channelData(0), fftSize, 48000,
                            fftSize, WindowType::Hann);
        const double fc = double(fmFixture.fc);
        const double fm = double(fmFixture.fm);
        const double beta = double(fmFixture.deviation) / fm;
        const double expectedRatio = 20.0 * std::log10(std::fabs(BesselJ1(beta) / BesselJ0(beta)));
        const double carDb = SpectrumMagnitudeDbAtHz(spectrum, fc);
        const double upDb = SpectrumMagnitudeDbAtHz(spectrum, fc + fm);
        const double downDb = SpectrumMagnitudeDbAtHz(spectrum, fc - fm);
        fmFixture.expect(std::fabs((upDb - carDb) - expectedRatio) < 3.0,
                         "FM upper sideband matches Bessel J1/J0 ratio");
        fmFixture.expect(std::fabs((downDb - carDb) - expectedRatio) < 3.0,
                         "FM lower sideband matches Bessel J1/J0 ratio");
        fmFixture.tearDown();
        totalFailures += fmFixture.failures();
    }

    // Start(when) timing, stop/restart, and phase/frequency accuracy.
    {
        OscillatorOracleFixture delayed;
        delayed.frequency = 440.0f;
        delayed.amplitude = 0.5f;
        delayed.startWhen = 0.05f;  // frame 2400 at 48 kHz
        delayed.expect(delayed.setUp(), "delayed-start oscillator sets up");
        delayed.render(4800);
        delayed.expectCapturedFinite("delayed-start finite");
        delayed.expect(PeakInRange(delayed.captured(), 0, 2300) < 1e-7,
                       "start(when) keeps output silent before scheduled start");
        delayed.expect(PeakInRange(delayed.captured(), 2500, 4800) > 0.2,
                       "start(when) produces audio after scheduled start");
        delayed.tearDown();
        totalFailures += delayed.failures();

        OscillatorOracleFixture lifecycle;
        lifecycle.frequency = 1000.0f;
        lifecycle.amplitude = 0.5f;
        lifecycle.expect(lifecycle.setUp(), "oscillator lifecycle sets up");
        lifecycle.render(512);
        lifecycle.expectCapturedAudible(1e-3, "oscillator initial audible");
        auto * osc = lifecycle.nodeAs<OscillatorNode>();
        if (osc)
        {
            lifecycle.resetCapture();
            osc->stop(0.0f);
            lifecycle.render(512);
            lifecycle.expectCapturedSilent(1e-7, "oscillator stop silence");
            osc->start(0.0f);
            lifecycle.resetCapture();
            lifecycle.render(512);
            lifecycle.expectCapturedAudible(1e-3, "oscillator restart after stop audible");
            const ToneMeasurement tone = MeasureTone(
                lifecycle.captured().channelData(0), 512, 48000, 4096);
            lifecycle.expect(CheckToneFrequency(tone, 1000.0).passed,
                             "restarted oscillator retains frequency accuracy");
        }
        lifecycle.tearDown();
        totalFailures += lifecycle.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("oscillator_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "oscillator_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
