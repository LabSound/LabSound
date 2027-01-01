// oscillator_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for Oscillator_1_0 (OscillatorNode).
//
// Node-specific wiring notes:
//  - Oscillator is a scheduled source: it has one output and no inputs, and it
//    only produces sound after start(when) is called. The fixture's minimal
//    graph connects its output 0 directly to the offline destination.
//  - `type` is an AudioSetting (enum), while frequency, detune, amplitude, and
//    bias are AudioParams. Tests pin smoothed values for deterministic output.
//
// Covered smoke focus: default source wiring, waveform types, frequency and
// amplitude response, silence before start, audible after start, stop silence,
// teardown, and restart.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

class OscillatorSmokeFixture : public NodeTestFixture
{
public:
    explicit OscillatorSmokeFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        if (!pinDefaultsEnabled)
            return;
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(waveform);
        osc.frequency()->setValue(frequency);
        osc.frequency()->resetSmoothedValue();
        osc.amplitude()->setValue(amplitude);
        osc.amplitude()->resetSmoothedValue();
        osc.bias()->setValue(bias);
        osc.bias()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<OscillatorNode &>(node).start(0.0f);
    }

    OscillatorType waveform = SINE;
    float frequency = 440.0f;
    float amplitude = 0.5f;
    float bias = 0.0f;
    bool autoStart = true;
    bool pinDefaultsEnabled = true;
};

int CountPositiveZeroCrossings(const CapturedAudio & audio, int channel = 0)
{
    const float * data = audio.channelData(channel);
    if (!data || audio.frames <= 1)
        return 0;
    int crossings = 0;
    for (int i = 1; i < audio.frames; ++i)
    {
        if (data[i - 1] <= 0.0f && data[i] > 0.0f)
            ++crossings;
    }
    return crossings;
}

struct WaveformCase
{
    OscillatorType type;
    const char * name;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Factory defaults, minimal source wiring, scheduled start silence, start,
    // stop, teardown, and restart.
    {
        OscillatorSmokeFixture fixture;
        fixture.autoStart = false;      // prove an unstarted scheduled source is silent
        fixture.pinDefaultsEnabled = false;  // exercise registry defaults (amp 1, sine, 440 Hz)

        fixture.expect(fixture.setUp(), "oscillator fixture sets up: " + fixture.error());
        fixture.expect(fixture.node() != nullptr, "registry constructs Oscillator node");
        auto * osc = fixture.nodeAs<OscillatorNode>();
        fixture.expect(osc != nullptr, "constructed node has OscillatorNode type");
        if (!osc)
        {
            totalFailures += fixture.failures();
            return 1;
        }

        fixture.expect(std::string(osc->name()) == "Oscillator", "node name is Oscillator");
        fixture.expect(osc->numberOfInputs() == 0, "scheduled oscillator has no inputs");
        fixture.expect(osc->numberOfOutputs() == 1, "scheduled oscillator has one output");
        fixture.expect(fixture.findParam("frequency") != nullptr, "frequency param exists");
        fixture.expect(fixture.findParam("detune") != nullptr, "detune param exists");
        fixture.expect(fixture.findParam("amplitude") != nullptr, "amplitude param exists");
        fixture.expect(fixture.findParam("bias") != nullptr, "bias param exists");
        fixture.expect(fixture.findSetting("type") != nullptr, "type setting exists");
        fixture.expect(osc->type() == SINE, "default waveform is SINE");
        fixture.expect(std::fabs(fixture.findParam("frequency")->defaultValue() - 440.0f) < 1e-6,
                       "default frequency parameter is 440 Hz");
        fixture.expect(std::fabs(fixture.findParam("amplitude")->defaultValue() - 1.0f) < 1e-6,
                       "default amplitude parameter is 1");

        // Before start, the scheduled source must render silence.
        fixture.render(512);
        fixture.expectCapturedFrames(512, "unstarted oscillator");
        fixture.expectCapturedFinite("unstarted oscillator");
        fixture.expectCapturedSilent(1e-7, "unstarted oscillator is silent");
        fixture.expect(!fixture.capturedAudible(1e-4), "unstarted oscillator is not audible");

        // Starting at time 0 after the context has advanced starts immediately.
        fixture.resetCapture();
        osc->start(0.0f);
        fixture.render(1024);
        fixture.expectCapturedFrames(1024, "started oscillator");
        fixture.expectCapturedFinite("started oscillator");
        fixture.expectCapturedAudible(1e-3, "started oscillator is audible");
        fixture.expectCapturedPeakNear(1.0, 0.02, 0, "default-amplitude oscillator peak");
        fixture.expectCapturedRmsNear(1.0 / std::sqrt(2.0), 0.02, 0, "default-amplitude oscillator RMS");

        // Stop silences subsequent output.
        fixture.resetCapture();
        osc->stop(0.0f);
        fixture.render(512);
        fixture.expectCapturedFrames(512, "stopped oscillator");
        fixture.expectCapturedFinite("stopped oscillator");
        fixture.expectCapturedSilent(1e-7, "stopped oscillator is silent");

        // Teardown releases the context; restart rebuilds a fresh audible graph.
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "tearDown releases oscillator context");
        fixture.autoStart = true;
        fixture.expect(fixture.restart(), "oscillator fixture restarts: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedAudible(1e-3, "restarted oscillator is audible");
        fixture.expect(fixture.failures() == 0, "default/start/stop oscillator checks pass");

        totalFailures += fixture.failures();
    }

