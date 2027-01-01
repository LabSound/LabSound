// sampledaudio_node_oracle_test.cpp
//
// Independent oracle tests for SampledAudioNode (SampledAudio_1_0):
//  - exact sample playback from a synthetic source bus and loop boundaries;
//  - start delay, grainOffset/grainDuration semantics;
//  - playbackRate/detune/dopplerRate rate+frequency laws;
//  - sample-rate conversion preservation (24k bus in 48k context);
//  - stereo channel independence and missing/corrupt asset diagnostics.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"
#include "support/FixtureTemp.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/SampledAudioNode.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;

class SampledOracleFixture : public NodeTestFixture
{
public:
    enum class Action { Start, StartLoop, StartGrain, StartDelayed, StartLoopTwice };

    explicit SampledOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & sampled = static_cast<SampledAudioNode &>(node);
        if (sourceBus)
            sampled.setBus(sourceBus);
        sampled.playbackRate()->setValue(playbackRate);
        sampled.playbackRate()->resetSmoothedValue();
        sampled.detune()->setValue(detuneCents);
        sampled.detune()->resetSmoothedValue();
        sampled.dopplerRate()->setValue(dopplerRate);
        sampled.dopplerRate()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        auto & sampled = static_cast<SampledAudioNode &>(node);
        switch (action)
        {
        case Action::Start:
            sampled.start(startTime);
            break;
        case Action::StartLoop:
            sampled.start(startTime, loopCount);
            break;
        case Action::StartLoopTwice:
            sampled.start(startTime, 2);
            break;
        case Action::StartGrain:
            sampled.start(startTime, grainOffsetSeconds, grainDurationSeconds, loopCount);
            break;
        case Action::StartDelayed:
            sampled.start(startTime);
            break;
        }
    }

    std::shared_ptr<AudioBus> sourceBus;
    Action action = Action::Start;
    float startTime = 0.0f;
    int loopCount = 0;
    float grainOffsetSeconds = 0.0f;
    float grainDurationSeconds = 0.0f;
    float playbackRate = 1.0f;
    float detuneCents = 0.0f;
    float dopplerRate = 1.0f;
};

std::shared_ptr<AudioBus> MakeSineBus(double hz, double amp, int frames, float sr,
                                      int channels = 1)
{
    auto bus = std::make_shared<AudioBus>(channels, frames);
    bus->setSampleRate(sr);
    for (int c = 0; c < channels; ++c)
    {
        float * data = bus->channel(c)->mutableData();
        const double ampC = c == 0 ? amp : amp * 0.5;
        const double hzC = c == 0 ? hz : hz * 2.0;
        for (int i = 0; i < frames; ++i)
            data[i] = static_cast<float>(ampC * std::sin(2.0 * kPi * hzC * double(i) / double(sr)));
    }
    return bus;
}

std::shared_ptr<AudioBus> MakeRampBus(int frames, float sr)
{
    auto bus = std::make_shared<AudioBus>(1, frames);
    bus->setSampleRate(sr);
    float * data = bus->channel(0)->mutableData();
    for (int i = 0; i < frames; ++i)
        data[i] = float(i + 1) / float(frames);
    return bus;
}

