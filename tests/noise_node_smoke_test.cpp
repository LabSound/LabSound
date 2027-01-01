// noise_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for Noise_1_0 (NoiseNode).
//
// Node-specific wiring notes:
//  - Scheduled source with one output and no inputs; must be started with
//    start(when). `type` is an enum setting (White, Pink, Brown) whose
//    numeric values match NoiseType. The minimal graph connects output 0
//    directly to the destination. Output is generated deterministically from
//    an internal PRNG seed (reset per node instance).
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/NoiseNode.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class NoiseSmokeFixture : public NodeTestFixture
{
public:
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

} // namespace

int main()
{
    int totalFailures = 0;

    // Registry defaults, waveform/type smoke, bounded finite output,
    // start/stop, teardown, and restart.
    {
        NoiseSmokeFixture fixture;
        fixture.pinType = false;
        fixture.autoStart = false;
        fixture.expect(fixture.setUp(), "noise fixture sets up: " + fixture.error());
        auto * noise = fixture.nodeAs<NoiseNode>();
        fixture.expect(noise != nullptr, "constructed node is NoiseNode");
        if (noise)
        {
            fixture.expect(std::string(noise->name()) == "Noise", "node name is Noise");
            fixture.expect(noise->numberOfInputs() == 0, "noise source has no inputs");
            fixture.expect(noise->numberOfOutputs() == 1, "noise source has one output");
            fixture.expect(noise->type() == NoiseNode::WHITE, "default noise type is White");
            fixture.expect(fixture.findSetting("type") != nullptr, "type setting exists");
        }

        // Unstarted scheduled source is silent.
        fixture.render(512);
        fixture.expectCapturedFrames(512, "unstarted noise frames");
        fixture.expectCapturedFinite("unstarted noise finite");
        fixture.expectCapturedSilent(1e-7, "unstarted noise is silent");

        // Start with default White noise.
        fixture.resetCapture();
        if (auto * n = fixture.nodeAs<NoiseNode>())
            n->start(0.0f);
        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "white noise frames");
        fixture.expectCapturedFinite("white noise finite");
        fixture.expectCapturedAudible(1e-3, "white noise audible");
        fixture.expect(fixture.capturedPeak(0) <= 2.0, "white noise bounded");
        fixture.expect(fixture.capturedRms(0) > 0.05, "white noise has energy");

        // Stop silences output.
        fixture.resetCapture();
        if (auto * n = fixture.nodeAs<NoiseNode>())
            n->stop(0.0f);
        fixture.render(512);
        fixture.expectCapturedFinite("stopped noise finite");
        fixture.expectCapturedSilent(1e-7, "stopped noise is silent");

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "noise fixture tears down");
        fixture.pinType = true;
        fixture.autoStart = true;
        fixture.expect(fixture.restart(), "noise fixture restarts: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedFinite("restarted noise finite");
        fixture.expectCapturedAudible(1e-3, "restarted noise audible");
        fixture.expect(fixture.failures() == 0, "noise default/start/stop checks pass");
        totalFailures += fixture.failures();
    }

    // Each supported noise type is selectable and produces bounded finite audio.
    {
        const NoiseNode::NoiseType types[] = {NoiseNode::WHITE, NoiseNode::PINK, NoiseNode::BROWN};
        const char * names[] = {"White", "Pink", "Brown"};
        for (int i = 0; i < 3; ++i)
        {
            NoiseSmokeFixture fixture;
            fixture.type = types[i];
            const std::string label = std::string("noise ") + names[i];
            fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
            auto * noise = fixture.nodeAs<NoiseNode>();
            fixture.expect(noise && noise->type() == types[i], label + " type selected");
            fixture.render(2048);
            fixture.expectCapturedFrames(2048, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.expect(fixture.capturedPeak(0) <= 2.0, label + " bounded");
            fixture.expect(fixture.failures() == 0, label + " smoke checks pass");
            totalFailures += fixture.failures();
        }
    }

    // Fixture enum-setting helper maps names to noise types.
    {
        NoiseSmokeFixture fixture;
        fixture.pinType = false;
        fixture.expect(fixture.setUp(), "noise enum fixture sets up: " + fixture.error());
        fixture.expect(fixture.setSettingEnum("type", "Pink"), "fixture sets noise type by name");
        auto * noise = fixture.nodeAs<NoiseNode>();
        fixture.expect(noise && noise->type() == NoiseNode::PINK, "enum name maps to Pink");
        fixture.expect(fixture.failures() == 0, "noise enum checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("noise_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "noise_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