    // Type setting via the fixture's setting helper and enum lookup.
    {
        OscillatorSmokeFixture fixture;
        fixture.expect(fixture.setUp(), "setting fixture sets up: " + fixture.error());
        fixture.expect(fixture.setSettingEnum("type", "Triangle"),
                       "fixture sets enum setting by name");
        auto * osc = fixture.nodeAs<OscillatorNode>();
        fixture.expect(osc && osc->type() == TRIANGLE, "type setting changes oscillator waveform");
        fixture.render(512);
        fixture.expectCapturedFinite("triangle via setting");
        fixture.expectCapturedAudible(1e-3, "triangle via setting is audible");
        fixture.expect(fixture.failures() == 0, "setting helper checks pass");
        totalFailures += fixture.failures();
    }

    // Built-in waveform types render finite, bounded, audible output.
    {
        const WaveformCase cases[] = {
            {SINE, "SINE"},
            {FAST_SINE, "FAST_SINE"},
            {SQUARE, "SQUARE"},
            {SAWTOOTH, "SAWTOOTH"},
            {FALLING_SAWTOOTH, "FALLING_SAWTOOTH"},
            {TRIANGLE, "TRIANGLE"},
        };
        for (const WaveformCase & wave : cases)
        {
            OscillatorSmokeFixture fixture;
            fixture.waveform = wave.type;
            fixture.amplitude = 0.5f;
            fixture.frequency = 440.0f;
            const std::string label = std::string("waveform ") + wave.name;
            fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
            auto * osc = fixture.nodeAs<OscillatorNode>();
            fixture.expect(osc && osc->type() == wave.type,
                           label + " type is applied");
            fixture.render(4096);
            fixture.expectCapturedFrames(4096, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            const AudioMetrics m = fixture.capturedMetrics();
            fixture.expect(m.peak <= 1.05, label + " peak stays bounded");
            fixture.expect(m.rms > 0.05, label + " has meaningful energy");
            fixture.expect(fixture.failures() == 0, label + " smoke checks pass");
            totalFailures += fixture.failures();
        }
    }

    // Frequency and amplitude response for the sine oscillator.
    {
        OscillatorSmokeFixture fixture;
        fixture.waveform = SINE;
        fixture.frequency = 440.0f;
        fixture.amplitude = 0.25f;
        fixture.expect(fixture.setUp(), "sine frequency fixture sets up: " + fixture.error());
        fixture.render(4800);  // 0.1 s at 48 kHz
        fixture.expectCapturedFinite("sine 440 finite");
        fixture.expectCapturedPeakNear(0.25, 0.02, 0, "sine amplitude 0.25 peak");
        fixture.expectCapturedRmsNear(0.25 / std::sqrt(2.0), 0.02, 0, "sine amplitude 0.25 RMS");
        const int crossings440 = CountPositiveZeroCrossings(fixture.captured());
        fixture.expect(crossings440 >= 40 && crossings440 <= 48,
                       "440 Hz sine produces ~44 positive zero crossings in 0.1 s");

        OscillatorSmokeFixture amplitudeFixture;
        amplitudeFixture.waveform = SINE;
        amplitudeFixture.frequency = 440.0f;
        amplitudeFixture.amplitude = 0.5f;
        amplitudeFixture.expect(amplitudeFixture.setUp(),
                                "amplitude fixture sets up: " + amplitudeFixture.error());
        amplitudeFixture.render(4800);
        amplitudeFixture.expectCapturedPeakNear(0.5, 0.02, 0, "sine amplitude 0.5 peak");
        amplitudeFixture.expectCapturedRmsNear(0.5 / std::sqrt(2.0), 0.02, 0,
                                                "sine amplitude 0.5 RMS");

        OscillatorSmokeFixture frequencyFixture;
        frequencyFixture.waveform = SINE;
        frequencyFixture.frequency = 880.0f;
        frequencyFixture.amplitude = 0.25f;
        frequencyFixture.expect(frequencyFixture.setUp(),
                                "frequency fixture sets up: " + frequencyFixture.error());
        frequencyFixture.render(4800);
        frequencyFixture.expectCapturedFinite("sine 880 finite");
        const int crossings880 = CountPositiveZeroCrossings(frequencyFixture.captured());
        frequencyFixture.expect(crossings880 >= 82 && crossings880 <= 94,
                                "880 Hz sine produces ~88 positive zero crossings in 0.1 s");
        frequencyFixture.expect(crossings880 > crossings440 + 20,
                                "doubling frequency increases zero-crossing rate");

        totalFailures += fixture.failures();
        totalFailures += amplitudeFixture.failures();
        totalFailures += frequencyFixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("oscillator_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "oscillator_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
