// audiodestination_node_oracle_test.cpp
//
// Independent oracle tests for AudioDestinationNode (AudioDestination_1_0):
//  - mono->stereo routing (same mono on both channels), stereo routing and
//    stereo->mono mixdown (0.5*(L+R)), multi-source summation;
//  - exact rendered frame counts and offline sampling-info advancement;
//  - stop/silence and lifecycle/restart semantics with clean capture reset;
//  - unconnected input silence and bounded/no-NaN output.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class DestinationOracleFixture : public NodeTestFixture
{
public:
    enum class Scenario
    {
        Unconnected,
        MonoConstant,
        StereoMerger,
        TwoMonoSum,
        MonoSourceDestinationMono,
        StereoSourceDestinationMono,
    };

    DestinationOracleFixture(Scenario scenario, const NodeFixtureConfig & config)
        : NodeTestFixture(config)
        , _scenario(scenario)
    {
    }

    std::shared_ptr<AudioNode> constructNode(AudioContext &) override
    {
        return destination();
    }

    void createDefaultInputs(AudioNode &) override
    {
        if (_scenario == Scenario::Unconnected)
            return;
        if (_scenario == Scenario::MonoConstant || _scenario == Scenario::MonoSourceDestinationMono)
        {
            auto c = std::make_shared<ConstantSourceNode>(context());
            c->offset()->setValue(0.25f);
            c->offset()->resetSmoothedValue();
            c->start(0.0f);
            connect(c, nodePtr(), 0, 0);
            sources.push_back(c);
        }
        else if (_scenario == Scenario::TwoMonoSum)
        {
            auto a = std::make_shared<ConstantSourceNode>(context());
            a->offset()->setValue(0.125f);
            a->offset()->resetSmoothedValue();
            a->start(0.0f);
            auto b = std::make_shared<ConstantSourceNode>(context());
            b->offset()->setValue(0.25f);
            b->offset()->resetSmoothedValue();
            b->start(0.0f);
            connect(a, nodePtr(), 0, 0);
            connect(b, nodePtr(), 0, 0);
            sources.push_back(a);
            sources.push_back(b);
        }
        else if (_scenario == Scenario::StereoMerger || _scenario == Scenario::StereoSourceDestinationMono)
        {
            left = std::make_shared<ConstantSourceNode>(context());
            left->offset()->setValue(0.25f);
            left->offset()->resetSmoothedValue();
            left->start(0.0f);
            right = std::make_shared<ConstantSourceNode>(context());
            right->offset()->setValue(0.75f);
            right->offset()->resetSmoothedValue();
            right->start(0.0f);
            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            connect(left, merger, 0, 0);
            connect(right, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
    }

    void teardownGraph() override
    {
        sources.clear();
        left.reset();
        right.reset();
        merger.reset();
    }

    Scenario scenario() const { return _scenario; }

    std::vector<std::shared_ptr<ConstantSourceNode>> sources;
    std::shared_ptr<ConstantSourceNode> left;
    std::shared_ptr<ConstantSourceNode> right;
    std::shared_ptr<ChannelMergerNode> merger;

private:
    Scenario _scenario;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Mono -> stereo: mono source copies to both output channels.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        DestinationOracleFixture fixture(DestinationOracleFixture::Scenario::MonoConstant, config);
        fixture.expect(fixture.setUp(), "mono->stereo destination sets up");
        auto * dest = fixture.nodeAs<AudioDestinationNode>();
        fixture.expect(dest != nullptr, "node under test is AudioDestinationNode");
        fixture.expect(fixture.context().isOfflineContext(),
                       "destination oracle runs offline");
        fixture.expect(dynamic_cast<AudioDevice_Null *>(fixture.destination()->device()) != nullptr,
                       "destination uses AudioDevice_Null");
        fixture.render(1000);
        fixture.expectCapturedFrames(1000, "mono->stereo exact frames");
        fixture.expectCapturedFinite("mono->stereo finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "stereo destination captures two channels");
        fixture.expectCapturedPeakNear(0.25, 1e-4, 0, "mono source on left channel");
        fixture.expectCapturedPeakNear(0.25, 1e-4, 1, "mono source on right channel");
        const SamplingInfo & info = fixture.destination()->getSamplingInfo();
        fixture.expect(info.current_sample_frame == 1000,
                       "sampling info frame count advances exactly");
        fixture.expect(std::fabs(info.current_time - 1000.0 / 48000.0) < 1e-9,
                       "sampling info time matches frames / sample rate");
        fixture.expect(std::fabs(info.sampling_rate - 48000.0f) < 1e-6,
                       "sampling info rate matches configuration");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stereo routing via merger: channels preserved independently.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        DestinationOracleFixture fixture(DestinationOracleFixture::Scenario::StereoMerger, config);
        fixture.expect(fixture.setUp(), "stereo destination sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("stereo routing finite");
        fixture.expectCapturedPeakNear(0.25, 1e-4, 0, "stereo left preserved");
        fixture.expectCapturedPeakNear(0.75, 1e-4, 1, "stereo right preserved");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Multiple mono sources sum on both stereo channels (WebAudio speakers).
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        DestinationOracleFixture fixture(DestinationOracleFixture::Scenario::TwoMonoSum, config);
        fixture.expect(fixture.setUp(), "sum destination sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("sum destination finite");
        fixture.expectCapturedPeakNear(0.375, 1e-4, 0, "summed mono left");
        fixture.expectCapturedPeakNear(0.375, 1e-4, 1, "summed mono right");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stereo -> mono destination mixdown: 0.5*(L+R) = 0.5.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        DestinationOracleFixture fixture(
            DestinationOracleFixture::Scenario::StereoSourceDestinationMono, config);
        fixture.expect(fixture.setUp(), "stereo->mono destination sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("stereo->mono finite");
        fixture.expect(fixture.captured().channelCount() == 1,
                       "mono destination captures one channel");
        fixture.expectCapturedPeakNear(0.5, 2e-3, 0,
                                       "stereo downmix averages channels");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Unconnected destination: finite stereo silence, exact frames/time.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        DestinationOracleFixture fixture(DestinationOracleFixture::Scenario::Unconnected, config);
        fixture.expect(fixture.setUp(), "unconnected destination sets up");
        fixture.render(512);
        fixture.expectCapturedFrames(512, "unconnected destination frames");
        fixture.expectCapturedFinite("unconnected destination finite");
        fixture.expectCapturedSilent(1e-7, "unconnected destination silent");
        fixture.expect(fixture.context().currentSampleFrame() == 512,
                       "context frame counter tracks destination");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Accumulated frames, stop/silence, and restart resets capture/time.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        DestinationOracleFixture fixture(DestinationOracleFixture::Scenario::MonoConstant, config);
        fixture.expect(fixture.setUp(), "lifecycle destination sets up");
        fixture.render(512);
        fixture.render(513);
        fixture.expectCapturedFrames(1025, "multi-call destination frames");
        fixture.expect(fixture.context().currentSampleFrame() == 1025,
                       "multi-call destination time accumulates");
        fixture.resetCapture();
        if (!fixture.sources.empty() && fixture.sources[0])
            fixture.sources[0]->stop(0.0f);
        fixture.render(512);
        fixture.expectCapturedFinite("stopped destination finite");
        fixture.expectCapturedSilent(1e-7, "stopped destination silence");
        fixture.tearDown();
        fixture.expect(fixture.restart(), "destination fixture restarts");
        fixture.render(1024);
        fixture.expectCapturedFrames(1024, "restarted destination frames");
        fixture.expectCapturedFinite("restarted destination finite");
        fixture.expectCapturedAudible(1e-3, "restarted destination audible");
        fixture.expect(fixture.context().currentSampleFrame() == 1024,
                       "restart resets sampling frame timeline");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("audiodestination_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "audiodestination_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
