// panner_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for Panner_1_0 (PannerNode).
//
// Node-specific wiring notes:
//  - Panner is a processor with one mono/stereo input and one stereo output.
//    The fixture destination must be configured with two output channels.
//    The minimal graph is mono source -> panner (EqualPower) -> stereo
//    destination.
//  - position/orientation/velocity are AudioParams; panning/distance models
//    and distance/cone values are AudioSettings. Default panning model is
//    EqualPower; default distance model is inverse with refDistance 1,
//    maxDistance 10000, rolloffFactor 1. The listener defaults to the origin
//    facing -Z with +Y up.
//  - Position +X pans hard right, -X hard left, and the origin gives an
//    equal-power center image. Distance gain attenuates by the inverse model.
//
// Covered smoke focus: registry defaults, minimal mono->panner->stereo wiring,
// center/left/right position panning, basic distance attenuation, source
// start/stop silence, unconnected-input silence, teardown, and restart.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PannerNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class PannerSmokeFixture : public NodeTestFixture
{
public:
    explicit PannerSmokeFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (!connectInput)
            return;
        source = std::make_shared<OscillatorNode>(context());
        source->setType(SINE);
        source->frequency()->setValue(440.0f);
        source->frequency()->resetSmoothedValue();
        source->amplitude()->setValue(0.5f);
        source->amplitude()->resetSmoothedValue();
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<PannerNode &>(node);
        panner.setPanningModel(EQUALPOWER);
        panner.setDistanceModel(distanceModel);
        panner.setRefDistance(refDistance);
        panner.setMaxDistance(maxDistance);
        panner.setRolloffFactor(rolloffFactor);
        panner.setPosition(positionX, positionY, positionZ);
    }

    void scheduleScenario(AudioNode &) override
    {
        if (source && autoStartSource)
            source->start(0.0f);
    }

    void teardownGraph() override { source.reset(); }

    std::shared_ptr<OscillatorNode> source;
    bool connectInput = true;
    bool autoStartSource = true;
    PannerNode::DistanceModel distanceModel = PannerNode::INVERSE_DISTANCE;
    float refDistance = 1.0f;
    float maxDistance = 10000.0f;
    float rolloffFactor = 1.0f;
    float positionX = 0.0f;
    float positionY = 0.0f;
    float positionZ = 0.0f;
};

NodeFixtureConfig StereoConfig()
{
    NodeFixtureConfig config;
    config.sampleRate = 48000.0f;
    config.outputChannels = 2;
    return config;
}

