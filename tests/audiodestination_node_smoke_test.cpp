// audiodestination_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for AudioDestination_1_0
// (AudioDestinationNode).
//
// Node-specific wiring notes:
//  - The destination is the terminal node of the offline context: one input,
//    no outputs. The NodeRegistry intentionally returns null for
//    AudioDestination because construction needs an AudioDevice, so this
//    fixture supplies its own destination node (the fixture's offline
//    AudioDevice_Null destination) as the node under test. The minimal graph
//    is a mono source -> destination, with the destination configured stereo
//    so both channel capture and frame behavior are exercised.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class DestinationSmokeFixture : public NodeTestFixture
{
public:
    explicit DestinationSmokeFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    std::shared_ptr<AudioNode> constructNode(AudioContext &) override
    {
        return destination();
    }

    void createDefaultInputs(AudioNode & node) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(level);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
        (void)node;
    }

    void teardownGraph() override { source.reset(); }

    float level = 0.25f;
    std::shared_ptr<ConstantSourceNode> source;
};

NodeFixtureConfig StereoConfig()
{
    NodeFixtureConfig config;
    config.sampleRate = 48000.0f;
    config.outputChannels = 2;
    return config;
}

} // namespace

int main()
{
    int totalFailures = 0;

    DestinationSmokeFixture fixture(StereoConfig());
    fixture.expect(fixture.setUp(), "destination fixture sets up: " + fixture.error());
    auto * dest = fixture.nodeAs<AudioDestinationNode>();
    fixture.expect(dest != nullptr, "node under test is AudioDestinationNode");
    if (dest)
    {
        fixture.expect(std::string(dest->name()) == "AudioDestination",
                       "node name is AudioDestination");
        fixture.expect(dest->numberOfInputs() == 1, "destination has one input");
        fixture.expect(dest->numberOfOutputs() == 1,
                       "destination exposes its descriptor channel output");
        fixture.expect(dest->device() != nullptr, "destination owns an AudioDevice");
        fixture.expect(dynamic_cast<AudioDevice_Null *>(dest->device()) != nullptr,
                       "offline fixture destination uses AudioDevice_Null");
    }
    fixture.expect(fixture.context().isOfflineContext(),
                   "destination runs in offline context");

    // Exact frames and channel capture; mono source -> stereo destination.
    fixture.render(1000);
    fixture.expectCapturedFrames(1000, "destination exact frames");
    fixture.expectCapturedFinite("destination finite");
    fixture.expect(fixture.captured().channelCount() == 2,
                   "destination outputs configured stereo channels");
    fixture.expectCapturedPeakNear(0.25, 1e-3, 0, "destination left channel level");
    fixture.expectCapturedPeakNear(0.25, 1e-3, 1, "destination right channel level");
    fixture.expect(fixture.context().currentSampleFrame() == 1000,
                   "destination sampling info advances frame counter");

    // Multi-call frame accounting.
    fixture.resetCapture();
    fixture.render(512);
    fixture.render(513);
    fixture.expectCapturedFrames(1025, "destination accumulated frames");

    // Stop source -> destination renders silence.
    if (fixture.source)
    {
        fixture.resetCapture();
        fixture.source->stop(0.0f);
        fixture.render(512);
        fixture.expectCapturedFinite("stopped destination finite");
        fixture.expectCapturedSilent(1e-7, "destination silence after source stop");
    }

    fixture.tearDown();
    fixture.expect(!fixture.isSetUp(), "destination fixture tears down");
    fixture.expect(fixture.restart(), "destination fixture restarts: " + fixture.error());
    fixture.render(1024);
    fixture.expectCapturedFinite("restarted destination finite");
    fixture.expectCapturedAudible(1e-3, "restarted destination audible");
    fixture.expectCapturedFrames(1024, "restarted destination frames");
    fixture.expect(fixture.failures() == 0, "destination checks pass");
    totalFailures += fixture.failures();

    if (totalFailures == 0)
    {
        std::printf("audiodestination_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "audiodestination_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
