// supersaw_node_oracle_test.cpp
//
// Independent oracle tests for SupersawNode (SuperSaw_1_0):
//  - sawCount=1 output matches a band-limited PolyBLEP sawtooth oscillator;
//  - sawCount/frequency/detune voice-mix reference (sum of detuned band-limited
//    PolyBLEP saws / n);
//  - spectral spread grows with detune and level/RMS consistency holds;
//  - start/stop/restart and parameter extremes stay finite/bounded.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/SupersawNode.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;

class SupersawOracleFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "SuperSaw"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & saw = static_cast<SupersawNode &>(node);
        saw.sawCount()->setUint32(sawCount);
        saw.frequency()->setValue(frequency);
        saw.frequency()->resetSmoothedValue();
        saw.detune()->setValue(detune);
        saw.detune()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<SupersawNode &>(node).start(0.0f);
    }

    uint32_t sawCount = 1;
    float frequency = 440.0f;
    float detune = 0.0f;
    bool autoStart = true;
};

double SupersawWrap01(double x) { return x - std::floor(x); }

double SupersawBlep(double t, double dt)
{
    if (t < dt)
        return -std::pow(t / dt - 1.0, 2.0);
    if (t > 1.0 - dt)
        return std::pow((t - 1.0) / dt + 1.0, 2.0);
    return 0.0;
}

// Analytic sum of n detuned descending band-limited PolyBLEP sawtooths divided
// by n. This mirrors OscillatorNode SAWTOOTH -> PolyBLEP RAMP.
std::vector<float> ReferenceSupersaw(uint32_t sawCount, double freq, double detuneCents,
                                     int frames, int sr)
{
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    if (sawCount == 0)
        return out;
    std::vector<double> phase(static_cast<size_t>(sawCount), 0.0);
    std::vector<double> increment(static_cast<size_t>(sawCount), 0.0);
    const float freqF = static_cast<float>(freq);
    const float detuneF = static_cast<float>(detuneCents);
    for (uint32_t i = 0; i < sawCount; ++i)
    {
        float voiceDetune = 0.0f;
        if (sawCount > 1)
        {
            const float n = detuneF / static_cast<float>(sawCount - 1);
            voiceDetune = -detuneF + static_cast<float>(i) * 2.0f * n;
        }
        const double hz = static_cast<double>(freqF) *
                          std::pow(2.0, static_cast<double>(voiceDetune) / 1200.0);
        increment[static_cast<size_t>(i)] = hz / static_cast<double>(sr);
    }
    const float invN = 1.0f / float(sawCount);
    for (int n = 0; n < frames; ++n)
    {
        float sum = 0.0f;
        for (uint32_t i = 0; i < sawCount; ++i)
        {
            const double t = SupersawWrap01(phase[static_cast<size_t>(i)]);
            const double dt = increment[static_cast<size_t>(i)];
            double y = 1.0 - 2.0 * t;
            y += SupersawBlep(t, dt);
            sum += static_cast<float>(y);
            phase[static_cast<size_t>(i)] = SupersawWrap01(phase[static_cast<size_t>(i)] + dt);
        }
        out[static_cast<size_t>(n)] = sum * invN;
    }
    return out;
}