double ChannelRms(const CapturedAudio & audio, int channel)
{
    const float * data = audio.channelData(channel);
    if (!data || audio.frames <= 0)
        return 0.0;
    double sum = 0.0;
    for (int i = 0; i < audio.frames; ++i)
        sum += double(data[i]) * double(data[i]);
    return std::sqrt(sum / double(audio.frames));
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Defaults, minimal mono -> EqualPower panner -> stereo wiring, center image,
    // unconnected silence, start/stop, teardown, and restart.
    {
        PannerSmokeFixture fixture(StereoConfig());
        fixture.expect(fixture.setUp(), "panner fixture sets up: " + fixture.error());
        auto * panner = fixture.nodeAs<PannerNode>();
        fixture.expect(panner != nullptr, "constructed node is PannerNode");
        if (panner)
        {
            fixture.expect(std::string(panner->name()) == "Panner", "node name is Panner");
            fixture.expect(panner->numberOfInputs() == 1, "panner has one input");
            fixture.expect(panner->numberOfOutputs() == 1, "panner has one output");
            fixture.expect(panner->panningModel() == EQUALPOWER,
                           "default panning model is EqualPower");
            fixture.expect(fixture.findParam("positionX") != nullptr, "positionX param exists");
            fixture.expect(fixture.findParam("positionY") != nullptr, "positionY param exists");
            fixture.expect(fixture.findParam("positionZ") != nullptr, "positionZ param exists");
            fixture.expect(fixture.findParam("orientationX") != nullptr,
                           "orientationX param exists");
            fixture.expect(fixture.findSetting("panningMode") != nullptr,
                           "panningMode setting exists");
            fixture.expect(fixture.findSetting("distanceModel") != nullptr,
                           "distanceModel setting exists");
        }

        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "center panner frames");
        fixture.expectCapturedFinite("center panner finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "panner captures stereo output");
        const double leftRms = ChannelRms(fixture.captured(), 0);
        const double rightRms = ChannelRms(fixture.captured(), 1);
        const double inputRms = 0.5 / std::sqrt(2.0);
        const double centerRms = inputRms / std::sqrt(2.0);
        fixture.expect(std::fabs(leftRms - centerRms) < 0.02,
                       "center pan left RMS matches equal-power center");
        fixture.expect(std::fabs(rightRms - centerRms) < 0.02,
                       "center pan right RMS matches equal-power center");
        fixture.expect(std::fabs(leftRms - rightRms) < 0.01,
                       "center pan is balanced left/right");

        // Stop the source: panner output becomes silence.
        if (fixture.source)
        {
            fixture.resetCapture();
            fixture.source->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("panner stopped finite");
            fixture.expectCapturedSilent(1e-7, "panner output silent after source stop");
        }

        // Teardown and restart the fixture.
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "panner fixture tears down");
        fixture.expect(fixture.restart(), "panner fixture restarts: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedFinite("restarted panner finite");
        fixture.expectCapturedAudible(1e-3, "restarted panner audible");
        fixture.expect(fixture.failures() == 0, "panner default/start/stop checks pass");
        totalFailures += fixture.failures();
    }

    // Position panning: +X hard right, -X hard left; distance inverse gain at 2x.
    {
        PannerSmokeFixture rightFixture(StereoConfig());
        rightFixture.positionX = 1.0f;
        rightFixture.expect(rightFixture.setUp(), "right panner sets up: " + rightFixture.error());
        rightFixture.render(2048);
        rightFixture.expectCapturedFinite("right panner finite");
        const double srcRms = 0.5 / std::sqrt(2.0);
        const double rightRms = ChannelRms(rightFixture.captured(), 1);
        const double leftRms = ChannelRms(rightFixture.captured(), 0);
        rightFixture.expect(std::fabs(rightRms - srcRms) < 0.03,
                            "source at +X routes full level to right channel");
        rightFixture.expect(leftRms < 1e-4, "source at +X is silent on left channel");
        rightFixture.expect(rightFixture.failures() == 0, "right pan checks pass");
        totalFailures += rightFixture.failures();

        PannerSmokeFixture leftFixture(StereoConfig());
        leftFixture.positionX = -1.0f;
        leftFixture.expect(leftFixture.setUp(), "left panner sets up: " + leftFixture.error());
        leftFixture.render(2048);
        leftFixture.expectCapturedFinite("left panner finite");
        const double leftOut = ChannelRms(leftFixture.captured(), 0);
        const double rightOut = ChannelRms(leftFixture.captured(), 1);
        leftFixture.expect(std::fabs(leftOut - srcRms) < 0.03,
                           "source at -X routes full level to left channel");
        leftFixture.expect(rightOut < 1e-4, "source at -X is silent on right channel");
        leftFixture.expect(leftFixture.failures() == 0, "left pan checks pass");
        totalFailures += leftFixture.failures();

        PannerSmokeFixture farFixture(StereoConfig());
        farFixture.positionX = 2.0f;
        farFixture.expect(farFixture.setUp(), "far panner sets up: " + farFixture.error());
        farFixture.render(2048);
        farFixture.expectCapturedFinite("far panner finite");
        const double farRightRms = ChannelRms(farFixture.captured(), 1);
        farFixture.expect(std::fabs(farRightRms - srcRms * 0.5) < 0.03,
                          "distance 2 with ref 1/rolloff 1 halves inverse gain");
        farFixture.expect(ChannelRms(farFixture.captured(), 0) < 1e-4,
                          "far source remains silent on left channel");
        farFixture.expect(farFixture.failures() == 0, "distance checks pass");
        totalFailures += farFixture.failures();
    }

    // Unconnected input renders stereo silence cleanly.
    {
        PannerSmokeFixture fixture(StereoConfig());
        fixture.connectInput = false;
        fixture.expect(fixture.setUp(), "unconnected panner sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFrames(512, "unconnected panner frames");
        fixture.expectCapturedFinite("unconnected panner finite");
        fixture.expectCapturedSilent(1e-7, "unconnected panner is silent");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "unconnected panner remains stereo");
        fixture.expect(fixture.failures() == 0, "unconnected panner checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("panner_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "panner_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
