// stereopanner_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for StereoPanner_1_0
// (StereoPannerNode).
//
// Node-specific wiring notes:
//  - Processor with one stereo input and one stereo output (output channel
//    count is always 2; configure the fixture destination with 2 channels).
//    `pan` is an AudioParam in [-1, 1] with default 0 (center).
//    Minimal graph: two ConstantSourceNodes -> ChannelMergerNode(2) -> stereo
//    panner -> destination. At pan=0 stereo passes through unchanged; pan=-1
//    mixes toward left only; pan=+1 mixes toward right only (equal-power).
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/StereoPannerNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class StereoPannerSmokeFixture : public NodeTestFixture
{
public:
    explicit StereoPannerSmokeFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "StereoPanner"; }

    void createDefaultInputs(AudioNode &) override
    {
        left = std::make_shared<ConstantSourceNode>(context());
        left->offset()->setValue(leftLevel);
        left->offset()->resetSmoothedValue();
        left->start(0.0f);

        right = std::make_shared<ConstantSourceNode>(context());
        right->offset()->setValue(rightLevel);
        right->offset()->resetSmoothedValue();
        right->start(0.0f);

        merger = std::make_shared<ChannelMergerNode>(context(), 2);
        merger->setOutputChannelCount(2);
        connect(left, merger, 0, 0);
        connect(right, merger, 1, 0);
        connect(merger, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        if (!pinPan)
            return;
        auto & panner = static_cast<StereoPannerNode &>(node);
        panner.pan()->setValue(pan);
        panner.pan()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        left.reset();
        right.reset();
        merger.reset();
    }

    float leftLevel = 0.25f;
    float rightLevel = 0.5f;
    float pan = 0.0f;
    bool pinPan = true;
    std::shared_ptr<ConstantSourceNode> left;
    std::shared_ptr<ConstantSourceNode> right;
    std::shared_ptr<ChannelMergerNode> merger;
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

    // Defaults: pan 0, stereo pass-through; stereo output channels.
    {
        StereoPannerSmokeFixture fixture(StereoConfig());
        fixture.pinPan = false;
        fixture.expect(fixture.setUp(), "stereopanner fixture sets up: " + fixture.error());
        auto * panner = fixture.nodeAs<StereoPannerNode>();
        fixture.expect(panner != nullptr, "constructed node is StereoPannerNode");
        if (panner)
        {
            fixture.expect(std::string(panner->name()) == "StereoPanner",
                           "node name is StereoPanner");
            fixture.expect(panner->numberOfInputs() == 1, "stereopanner has one input");
            fixture.expect(panner->numberOfOutputs() == 1, "stereopanner has one output");
            fixture.expect(fixture.findParam("pan") != nullptr, "pan param exists");
            fixture.expect(std::fabs(panner->pan()->defaultValue()) < 1e-6,
                           "default pan is 0 (center)");
            fixture.expect(std::fabs(panner->pan()->minValue() - (-1.0)) < 1e-6 &&
                               std::fabs(panner->pan()->maxValue() - 1.0) < 1e-6,
                           "pan range is [-1, 1]");
        }
        fixture.render(512);
        fixture.expectCapturedFrames(512, "stereopanner frames");
        fixture.expectCapturedFinite("stereopanner finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "stereopanner captures stereo");
        fixture.expectCapturedPeakNear(0.25, 1e-3, 0, "center pan preserves left level");
        fixture.expectCapturedPeakNear(0.5, 1e-3, 1, "center pan preserves right level");
        if (fixture.left)
        {
            fixture.resetCapture();
            fixture.left->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped left source finite");
        }
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "stereopanner tears down");
        fixture.pinPan = true;
        fixture.expect(fixture.restart(), "stereopanner restarts: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFinite("restarted stereopanner finite");
        fixture.expectCapturedAudible(1e-3, "restarted stereopanner audible");
        fixture.expect(fixture.failures() == 0, "stereopanner default checks pass");
        totalFailures += fixture.failures();
    }

    // Extreme pan left: right channel silent, left carries both channels.
    {
        StereoPannerSmokeFixture fixture(StereoConfig());
        fixture.pan = -1.0f;
        fixture.expect(fixture.setUp(), "panner left fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFinite("panner left finite");
        fixture.expectCapturedPeakNear(0.75, 2e-3, 0, "hard-left left channel sums inputs");
        fixture.expect(fixture.capturedPeak(1) < 1e-4, "hard-left right channel silent");
        fixture.expect(fixture.failures() == 0, "panner left checks pass");
        totalFailures += fixture.failures();
    }

    // Extreme pan right: left channel silent, right carries both channels.
    {
        StereoPannerSmokeFixture fixture(StereoConfig());
        fixture.pan = 1.0f;
        fixture.expect(fixture.setUp(), "panner right fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFinite("panner right finite");
        fixture.expect(fixture.capturedPeak(0) < 1e-4, "hard-right left channel silent");
        fixture.expectCapturedPeakNear(0.75, 2e-3, 1, "hard-right right channel sums inputs");
        fixture.expect(fixture.failures() == 0, "panner right checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("stereopanner_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "stereopanner_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
