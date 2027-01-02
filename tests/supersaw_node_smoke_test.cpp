// supersaw_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for SuperSaw_1_0 (SupersawNode).
//
// Node-specific wiring notes:
//  - Scheduled source with one output and no inputs; must be started with
//    start(when). `sawCount` is an Integer AudioSetting (default 1), while
//    `frequency` (440 Hz) and `detune` (1) are AudioParams. Internally it
//    creates and mixes sawCount sawtooth OscillatorNodes. The minimal graph
//    connects output 0 directly to the destination.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/SupersawNode.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class SupersawSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "SuperSaw"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & saw = static_cast<SupersawNode &>(node);
        saw.setting("sawCount")->setUint32(sawCount);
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
    float detune = 1.0f;
    bool autoStart = true;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Registry defaults, attributes, output, sawCount change, stop, teardown,
    // and restart.
    {
        SupersawSmokeFixture fixture;
        fixture.autoStart = false;
        fixture.expect(fixture.setUp(), "supersaw fixture sets up: " + fixture.error());
        auto * saw = fixture.nodeAs<SupersawNode>();
        fixture.expect(saw != nullptr, "constructed node is SupersawNode");
        if (saw)
        {
            fixture.expect(std::string(saw->name()) == "SuperSaw", "node name is SuperSaw");
            fixture.expect(saw->numberOfInputs() == 0, "supersaw source has no inputs");
            fixture.expect(saw->numberOfOutputs() == 1, "supersaw source has one output");
            fixture.expect(saw->sawCount() != nullptr, "sawCount setting exists");
            fixture.expect(fixture.findParam("frequency") != nullptr, "frequency param exists");
            fixture.expect(fixture.findParam("detune") != nullptr, "detune param exists");
            fixture.expect(std::fabs(fixture.findParam("frequency")->defaultValue() - 440.0f) < 1e-6,
                           "default frequency is 440 Hz");
        }

        fixture.render(512);
        fixture.expectCapturedFinite("unstarted supersaw finite");
        fixture.expectCapturedSilent(1e-7, "unstarted supersaw silent");

        fixture.resetCapture();
        if (auto * s = fixture.nodeAs<SupersawNode>())
            s->start(0.0f);
        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "supersaw frames");
        fixture.expectCapturedFinite("supersaw finite");
        fixture.expectCapturedAudible(1e-3, "supersaw audible");
        fixture.expect(fixture.capturedPeak(0) <= 2.0, "supersaw bounded");

        // Change sawCount and render again.
        fixture.resetCapture();
        fixture.expect(fixture.setSettingUint("sawCount", 4), "sawCount setting updated");
        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "supersaw sawCount=4 frames");
        fixture.expectCapturedFinite("supersaw sawCount=4 finite");
        fixture.expectCapturedAudible(1e-3, "supersaw sawCount=4 audible");

        // Stop silences output.
        if (auto * s = fixture.nodeAs<SupersawNode>())
        {
            fixture.resetCapture();
            s->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped supersaw finite");
            fixture.expectCapturedSilent(1e-7, "stopped supersaw silent");
        }

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "supersaw fixture tears down");
        fixture.autoStart = true;
        fixture.expect(fixture.restart(), "supersaw fixture restarts: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedFinite("restarted supersaw finite");
        fixture.expectCapturedAudible(1e-3, "restarted supersaw audible");
        fixture.expect(fixture.failures() == 0, "supersaw checks pass");
        totalFailures += fixture.failures();
    }

    // Frequency/detune changes remain finite and audible.
    {
        SupersawSmokeFixture fixture;
        fixture.sawCount = 3;
        fixture.frequency = 220.0f;
        fixture.detune = 5.0f;
        fixture.expect(fixture.setUp(), "supersaw 220 fixture sets up: " + fixture.error());
        fixture.render(2048);
        fixture.expectCapturedFinite("supersaw 220 finite");
        fixture.expectCapturedAudible(1e-3, "supersaw 220 audible");
        fixture.expect(fixture.capturedPeak(0) <= 2.0, "supersaw 220 bounded");
        fixture.expect(fixture.failures() == 0, "supersaw frequency checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("supersaw_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "supersaw_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
