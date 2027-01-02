// sampledaudio_scheduling_regression_test.cpp
//
// Regression coverage for SampledAudioNode scheduling, channel-width
// stability, resampling, and context-shutdown safety:
//  - exact sample starts for start() at absolute times and schedule() at
//    relative times, including delays, starts in the past, and double-precision
//    absolute times after long runtime (10 minutes);
//  - multiple starts in one quantum and stops inside a quantum;
//  - partial-quantum resampler rendering at playback rates 0.5 and 1.5 from a
//    non-zero offset without truncating or zeroing other instances;
//  - the descriptor starts mono so connecting a silent source cannot change a
//    panner's mono/stereo law (no level jump), while stereo source buses widen
//    the output on the first quantum (direct and through a gain);
//  - a 6-channel source bus widens the SampledAudio output from the mono
//    descriptor (including invalidating an in-place render bus) and preserves
//    all six channels through ChannelSplitter/ChannelMerger swapping;
//  - start/schedule/stop after the owning AudioContext has been destroyed do
//    not touch freed context state (weak AudioContextInterface guard retained);
//  - clearSchedules preserves pending bus assignment while clearing pending
//    starts, and one-shot clip completion transitions the scheduler and fires
//    onEnded exactly once.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ChannelSplitterNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/Logging.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr float kRate = 48000.0f;

std::shared_ptr<AudioBus> MakeBus(const std::vector<std::vector<float>> & channels,
                                  float sampleRate = kRate)
{
    if (channels.empty())
        return nullptr;
    const int frames = static_cast<int>(channels[0].size());
    auto bus = std::make_shared<AudioBus>(static_cast<int>(channels.size()), frames);
    bus->setSampleRate(sampleRate);
    for (int c = 0; c < static_cast<int>(channels.size()); ++c)
    {
        float * data = bus->channel(c)->mutableData();
        for (int i = 0; i < frames; ++i)
            data[i] = i < static_cast<int>(channels[c].size()) ? channels[c][i] : 0.0f;
    }
    return bus;
}

int FirstNonZero(const CapturedAudio & audio, int start = 0, int end = -1)
{
    if (end < 0 || end > audio.frames)
        end = audio.frames;
    const float * data = audio.channelData(0);
    for (int i = std::max(0, start); i < end && data; ++i)
        if (std::fabs(data[i]) > 1e-6f)
            return i;
    return -1;
}

int LastNonZero(const CapturedAudio & audio, int start = 0, int end = -1)
{
    if (end < 0 || end > audio.frames)
        end = audio.frames;
    const float * data = audio.channelData(0);
    for (int i = end - 1; i >= std::max(0, start) && data; --i)
        if (std::fabs(data[i]) > 1e-6f)
            return i;
    return -1;
}

int CountNonZero(const CapturedAudio & audio, int start, int end)
{
    if (end > audio.frames)
        end = audio.frames;
    const float * data = audio.channelData(0);
    int count = 0;
    for (int i = std::max(0, start); i < end && data; ++i)
        if (std::fabs(data[i]) > 1e-6f)
            ++count;
    return count;
}

class SampledScheduleFixture : public NodeTestFixture
{
public:
    explicit SampledScheduleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        bus = MakeBus(sourceChannels, busRate);
        auto & sampled = static_cast<SampledAudioNode &>(node);
        sampled.setBus(bus);
        sampled.playbackRate()->setValue(playbackRate);
        sampled.playbackRate()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (!autoSchedule)
            return;
        auto & sampled = static_cast<SampledAudioNode &>(node);
        if (useSchedule)
            sampled.schedule(startWhen, loopCount);
        else
            sampled.start(startWhen, loopCount);
        if (autoStop)
            sampled.stop(stopWhen);
    }

    void teardownGraph() override { bus.reset(); }

    std::vector<std::vector<float>> sourceChannels { { 1.0f } };
    float busRate = kRate;
    bool autoSchedule = true;
    bool useSchedule = false;
    double startWhen = 0.0;
    int loopCount = 0;
    bool autoStop = false;
    double stopWhen = 0.0;
    float playbackRate = 1.0f;
    std::shared_ptr<AudioBus> bus;
};

