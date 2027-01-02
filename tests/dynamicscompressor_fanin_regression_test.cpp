// dynamicscompressor_fanin_regression_test.cpp
//
// Regression coverage for DynamicsCompressorNode mixed-channel multi-source
// fan-in:
//  - two stereo branches (including lazy-width ChannelMerger/Gain branches)
//    directly fan in to one compressor input without an explicit mixer;
//  - mixed mono/stereo and three-source fan-in render safely;
//  - exact frames, finite/bounded/audible stereo output, deterministic fresh
//    renders, channel-count alignment, and no crash under sanitizers.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/Logging.h"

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

class CompressorFanInFixture : public NodeTestFixture
{
public:
    enum class Scenario
    {
        TwoStereoMergers,
        TwoStereoGainBranches,
        StereoPlusMono,
        ThreeSourcesMixed,
        MonoOnly,
    };

    explicit CompressorFanInFixture(Scenario scenario, const NodeFixtureConfig & config)
        : NodeTestFixture(config)
        , scenario(scenario)
    {
    }

    const char * nodeTypeId() const override { return "DynamicsCompressor"; }

    std::shared_ptr<ConstantSourceNode> MakeConstant(const std::string & name, float value)
    {
        auto source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(value);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        nodes.push_back(source);
        (void)name;
        return source;
    }

    std::shared_ptr<ChannelMergerNode> MakeStereo(const std::string & name,
                                                  float leftValue, float rightValue)
    {
        auto merger = std::make_shared<ChannelMergerNode>(context(), 2);
        merger->setOutputChannelCount(2);
        auto left = MakeConstant(name + "_L", leftValue);
        auto right = MakeConstant(name + "_R", rightValue);
        connect(left, merger, 0, 0);
        connect(right, merger, 1, 0);
        nodes.push_back(merger);
        return merger;
    }

    void createDefaultInputs(AudioNode & node) override
    {
        if (scenario == Scenario::TwoStereoMergers)
        {
            auto a = MakeStereo("a", 0.30f, 0.10f);
            auto b = MakeStereo("b", 0.20f, 0.35f);
            connect(a, nodePtr(), 0, 0);
            connect(b, nodePtr(), 0, 0);
        }
        else if (scenario == Scenario::TwoStereoGainBranches)
        {
            auto source = MakeStereo("source", 0.40f, 0.30f);
            auto g1 = std::make_shared<GainNode>(context());
            g1->gain()->setValue(0.5f);
            g1->gain()->resetSmoothedValue();
            auto g2 = std::make_shared<GainNode>(context());
            g2->gain()->setValue(0.75f);
            g2->gain()->resetSmoothedValue();
            connect(source, g1, 0, 0);
            connect(source, g2, 0, 0);
            connect(g1, nodePtr(), 0, 0);
            connect(g2, nodePtr(), 0, 0);
            nodes.push_back(g1);
            nodes.push_back(g2);
        }
        else if (scenario == Scenario::StereoPlusMono)
        {
            auto stereo = MakeStereo("stereo", 0.45f, 0.20f);
            auto mono = MakeConstant("mono", 0.15f);
            connect(stereo, nodePtr(), 0, 0);
            connect(mono, nodePtr(), 0, 0);
        }
        else if (scenario == Scenario::ThreeSourcesMixed)
        {
            auto stereoA = MakeStereo("a", 0.35f, 0.10f);
            auto stereoB = MakeStereo("b", 0.20f, 0.40f);
            auto mono = MakeConstant("mono", 0.15f);
            connect(stereoA, nodePtr(), 0, 0);
            connect(stereoB, nodePtr(), 0, 0);
            connect(mono, nodePtr(), 0, 0);
        }
        else
        {
            auto mono = MakeConstant("mono", 0.5f);
            connect(mono, nodePtr(), 0, 0);
        }
        (void)node;
    }

    void teardownGraph() override { nodes.clear(); }

    Scenario scenario;
    std::vector<std::shared_ptr<AudioNode>> nodes;
};

NodeFixtureConfig StereoConfig()
{
    NodeFixtureConfig config;
    config.sampleRate = 48000.0f;
    config.outputChannels = 2;
    config.renderQuantumFrames = 128;
    return config;
}

double MaxChannelDifference(const CapturedAudio & audio)
{
    if (audio.frames <= 0 || audio.channelCount() < 2)
        return 0.0;
    double maxDiff = 0.0;
    const float * left = audio.channelData(0);
    const float * right = audio.channelData(1);
    for (int i = 0; i < audio.frames; ++i)
        maxDiff = std::max(maxDiff, std::fabs(double(left[i]) - double(right[i])));
    return maxDiff;
}

