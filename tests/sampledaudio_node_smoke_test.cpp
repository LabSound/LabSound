// sampledaudio_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for SampledAudio_1_0
// (SampledAudioNode).
//
// Node-specific wiring notes:
//  - SampledAudio is a scheduled source with one output and no inputs. It has
//    no sound until a source AudioBus is assigned (setBus) and a playback is
//    scheduled (start/schedule), which queues work consumed during rendering.
//  - The `sourceBus` setting and setBus are asynchronous: fixture pinDefaults
//    assigns a bus loaded through loadAudioAsset(); scheduleScenario queues
//    the playback scenario. The minimal graph connects output 0 directly to
//    the offline destination.
//  - The output conforms to the source bus channel count and resamples when the
//    source bus sample rate differs from the context sample rate.
//
// Covered smoke focus: registry defaults, source-bus asset loading, default
// playback, schedule timing/loop controls, start/stop/teardown, and missing
// asset failure handling.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/SampledAudioNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class SampledAudioSmokeFixture : public NodeTestFixture
{
public:
    enum class Mode
    {
        None,
        Start,
        Schedule,
        ScheduleDelayed,
        ScheduleLoopOnce,
    };

    explicit SampledAudioSmokeFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & sampled = static_cast<SampledAudioNode &>(node);
        sourceBus = loadAudioAsset(assetPath, mixToMono);
        if (sourceBus)
            sampled.setBus(sourceBus);
        sampled.playbackRate()->setValue(playbackRate);
        sampled.playbackRate()->resetSmoothedValue();
        sampled.detune()->setValue(0.0f);
        sampled.detune()->resetSmoothedValue();
        sampled.dopplerRate()->setValue(1.0f);
        sampled.dopplerRate()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        auto & sampled = static_cast<SampledAudioNode &>(node);
        switch (mode)
        {
        case Mode::None:
            break;
        case Mode::Start:
            sampled.start(0.0f);
            break;
        case Mode::Schedule:
            sampled.schedule(0.0f);
            break;
        case Mode::ScheduleDelayed:
            sampled.schedule(delaySeconds);
            break;
        case Mode::ScheduleLoopOnce:
            sampled.schedule(0.0f, 1);
            break;
        }
    }

    void teardownGraph() override { sourceBus.reset(); }

    bool assetLoaded() const { return sourceBus != nullptr; }

    std::string assetPath;
    bool mixToMono = true;
    Mode mode = Mode::Start;
    float delaySeconds = 0.0f;
    float playbackRate = 1.0f;
    std::shared_ptr<AudioBus> sourceBus;
};

double RangePeak(const CapturedAudio & audio, int startFrame, int endFrame)
{
    const int frames = audio.frames;
    const int begin = std::max(0, startFrame);
    const int end = std::min(frames, endFrame);
    double peak = 0.0;
    for (int c = 0; c < audio.channelCount(); ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = begin; i < end; ++i)
            peak = std::max(peak, double(std::fabs(data[i])));
    }
    return peak;
}

} // namespace

