// gain_node_oracle_test.cpp
//
// Independent oracle tests for GainNode (Gain_1_0):
//  - analytic linear law y = g*x across negative/zero/positive/extreme gains;
//  - sine amplitude/frequency oracle;
//  - time-varying y=(g_intrinsic + modulator)*x modulation;
//  - stereo channel independence;
//  - de-zippered gain-change continuity and settled silence;
//  - reset/restart behavior and bounded/no-NaN output.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"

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

class GainOracleFixture : public NodeTestFixture
{
public:
    enum class SourceKind { Constant, Sine, Stereo };
    enum class ModulatorKind { None, Constant, Sine };

    explicit GainOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Gain"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (sourceKind == SourceKind::Constant)
        {
            constant = std::make_shared<ConstantSourceNode>(context());
            constant->offset()->setValue(sourceLevel);
            constant->offset()->resetSmoothedValue();
            constant->start(0.0f);
            connect(constant, nodePtr(), 0, 0);
        }
        else if (sourceKind == SourceKind::Sine)
        {
            sine = std::make_shared<OscillatorNode>(context());
            sine->setType(SINE);
            sine->frequency()->setValue(sourceHz);
            sine->frequency()->resetSmoothedValue();
            sine->amplitude()->setValue(sourceLevel);
            sine->amplitude()->resetSmoothedValue();
            sine->start(0.0f);
            connect(sine, nodePtr(), 0, 0);
        }
        else if (sourceKind == SourceKind::Stereo)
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

