// polyblep_node_oracle_test.cpp
//
// Independent oracle tests for PolyBLEPNode (PolyBLEP_1_0):
//  - independent mathematical reference for all PolyBLEP waveform types
//    (triangle/square/rectangle/saw/ramp/modified/rectified/pulse/trapezoid);
//  - frequency/detune/amplitude laws, sample-accurate automation, audio-rate
//    frequency modulation through a Gain chain, and edge frequencies/sample
//    rates;
//  - alias reduction vs naive saw/square references (existing FFT helpers);
//  - delayed start offset handling, start/stop/restart and bounded/no-NaN
//    behavior.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/PolyBLEPNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;
constexpr double kPulseWidth = 0.5;

double Wrap01(double x) { return x - std::floor(x); }
double Blep(double t, double dt)
{
    if (t < dt)
        return -std::pow(t / dt - 1.0, 2.0);
    if (t > 1.0 - dt)
        return std::pow((t - 1.0) / dt + 1.0, 2.0);
    return 0.0;
}
double Blamp(double t, double dt)
{
    if (t < dt)
    {
        t = t / dt - 1.0;
        return -1.0 / 3.0 * t * t * t;
    }
    if (t > 1.0 - dt)
    {
        t = (t - 1.0) / dt + 1.0;
        return 1.0 / 3.0 * t * t * t;
    }
    return 0.0;
}