double FrequencyVarianceAround(const Spectrum & spectrum, double centerHz,
                               double loHz, double hiHz)
{
    const int lo = std::max(1, int(std::floor(loHz / spectrum.binHz())));
    const int hi = std::min(spectrum.binCount() - 1, int(std::ceil(hiHz / spectrum.binHz())));
    double totalPower = 0.0;
    double weighted = 0.0;
    for (int k = lo; k <= hi; ++k)
    {
        const double m = spectrum.magnitude[static_cast<size_t>(k)];
        const double p = m * m;
        const double d = double(k) * spectrum.binHz() - centerHz;
        totalPower += p;
        weighted += p * d * d;
    }
    return totalPower > 0.0 ? weighted / totalPower : 0.0;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // sawCount=1 frequency/amplitude waveform analytic laws.
    {
        SupersawOracleFixture fixture;
        fixture.sawCount = 1;
        fixture.frequency = 440.0f;
        fixture.detune = 0.0f;
        fixture.expect(fixture.setUp(), "supersaw single sets up");
        fixture.render(4800);
        fixture.expectCapturedFinite("supersaw single finite");
        fixture.expectCapturedRmsNear(1.0 / std::sqrt(3.0), 0.03, 0,
                                      "single sawtooth RMS 1/sqrt(3)");
        fixture.expectCapturedPeakNear(1.0, 0.03, 0, "single sawtooth peak ~1");
        const ToneMeasurement tone =
            MeasureTone(fixture.captured().channelData(0), 4800, 48000, 8192);
        fixture.expect(CheckToneFrequency(tone, 440.0).passed,
                       "single sawtooth frequency matches 440 Hz");
        fixture.expect(CheckToneAmplitude(tone, 2.0 / kPi).passed,
                       "single sawtooth fundamental amplitude 2/pi");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Voice mix reference across sawCount and detune values.
    {
        const uint32_t counts[] = {2, 3, 5};
        const float detunes[] = {0.0f, 20.0f, 100.0f};
        for (uint32_t count : counts)
        {
            for (float detune : detunes)
            {
                SupersawOracleFixture fixture;
                fixture.sawCount = count;
                fixture.frequency = 440.0f;
                fixture.detune = detune;
                const std::string label = "supersaw n=" + std::to_string(count) +
                                          " detune=" + std::to_string(detune);
                fixture.expect(fixture.setUp(), label + " sets up");
                fixture.render(4096);
                fixture.expectCapturedFinite(label + " finite");
                fixture.expect(fixture.capturedPeak(0) <= 1.5, label + " bounded");
                const std::vector<float> ref =
                    ReferenceSupersaw(count, 440.0, double(detune), 4096, 48000);
                const float * got = fixture.captured().channelData(0);
                double maxErr = 0.0;
                for (int n = 0; n < 4096 && got; ++n)
                    maxErr = std::max(maxErr,
                                      std::fabs(double(got[n]) - double(ref[static_cast<size_t>(n)])));
                fixture.expect(maxErr < 0.03,
                               label + " matches independent detuned-saw mix (err=" +
                                   std::to_string(maxErr) + ")");
                fixture.tearDown();
                totalFailures += fixture.failures();
            }
        }
    }

    // Level consistency with zero detune: all voices aligned -> same saw
    // waveform/RMS regardless of sawCount.
    {
        std::vector<float> reference;
        for (uint32_t count : {1u, 2u, 5u})
        {
            SupersawOracleFixture fixture;
            fixture.sawCount = count;
            fixture.frequency = 440.0f;
            fixture.detune = 0.0f;
            fixture.expect(fixture.setUp(), "aligned supersaw sets up");
            fixture.render(2048);
            fixture.expect(fixture.capturedRms(0) > 0.45 &&
                               fixture.capturedRms(0) < 0.7,
                           "aligned voice mix preserves sawtooth RMS");
            const std::vector<float> & samples = fixture.captured().channels[0];
            if (reference.empty())
                reference = samples;
            else
            {
                double maxErr = 0.0;
                for (size_t i = 0; i < samples.size(); ++i)
                    maxErr = std::max(maxErr, std::fabs(double(samples[i]) - reference[i]));
                fixture.expect(maxErr < 0.03,
                               "zero-detune sawCount preserves aligned waveform level");
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Spectral spread grows with detune: side-band energy away from fc grows,
    // and the center-peak level drops as voices dephase for larger sawCount.
    {
        const int frames = 65536;
        const int fftSize = 65536;
        const double fc = 440.0;
        auto spreadPower = [&](uint32_t count, float detune) {
            SupersawOracleFixture fixture;
            fixture.sawCount = count;
            fixture.frequency = float(fc);
            fixture.detune = detune;
            fixture.expect(fixture.setUp(), "spread fixture sets up");
            fixture.render(frames);
            const Spectrum spectrum =
                ComputeSpectrum(fixture.captured().channelData(0), frames, 48000, fftSize);
            const double spread = FrequencyVarianceAround(spectrum, fc, fc * 0.8, fc * 1.2);
            fixture.tearDown();
            totalFailures += fixture.failures();
            return spread;
        };
        const double lowSpread = spreadPower(5, 0.0f);
        const double midSpread = spreadPower(5, 20.0f);
        const double highSpread = spreadPower(5, 100.0f);
        SupersawOracleFixture check;
        check.expect(highSpread > midSpread * 2.0 && midSpread > lowSpread * 2.0,
                     "spectral variance increases with detune low=" +
                         std::to_string(lowSpread) + " mid=" + std::to_string(midSpread) +
                         " high=" + std::to_string(highSpread));
        totalFailures += check.failures();
    }

    // Start/stop/restart and parameter extremes.
    {
        SupersawOracleFixture fixture;
        fixture.sawCount = 5;
        fixture.frequency = 440.0f;
        fixture.detune = 50.0f;
        fixture.expect(fixture.setUp(), "supersaw lifecycle sets up");
        fixture.render(1024);
        fixture.expectCapturedFinite("supersaw lifecycle finite");
        fixture.expectCapturedAudible(1e-3, "supersaw lifecycle audible");
        auto * saw = fixture.nodeAs<SupersawNode>();
        if (saw)
        {
            fixture.resetCapture();
            saw->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped supersaw finite");
            fixture.expectCapturedSilent(1e-7, "stopped supersaw silent");
            fixture.resetCapture();
            saw->start(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("restarted supersaw finite");
            fixture.expectCapturedAudible(1e-3, "restarted supersaw audible");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();

        SupersawOracleFixture extremeCount;
        extremeCount.sawCount = 16;
        extremeCount.frequency = 10000.0f;
        extremeCount.detune = 120.0f;
        extremeCount.expect(extremeCount.setUp(), "extreme supersaw sets up");
        extremeCount.render(512);
        extremeCount.expectCapturedFinite("extreme supersaw finite");
        extremeCount.expect(extremeCount.capturedPeak(0) <= 2.0, "extreme supersaw bounded");
        extremeCount.tearDown();
        totalFailures += extremeCount.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("supersaw_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "supersaw_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