        if (modulatorKind == ModulatorKind::Constant)
        {
            modulatorConst = std::make_shared<ConstantSourceNode>(context());
            modulatorConst->offset()->setValue(modulatorConstant);
            modulatorConst->offset()->resetSmoothedValue();
            modulatorConst->start(0.0f);
            context().connectParam(static_cast<GainNode &>(*nodePtr()).gain(),
                                   modulatorConst, 0);
        }
        else if (modulatorKind == ModulatorKind::Sine)
        {
            modulatorSine = std::make_shared<OscillatorNode>(context());
            modulatorSine->setType(SINE);
            modulatorSine->frequency()->setValue(modulatorHz);
            modulatorSine->frequency()->resetSmoothedValue();
            modulatorSine->amplitude()->setValue(modulatorAmplitude);
            modulatorSine->amplitude()->resetSmoothedValue();
            modulatorSine->start(0.0f);
            context().connectParam(static_cast<GainNode &>(*nodePtr()).gain(),
                                   modulatorSine, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        if (!pinGain)
            return;
        auto & gain = static_cast<GainNode &>(node);
        gain.gain()->setValue(gainValue);
        gain.gain()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        constant.reset();
        sine.reset();
        left.reset();
        right.reset();
        merger.reset();
        modulatorConst.reset();
        modulatorSine.reset();
    }

    SourceKind sourceKind = SourceKind::Constant;
    ModulatorKind modulatorKind = ModulatorKind::None;
    float sourceLevel = 0.5f;
    float sourceHz = 1000.0f;
    float leftLevel = 0.4f;
    float rightLevel = 0.8f;
    float modulatorConstant = 0.25f;
    float modulatorHz = 100.0f;
    float modulatorAmplitude = 0.2f;
    float gainValue = 1.0f;
    bool pinGain = true;

    std::shared_ptr<ConstantSourceNode> constant;
    std::shared_ptr<OscillatorNode> sine;
    std::shared_ptr<ConstantSourceNode> left;
    std::shared_ptr<ConstantSourceNode> right;
    std::shared_ptr<ChannelMergerNode> merger;
    std::shared_ptr<ConstantSourceNode> modulatorConst;
    std::shared_ptr<OscillatorNode> modulatorSine;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Linear gain law across negative, zero, positive, and extreme gain values.
    {
        const double gains[] = {-1.0, 0.0, 0.25, 1.0, 4.0, 10000.0};
        for (double g : gains)
        {
            GainOracleFixture fixture;
            fixture.sourceKind = GainOracleFixture::SourceKind::Constant;
            fixture.sourceLevel = 0.5f;
            fixture.gainValue = static_cast<float>(g);
            const std::string label = "gain law g=" + std::to_string(g);
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(256);
            fixture.expectCapturedFrames(256, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            const double expected = 0.5 * g;
            const float * data = fixture.captured().channelData(0);
            double maxErr = 0.0;
            for (int i = 0; i < 256 && data; ++i)
                maxErr = std::max(maxErr, std::fabs(double(data[i]) - expected));
            fixture.expect(maxErr < 1e-3 * std::max(1.0, std::fabs(expected)),
                           label + " matches y = g*x");
            if (g == 0.0)
                fixture.expectCapturedSilent(1e-7, "zero gain produces silence");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Sine amplitude/frequency oracle against independent analytic reference.
    {
        GainOracleFixture fixture;
        fixture.sourceKind = GainOracleFixture::SourceKind::Sine;
        fixture.sourceHz = 1000.0f;
        fixture.sourceLevel = 0.5f;
        fixture.gainValue = 0.25f;
        fixture.expect(fixture.setUp(), "gain sine oracle sets up");
        fixture.render(2048);
        fixture.expectCapturedFinite("gain sine oracle finite");
        const ToneMeasurement tone = MeasureTone(fixture.captured().channelData(0),
                                                  fixture.captured().frames, 48000, 4096);
        fixture.expect(CheckToneFrequency(tone, 1000.0).passed,
                       "gain sine preserves frequency");
        fixture.expect(CheckToneAmplitude(tone, 0.125).passed,
                       "gain sine multiplies amplitude by 0.25");
        const float * data = fixture.captured().channelData(0);
        double maxErr = 0.0;
        const double omega = 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
        for (int i = 0; i < 2048 && data; ++i)
        {
            const double expected = 0.125 * std::sin(omega * double(i));
            maxErr = std::max(maxErr, std::fabs(double(data[i]) - expected));
        }
        fixture.expect(maxErr < 0.02, "gain sine matches analytic sine reference");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Output -> param modulation: y = (0.5 + 0.2*sin(2*pi*100t)) * 0.5.
    {
        GainOracleFixture fixture;
        fixture.sourceKind = GainOracleFixture::SourceKind::Constant;
        fixture.sourceLevel = 0.5f;
        fixture.gainValue = 0.5f;
        fixture.modulatorKind = GainOracleFixture::ModulatorKind::Sine;
        fixture.modulatorHz = 100.0f;
        fixture.modulatorAmplitude = 0.2f;
        fixture.expect(fixture.setUp(), "gain modulation oracle sets up");
        fixture.render(2048);
        fixture.expectCapturedFinite("gain modulation finite");
        const float * data = fixture.captured().channelData(0);
        const double wm = 2.0 * 3.14159265358979323846 * 100.0 / 48000.0;
        double maxErr = 0.0;
        for (int i = 0; i < 2048 && data; ++i)
        {
            const double expected = 0.5 * (0.5 + 0.2 * std::sin(wm * double(i)));
            maxErr = std::max(maxErr, std::fabs(double(data[i]) - expected));
        }
        fixture.expect(maxErr < 0.02, "gain modulation matches analytic envelope");
        fixture.tearDown();
        totalFailures += fixture.failures();

        GainOracleFixture constantMod;
        constantMod.sourceKind = GainOracleFixture::SourceKind::Constant;
        constantMod.sourceLevel = 0.5f;
        constantMod.gainValue = 0.5f;
        constantMod.modulatorKind = GainOracleFixture::ModulatorKind::Constant;
        constantMod.modulatorConstant = 0.25f;
        constantMod.expect(constantMod.setUp(), "gain constant modulation sets up");
        constantMod.render(512);
        constantMod.expectCapturedPeakNear(0.5 * 0.75, 2e-3, 0,
                                           "constant modulation sums with intrinsic gain");
        constantMod.tearDown();
        totalFailures += constantMod.failures();
    }

    // Stereo channel independence.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        GainOracleFixture fixture(config);
        fixture.sourceKind = GainOracleFixture::SourceKind::Stereo;
        fixture.leftLevel = 0.4f;
        fixture.rightLevel = 0.8f;
        fixture.gainValue = 0.5f;
        fixture.expect(fixture.setUp(), "stereo gain oracle sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("stereo gain finite");
        fixture.expectCapturedPeakNear(0.2, 1e-3, 0, "stereo gain scales left");
        fixture.expectCapturedPeakNear(0.4, 1e-3, 1, "stereo gain scales right");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // De-zippered gain change continuity and settled silence.
    {
        GainOracleFixture fixture;
        fixture.sourceKind = GainOracleFixture::SourceKind::Constant;
        fixture.sourceLevel = 0.5f;
        fixture.gainValue = 1.0f;
        fixture.expect(fixture.setUp(), "gain continuity fixture sets up");
        fixture.render(512);
        fixture.expectCapturedPeakNear(0.5, 1e-3, 0, "gain unity baseline");
        fixture.resetCapture();
        fixture.expect(fixture.setParam("gain", 0.0f, false), "gain change parameter set");
        fixture.render(2048);
        fixture.expectCapturedFinite("gain change finite");
        const float * data = fixture.captured().channelData(0);
        double maxStep = 0.0;
        bool nonIncreasing = true;
        double previous = 0.5;
        for (int i = 0; i < 2048 && data; ++i)
        {
            maxStep = std::max(maxStep, std::fabs(double(data[i]) - previous));
            if (double(data[i]) > previous + 1e-6)
                nonIncreasing = false;
            previous = data[i];
        }
        fixture.expect(maxStep < 0.01, "gain change is de-zippered (no click)");
        fixture.expect(nonIncreasing, "gain decrease is monotonic");
        double tailPeak = 0.0;
        for (int i = 2048 - 256; i < 2048 && data; ++i)
            tailPeak = std::max(tailPeak, double(std::fabs(data[i])));
        fixture.expect(tailPeak < 1e-4, "gain change settles to silence");

        fixture.expect(fixture.restart(), "gain fixture restarts");
        fixture.render(512);
        fixture.expectCapturedPeakNear(0.5, 1e-3, 0,
                                       "restart restores pinned gain immediately");
        fixture.tearDown();
        fixture.expect(fixture.failures() == 0, "gain continuity/restart checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("gain_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "gain_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