// Independent test-side implementation of the named waveform laws.
double ReferencePolyBlep(PolyBLEPType type, double t, double dt, double amplitude)
{
    const double pw = kPulseWidth;
    switch (type)
    {
    case PolyBLEPType::TRIANGLE:
    {
        const double t1 = Wrap01(t + 0.25);
        const double t2 = Wrap01(t + 0.75);
        double y = t * 4.0;
        if (y >= 3.0)
            y -= 4.0;
        else if (y > 1.0)
            y = 2.0 - y;
        y += 4.0 * dt * (Blamp(t1, dt) - Blamp(t2, dt));
        return amplitude * y;
    }
    case PolyBLEPType::SQUARE:
    {
        const double t2 = Wrap01(t + 0.5);
        double y = (t < 0.5) ? 1.0 : -1.0;
        y += Blep(t, dt) - Blep(t2, dt);
        return amplitude * y;
    }
    case PolyBLEPType::RECTANGLE:
    {
        const double t2 = Wrap01(t + 1.0 - pw);
        double y = -2.0 * pw;
        if (t < pw)
            y += 2.0;
        y += Blep(t, dt) - Blep(t2, dt);
        return amplitude * y;
    }
    case PolyBLEPType::SAWTOOTH:
    {
        const double tt = Wrap01(t + 0.5);
        double y = 2.0 * tt - 1.0;
        y -= Blep(tt, dt);
        return amplitude * y;
    }
    case PolyBLEPType::RAMP:
    {
        const double tt = Wrap01(t);
        double y = 1.0 - 2.0 * tt;
        y += Blep(tt, dt);
        return amplitude * y;
    }
    case PolyBLEPType::MODIFIED_TRIANGLE:
    {
        const double t1 = Wrap01(t + 0.5 * pw);
        const double t2 = Wrap01(t + 1.0 - 0.5 * pw);
        double y = t * 2.0;
        if (y >= 2.0 - pw)
            y = (y - 2.0) / pw;
        else if (y >= pw)
            y = 1.0 - (y - pw) / (1.0 - pw);
        else
            y /= pw;
        y += dt / (pw - pw * pw) * (Blamp(t1, dt) - Blamp(t2, dt));
        return amplitude * y;
    }
    case PolyBLEPType::MODIFIED_SQUARE:
    {
        double t1 = Wrap01(t + 0.875 + 0.25 * (pw - 0.5));
        double t2 = Wrap01(t + 0.375 + 0.25 * (pw - 0.5));
        double y = (t1 < 0.5) ? 1.0 : -1.0;
        y += Blep(t1, dt) - Blep(t2, dt);
        t1 = Wrap01(t1 + 0.5 * (1.0 - pw));
        t2 = Wrap01(t2 + 0.5 * (1.0 - pw));
        y += (t1 < 0.5) ? 1.0 : -1.0;
        y += Blep(t1, dt) - Blep(t2, dt);
        return amplitude * 0.5 * y;
    }
    case PolyBLEPType::HALF_WAVE_RECTIFIED_SINE:
    {
        const double t2 = Wrap01(t + 0.5);
        double y = (t < 0.5) ? 2.0 * std::sin(kTau * t) - 2.0 / kPi
                             : -2.0 / kPi;
        y += kTau * dt * (Blamp(t, dt) + Blamp(t2, dt));
        return amplitude * y;
    }
    case PolyBLEPType::FULL_WAVE_RECTIFIED_SINE:
    {
        const double tt = Wrap01(t + 0.25);
        double y = 2.0 * std::sin(kPi * tt) - 4.0 / kPi;
        y += kTau * dt * Blamp(tt, dt);
        return amplitude * y;
    }
    case PolyBLEPType::TRIANGULAR_PULSE:
    {
        double t1 = Wrap01(t + 0.75 + 0.5 * pw);
        double y;
        if (t1 >= pw)
            y = -pw;
        else
        {
            y = 4.0 * t1;
            y = (y >= 2.0 * pw) ? 4.0 - y / pw - pw : y / pw - pw;
        }
        if (pw > 0.0)
        {
            const double t2 = Wrap01(t1 + 1.0 - 0.5 * pw);
            const double t3 = Wrap01(t1 + 1.0 - pw);
            y += 2.0 * dt / pw * (Blamp(t1, dt) - 2.0 * Blamp(t2, dt) + Blamp(t3, dt));
        }
        return amplitude * y;
    }
    case PolyBLEPType::TRAPEZOID_FIXED:
    {
        double y = 4.0 * t;
        if (y >= 3.0)
            y -= 4.0;
        else if (y > 1.0)
            y = 2.0 - y;
        y = std::max(-1.0, std::min(1.0, 2.0 * y));
        double t1 = Wrap01(t + 0.125);
        double t2 = Wrap01(t1 + 0.5);
        y += 4.0 * dt * (Blamp(t1, dt) - Blamp(t2, dt));
        t1 = Wrap01(t + 0.375);
        t2 = Wrap01(t1 + 0.5);
        y += 4.0 * dt * (Blamp(t1, dt) - Blamp(t2, dt));
        return amplitude * y;
    }
    case PolyBLEPType::TRAPEZOID_VARIABLE:
    {
        const double pulse = std::min(0.9999, pw);
        const double scale = 1.0 / (1.0 - pulse);
        double y = 4.0 * t;
        if (y >= 3.0)
            y -= 4.0;
        else if (y > 1.0)
            y = 2.0 - y;
        y = std::max(-1.0, std::min(1.0, scale * y));
        double t1 = Wrap01(t + 0.25 - 0.25 * pulse);
        double t2 = Wrap01(t1 + 0.5);
        y += scale * 2.0 * dt * (Blamp(t1, dt) - Blamp(t2, dt));
        t1 = Wrap01(t + 0.25 + 0.25 * pulse);
        t2 = Wrap01(t1 + 0.5);
        y += scale * 2.0 * dt * (Blamp(t1, dt) - Blamp(t2, dt));
        return amplitude * y;
    }
    case PolyBLEPType::SINE:
        return amplitude * std::sin(kTau * t);
    case PolyBLEPType::FALLING_SAWTOOTH:
    {
        const double tt = Wrap01(t);
        double y = -2.0 * tt;
        y += Blep(tt, dt);
        return amplitude * y;
    }
    default:
        return 0.0;
    }
}

std::vector<float> ReferenceWaveform(PolyBLEPType type, double hz, double amp,
                                     int frames, double sr)
{
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    const double dt = hz / sr;
    double t = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        out[static_cast<size_t>(i)] = static_cast<float>(
            static_cast<float>(amp) * static_cast<float>(ReferencePolyBlep(type, t, dt, 1.0)));
        t = Wrap01(t + dt);
    }
    return out;
}

