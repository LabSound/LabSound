// clip_powermonitor_regression_test.cpp
//
// Regression coverage for ClipNode and PowerMonitorNode missing bus outputs:
//  - both registry nodes expose one input and one output pin;
//  - ClipNode hard-clip and tanh modes process mono/stereo buses and drive
//    downstream nodes with exact frames/finite/deterministic output;
//  - PowerMonitorNode passes mono/stereo through unchanged, follows input
//    channel counts, computes finite dB readings (including low/silent input
//    clamp), and still works in monitor-only automatic-pull mode.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/ClipNode.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/PowerMonitorNode.h"
#include "LabSound/extended/Registry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class ClipFixture : public NodeTestFixture
{
public:
    explicit ClipFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Clip"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (stereoInput)
        {
            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            leftSource = std::make_shared<ConstantSourceNode>(context());
            leftSource->offset()->setValue(leftValue);
            leftSource->offset()->resetSmoothedValue();
            leftSource->start(0.0f);
            rightSource = std::make_shared<ConstantSourceNode>(context());
            rightSource->offset()->setValue(rightValue);
            rightSource->offset()->resetSmoothedValue();
            rightSource->start(0.0f);
            connect(leftSource, merger, 0, 0);
            connect(rightSource, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
        else
        {
            source = std::make_shared<ConstantSourceNode>(context());
            source->offset()->setValue(inputValue);
            source->offset()->resetSmoothedValue();
            source->start(0.0f);
            connect(source, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & clip = static_cast<ClipNode &>(node);
        clip.setMode(mode);
        if (overrideA)
            clip.aVal()->setValue(a);
        if (overrideB)
            clip.bVal()->setValue(b);
        if (overrideA)
            clip.aVal()->resetSmoothedValue();
        if (overrideB)
            clip.bVal()->resetSmoothedValue();
    }

    void buildDefaultWiring(AudioNode & node) override
    {
        if (useDownstreamGain)
        {
            downstreamGain = std::make_shared<GainNode>(context());
            downstreamGain->gain()->setValue(0.5f);
            downstreamGain->gain()->resetSmoothedValue();
            connect(nodePtr(), downstreamGain, 0, 0);
            connect(downstreamGain, destination(), 0, 0);
            return;
        }
        NodeTestFixture::buildDefaultWiring(node);
    }

    void teardownGraph() override
    {
        source.reset();
        leftSource.reset();
        rightSource.reset();
        merger.reset();
        downstreamGain.reset();
    }

    bool stereoInput = false;
    float inputValue = 0.5f;
    float leftValue = 0.8f;
    float rightValue = -0.8f;
    ClipNode::Mode mode = ClipNode::CLIP;
    bool overrideA = false;
    bool overrideB = false;
    float a = -1.0f;
    float b = 1.0f;
    bool useDownstreamGain = false;
    std::shared_ptr<ConstantSourceNode> source;
    std::shared_ptr<ConstantSourceNode> leftSource;
    std::shared_ptr<ConstantSourceNode> rightSource;
    std::shared_ptr<ChannelMergerNode> merger;
    std::shared_ptr<GainNode> downstreamGain;
};

class PowerMonitorFixture : public NodeTestFixture
{
public:
    explicit PowerMonitorFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "PowerMonitor"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (stereoInput)
        {
            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            leftSource = std::make_shared<ConstantSourceNode>(context());
            leftSource->offset()->setValue(leftValue);
            leftSource->offset()->resetSmoothedValue();
            leftSource->start(0.0f);
            rightSource = std::make_shared<ConstantSourceNode>(context());
            rightSource->offset()->setValue(rightValue);
            rightSource->offset()->resetSmoothedValue();
            rightSource->start(0.0f);
            connect(leftSource, merger, 0, 0);
            connect(rightSource, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
        else if (connectSource)
        {
            source = std::make_shared<ConstantSourceNode>(context());
            source->offset()->setValue(inputValue);
            source->offset()->resetSmoothedValue();
            source->start(0.0f);
            connect(source, nodePtr(), 0, 0);
        }
    }

    void buildDefaultWiring(AudioNode & node) override
    {
        if (monitorOnly)
            return; // no downstream connection; added as automatic pull node by test
        NodeTestFixture::buildDefaultWiring(node);
    }

    void teardownGraph() override
    {
        source.reset();
        leftSource.reset();
        rightSource.reset();
        merger.reset();
    }

    bool stereoInput = false;
    float inputValue = 0.25f;
    float leftValue = 0.25f;
    float rightValue = -0.5f;
    bool connectSource = true;
    bool monitorOnly = false;
    std::shared_ptr<ConstantSourceNode> source;
    std::shared_ptr<ConstantSourceNode> leftSource;
    std::shared_ptr<ConstantSourceNode> rightSource;
    std::shared_ptr<ChannelMergerNode> merger;
};

bool AllSamplesNear(const CapturedAudio & audio, int channel, double expected,
                    double tolerance)
{
    if (channel < 0 || channel >= audio.channelCount() || audio.frames <= 0)
        return false;
    const float * data = audio.channelData(channel);
    if (!data)
        return false;
    for (int i = 0; i < audio.frames; ++i)
    {
        if (!std::isfinite(data[i]) ||
            std::fabs(double(data[i]) - expected) > tolerance)
            return false;
    }
    return true;
}

double ExpectedPowerDb(float totalPower, int channels, int frames)
{
    const double kMinPower = 0.000125;
    double power = totalPower;
    if (!std::isfinite(power) || power < kMinPower)
        power = kMinPower;
    const double rms = std::sqrt(power / (double(channels) * double(frames)));
    return 20.0 * std::log10(rms);
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    // ClipNode construction/descriptor shape.
    {
        ClipFixture fixture;
        fixture.expect(fixture.setUp(), "clip fixture sets up: " + fixture.error());
        auto * clip = fixture.nodeAs<ClipNode>();
        fixture.expect(clip != nullptr, "constructed node is ClipNode");
        fixture.expect(clip && std::string(clip->name()) == "Clip",
                       "node name is Clip");
        fixture.expect(clip && clip->numberOfInputs() == 1,
                       "clip has one input pin");
        fixture.expect(clip && clip->numberOfOutputs() == 1,
                       "clip exposes one bus output pin");
        fixture.expect(clip && clip->output(0) != nullptr &&
                           clip->output(0)->numberOfChannels() == 1,
                       "clip output exists with initial mono channel");
        const AudioNodeDescriptor * desc = ClipNode::desc();
        fixture.expect(desc != nullptr && desc->initialChannelCount == 1,
                       "Clip descriptor initialChannelCount is 1");
        fixture.expect(NodeRegistry::Instance().Descriptor("Clip") != nullptr,
                       "Clip is registered with a descriptor");
        fixture.render(256);
        fixture.expectCapturedFrames(256, "clip pass-through frames");
        fixture.expectCapturedFinite("clip pass-through finite");
        fixture.expectCapturedPeakNear(0.5, 1e-4, 0,
                                       "clip default CLIP [-1,1] passes 0.5");
        fixture.tearDown();
        fixture.expect(fixture.restart(), "clip restarts: " + fixture.error());
        fixture.render(256);
        fixture.expectCapturedFinite("clip restart finite");
        fixture.expectCapturedPeakNear(0.5, 1e-4, 0, "clip restart deterministic");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // ClipNode CLIP mode shaping (mono + stereo channel-count following).
    {
        ClipFixture fixture;
        fixture.inputValue = 0.75f;
        fixture.overrideA = true;
        fixture.overrideB = true;
        fixture.a = -0.25f;
        fixture.b = 0.25f;
        fixture.expect(fixture.setUp(), "clip clamps fixture sets up");
        fixture.render(256);
        fixture.expectCapturedFrames(256, "clip clamp frames");
        fixture.expectCapturedFinite("clip clamp finite");
        fixture.expectCapturedPeakNear(0.25, 1e-4, 0, "clip clamps positive input to max");
        fixture.tearDown();
        totalFailures += fixture.failures();

        NodeFixtureConfig stereoConfig;
        stereoConfig.outputChannels = 2;
        ClipFixture stereoFixture(stereoConfig);
        stereoFixture.stereoInput = true;
        stereoFixture.leftValue = 0.8f;
        stereoFixture.rightValue = -0.8f;
        stereoFixture.overrideA = true;
        stereoFixture.overrideB = true;
        stereoFixture.a = -0.3f;
        stereoFixture.b = 0.3f;
        stereoFixture.expect(stereoFixture.setUp(), "stereo clip fixture sets up");
        stereoFixture.render(512);
        stereoFixture.expectCapturedFrames(512, "stereo clip frames");
        stereoFixture.expectCapturedFinite("stereo clip finite");
        stereoFixture.expect(stereoFixture.captured().channelCount() == 2,
                             "stereo clip captures two channels");
        stereoFixture.expect(AllSamplesNear(stereoFixture.captured(), 0, 0.3, 1e-4),
                             "stereo clip left clamps high");
        stereoFixture.expect(AllSamplesNear(stereoFixture.captured(), 1, -0.3, 1e-4),
                             "stereo clip right clamps low");
        auto * clip = stereoFixture.nodeAs<ClipNode>();
        stereoFixture.expect(clip && clip->output(0)->numberOfChannels() == 2,
                             "clip output channel count follows stereo input");
        stereoFixture.tearDown();
        totalFailures += stereoFixture.failures();

        // Downstream connection: Clip -> Gain(0.5) -> destination.
        ClipFixture downstreamFixture;
        downstreamFixture.useDownstreamGain = true;
        downstreamFixture.inputValue = 0.8f;
        downstreamFixture.overrideA = true;
        downstreamFixture.overrideB = true;
        downstreamFixture.a = -0.4f;
        downstreamFixture.b = 0.4f;
        downstreamFixture.expect(downstreamFixture.setUp(),
                                 "clip downstream fixture sets up");
        downstreamFixture.render(256);
        downstreamFixture.expectCapturedFrames(256, "clip downstream frames");
        downstreamFixture.expectCapturedFinite("clip downstream finite");
        downstreamFixture.expectCapturedPeakNear(0.2, 1e-4, 0,
                                                 "clip drives downstream gain (0.4*0.5)");
        downstreamFixture.tearDown();
        totalFailures += downstreamFixture.failures();
    }

    // ClipNode TANH mode: a=output gain, b=input gain.
    {
        ClipFixture fixture;
        fixture.mode = ClipNode::TANH;
        fixture.inputValue = 0.5f;
        fixture.overrideA = true;
        fixture.overrideB = true;
        fixture.a = 0.5f;
        fixture.b = 2.0f;
        fixture.expect(fixture.setUp(), "clip tanh fixture sets up");
        fixture.render(256);
        fixture.expectCapturedFrames(256, "clip tanh frames");
        fixture.expectCapturedFinite("clip tanh finite");
        const double expected = 0.5 * std::tanh(2.0 * 0.5);
        fixture.expectCapturedPeakNear(expected, 2e-4, 0,
                                       "clip TANH applies a*tanh(b*x)");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // PowerMonitorNode construction/shape.
    {
        PowerMonitorFixture fixture;
        fixture.expect(fixture.setUp(), "power monitor fixture sets up: " + fixture.error());
        auto * monitor = fixture.nodeAs<PowerMonitorNode>();
        fixture.expect(monitor != nullptr, "constructed node is PowerMonitorNode");
        fixture.expect(monitor && std::string(monitor->name()) == "PowerMonitor",
                       "node name is PowerMonitor");
        fixture.expect(monitor && monitor->numberOfInputs() == 1,
                       "power monitor has one input pin");
        fixture.expect(monitor && monitor->numberOfOutputs() == 1,
                       "power monitor exposes one bus output pin");
        fixture.expect(monitor && monitor->output(0) != nullptr &&
                           monitor->output(0)->numberOfChannels() == 1,
                       "power monitor output exists with initial mono channel");
        const AudioNodeDescriptor * desc = PowerMonitorNode::desc();
        fixture.expect(desc != nullptr && desc->initialChannelCount == 1,
                       "PowerMonitor descriptor initialChannelCount is 1");
        fixture.expect(NodeRegistry::Instance().Descriptor("PowerMonitor") != nullptr,
                       "PowerMonitor is registered with a descriptor");
        fixture.expect(monitor && monitor->windowSize() == 128,
                       "power monitor default windowSize is 128");
        fixture.render(256);
        fixture.expectCapturedFrames(256, "power monitor mono frames");
        fixture.expectCapturedFinite("power monitor mono finite");
        fixture.expectCapturedPeakNear(0.25, 1e-5f, 0,
                                       "power monitor mono pass-through exact");
        fixture.expect(monitor && std::isfinite(monitor->db()) &&
                           monitor->db() <= 0.0f,
                       "power monitor reports finite non-positive dB for signal");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // PowerMonitorNode pass-through stereo/channel count + dB reading.
    {
        NodeFixtureConfig stereoConfig;
        stereoConfig.outputChannels = 2;
        PowerMonitorFixture fixture(stereoConfig);
        fixture.stereoInput = true;
        fixture.leftValue = 0.25f;
        fixture.rightValue = -0.5f;
        fixture.expect(fixture.setUp(), "stereo power monitor fixture sets up");
        fixture.render(512);
        fixture.expectCapturedFrames(512, "power monitor stereo frames");
        fixture.expectCapturedFinite("power monitor stereo finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "power monitor stereo captures two channels");
        fixture.expect(AllSamplesNear(fixture.captured(), 0, 0.25, 1e-5),
                       "power monitor left pass-through");
        fixture.expect(AllSamplesNear(fixture.captured(), 1, -0.5, 1e-5),
                       "power monitor right pass-through");
        auto * monitor = fixture.nodeAs<PowerMonitorNode>();
        fixture.expect(monitor && monitor->output(0)->numberOfChannels() == 2,
                       "power monitor output channel count follows stereo input");
        // Last 128-frame quantum: power = 128*(0.25^2 + 0.5^2) = 40;
        // rms = sqrt(40 / (2*128)); dB = 20log10(rms) ~= -8.0618.
        const double expectedDb = ExpectedPowerDb(128.0 * (0.25 * 0.25 + 0.5 * 0.5), 2, 128);
        fixture.expect(monitor && std::isfinite(monitor->db()) &&
                           std::fabs(double(monitor->db()) - expectedDb) < 0.05,
                       "power monitor dB matches stereo RMS formula");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // PowerMonitorNode low/silent input yields finite clamped dB; reset restores 0.
    {
        PowerMonitorFixture fixture;
        fixture.inputValue = 0.0f;
        fixture.expect(fixture.setUp(), "silent power monitor fixture sets up");
        fixture.render(128);
        fixture.expectCapturedFrames(128, "silent power monitor frames");
        fixture.expectCapturedFinite("silent power monitor finite");
        fixture.expectCapturedSilent(1e-7, "silent power monitor pass-through silent");
        auto * monitor = fixture.nodeAs<PowerMonitorNode>();
        const double expectedDb = ExpectedPowerDb(0.0, 1, 128);
        fixture.expect(monitor && std::isfinite(monitor->db()) &&
                           std::fabs(double(monitor->db()) - expectedDb) < 0.05,
                       "silent power monitor clamps to finite min power dB");
        if (monitor)
        {
            ContextRenderLock lock(&fixture.context(), "power monitor reset");
            monitor->reset(lock);
            fixture.expect(monitor->db() == 0.0f, "power monitor reset clears dB");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // PowerMonitorNode monitor-only semantics: no downstream connection, but
    // automatic-pull processing still produces a valid dB reading and a valid
    // optional bus output shape.
    {
        PowerMonitorFixture fixture;
        fixture.monitorOnly = true;
        fixture.inputValue = 0.25f;
        fixture.expect(fixture.setUp(), "monitor-only power monitor fixture sets up");
        fixture.context().addAutomaticPullNode(fixture.nodePtr());
        fixture.render(128);
        fixture.expectCapturedFrames(128, "monitor-only destination frames");
        fixture.expectCapturedSilent(1e-7, "monitor-only destination remains silent");
        auto * monitor = fixture.nodeAs<PowerMonitorNode>();
        const double expectedDb = ExpectedPowerDb(128.0 * 0.25 * 0.25, 1, 128);
        fixture.expect(monitor && std::isfinite(monitor->db()) &&
                           std::fabs(double(monitor->db()) - expectedDb) < 0.05,
                       "monitor-only automatic pull computes dB without downstream wiring");
        fixture.context().removeAutomaticPullNode(fixture.nodePtr());
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("clip_powermonitor_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "clip_powermonitor_regression_test: %d failure(s)\n",
                 totalFailures);
    return 1;
}