class MultiChannelBusFixture : public NodeTestFixture
{
public:
    explicit MultiChannelBusFixture(const NodeFixtureConfig & config,
                                    bool swapThroughSplitterMerger)
        : NodeTestFixture(config)
        , swap(swapThroughSplitterMerger)
    {
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        std::vector<std::vector<float>> channels;
        for (int c = 0; c < 6; ++c)
            channels.emplace_back(256, 0.1f * static_cast<float>(c + 1));
        bus = MakeBus(channels);
        static_cast<SampledAudioNode &>(node).setBus(bus);
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<SampledAudioNode &>(node).start(0.0);
    }

    void buildDefaultWiring(AudioNode & node) override
    {
        if (!swap)
        {
            NodeTestFixture::buildDefaultWiring(node);
            return;
        }

        splitter = std::make_shared<ChannelSplitterNode>(context(), 6);
        merger = std::make_shared<ChannelMergerNode>(context(), 6);
        merger->setOutputChannelCount(6);
        connect(nodePtr(), splitter, 0, 0);
        for (int c = 0; c < 6; ++c)
            connect(splitter, merger, 5 - c, c);
        connect(merger, destination(), 0, 0);
    }

    void teardownGraph() override
    {
        splitter.reset();
        merger.reset();
        bus.reset();
    }

    bool swap = false;
    std::shared_ptr<AudioBus> bus;
    std::shared_ptr<ChannelSplitterNode> splitter;
    std::shared_ptr<ChannelMergerNode> merger;
};

class StereoBusFixture : public NodeTestFixture
{
public:
    explicit StereoBusFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        bus = MakeBus({ { 0.25f, 0.25f, 0.25f, 0.25f },
                        { 0.5f, 0.5f, 0.5f, 0.5f } });
        static_cast<SampledAudioNode &>(node).setBus(bus);
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<SampledAudioNode &>(node).start(0.0);
    }

    void buildDefaultWiring(AudioNode & node) override
    {
        if (useGain)
        {
            gain = std::make_shared<GainNode>(context());
            gain->gain()->setValue(0.5f);
            gain->gain()->resetSmoothedValue();
            connect(nodePtr(), gain, 0, 0);
            connect(gain, destination(), 0, 0);
            return;
        }
        NodeTestFixture::buildDefaultWiring(node);
    }

    void teardownGraph() override
    {
        bus.reset();
        gain.reset();
    }

    bool useGain = false;
    std::shared_ptr<AudioBus> bus;
    std::shared_ptr<GainNode> gain;
};

struct ManualOffline
{
    std::shared_ptr<AudioContext> ctx;
    std::shared_ptr<AudioDevice_Null> device;
    std::shared_ptr<AudioDestinationNode> dest;
    std::shared_ptr<AudioBus> bus;
    uint64_t frame = 0;
    float rate = kRate;

    ManualOffline(int channels, float sampleRate)
        : rate(sampleRate)
    {
        AudioStreamConfig inputConfig {};
        AudioStreamConfig outputConfig {};
        outputConfig.device_index = 0;
        outputConfig.desired_channels = static_cast<uint32_t>(channels);
        outputConfig.desired_samplerate = sampleRate;
        ctx = std::make_shared<AudioContext>(true, false);
        device = std::make_shared<AudioDevice_Null>(inputConfig, outputConfig);
        dest = std::make_shared<AudioDestinationNode>(*ctx, device);
        ctx->setDestinationNode(dest);
        ctx->startOfflineRendering();
        bus = std::make_shared<AudioBus>(channels, AudioNode::ProcessingSizeInFrames);
        bus->setSampleRate(sampleRate);
    }

    ~ManualOffline()
    {
        if (ctx)
            ctx->close();
        bus.reset();
        dest.reset();
        device.reset();
        ctx.reset();
    }

    void RenderFrames(int frames, std::vector<float> * capturedChannel0 = nullptr,
                      bool updateFrame = true)
    {
        int remaining = frames;
        while (remaining > 0)
        {
            const int step = std::min(remaining, static_cast<int>(AudioNode::ProcessingSizeInFrames));
            bus->zero();
            SamplingInfo info {};
            info.sampling_rate = rate;
            info.current_sample_frame = frame + static_cast<uint64_t>(step);
            info.current_time =
                static_cast<double>(info.current_sample_frame) / static_cast<double>(rate);
            const auto now = std::chrono::high_resolution_clock::now();
            info.epoch[0] = now;
            info.epoch[1] = now;
            dest->render(nullptr, nullptr, bus.get(), step, info);
            if (capturedChannel0)
            {
                const float * data = bus->channel(0)->data();
                capturedChannel0->insert(capturedChannel0->end(), data, data + step);
            }
            if (updateFrame)
                frame += static_cast<uint64_t>(step);
            remaining -= step;
        }
    }