bool PeakInRange(const CapturedAudio & audio, int begin, int end,
                 double & peakLeft, double & peakRight)
{
    peakLeft = 0.0;
    peakRight = 0.0;
    if (audio.channelCount() < 2)
        return false;
    begin = std::max(0, begin);
    end = std::min(audio.frames, end);
    const float * left = audio.channelData(0);
    const float * right = audio.channelData(1);
    for (int i = begin; i < end; ++i)
    {
        peakLeft = std::max(peakLeft, double(std::fabs(left[i])));
        peakRight = std::max(peakRight, double(std::fabs(right[i])));
    }
    return true;
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    struct ScenarioCase
    {
        CompressorFanInFixture::Scenario scenario;
        int expectedCompressorChannels;
        const char * name;
        bool expectStereoDifference;
    };
    const ScenarioCase cases[] = {
        { CompressorFanInFixture::Scenario::TwoStereoMergers, 2, "two-stereo-mergers", true },
        { CompressorFanInFixture::Scenario::TwoStereoGainBranches, 2,
          "two-stereo-gain-branches", true },
        { CompressorFanInFixture::Scenario::StereoPlusMono, 2, "stereo-plus-mono", true },
        { CompressorFanInFixture::Scenario::ThreeSourcesMixed, 2, "three-sources-mixed", true },
        { CompressorFanInFixture::Scenario::MonoOnly, 1, "mono-only", false },
    };

    for (const ScenarioCase & c : cases)
    {
        const std::string label = c.name;
        CompressorFanInFixture fixture(c.scenario, StereoConfig());
        fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
        fixture.render(2048);
        fixture.expectCapturedFrames(2048, label + " exact frames");
        fixture.expectCapturedFinite(label + " finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       label + " destination captures stereo");
        const AudioMetrics metrics = fixture.capturedMetrics();
        fixture.expect(metrics.peak <= 10.0, label + " bounded output");
        double leftPeakAfterDelay = 0.0, rightPeakAfterDelay = 0.0;
        PeakInRange(fixture.captured(), 512, 2048, leftPeakAfterDelay, rightPeakAfterDelay);
        fixture.expect(leftPeakAfterDelay > 1e-4 && rightPeakAfterDelay > 1e-4,
                       label + " audible on both destination channels after pre-delay");

        auto * compressor = fixture.nodeAs<DynamicsCompressorNode>();
        fixture.expect(compressor != nullptr, label + " node is DynamicsCompressorNode");
        fixture.expect(compressor &&
                           compressor->output(0)->numberOfChannels() ==
                               c.expectedCompressorChannels,
                       label + " compressor output channels align with input bus");
        fixture.expect(compressor && std::isfinite(compressor->reduction()->value()),
                       label + " reduction readback finite");

        if (c.expectStereoDifference)
        {
            const double diff = MaxChannelDifference(fixture.captured());
            fixture.expect(diff > 1e-4,
                           label + " processes both stereo channels independently (diff=" +
                               std::to_string(diff) + ")");
        }

        // Fresh-process determinism for the same topology/input values.
        CompressorFanInFixture repeat(c.scenario, StereoConfig());
        repeat.expect(repeat.setUp(), label + " repeat fixture sets up");
        repeat.render(2048);
        repeat.expectCapturedFrames(2048, label + " repeat frames");
        repeat.expectCapturedFinite(label + " repeat finite");
        double maxDiff = 0.0;
        const int channels = std::min(fixture.captured().channelCount(),
                                      repeat.captured().channelCount());
        for (int ch = 0; ch < channels; ++ch)
        {
            const float * a = fixture.captured().channelData(ch);
            const float * b = repeat.captured().channelData(ch);
            for (int i = 0; i < 2048 && a && b; ++i)
                maxDiff = std::max(maxDiff, std::fabs(double(a[i]) - double(b[i])));
        }
        repeat.expect(maxDiff < 1e-6,
                      label + " deterministic output across fresh renders (maxDiff=" +
                          std::to_string(maxDiff) + ")");

        fixture.tearDown();
        repeat.tearDown();
        totalFailures += fixture.failures();
        totalFailures += repeat.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("dynamicscompressor_fanin_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "dynamicscompressor_fanin_regression_test: %d failure(s)\n",
                 totalFailures);
    return 1;
}
