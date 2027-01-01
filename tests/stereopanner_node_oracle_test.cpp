// stereopanner_node_oracle_test.cpp
//
// Independent oracle tests for StereoPannerNode (StereoPanner_1_0):
//  - equal-power pan law for mono input across [-1, 1] and power invariance;
//  - stereo-input equal-power formulas, channel isolation/dominance, extremes;
//  - pan clamping outside [-1, 1];
//  - de-zippered automation continuity and settled target;
//  - bounded/no-NaN stereo output.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/StereoPannerNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;

class StereoPannerOracleFixture : public NodeTestFixture
{
public:
    explicit StereoPannerOracleFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "StereoPanner"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (stereoInput)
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
        else
        {
            left = std::make_shared<ConstantSourceNode>(context());
            left->offset()->setValue(leftLevel);
            left->offset()->resetSmoothedValue();
            left->start(0.0f);
            connect(left, nodePtr(), 0, 0);
        }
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

    bool stereoInput = false;
    float leftLevel = 1.0f;
    float rightLevel = 1.0f;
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

    // Mono equal-power pan law across [-1, 1] and L^2+R^2 = 1.
    {
        const double pans[] = {-1.0, -0.75, -0.5, -0.25, 0.0, 0.25, 0.5, 0.75, 1.0};
        for (double pan : pans)
        {
            StereoPannerOracleFixture fixture(StereoConfig());
            fixture.stereoInput = false;
            fixture.leftLevel = 1.0f;
            fixture.pan = static_cast<float>(pan);
            const std::string label = "mono pan " + std::to_string(pan);
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(256);
            fixture.expectCapturedFinite(label + " finite");
            const double radian = (pan * 0.5 + 0.5) * (kPi * 0.5);
            const double expectedL = std::cos(radian);
            const double expectedR = std::sin(radian);
            fixture.expect(fixture.captured().channelCount() == 2,
                           label + " stereo output");
            fixture.expect(std::fabs(fixture.capturedPeak(0) - expectedL) < 2e-3,
                           label + " left gain matches cos law");
            fixture.expect(std::fabs(fixture.capturedPeak(1) - expectedR) < 2e-3,
                           label + " right gain matches sin law");
            const double l = fixture.capturedPeak(0);
            const double r = fixture.capturedPeak(1);
            fixture.expect(std::fabs(l * l + r * r - 1.0) < 5e-3,
                           label + " equal-power energy sum");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Stereo input equal-power stereo panner formulas and extremes.
    {
        struct PanCase { double pan; double expectedL; double expectedR; };
        const PanCase cases[] = {
            {-1.0, 2.0, 0.0},
            {-0.5, 1.0 + std::cos(kPi * 0.25), std::sin(kPi * 0.25)},
            {0.0, 1.0, 1.0},
            {0.5, std::cos(kPi * 0.25), 1.0 + std::sin(kPi * 0.25)},
            {1.0, 0.0, 2.0},
        };
        for (const PanCase & c : cases)
        {
            StereoPannerOracleFixture fixture(StereoConfig());
            fixture.stereoInput = true;
            fixture.leftLevel = 1.0f;
            fixture.rightLevel = 1.0f;
            fixture.pan = static_cast<float>(c.pan);
            const std::string label = "stereo pan " + std::to_string(c.pan);
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(256);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(std::fabs(fixture.capturedPeak(0) - c.expectedL) < 3e-3,
                           label + " left channel matches stereo equal-power law");
            fixture.expect(std::fabs(fixture.capturedPeak(1) - c.expectedR) < 3e-3,
                           label + " right channel matches stereo equal-power law");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Pan values outside [-1, 1] clamp to hard left/right.
    {
        StereoPannerOracleFixture leftClamp(StereoConfig());
        leftClamp.pan = -5.0f;
        leftClamp.expect(leftClamp.setUp(), "negative clamp fixture sets up");
        leftClamp.render(256);
        leftClamp.expectCapturedFinite("negative clamp finite");
        leftClamp.expect(std::fabs(leftClamp.capturedPeak(0) - 1.0) < 2e-3 &&
                             leftClamp.capturedPeak(1) < 1e-4,
                         "pan below -1 clamps hard left");
        leftClamp.tearDown();
        totalFailures += leftClamp.failures();

        StereoPannerOracleFixture rightClamp(StereoConfig());
        rightClamp.pan = 5.0f;
        rightClamp.expect(rightClamp.setUp(), "positive clamp fixture sets up");
        rightClamp.render(256);
        rightClamp.expectCapturedFinite("positive clamp finite");
        rightClamp.expect(rightClamp.capturedPeak(0) < 1e-4 &&
                              std::fabs(rightClamp.capturedPeak(1) - 1.0) < 2e-3,
                          "pan above 1 clamps hard right");
        rightClamp.tearDown();
        totalFailures += rightClamp.failures();
    }

    // Automation/de-zipper continuity: pan 0 -> 1 over a mono constant source.
    {
        StereoPannerOracleFixture fixture(StereoConfig());
        fixture.leftLevel = 0.5f;
        fixture.pan = 0.0f;
        fixture.expect(fixture.setUp(), "pan automation fixture sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("pan initial finite");
        const double baseline = 0.5 * std::cos(kPi * 0.25);
        fixture.resetCapture();
        fixture.expect(fixture.setParam("pan", 1.0f, false), "pan target updated");
        fixture.render(48000);
        fixture.expectCapturedFinite("pan transition finite");
        const float * left = fixture.captured().channelData(0);
        const float * right = fixture.captured().channelData(1);
        double maxStep = 0.0;
        double previousL = baseline;
        double previousR = baseline;
        for (int i = 0; i < fixture.captured().frames; ++i)
        {
            maxStep = std::max(maxStep, std::fabs(double(left[i]) - previousL));
            maxStep = std::max(maxStep, std::fabs(double(right[i]) - previousR));
            previousL = left[i];
            previousR = right[i];
        }
        fixture.expect(maxStep < 0.01, "pan transition is de-zippered without clicks");
        double tailLeft = 0.0, tailRight = 0.0;
        for (int i = 48000 - 256; i < 48000; ++i)
        {
            tailLeft = std::max(tailLeft, double(std::fabs(left[i])));
            tailRight = std::max(tailRight, double(std::fabs(right[i])));
        }
        fixture.expect(tailLeft < 0.01, "pan settles left channel to silence");
        fixture.expect(std::fabs(tailRight - 0.5) < 0.01,
                       "pan settles right channel to target gain");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("stereopanner_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "stereopanner_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
