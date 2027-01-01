// noise_node_oracle_test.cpp
//
// Independent oracle tests for NoiseNode (Noise_1_0):
//  - White/Pink/Brown spectral-density slope expectations via FFT;
//  - deterministic fixed-seed contract and type discrimination;
//  - start/stop, bounded/no-NaN output;
//  - sample-rate and render-quantum invariants.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/NoiseNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

class NoiseOracleFixture : public NodeTestFixture
{
public:
    explicit NoiseOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Noise"; }
    void pinDefaults(AudioNode & node) override
    {
        if (pinType)
            static_cast<NoiseNode &>(node).setType(type);
    }
    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<NoiseNode &>(node).start(0.0f);
    }

    NoiseNode::NoiseType type = NoiseNode::WHITE;
    bool pinType = true;
    bool autoStart = true;
};

double BandMeanPower(const Spectrum & spectrum, double centerHz)
{
    const int lo = std::max(1, int(std::floor(centerHz * 0.8 / spectrum.binHz())));
    const int hi = std::min(spectrum.binCount() - 1,
                            int(std::ceil(centerHz * 1.2 / spectrum.binHz())));
    double sum = 0.0;
    int count = 0;
    for (int k = lo; k <= hi; ++k)
    {
        const double mag = spectrum.magnitude[static_cast<size_t>(k)];
        sum += mag * mag;
        ++count;
    }
    return count > 0 ? sum / double(count) : 0.0;
}

double LogLogSlope(const Spectrum & spectrum, double f1, double f2)
{
    const double p1 = BandMeanPower(spectrum, f1);
    const double p2 = BandMeanPower(spectrum, f2);
    return 10.0 * std::log10(std::max(p2, 1e-30) / std::max(p1, 1e-30)) /
           std::log2(f2 / f1);
}

} // namespace

int main()
{
    int totalFailures = 0;
    const int frames = 32768;
    const int sr = 48000;
    const int fftSize = 32768;

    // Spectral slope expectations: white ~0 dB/oct, pink ~-3 dB/oct, brown
    // ~-6 dB/oct (power spectral density slope).
    {
        struct SlopeCase { NoiseNode::NoiseType type; const char * name; double expected; double tol; };
        const SlopeCase cases[] = {
            {NoiseNode::WHITE, "white", 0.0, 1.5},
            {NoiseNode::PINK, "pink", -3.0, 1.8},
            {NoiseNode::BROWN, "brown", -6.0, 2.0},
        };
        for (const SlopeCase & c : cases)
        {
            NoiseOracleFixture fixture;
            fixture.type = c.type;
            const std::string label = std::string("noise slope ") + c.name;
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(frames);
            fixture.expectCapturedFrames(frames, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.expect(fixture.capturedPeak(0) <= 4.0, label + " bounded");
            const Spectrum spectrum =
                ComputeSpectrum(fixture.captured().channelData(0), frames, sr, fftSize);
            const double slope = LogLogSlope(spectrum, 500.0, 4000.0);
            fixture.expect(std::fabs(slope - c.expected) < c.tol,
                           label + " spectral slope " + std::to_string(slope) +
                               " dB/oct near expected " + std::to_string(c.expected) +
                               " +/- " + std::to_string(c.tol));
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Deterministic fixed-seed contract + different types produce different data.
    {
        NoiseOracleFixture a;
        a.type = NoiseNode::WHITE;
        NoiseOracleFixture b;
        b.type = NoiseNode::WHITE;
        a.expect(a.setUp(), "deterministic noise A sets up");
        b.expect(b.setUp(), "deterministic noise B sets up");
        a.render(2048);
        b.render(2048);
        a.expect(a.captured().channels[0] == b.captured().channels[0],
                 "fresh noise fixtures share deterministic fixed-seed output");
        a.tearDown();
        b.tearDown();
        totalFailures += a.failures();
        totalFailures += b.failures();

        NoiseOracleFixture pink;
        pink.type = NoiseNode::PINK;
        NoiseOracleFixture white;
        white.type = NoiseNode::WHITE;
        pink.expect(pink.setUp() && white.setUp(), "noise type comparison sets up");
        pink.render(2048);
        white.render(2048);
        pink.expect(pink.captured().channels[0] != white.captured().channels[0],
                    "pink and white noise outputs differ");
        pink.tearDown();
        white.tearDown();
        totalFailures += pink.failures();
        totalFailures += white.failures();
    }

    // Start/stop silence and no-NaN behavior.
    {
        NoiseOracleFixture fixture;
        fixture.autoStart = false;
        fixture.expect(fixture.setUp(), "noise start/stop fixture sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("unstarted noise finite");
        fixture.expectCapturedSilent(1e-7, "unstarted noise silent");
        auto * noise = fixture.nodeAs<NoiseNode>();
        if (noise)
            noise->start(0.0f);
        fixture.resetCapture();
        fixture.render(2048);
        fixture.expectCapturedFinite("started noise finite");
        fixture.expectCapturedAudible(1e-3, "started noise audible");
        if (noise)
            noise->stop(0.0f);
        fixture.resetCapture();
        fixture.render(512);
        fixture.expectCapturedFinite("stopped noise finite");
        fixture.expectCapturedSilent(1e-7, "stopped noise silent");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Quantum invariance and independence from sample rate for the fixed seed.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        std::vector<float> reference;
        for (int quantum : {128, 64, 32, 16})
        {
            config.renderQuantumFrames = quantum;
            NoiseOracleFixture fixture(config);
            fixture.type = NoiseNode::WHITE;
            fixture.expect(fixture.setUp(), "quantum noise fixture sets up");
            fixture.render(1024);
            const std::vector<float> & samples = fixture.captured().channels[0];
            if (reference.empty())
                reference = samples;
            else
                fixture.expect(samples == reference,
                               "noise output invariant across render quantum sizes");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        NodeFixtureConfig config44;
        config44.sampleRate = 44100.0f;
        config44.outputChannels = 1;
        NoiseOracleFixture fixture44(config44);
        fixture44.type = NoiseNode::WHITE;
        fixture44.expect(fixture44.setUp(), "44.1k noise fixture sets up");
        fixture44.render(1024);
        fixture44.expect(fixture44.captured().channels[0] == reference,
                         "fixed-seed noise sequence independent of context sample rate");
        fixture44.tearDown();
        totalFailures += fixture44.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("noise_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "noise_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
