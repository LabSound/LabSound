// recorder_node_regression_test.cpp
//
// Regression coverage for RecorderNode stereo capture:
//  - createBusFromRecording(false) preserves distinct L/R channels instead of
//    duplicating channel 0 into every channel;
//  - returned buses have exact frame counts/lengths, sample rate, and remain
//    valid across later renders/extractions (buffer lifetime safety);
//  - pass-through output conforms to stereo input channels;
//  - mixToMono averages channels at matching sample indices;
//  - custom AudioStreamConfig capture path works and reports configured rate;
//  - reset clears captured data without disturbing a previously extracted bus.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/RecorderNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

class RecorderRegressionFixture : public NodeTestFixture
{
public:
    explicit RecorderRegressionFixture(const NodeFixtureConfig & config,
                                       bool useCustomConfig = false)
        : NodeTestFixture(config)
        , customConfig(useCustomConfig)
    {
    }

    const char * nodeTypeId() const override { return "Recorder"; }

    std::shared_ptr<AudioNode> constructNode(AudioContext & ctx) override
    {
        if (customConfig)
        {
            AudioStreamConfig streamConfig {};
            streamConfig.device_index = 0;
            streamConfig.desired_channels = 2;
            streamConfig.desired_samplerate = config().sampleRate;
            return std::make_shared<RecorderNode>(ctx, streamConfig);
        }
        return NodeTestFixture::constructNode(ctx);
    }

    void createDefaultInputs(AudioNode &) override
    {
        left = std::make_shared<ConstantSourceNode>(context());
        left->offset()->setValue(0.25f);
        left->offset()->resetSmoothedValue();
        left->start(0.0f);

        right = std::make_shared<ConstantSourceNode>(context());
        right->offset()->setValue(-0.5f);
        right->offset()->resetSmoothedValue();
        right->start(0.0f);

        merger = std::make_shared<ChannelMergerNode>(context(), 2);
        merger->setOutputChannelCount(2);
        connect(left, merger, 0, 0);
        connect(right, merger, 1, 0);
        connect(merger, nodePtr(), 0, 0);
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoRecord)
            static_cast<RecorderNode &>(node).startRecording();
    }

    void teardownGraph() override
    {
        left.reset();
        right.reset();
        merger.reset();
    }

    bool customConfig = false;
    bool autoRecord = true;
    std::shared_ptr<ConstantSourceNode> left;
    std::shared_ptr<ConstantSourceNode> right;
    std::shared_ptr<ChannelMergerNode> merger;
};