int FirstAudibleFrame(const CapturedAudio & audio, double threshold = 1e-4)
{
    const float * data = audio.channelData(0);
    for (int i = 0; i < audio.frames && data; ++i)
        if (std::fabs(double(data[i])) > threshold)
            return i;
    return -1;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Exact sample playback from source bus (same sample rate) and one-shot.
    {
        const int busFrames = 480;
        SampledOracleFixture fixture;
        fixture.sourceBus = MakeRampBus(busFrames, 48000.0f);
        fixture.action = SampledOracleFixture::Action::Start;
        fixture.expect(fixture.setUp(), "sampled exact fixture sets up");
        fixture.render(busFrames + 512);
        fixture.expectCapturedFrames(busFrames + 512, "sampled exact frames");
        fixture.expectCapturedFinite("sampled exact finite");
        const float * got = fixture.captured().channelData(0);
        const float * src = fixture.sourceBus->channel(0)->data();
        double maxErr = 0.0;
        for (int i = 0; i < busFrames && got && src; ++i)
            maxErr = std::max(maxErr, std::fabs(double(got[i]) - double(src[i])));
        fixture.expect(maxErr < 1e-5, "same-rate playback matches source samples");
        bool tailSilent = true;
        for (int i = busFrames; i < busFrames + 512 && got; ++i)
            if (std::fabs(double(got[i])) > 1e-6)
                tailSilent = false;
        fixture.expect(tailSilent, "one-shot playback tail is silent");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Loop boundary accuracy: loopCount=1 repeats exactly once; loopCount=2
    // repeats twice, with exact sample boundaries.
    {
        const int busFrames = 240;
        for (int loopCount : {1, 2})
        {
            SampledOracleFixture fixture;
            fixture.sourceBus = MakeRampBus(busFrames, 48000.0f);
            fixture.action = SampledOracleFixture::Action::StartLoop;
            fixture.loopCount = loopCount;
            const std::string label = "loopCount " + std::to_string(loopCount);
            fixture.expect(fixture.setUp(), label + " sets up");
            const int expectedTotal = busFrames * (loopCount + 1);
            fixture.render(expectedTotal + 256);
            fixture.expectCapturedFinite(label + " finite");
            const float * got = fixture.captured().channelData(0);
            const float * src = fixture.sourceBus->channel(0)->data();
            double maxErr = 0.0;
            for (int i = 0; i < expectedTotal && got && src; ++i)
            {
                const float expected = src[i % busFrames];
                maxErr = std::max(maxErr, std::fabs(double(got[i]) - double(expected)));
            }
            fixture.expect(maxErr < 1e-5,
                           label + " repeats source exactly at loop boundary");
            bool silentAfter = true;
            for (int i = expectedTotal; i < expectedTotal + 256 && got; ++i)
                if (std::fabs(double(got[i])) > 1e-6)
                    silentAfter = false;
            fixture.expect(silentAfter, label + " retires to silence after repeats");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Grain offset/duration: output starts at grainOffset for grainDuration.
    {
        const int busFrames = 1000;
        SampledOracleFixture fixture;
        fixture.sourceBus = MakeRampBus(busFrames, 48000.0f);
        fixture.action = SampledOracleFixture::Action::StartGrain;
        fixture.grainOffsetSeconds = 100.0f / 48000.0f;
        fixture.grainDurationSeconds = 120.0f / 48000.0f;
        fixture.loopCount = 0;
        fixture.expect(fixture.setUp(), "grain fixture sets up");
        fixture.render(400);
        fixture.expectCapturedFinite("grain finite");
        const float * got = fixture.captured().channelData(0);
        const float * src = fixture.sourceBus->channel(0)->data();
        double maxErr = 0.0;
        for (int i = 0; i < 120 && got && src; ++i)
            maxErr = std::max(maxErr, std::fabs(double(got[i]) - double(src[100 + i])));
        fixture.expect(maxErr < 2e-4, "grain output matches source[offset..offset+duration)");
        bool restSilent = true;
        for (int i = 130; i < 400 && got; ++i)
            if (std::fabs(double(got[i])) > 1e-3)
                restSilent = false;
        fixture.expect(restSilent, "grain output is silent after grain duration");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Delayed start: start(0.05) begins at frame 2400 exactly (48 kHz).
    {
        SampledOracleFixture fixture;
        fixture.sourceBus = MakeRampBus(4800, 48000.0f);
        fixture.action = SampledOracleFixture::Action::StartDelayed;
        fixture.startTime = 0.05f;
        fixture.expect(fixture.setUp(), "delayed-start sampled fixture sets up");
        fixture.render(4000);
        fixture.expectCapturedFinite("delayed-start sampled finite");
        const int first = FirstAudibleFrame(fixture.captured(), 1e-4);
        fixture.expect(first == 2400,
                       "start(0.05) begins at exact frame 2400, got " + std::to_string(first));
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // playbackRate / detune / dopplerRate pitch+rate laws using tones.
    {
        struct RateCase { float rate; float detune; float doppler; double expectedHz; };
        const RateCase cases[] = {
            {2.0f, 0.0f, 1.0f, 880.0},
            {0.5f, 0.0f, 1.0f, 220.0},
            {1.0f, 1200.0f, 1.0f, 880.0},
            {1.0f, 0.0f, 2.0f, 880.0},
        };
        for (const RateCase & c : cases)
        {
            SampledOracleFixture fixture;
            fixture.sourceBus = MakeSineBus(440.0, 0.5, 4800, 48000.0f);
            fixture.playbackRate = c.rate;
            fixture.detuneCents = c.detune;
            fixture.dopplerRate = c.doppler;
            const std::string label = "rate case hz=" + std::to_string(c.expectedHz);
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(2048);
            fixture.expectCapturedFinite(label + " finite");
            const ToneMeasurement tone =
                MeasureTone(fixture.captured().channelData(0), 2048, 48000, 4096);
            fixture.expect(CheckToneFrequency(tone, c.expectedHz).passed,
                           label + " rate/detune law frequency");
            fixture.expect(CheckToneAmplitude(tone, 0.5).passed,
                           label + " resampled tone preserves amplitude");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Source bus at 24 kHz played in 48 kHz context preserves pitch and
    // stretches duration (2x frames).
    {
        SampledOracleFixture fixture;
        fixture.sourceBus = MakeSineBus(440.0, 0.5, 12000, 24000.0f);
        fixture.expect(fixture.setUp(), "resampling fixture sets up");
        fixture.render(16000);
        fixture.expectCapturedFinite("resampling finite");
        const ToneMeasurement tone =
            MeasureTone(fixture.captured().channelData(0), 16000, 48000, 16384);
        fixture.expect(CheckToneFrequency(tone, 440.0).passed,
                       "24k source bus preserves 440 Hz pitch at 48k context");
        fixture.expect(CheckToneAmplitude(tone, 0.5).passed,
                       "24k->48k resampling preserves amplitude");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stereo source bus preserves channels independently.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        SampledOracleFixture fixture(config);
        fixture.sourceBus = MakeSineBus(500.0, 0.5, 2400, 48000.0f, 2);
        fixture.expect(fixture.setUp(), "stereo sampled fixture sets up");
        fixture.render(1024);
        fixture.expect(fixture.captured().channelCount() == 2,
                       "stereo sampled playback captures two channels");
        fixture.expectCapturedFinite("stereo sampled finite");
        const ToneMeasurement left =
            MeasureTone(fixture.captured().channelData(0), 1024, 48000, 4096);
        const ToneMeasurement right =
            MeasureTone(fixture.captured().channelData(1), 1024, 48000, 4096);
        fixture.expect(CheckToneFrequency(left, 500.0).passed &&
                           CheckToneAmplitude(left, 0.5).passed,
                       "stereo left channel matches source");
        fixture.expect(CheckToneFrequency(right, 1000.0).passed &&
                           CheckToneAmplitude(right, 0.25).passed,
                       "stereo right channel matches source");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Missing/corrupt asset diagnostics through the fixture loader.
    {
        TempDir temp("sampled_oracle_assets");
        SampledOracleFixture fixture;
        fixture.action = SampledOracleFixture::Action::Start;
        fixture.expect(fixture.setUp(), "missing-bus sampled fixture sets up");
        fixture.render(256);
        fixture.expectCapturedFinite("missing-bus sampled finite");
        fixture.expectCapturedSilent(1e-7, "missing source bus renders silence");
        std::ofstream out(temp.file("corrupt.wav"), std::ios::binary);
        out << "garbage";
        out.close();
        fixture.expect(fixture.loadAudioAsset(temp.file("corrupt.wav"), true) == nullptr,
                       "corrupt sample asset returns null");
        fixture.expect(fixture.loadAudioAsset(temp.file("absent.wav"), true) == nullptr,
                       "missing sample asset returns null");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("sampledaudio_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "sampledaudio_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