    // Publish a synthetic destination clock position without rendering the
    // intermediate audio, so exact double-time scheduling can be tested at
    // 10-minute context times quickly.
    void JumpClockTo(uint64_t targetFrame)
    {
        bus->zero();
        SamplingInfo info {};
        info.sampling_rate = rate;
        info.current_sample_frame = targetFrame;
        info.current_time = static_cast<double>(targetFrame) / static_cast<double>(rate);
        const auto now = std::chrono::high_resolution_clock::now();
        info.epoch[0] = now;
        info.epoch[1] = now;
        dest->render(nullptr, nullptr, bus.get(), AudioNode::ProcessingSizeInFrames, info);
        frame = targetFrame;
    }
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    // Descriptor channel width: mono until a bus is played.
    {
        const AudioNodeDescriptor * desc = SampledAudioNode::desc();
        const bool ok = desc && desc->initialChannelCount == 1;
        if (!ok)
        {
            std::fprintf(stderr, "FAIL: SampledAudioNode descriptor initialChannelCount=%d expected 1\n",
                         desc ? desc->initialChannelCount : -1);
            ++totalFailures;
        }
    }

    // Exact absolute start positions for single-sample clicks.
    {
        const int offsets[] = { 0, 1, 37, 100, 333, 777 };
        for (int offset : offsets)
        {
            SampledScheduleFixture fixture;
            fixture.autoSchedule = false;
            const std::string label = "absolute start frame " + std::to_string(offset);
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.nodeAs<SampledAudioNode>()->start(
                static_cast<double>(offset) / static_cast<double>(kRate));
            fixture.render(1024);
            fixture.expectCapturedFrames(1024, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(FirstNonZero(fixture.captured()) == offset,
                           label + " first sample at " +
                               std::to_string(FirstNonZero(fixture.captured())));
            fixture.expect(CountNonZero(fixture.captured(), 0, 1024) == 1,
                           label + " single-sample click");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Exact relative schedule positions.
    {
        const int offsets[] = { 0, 37, 333 };
        for (int offset : offsets)
        {
            SampledScheduleFixture fixture;
            fixture.autoSchedule = false;
            const std::string label = "relative schedule frame " + std::to_string(offset);
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.nodeAs<SampledAudioNode>()->schedule(
                static_cast<double>(offset) / static_cast<double>(kRate));
            fixture.render(1024);
            fixture.expectCapturedFrames(1024, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(FirstNonZero(fixture.captured()) == offset,
                           label + " first sample at " +
                               std::to_string(FirstNonZero(fixture.captured())));
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Absolute start after a non-zero context time; relative schedule counts
    // from the quantum that dequeues it.
    {
        SampledScheduleFixture fixture;
        fixture.autoSchedule = false;
        fixture.expect(fixture.setUp(), "delayed absolute fixture sets up");
        fixture.render(128);
        fixture.resetCapture();
        fixture.nodeAs<SampledAudioNode>()->start(200.0 / kRate);
        fixture.render(256);
        fixture.expect(FirstNonZero(fixture.captured()) == 72,
                       "absolute start at frame 200 lands 72 frames into capture at 128");
        fixture.tearDown();
        totalFailures += fixture.failures();

        SampledScheduleFixture relative;
        relative.autoSchedule = false;
        relative.expect(relative.setUp(), "delayed relative fixture sets up");
        relative.render(180);
        relative.resetCapture();
        relative.nodeAs<SampledAudioNode>()->schedule(50.0 / kRate);
        relative.render(256);
        relative.expect(FirstNonZero(relative.captured()) == 50,
                        "relative schedule after frame 180 lands 50 frames into capture");
        relative.tearDown();
        totalFailures += relative.failures();

        // Start time in the past means start immediately at the next render.
        SampledScheduleFixture past;
        past.autoSchedule = false;
        past.expect(past.setUp(), "past start fixture sets up");
        past.render(256);
        past.resetCapture();
        past.nodeAs<SampledAudioNode>()->start(0.001);
        past.render(128);
        past.expect(FirstNonZero(past.captured()) == 0,
                    "start in the past starts at the next render quantum");
        past.tearDown();
        totalFailures += past.failures();
    }

    // Double-precision absolute start after 10 minutes of context time.
    {
        ManualOffline offline(1, kRate);
        auto bus = MakeBus({ { 1.0f } });
        auto node = std::make_shared<SampledAudioNode>(*offline.ctx);
        node->setBus(bus);
        offline.ctx->connect(offline.dest, node);
        const uint64_t tenMinutes = 600ull * 48000ull;
        offline.JumpClockTo(tenMinutes);
        const double startTime =
            static_cast<double>(tenMinutes + 37ull) / static_cast<double>(kRate);
        node->start(startTime);
        std::vector<float> captured;
        offline.RenderFrames(256, &captured);
        bool foundAt37 = captured.size() >= 38 && std::fabs(captured[37]) > 1e-6f;
        bool elsewhereSilent = true;
        for (size_t i = 0; i < captured.size(); ++i)
            if (i != 37 && std::fabs(captured[i]) > 1e-6f)
                elsewhereSilent = false;
        if (!foundAt37 || !elsewhereSilent)
        {
            std::fprintf(stderr, "FAIL: 10-minute absolute start not exact at frame %llu+37\n",
                         static_cast<unsigned long long>(tenMinutes));
            ++totalFailures;
        }
        node.reset();
    }

    // Two starts in one quantum: both clicks must survive.
    {
        SampledScheduleFixture fixture;
        fixture.autoSchedule = false;
        fixture.expect(fixture.setUp(), "two-start fixture sets up");
        auto * sampled = fixture.nodeAs<SampledAudioNode>();
        sampled->start(10.0 / kRate);
        sampled->start(50.0 / kRate);
        fixture.render(128);
        fixture.expectCapturedFrames(128, "two-start frames");
        fixture.expectCapturedFinite("two-start finite");
        fixture.expect(FirstNonZero(fixture.captured(), 0, 40) == 10,
                       "first start lands at frame 10");
        fixture.expect(FirstNonZero(fixture.captured(), 40, 128) == 50,
                       "second start lands at frame 50");
        fixture.expect(CountNonZero(fixture.captured(), 0, 128) == 2,
                       "both starts produce their click");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // clearSchedules must clear pending schedules without discarding a pending
    // setBus operation, and must still silence a pending start.
    {
        SampledScheduleFixture fixture;
        fixture.autoSchedule = false;
        fixture.sourceChannels = { { 1.0f, 1.0f, 1.0f } };
        fixture.expect(fixture.setUp(), "clearSchedules bus fixture sets up");
        auto * sampled = fixture.nodeAs<SampledAudioNode>();
        sampled->clearSchedules();
        sampled->start(0.0);
        fixture.render(128);
        fixture.expectCapturedFrames(128, "clearSchedules bus frames");
        fixture.expectCapturedFinite("clearSchedules bus finite");
        fixture.expect(FirstNonZero(fixture.captured()) == 0,
                       "clearSchedules preserves pending setBus for later start");

        sampled->start(0.0);
        sampled->clearSchedules();
        fixture.resetCapture();
        fixture.render(128);
        fixture.expectCapturedFrames(128, "clearSchedules pending start frames");
        fixture.expectCapturedSilent(1e-7,
                                     "clearSchedules cancels a pending start");
        sampled->start(0.0);
        fixture.resetCapture();
        fixture.render(128);
        fixture.expectCapturedAudible(1e-3,
                                      "start after clearSchedules remains audible");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // One-shot buffer completion transitions the scheduler out of playing and
    // dispatches onEnded once; a later start still plays.
    {
        SampledScheduleFixture fixture;
        fixture.autoSchedule = false;
        fixture.sourceChannels = { { 0.5f } };
        fixture.expect(fixture.setUp(), "one-shot completion fixture sets up");
        auto * sampled = fixture.nodeAs<SampledAudioNode>();
        int endedCount = 0;
        sampled->setOnEnded([&endedCount]() { ++endedCount; });
        sampled->start(0.0);
        fixture.render(256);
        fixture.expectCapturedFrames(256, "one-shot completion frames");
        fixture.expectCapturedFinite("one-shot completion finite");
        fixture.expectCapturedPeakNear(0.5, 1e-4, 0, "one-shot sample played");
        fixture.context().dispatchEvents();
        fixture.expect(endedCount == 1,
                       "one-shot completion enqueues onEnded exactly once (got " +
                           std::to_string(endedCount) + ")");
        fixture.expect(!sampled->isPlayingOrScheduled(),
                       "one-shot completion leaves scheduler not playing");
        fixture.expect(sampled->playbackState() == SchedulingState::FINISHING,
                       "one-shot completion transitions to FINISHING");

        fixture.resetCapture();
        sampled->start(0.0);
        fixture.render(128);
        fixture.expectCapturedAudible(1e-3,
                                      "restart after one-shot completion is audible");
        fixture.context().dispatchEvents();
        fixture.expect(endedCount == 2,
                       "restarted one-shot completion enqueues onEnded again");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stop within a quantum silences exactly from the stop frame onward.
    {
        SampledScheduleFixture fixture;
        fixture.autoSchedule = false;
        fixture.sourceChannels = { std::vector<float>(256, 1.0f) };
        fixture.expect(fixture.setUp(), "mid-quantum stop fixture sets up");
        auto * sampled = fixture.nodeAs<SampledAudioNode>();
        sampled->start(0.0);
        fixture.render(128);
        fixture.expectCapturedPeakNear(1.0, 1e-4, 0, "source playing before stop");
        fixture.resetCapture();
        sampled->stop(200.0 / kRate); // frame 200, 72 frames into next quantum
        fixture.render(256);
        fixture.expectCapturedFrames(256, "stop capture frames");
        fixture.expectCapturedFinite("stop capture finite");
        const float * data = fixture.captured().channelData(0);
        bool exact = data != nullptr;
        if (data)
        {
            for (int i = 0; i < 72; ++i)
                if (std::fabs(double(data[i]) - 1.0) > 1e-4)
                    exact = false;
            for (int i = 72; i < 256; ++i)
                if (std::fabs(double(data[i])) > 1e-4)
                    exact = false;
        }
        fixture.expect(exact, "stop at frame 200 silences exactly frames 72..255 of next capture");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Resampling at rates 0.5 and 1.5 from a non-zero offset renders partial
    // quanta correctly and does not truncate or erase the instance.
    {
        struct RateCase
        {
            float rate;
            int sourceFrames;
            const char * label;
        };
        const RateCase cases[] = {
            { 0.5f, 64, "playbackRate 0.5 from offset 37" },
            { 1.5f, 64, "playbackRate 1.5 from offset 37" },
        };
        for (const RateCase & c : cases)
        {
            SampledScheduleFixture fixture;
            fixture.autoSchedule = false;
            fixture.playbackRate = c.rate;
            fixture.sourceChannels = { std::vector<float>(c.sourceFrames, 1.0f) };
            const std::string label = c.label;
            fixture.expect(fixture.setUp(), label + " setUp");
            fixture.nodeAs<SampledAudioNode>()->start(37.0 / kRate);
            fixture.render(512);
            fixture.expectCapturedFrames(512, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            const int first = FirstNonZero(fixture.captured());
            const int last = LastNonZero(fixture.captured());
            const int expectedApprox =
                static_cast<int>(std::lround(double(c.sourceFrames) / double(c.rate)));
            fixture.expect(first == 37,
                           label + " first sample at offset 37 (got " +
                               std::to_string(first) + ")");
            fixture.expect(last >= 37 + expectedApprox - 3 &&
                               last <= 37 + expectedApprox + 3,
                           label + " rendered span matches source length/rate (last=" +
                               std::to_string(last) + ", expected ~" +
                               std::to_string(37 + expectedApprox) + ")");
            fixture.expect(CountNonZero(fixture.captured(), 37, 37 + expectedApprox) >=
                               expectedApprox - 2,
                           label + " no dropped samples in partial quanta");
            fixture.expectCapturedPeakNear(1.0, 2e-2, 0, label + " constant level preserved");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Two overlapping resampled instances in one quantum are summed, not
    // erased by each other.
    {
        SampledScheduleFixture fixture;
        fixture.autoSchedule = false;
        fixture.playbackRate = 0.5f;
        fixture.sourceChannels = { std::vector<float>(8, 1.0f) };
        fixture.expect(fixture.setUp(), "two resampled instances fixture sets up");
        auto * sampled = fixture.nodeAs<SampledAudioNode>();
        sampled->start(10.0 / kRate);
        sampled->start(60.0 / kRate);
        fixture.render(128);
        fixture.expectCapturedFrames(128, "two resampled frames");
        fixture.expectCapturedFinite("two resampled finite");
        fixture.expect(FirstNonZero(fixture.captured(), 0, 40) == 10,
                       "first resampled instance starts at 10");
        fixture.expect(FirstNonZero(fixture.captured(), 40, 128) == 60,
                       "second resampled instance starts at 60");
        fixture.expect(CountNonZero(fixture.captured(), 10, 26) >= 14,
                       "first resampled instance retains its span");
        fixture.expect(CountNonZero(fixture.captured(), 60, 76) >= 14,
                       "second resampled instance retains its span");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Connecting a silent mono SampledAudioNode must not change an existing
    // mono panner mix's level (old default stereo output changed the panner
    // to its stereo pan law for the first quantum).
    {
        ManualOffline offline(2, kRate);
        auto source = std::make_shared<ConstantSourceNode>(*offline.ctx);
        source->offset()->setValue(0.5f);
        source->offset()->resetSmoothedValue();
        source->start(0.0);
        auto panner = std::make_shared<StereoPannerNode>(*offline.ctx);
        panner->pan()->setValue(0.3f);
        panner->pan()->resetSmoothedValue();
        offline.ctx->connect(panner, source);
        offline.ctx->connect(offline.dest, panner);

        std::vector<float> baseline;
        offline.RenderFrames(256, &baseline);

        auto silent = std::make_shared<SampledAudioNode>(*offline.ctx);
        auto silentBus = MakeBus({ std::vector<float>(64, 0.0f) });
        silent->setBus(silentBus);
        offline.ctx->connect(panner, silent);

        std::vector<float> after;
        offline.RenderFrames(256, &after);
        bool equal = baseline.size() == after.size();
        double maxDiff = 0.0;
        for (size_t i = 0; i < baseline.size() && i < after.size(); ++i)
        {
            maxDiff = std::max(maxDiff, std::fabs(double(baseline[i]) - double(after[i])));
            if (maxDiff > 1e-6)
                equal = false;
        }
        if (!equal)
        {
            std::fprintf(stderr,
                         "FAIL: connecting silent SampledAudio changed panner output (maxDiff=%g)\n",
                         maxDiff);
            ++totalFailures;
        }
        silent.reset();
        panner.reset();
        source.reset();
    }

    // Stereo SampledAudio buses widen on the first quantum, direct and through
    // a downstream gain.
    {
        NodeFixtureConfig config;
        config.sampleRate = kRate;
        config.outputChannels = 2;
        StereoBusFixture direct(config);
        direct.useGain = false;
        direct.expect(direct.setUp(), "stereo direct fixture sets up");
        direct.render(128);
        direct.expectCapturedFrames(128, "stereo direct frames");
        direct.expectCapturedFinite("stereo direct finite");
        direct.expect(direct.captured().channelCount() == 2,
                      "stereo direct captures two channels");
        direct.expectCapturedPeakNear(0.25, 1e-5, 0, "stereo direct left first quantum");
        direct.expectCapturedPeakNear(0.5, 1e-5, 1, "stereo direct right first quantum");
        direct.tearDown();
        totalFailures += direct.failures();

        StereoBusFixture throughGain(config);
        throughGain.useGain = true;
        throughGain.expect(throughGain.setUp(), "stereo gain fixture sets up");
        throughGain.render(128);
        throughGain.expectCapturedFrames(128, "stereo gain frames");
        throughGain.expectCapturedFinite("stereo gain finite");
        throughGain.expect(throughGain.captured().channelCount() == 2,
                           "stereo gain captures two channels");
        throughGain.expectCapturedPeakNear(0.125, 1e-5, 0,
                                           "stereo through gain left first quantum");
        throughGain.expectCapturedPeakNear(0.25, 1e-5, 1,
                                           "stereo through gain right first quantum");
        throughGain.tearDown();
        totalFailures += throughGain.failures();
    }

    // Six-channel SampledAudio source widens from the mono descriptor.
    // First into a mono destination, so the output initially had a matching
    // in-place destination bus; setNumberOfChannels(6) must invalidate that
    // in-place bus and render all six channels instead of the stale bus
    // (issue #186). Then route six channels through Splitter -> swapped
    // Merger -> six-channel destination and verify each channel survives.
    {
        NodeFixtureConfig monoConfig;
        monoConfig.sampleRate = kRate;
        monoConfig.outputChannels = 1;
        MultiChannelBusFixture monoFixture(monoConfig, false);
        monoFixture.expect(monoFixture.setUp(),
                           "six-channel mono-destination fixture sets up");
        monoFixture.render(256);
        monoFixture.expectCapturedFrames(256, "six-channel mono-destination frames");
        monoFixture.expect(monoFixture.captured().channelCount() == 1,
                           "six-channel source renders through mono destination");
        monoFixture.expectCapturedFinite("six-channel mono-destination finite");
        monoFixture.expect(monoFixture.capturedPeak(0) > 1e-3,
                           "six-channel mono-destination is audible");
        auto * monoNode = monoFixture.nodeAs<SampledAudioNode>();
        monoFixture.expect(monoNode && monoNode->output(0)->numberOfChannels() == 6,
                           "SampledAudio output settles at six channels");
        {
            ContextRenderLock lock(&monoFixture.context(), "six-channel bus check");
            AudioBus * activeBus = monoNode ? monoNode->output(0)->bus(lock) : nullptr;
            monoFixture.expect(activeBus && activeBus->numberOfChannels() == 6,
                               "active output bus is six channels after widening");
        }
        monoFixture.tearDown();
        totalFailures += monoFixture.failures();

        NodeFixtureConfig sixConfig;
        sixConfig.sampleRate = kRate;
        sixConfig.outputChannels = 6;
        MultiChannelBusFixture sixFixture(sixConfig, true);
        sixFixture.expect(sixFixture.setUp(),
                          "six-channel splitter/merger fixture sets up");
        sixFixture.render(128);
        sixFixture.expectCapturedFrames(128, "six-channel swapped frames");
        sixFixture.expect(sixFixture.captured().channelCount() == 6,
                          "six-channel swapped capture has six channels");
        sixFixture.expectCapturedFinite("six-channel swapped finite");
        const CapturedAudio & swapped = sixFixture.captured();
        for (int c = 0; c < 6; ++c)
        {
            const float expected = 0.1f * static_cast<float>(6 - c);
            bool channelMatches = true;
            for (int i = 0; i < swapped.frames; ++i)
            {
                if (std::fabs(swapped.sample(c, i) - expected) > 1e-5f)
                {
                    channelMatches = false;
                    break;
                }
            }
            sixFixture.expect(channelMatches,
                              "splitter/merger swapped channel " + std::to_string(c) +
                                  " matches source channel " + std::to_string(5 - c));
        }
        sixFixture.tearDown();
        totalFailures += sixFixture.failures();
    }

    // Context-shutdown safety: the weak AudioContextInterface guard is kept,
    // so scheduling calls after context destruction safely no-op.
    {
        std::shared_ptr<SampledAudioNode> node;
        auto bus = MakeBus({ std::vector<float>(64, 0.5f) });
        {
            ManualOffline offline(1, kRate);
            node = std::make_shared<SampledAudioNode>(*offline.ctx);
            node->setBus(bus);
            offline.ctx->connect(offline.dest, node);
            node->start(0.0);
            offline.RenderFrames(128);
        } // context/destination/device destroyed while node remains alive
        node->start(1.0);
        node->schedule(0.25);
        node->stop(2.0);
        if (node->getCursor() > 0)
        {
            // Cursor is from the last rendered quantum; scheduling after
            // shutdown must not have touched the context or panic.
        }
        node.reset();
        bus.reset();
    }

    if (totalFailures == 0)
    {
        std::printf("sampledaudio_scheduling_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "sampledaudio_scheduling_regression_test: %d failure(s)\n",
                 totalFailures);
    return 1;
}