bool AllNear(const AudioBus * bus, int channel, int frames, float expected, float tol = 1e-6f)
{
    if (!bus || channel < 0 || channel >= bus->numberOfChannels() || bus->length() < frames)
        return false;
    const float * data = bus->channel(channel)->data();
    for (int i = 0; i < frames; ++i)
        if (std::fabs(data[i] - expected) > tol)
            return false;
    return true;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Default registry RecorderNode: stereo capture, exact lengths across
    // chunked renders, extracted bus lifetime, pass-through stereo, and mono mix.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        RecorderRegressionFixture fixture(config);
        fixture.expect(fixture.setUp(), "recorder fixture sets up: " + fixture.error());
        auto * recorder = fixture.nodeAs<RecorderNode>();
        fixture.expect(recorder != nullptr, "node under test is RecorderNode");

        fixture.render(512);
        fixture.expectCapturedFrames(512, "recorder pass-through frames");
        fixture.expectCapturedFinite("recorder pass-through finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "recorder pass-through preserves stereo");
        fixture.expect(AllNear(fixture.captureAsBus().get(), 0, 512, 0.25f) &&
                           AllNear(fixture.captureAsBus().get(), 1, 512, -0.5f),
                       "recorder pass-through preserves distinct L/R");
        const double expectedLen512 = 512.0 / 48000.0;
        fixture.expect(std::fabs(double(recorder->recordedLengthInSeconds()) - expectedLen512) <
                           1e-5,
                       "recordedLengthInSeconds reports first chunk length");

        std::unique_ptr<AudioBus> bus1 = recorder->createBusFromRecording(false);
        fixture.expect(bus1 != nullptr, "createBusFromRecording(false) returns bus");
        if (bus1)
        {
            fixture.expect(bus1->numberOfChannels() == 2,
                           "stereo recording extracts two channels (no duplication)");
            fixture.expect(bus1->length() == 512, "first recording bus length exact");
            fixture.expect(std::fabs(bus1->sampleRate() - 48000.0f) < 1e-3f,
                           "recording bus sample rate preserved");
            fixture.expect(AllNear(bus1.get(), 0, 512, 0.25f),
                           "recording bus left channel contains left source only");
            fixture.expect(AllNear(bus1.get(), 1, 512, -0.5f),
                           "recording bus right channel contains right source only");
        }

        // Extraction clears the buffer; a second capture starts empty.
        fixture.expect(recorder->createBusFromRecording(false) == nullptr,
                       "second extraction with empty recording returns null");
        fixture.expect(std::fabs(recorder->recordedLengthInSeconds()) < 1e-9f,
                       "recorded length resets after extraction");

        // Keep a copy of channel 1 from bus1, render more frames, and verify
        // bus1 storage remains untouched by later renders/extractions.
        std::vector<float> bus1Right;
        if (bus1)
        {
            const float * r = bus1->channel(1)->data();
            bus1Right.assign(r, r + 512);
        }
        fixture.resetCapture();
        fixture.render(303);
        fixture.expectCapturedFrames(303, "second recorder render frames");
        fixture.expectCapturedFinite("second recorder render finite");
        fixture.expect(AllNear(fixture.captureAsBus().get(), 0, 303, 0.25f) &&
                           AllNear(fixture.captureAsBus().get(), 1, 303, -0.5f),
                       "second recorder render preserves pass-through stereo");

        if (bus1)
        {
            const float * r = bus1->channel(1)->data();
            bool unchanged = true;
            for (int i = 0; i < 512; ++i)
                if (r[i] != bus1Right[static_cast<size_t>(i)])
                    unchanged = false;
            fixture.expect(unchanged && bus1->length() == 512 && bus1->numberOfChannels() == 2,
                           "first recording bus remains valid after later renders");
        }
        std::unique_ptr<AudioBus> bus2 = recorder->createBusFromRecording(false);
        fixture.expect(bus2 != nullptr, "second createBusFromRecording returns bus");
        if (bus2)
        {
            fixture.expect(bus2->numberOfChannels() == 2 && bus2->length() == 303,
                           "second recording bus preserves stereo and exact second length");
            fixture.expect(AllNear(bus2.get(), 0, 303, 0.25f) &&
                               AllNear(bus2.get(), 1, 303, -0.5f),
                           "second recording bus channels distinct and correct");
        }
        if (bus1)
        {
            const float * r = bus1->channel(1)->data();
            bool unchanged = true;
            for (int i = 0; i < 512; ++i)
                if (r[i] != bus1Right[static_cast<size_t>(i)])
                    unchanged = false;
            fixture.expect(unchanged,
                           "first bus still unchanged after second extraction");
        }

        // Mono mixdown: average of stereo channels at matching indices.
        recorder->startRecording();
        fixture.resetCapture();
        fixture.render(400);
        recorder->stopRecording();
        std::unique_ptr<AudioBus> monoBus = recorder->createBusFromRecording(true);
        fixture.expect(monoBus != nullptr, "mixToMono extraction returns bus");
        if (monoBus)
        {
            fixture.expect(monoBus->numberOfChannels() == 1 && monoBus->length() == 400,
                           "mixToMono returns one channel of exact length");
            fixture.expect(AllNear(monoBus.get(), 0, 400, 0.5f * (0.25f - 0.5f)),
                           "mixToMono averages L/R at matching indices");
        }

        // reset clears the in-progress recording; previously extracted bus
        // remains intact.
        recorder->startRecording();
        fixture.resetCapture();
        fixture.render(64);
        {
            ContextRenderLock lock(&fixture.context(), "recorder reset test");
            recorder->reset(lock);
        }
        recorder->stopRecording();
        fixture.expect(recorder->createBusFromRecording(false) == nullptr,
                       "reset clears buffered recording");
        if (bus1)
            fixture.expect(AllNear(bus1.get(), 0, 512, 0.25f) &&
                               AllNear(bus1.get(), 1, 512, -0.5f),
                           "reset leaves previously extracted bus intact");

        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Custom AudioStreamConfig capture path (direct constructor, not registry).
    {
        NodeFixtureConfig config;
        config.sampleRate = 44100.0f;
        config.outputChannels = 2;
        RecorderRegressionFixture fixture(config, true);
        fixture.expect(fixture.setUp(), "custom-config recorder sets up: " + fixture.error());
        auto * recorder = fixture.nodeAs<RecorderNode>();
        fixture.expect(recorder != nullptr, "custom-config node is RecorderNode");
        fixture.render(128);
        fixture.render(77);
        recorder->stopRecording();
        fixture.expect(std::fabs(double(recorder->recordedLengthInSeconds()) -
                                 (205.0 / 44100.0)) < 1e-5,
                       "custom-config recorded length uses configured sample rate");
        std::unique_ptr<AudioBus> bus = recorder->createBusFromRecording(false);
        fixture.expect(bus != nullptr, "custom-config extraction returns bus");
        if (bus)
        {
            fixture.expect(bus->numberOfChannels() == 2 && bus->length() == 205,
                           "custom-config stereo capture preserves exact frames/channels");
            fixture.expect(std::fabs(bus->sampleRate() - 44100.0f) < 1e-3f,
                           "custom-config recording bus sample rate matches config");
            fixture.expect(AllNear(bus.get(), 0, 205, 0.25f) &&
                               AllNear(bus.get(), 1, 205, -0.5f),
                           "custom-config stereo channels distinct and correct");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("recorder_node_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "recorder_node_regression_test: %d failure(s)\n", totalFailures);
    return 1;
}