std::vector<float> NaiveWaveform(PolyBLEPType type, double hz, double amp,
                                 int frames, double sr)
{
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    const double dt = hz / sr;
    double t = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        double y = 0.0;
        if (type == PolyBLEPType::SQUARE)
            y = (t < 0.5) ? 1.0 : -1.0;
        else if (type == PolyBLEPType::SAWTOOTH)
        {
            const double tt = Wrap01(t + 0.5);
            y = 2.0 * tt - 1.0;
        }
        out[static_cast<size_t>(i)] = static_cast<float>(amp * y);
        t = Wrap01(t + dt);
    }
    return out;
}

class PolyBlepOracleFixture : public NodeTestFixture
{
public:
    explicit PolyBlepOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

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
    }
    void scheduleScenario(AudioNode & node) override
    {
        auto & osc = static_cast<PolyBLEPNode &>(node);
        if (autoStart)
            osc.start(startWhen);
        if (frequencyStep)
        {
            osc.frequency()->setValueAtTime(frequency, 0.0f);
            osc.frequency()->setValueAtTime(stepFrequency, stepTime);
        }
        if (detuneStep)
        {
            osc.detune()->setValueAtTime(detune, 0.0f);
            osc.detune()->setValueAtTime(stepDetune, stepTime);
        }
        if (amplitudeStep)
        {
            osc.amplitude()->setValueAtTime(amplitude, 0.0f);
            osc.amplitude()->setValueAtTime(stepAmplitude, stepTime);
        }
    }

    PolyBLEPType type = PolyBLEPType::SAWTOOTH;
    float frequency = 440.0f;
    float detune = 0.0f;
    float amplitude = 0.5f;
    bool autoStart = true;
    bool frequencyStep = false;
    float stepFrequency = 440.0f;
    bool detuneStep = false;
    float stepDetune = 1200.0f;
    bool amplitudeStep = false;
    float stepAmplitude = 0.25f;
    float stepTime = 0.5f;
    float startWhen = 0.0f;
};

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

class PolyBlepLfoFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "PolyBLEP"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & car = static_cast<PolyBLEPNode &>(node);
        car.setType(PolyBLEPType::SINE);
        car.frequency()->setValue(fc);
        car.frequency()->resetSmoothedValue();
        car.amplitude()->setValue(0.5f);
        car.amplitude()->resetSmoothedValue();
        car.start(0.0f);

        lfo = std::make_shared<OscillatorNode>(context());
        lfo->setType(SINE);
        lfo->frequency()->setValue(fm);
        lfo->frequency()->resetSmoothedValue();
        lfo->amplitude()->setValue(1.0f);
        lfo->amplitude()->resetSmoothedValue();
        lfo->start(0.0f);

        gain = std::make_shared<GainNode>(context());
        gain->gain()->setValue(deviation);
        gain->gain()->resetSmoothedValue();
        connect(lfo, gain, 0, 0);
        context().connectParam(car.frequency(), gain, 0);
    }

    void teardownGraph() override
    {
        gain.reset();
        lfo.reset();
    }

    float fc = 480.0f * 48000.0f / 16384.0f;
    float fm = 32.0f * 48000.0f / 16384.0f;
    float deviation = 32.0f * 0.5f * 48000.0f / 16384.0f;
    std::shared_ptr<OscillatorNode> lfo;
    std::shared_ptr<GainNode> gain;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // All waveform types match the independent reference sample-by-sample.
    for (int i = 0; i < static_cast<int>(PolyBLEPType::_PolyBLEPCount); ++i)
    {
        const PolyBLEPType type = static_cast<PolyBLEPType>(i);
        PolyBlepOracleFixture fixture;
        fixture.type = type;
        fixture.frequency = 440.0f;
        fixture.amplitude = 0.5f;
        const std::string label = "polyblep type " + std::to_string(i);
        fixture.expect(fixture.setUp(), label + " sets up");
        fixture.render(2048);
        fixture.expectCapturedFinite(label + " finite");
        const std::vector<float> ref =
            ReferenceWaveform(type, 440.0, 0.5, 2048, 48000.0);
        const float * got = fixture.captured().channelData(0);
        double maxErr = 0.0;
        for (int n = 0; n < 2048 && got; ++n)
            maxErr = std::max(maxErr, std::fabs(double(got[n]) - double(ref[static_cast<size_t>(n)])));
        fixture.expect(maxErr < 2e-5,
                       label + " matches independent waveform reference (err=" +
                           std::to_string(maxErr) + ")");
        fixture.expect(fixture.capturedPeak(0) <= 1.5, label + " bounded");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Amplitude linearity law and amplitude zero silence.
    {
        PolyBlepOracleFixture a;
        a.type = PolyBLEPType::SAWTOOTH;
        a.frequency = 1000.0f;
        a.amplitude = 0.4f;
        a.expect(a.setUp(), "polyblep amplitude fixture sets up");
        a.render(1024);
        const std::vector<float> ref =
            ReferenceWaveform(PolyBLEPType::SAWTOOTH, 1000.0, 0.4, 1024, 48000.0);
        const float * got = a.captured().channelData(0);
        double maxErr = 0.0;
        for (int n = 0; n < 1024 && got; ++n)
            maxErr = std::max(maxErr, std::fabs(double(got[n]) - double(ref[static_cast<size_t>(n)])));
        a.expect(maxErr < 2e-5, "amplitude 0.4 matches reference scaling");
        a.tearDown();
        totalFailures += a.failures();

        PolyBlepOracleFixture zero;
        zero.type = PolyBLEPType::SQUARE;
        zero.amplitude = 0.0f;
        zero.expect(zero.setUp(), "zero-amplitude polyblep sets up");
        zero.render(512);
        zero.expectCapturedFinite("zero-amplitude finite");
        zero.expectCapturedSilent(1e-7, "zero amplitude is silent");
        zero.tearDown();
        totalFailures += zero.failures();
    }

    // Static detune law: +1200 cents doubles frequency, -1200 halves it.
    for (float cents : {1200.0f, -1200.0f})
    {
        PolyBlepOracleFixture fixture;
        fixture.type = PolyBLEPType::SINE;
        fixture.frequency = 440.0f;
        fixture.detune = cents;
        fixture.amplitude = 0.5f;
        const std::string label = "detune " + std::to_string(int(cents));
        fixture.expect(fixture.setUp(), label + " sets up");
        fixture.render(1024);
        fixture.expectCapturedFinite(label + " finite");
        const double expectedHz = 440.0 * std::pow(2.0, double(cents) / 1200.0);
        const std::vector<float> ref =
            ReferenceWaveform(PolyBLEPType::SINE, expectedHz, 0.5, 1024, 48000.0);
        const float * got = fixture.captured().channelData(0);
        double maxErr = 0.0;
        for (int n = 0; n < 1024 && got; ++n)
            maxErr = std::max(maxErr, std::fabs(double(got[n]) - double(ref[static_cast<size_t>(n)])));
        fixture.expect(maxErr < 2e-5,
                       label + " matches detuned sine reference (err=" +
                           std::to_string(maxErr) + ")");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Sample-accurate frequency, detune, and amplitude AudioParam automation
    // (setValueAtTime) update within the render timeline rather than only once
    // per quantum.
    {
        const int totalFrames = 32768;
        const int beforeStart = 4096;
        const int afterStart = 24576;
        const int windowFrames = 8192;
        struct StepCase
        {
            bool frequencyStep;
            bool detuneStep;
            bool amplitudeStep;
            const char * name;
            double beforeHz;
            double afterHz;
            double beforeAmp;
            double afterAmp;
        };
        const StepCase cases[] = {
            {true, false, false, "frequency setValueAtTime", 220.0, 440.0, 0.5, 0.5},
            {false, true, false, "detune setValueAtTime", 220.0, 440.0, 0.5, 0.5},
            {false, false, true, "amplitude setValueAtTime", 1000.0, 1000.0, 0.5, 0.25},
        };
        for (const StepCase & c : cases)
        {
            PolyBlepOracleFixture fixture;
            fixture.type = PolyBLEPType::SINE;
            fixture.frequency = c.frequencyStep ? 220.0f : float(c.beforeHz);
            fixture.detune = 0.0f;
            fixture.amplitude = float(c.beforeAmp);
            fixture.frequencyStep = c.frequencyStep;
            fixture.stepFrequency = float(c.afterHz);
            fixture.detuneStep = c.detuneStep;
            fixture.stepDetune = 1200.0f;
            fixture.amplitudeStep = c.amplitudeStep;
            fixture.stepAmplitude = float(c.afterAmp);
            fixture.stepTime = 0.5f;
            const std::string label = c.name;
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(totalFrames);
            fixture.expectCapturedFinite(label + " finite");
            const float * data = fixture.captured().channelData(0);
            const ToneMeasurement before =
                MeasureTone(data + beforeStart, windowFrames, 48000, windowFrames);
            const ToneMeasurement after =
                MeasureTone(data + afterStart, windowFrames, 48000, windowFrames);
            fixture.expect(CheckToneFrequency(before, c.beforeHz).passed,
                           label + " pre-step frequency " + std::to_string(c.beforeHz) +
                               " (got " + std::to_string(before.frequencyHz) + ")");
            fixture.expect(CheckToneFrequency(after, c.afterHz).passed,
                           label + " post-step frequency " + std::to_string(c.afterHz) +
                               " (got " + std::to_string(after.frequencyHz) + ")");
            fixture.expect(CheckToneAmplitude(before, c.beforeAmp).passed,
                           label + " pre-step amplitude " + std::to_string(c.beforeAmp));
            fixture.expect(CheckToneAmplitude(after, c.afterAmp).passed,
                           label + " post-step amplitude " + std::to_string(c.afterAmp));
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Audio-rate frequency modulation through a Gain chain matches Bessel
    // sideband expectations (the issue #195 oscillator -> gain -> param path).
    {
        const int fftSize = 16384;
        PolyBlepLfoFixture fixture;
        fixture.expect(fixture.setUp(), "polyblep LFO FM fixture sets up");
        fixture.render(fftSize);
        fixture.expectCapturedFinite("polyblep LFO FM finite");
        const Spectrum spectrum =
            ComputeSpectrum(fixture.captured().channelData(0), fftSize, 48000,
                            fftSize, WindowType::Hann);
        const double fc = double(fixture.fc);
        const double fm = double(fixture.fm);
        const double beta = double(fixture.deviation) / fm;
        const double expectedRatio =
            20.0 * std::log10(std::fabs(BesselJ1(beta) / BesselJ0(beta)));
        const double carDb = SpectrumMagnitudeDbAtHz(spectrum, fc);
        const double upDb = SpectrumMagnitudeDbAtHz(spectrum, fc + fm);
        const double downDb = SpectrumMagnitudeDbAtHz(spectrum, fc - fm);
        fixture.expect(std::fabs((upDb - carDb) - expectedRatio) < 3.0,
                       "polyblep FM upper sideband matches Bessel J1/J0 ratio");
        fixture.expect(std::fabs((downDb - carDb) - expectedRatio) < 3.0,
                       "polyblep FM lower sideband matches Bessel J1/J0 ratio");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Aliasing reduction: PolyBLEP saw/square alias peak versus naive saw/square.
    {
        const int frames = 16384;
        const int fftSize = 16384;
        const double hz = 5000.0;
        const double amp = 0.5;
        for (PolyBLEPType type : {PolyBLEPType::SAWTOOTH, PolyBLEPType::SQUARE})
        {
            PolyBlepOracleFixture fixture;
            fixture.type = type;
            fixture.frequency = float(hz);
            fixture.amplitude = float(amp);
            const std::string label =
                type == PolyBLEPType::SAWTOOTH ? "sawtooth" : "square";
            fixture.expect(fixture.setUp(), label + " alias fixture sets up");
            fixture.render(frames);
            std::vector<float> blepSamples = fixture.captured().channels[0];
            const std::vector<float> naiveSamples =
                NaiveWaveform(type, hz, amp, frames, 48000.0);
            const AliasResult blepAlias =
                MeasureAlias(blepSamples.data(), frames, 48000, hz, 10, fftSize);
            const AliasResult naiveAlias =
                MeasureAlias(naiveSamples.data(), frames, 48000, hz, 10, fftSize);
            fixture.expect(blepAlias.valid && naiveAlias.valid,
                           label + " alias measurements valid");
            fixture.expect(blepAlias.aliasPeakDbRelative < naiveAlias.aliasPeakDbRelative - 3.0,
                           label + " PolyBLEP reduces alias peak vs naive (blep=" +
                               std::to_string(blepAlias.aliasPeakDbRelative) +
                               " naive=" + std::to_string(naiveAlias.aliasPeakDbRelative) + ")");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Edge frequencies and sample rates stay finite and bounded; reference
    // matching also holds at another sample rate.
    {
        const float rates[] = {44100.0f, 96000.0f};
        for (float sr : rates)
        {
            NodeFixtureConfig config;
            config.sampleRate = sr;
            config.outputChannels = 1;
            PolyBlepOracleFixture fixture(config);
            fixture.type = PolyBLEPType::SAWTOOTH;
            fixture.frequency = 1000.0f;
            fixture.amplitude = 0.5f;
            const std::string label = "polyblep sr " + std::to_string(int(sr));
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(1024);
            fixture.expectCapturedFinite(label + " finite");
            const std::vector<float> ref =
                ReferenceWaveform(PolyBLEPType::SAWTOOTH, 1000.0, 0.5, 1024, double(sr));
            const float * got = fixture.captured().channelData(0);
            double maxErr = 0.0;
            for (int n = 0; n < 1024 && got; ++n)
                maxErr = std::max(maxErr, std::fabs(double(got[n]) - double(ref[static_cast<size_t>(n)])));
            fixture.expect(maxErr < 2e-5, label + " matches reference at this sample rate");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        const float freqs[] = {20.0f, 18000.0f};
        for (float hz : freqs)
        {
            PolyBlepOracleFixture fixture;
            fixture.type = PolyBLEPType::SQUARE;
            fixture.frequency = hz;
            fixture.amplitude = 0.5f;
            const std::string label = "polyblep edge freq " + std::to_string(hz);
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(512);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(fixture.capturedPeak(0) <= 2.0, label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Delayed start keeps pre-start silence and processes the partial first
    // quantum at the correct offset.
    {
        PolyBlepOracleFixture delayed;
        delayed.type = PolyBLEPType::SINE;
        delayed.frequency = 440.0f;
        delayed.amplitude = 0.5f;
        delayed.startWhen = 0.05f;  // frame 2400 at 48 kHz
        delayed.expect(delayed.setUp(), "polyblep delayed-start fixture sets up");
        delayed.render(4800);
        delayed.expectCapturedFinite("polyblep delayed-start finite");
        const float * data = delayed.captured().channelData(0);
        double prePeak = 0.0;
        double postPeak = 0.0;
        for (int i = 0; i < 2300 && data; ++i)
            prePeak = std::max(prePeak, double(std::fabs(data[i])));
        for (int i = 2500; i < 4800 && data; ++i)
            postPeak = std::max(postPeak, double(std::fabs(data[i])));
        delayed.expect(prePeak < 1e-7,
                       "polyblep delayed start silent before scheduled start");
        delayed.expect(postPeak > 0.2,
                       "polyblep delayed start audible after scheduled start");
        delayed.tearDown();
        totalFailures += delayed.failures();
    }

    // Start/stop/restart silence and recovery.
    {
        PolyBlepOracleFixture fixture;
        fixture.type = PolyBLEPType::SQUARE;
        fixture.frequency = 440.0f;
        fixture.amplitude = 0.5f;
        fixture.expect(fixture.setUp(), "polyblep lifecycle fixture sets up");
        fixture.render(512);
        fixture.expectCapturedAudible(1e-3, "polyblep initial audible");
        auto * node = fixture.nodeAs<PolyBLEPNode>();
        if (node)
        {
            fixture.resetCapture();
            node->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedSilent(1e-7, "polyblep stop silence");
            fixture.resetCapture();
            node->start(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("polyblep restart finite");
            fixture.expectCapturedAudible(1e-3, "polyblep restart audible");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("polyblep_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "polyblep_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