int main()
{
    const std::string samplePath = std::string(LABSOUND_TEST_SAMPLE_DIR) + "/snare.wav";
    int totalFailures = 0;

    // Registry construction, defaults, asset load, default playback start,
    // tail silence, stop, and teardown.
    {
        SampledAudioSmokeFixture fixture;
        fixture.assetPath = samplePath;
        fixture.mode = SampledAudioSmokeFixture::Mode::Start;
        fixture.expect(fixture.setUp(), "sampled fixture sets up: " + fixture.error());
        auto * sampled = fixture.nodeAs<SampledAudioNode>();
        fixture.expect(sampled != nullptr, "constructed node is SampledAudioNode");
        if (sampled)
        {
            fixture.expect(std::string(sampled->name()) == "SampledAudio",
                           "node name is SampledAudio");
            fixture.expect(sampled->numberOfInputs() == 0,
                           "SampledAudio has no inputs");
            fixture.expect(sampled->numberOfOutputs() == 1,
                           "SampledAudio has one output");
            fixture.expect(fixture.findParam("playbackRate") != nullptr,
                           "playbackRate param exists");
            fixture.expect(fixture.findParam("detune") != nullptr,
                           "detune param exists");
            fixture.expect(fixture.findParam("dopplerRate") != nullptr,
                           "dopplerRate param exists");
            fixture.expect(fixture.findSetting("sourceBus") != nullptr,
                           "sourceBus setting exists");
            fixture.expect(std::fabs(fixture.findParam("playbackRate")->defaultValue() - 1.0f) < 1e-6,
                           "default playbackRate is 1");
            fixture.expect(std::fabs(fixture.findParam("detune")->defaultValue()) < 1e-6,
                           "default detune is 0");
            fixture.expect(std::fabs(fixture.findParam("dopplerRate")->defaultValue() - 1.0f) < 1e-6,
                           "default dopplerRate is 1");
        }
        fixture.expect(fixture.assetLoaded(), "fixture loaded source bus asset");
        if (!fixture.sourceBus)
        {
            ++totalFailures;
        }
        else
        {
            const double durationSeconds =
                double(fixture.sourceBus->length()) / double(fixture.sourceBus->sampleRate());
            const int clipFrames = int(std::ceil(durationSeconds * 48000.0));
            const int renderFrames = clipFrames + 4096;
            fixture.expect(fixture.sourceBus->sampleRate() == 44100.0f,
                           "snare asset is 44100 Hz");
            fixture.render(renderFrames);
            fixture.expectCapturedFrames(renderFrames, "default sampled playback");
            fixture.expectCapturedFinite("default sampled playback finite");
            fixture.expectCapturedAudible(1e-3, "default sampled playback audible");
            fixture.expect(RangePeak(fixture.captured(), 0, 2048) > 1e-3,
                           "playback starts immediately at time 0");
            fixture.expect(RangePeak(fixture.captured(), renderFrames - 1024, renderFrames) < 1e-7,
                           "one-shot playback tail is silent");

            // Stop while playing silences subsequent output.
            SampledAudioSmokeFixture stopFixture;
            stopFixture.assetPath = samplePath;
            stopFixture.mode = SampledAudioSmokeFixture::Mode::Start;
            stopFixture.expect(stopFixture.setUp(), "stop fixture sets up: " + stopFixture.error());
            stopFixture.render(1024);
            stopFixture.expectCapturedAudible(1e-3, "stop fixture initial audio");
            auto * stopNode = stopFixture.nodeAs<SampledAudioNode>();
            stopFixture.resetCapture();
            if (stopNode)
            {
                stopNode->stop(0.0f);
                stopFixture.render(512);
                stopFixture.expectCapturedFinite("stopped sampled output finite");
                stopFixture.expectCapturedSilent(1e-7, "stopped sampled output is silent");
            }
            stopFixture.tearDown();
            stopFixture.expect(!stopFixture.isSetUp(), "sampled context tears down");
            totalFailures += stopFixture.failures();
        }
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "sampled fixture tears down");
        fixture.expect(fixture.failures() == 0, "sampled defaults checks pass");
        totalFailures += fixture.failures();
    }

    // schedule(when) delays playback until the requested context time.
    {
        SampledAudioSmokeFixture fixture;
        fixture.assetPath = samplePath;
        fixture.mode = SampledAudioSmokeFixture::Mode::ScheduleDelayed;
        fixture.delaySeconds = 0.05f;  // 2400 frames at 48000 Hz
        fixture.expect(fixture.setUp(), "delayed schedule fixture sets up: " + fixture.error());
        fixture.render(4096);
        fixture.expectCapturedFrames(4096, "delayed schedule frames");
        fixture.expectCapturedFinite("delayed schedule finite");
        fixture.expect(RangePeak(fixture.captured(), 0, 2000) < 1e-7,
                       "delayed schedule is silent before the scheduled time");
        fixture.expect(RangePeak(fixture.captured(), 2400, 4096) > 1e-3,
                       "delayed schedule becomes audible at/after scheduled time");
        fixture.expect(fixture.failures() == 0, "delayed schedule checks pass");
        totalFailures += fixture.failures();
    }

    // schedule(when, loopCount) repeats once, then retires to silence.
    {
        SampledAudioSmokeFixture fixture;
        fixture.assetPath = samplePath;
        fixture.mode = SampledAudioSmokeFixture::Mode::ScheduleLoopOnce;
        fixture.expect(fixture.setUp(), "looped schedule fixture sets up: " + fixture.error());
        const double durationSeconds =
            fixture.sourceBus
                ? double(fixture.sourceBus->length()) / double(fixture.sourceBus->sampleRate())
                : 0.34;
        const int clipFrames = int(std::ceil(durationSeconds * 48000.0));
        const int renderFrames = clipFrames * 2 + 4096;
        fixture.render(renderFrames);
        fixture.expectCapturedFrames(renderFrames, "looped schedule frames");
        fixture.expectCapturedFinite("looped schedule finite");
        fixture.expect(RangePeak(fixture.captured(), clipFrames + 256, clipFrames + 2304) > 1e-3,
                       "loopCount=1 plays the clip a second time");
        fixture.expect(RangePeak(fixture.captured(), renderFrames - 1024, renderFrames) < 1e-7,
                       "looped schedule retires to silence after the final repeat");
        fixture.expect(fixture.failures() == 0, "looped schedule checks pass");
        totalFailures += fixture.failures();
    }

    // Missing asset: load fails cleanly, node renders silence, teardown is
    // clean, and a later valid restart recovers.
    {
        SampledAudioSmokeFixture fixture;
        fixture.assetPath = samplePath + ".does_not_exist";
        fixture.mode = SampledAudioSmokeFixture::Mode::Start;
        fixture.expect(fixture.setUp(), "missing-asset fixture still sets up: " + fixture.error());
        fixture.expect(!fixture.assetLoaded(), "missing sampled asset reports failed load");
        fixture.expect(fixture.node() != nullptr, "node exists despite missing asset");
        fixture.render(512);
        fixture.expectCapturedFrames(512, "missing-asset frames");
        fixture.expectCapturedFinite("missing-asset output finite");
        fixture.expectCapturedSilent(1e-7, "missing-asset output is silent");
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "missing-asset context tears down cleanly");

        fixture.assetPath = samplePath;
        fixture.expect(fixture.restart(), "valid asset restart succeeds: " + fixture.error());
        fixture.expect(fixture.assetLoaded(), "valid asset loads after restart");
        fixture.render(1024);
        fixture.expectCapturedFinite("recovered sampled playback finite");
        fixture.expectCapturedAudible(1e-3, "recovered sampled playback audible");
        fixture.expect(fixture.failures() == 0, "missing-asset checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("sampledaudio_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "sampledaudio_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
