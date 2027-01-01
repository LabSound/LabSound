// delay_node_oracle_test.cpp
//
// Independent oracle tests for DelayNode (Delay_1_0):
//  - impulse response exact sample delay for integer delay times;
//  - fractional delay linear interpolation (impulse splits 0.5/0.5);
//  - delayTime setting changes and max-delay clamping / negative clamp;
//  - sample-rate delay conversion (44.1 kHz);
//  - tail drain/reset/restart freshness and bounded/no-NaN output.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"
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

class DelayOracleFixture : public NodeTestFixture
{
public:
    enum class SourceKind { Impulse, Constant };

    explicit DelayOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Delay"; }

    std::shared_ptr<AudioNode> constructNode(AudioContext & ctx) override
    {
        if (maxDelaySeconds >= 0.0)
            return std::make_shared<DelayNode>(ctx, maxDelaySeconds);
        return NodeTestFixture::constructNode(ctx);
    }

    void createDefaultInputs(AudioNode &) override
    {
        if (sourceKind == SourceKind::Impulse)
        {
            impulseBus = std::make_shared<AudioBus>(1, 1);
            impulseBus->setSampleRate(sampleRate);
            impulseBus->channel(0)->mutableData()[0] = 1.0f;
            impulseSource = std::make_shared<SampledAudioNode>(context());
            impulseSource->setBus(impulseBus);
            impulseSource->start(0.0f);
            connect(impulseSource, nodePtr(), 0, 0);
        }
        else
        {
            constant = std::make_shared<ConstantSourceNode>(context());
            constant->offset()->setValue(constantLevel);
            constant->offset()->resetSmoothedValue();
            constant->start(0.0f);
            connect(constant, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        if (!pinDelay)
            return;
        static_cast<DelayNode &>(node).delayTime()->setFloat(delaySeconds);
    }

    void teardownGraph() override
    {
        impulseSource.reset();
        impulseBus.reset();
        constant.reset();
    }

    SourceKind sourceKind = SourceKind::Impulse;
    bool pinDelay = true;
    float delaySeconds = 0.0f;
    float maxDelaySeconds = -1.0f;
    float sampleRate = 48000.0f;
    float constantLevel = 1.0f;
    std::shared_ptr<SampledAudioNode> impulseSource;
    std::shared_ptr<AudioBus> impulseBus;
    std::shared_ptr<ConstantSourceNode> constant;
};

double PeakInRange(const CapturedAudio & audio, int begin, int end)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    double peak = 0.0;
    const float * data = audio.channelData(0);
    for (int i = start; i < stop && data; ++i)
        peak = std::max(peak, double(std::fabs(data[i])));
    return peak;
}

int PeakFrame(const CapturedAudio & audio)
{
    int best = -1;
    double bestValue = 0.0;
    const float * data = audio.channelData(0);
    for (int i = 0; i < audio.frames && data; ++i)
    {
        const double a = std::fabs(double(data[i]));
        if (a > bestValue)
        {
            bestValue = a;
            best = i;
        }
    }
    return best;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Exact integer-sample delays via impulse response.
    {
        const int delaysInFrames[] = {1, 64, 100, 480};
        for (int delayFrames : delaysInFrames)
        {
            DelayOracleFixture fixture;
            fixture.sourceKind = DelayOracleFixture::SourceKind::Impulse;
            fixture.delaySeconds = float(delayFrames) / 48000.0f;
            const std::string label = "integer delay " + std::to_string(delayFrames);
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(delayFrames + 128);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(PeakFrame(fixture.captured()) == delayFrames,
                           label + " impulse appears at exact delay frame");
            // delayTime is stored in seconds as float; exact frame rounding can
            // leave sub-1e-4 interpolation leakage before the tap.
            fixture.expect(PeakInRange(fixture.captured(), 0, delayFrames) < 1e-4,
                           label + " pre-delay peak=" +
                               std::to_string(PeakInRange(fixture.captured(), 0, delayFrames)));
            fixture.expect(std::fabs(fixture.capturedPeak(0) - 1.0) < 1e-3,
                           label + " impulse amplitude preserved");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Fractional delay 100.5 samples splits impulse linearly 0.5 / 0.5.
    {
        DelayOracleFixture fixture;
        fixture.sourceKind = DelayOracleFixture::SourceKind::Impulse;
        fixture.delaySeconds = 100.5f / 48000.0f;
        fixture.expect(fixture.setUp(), "fractional delay sets up");
        fixture.render(256);
        fixture.expectCapturedFinite("fractional delay finite");
        const float * data = fixture.captured().channelData(0);
        fixture.expect(std::fabs(double(data[100]) - 0.5) < 0.01,
                       "fractional impulse first tap is 0.5");
        fixture.expect(std::fabs(double(data[101]) - 0.5) < 0.01,
                       "fractional impulse second tap is 0.5");
        fixture.expect(PeakInRange(fixture.captured(), 0, 95) < 1e-7 &&
                           PeakInRange(fixture.captured(), 110, 256) < 1e-7,
                       "fractional impulse has no unrelated taps");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Delay-time change between fresh settings and max/negative clamping.
    {
        DelayOracleFixture shortDelay;
        shortDelay.delaySeconds = 0.002f;  // 96 frames
        shortDelay.expect(shortDelay.setUp(), "short delay sets up");
        shortDelay.render(256);
        shortDelay.expect(PeakFrame(shortDelay.captured()) == 96,
                          "delayTime 2 ms maps to 96 frames");
        shortDelay.tearDown();
        totalFailures += shortDelay.failures();

        DelayOracleFixture clampedMax;
        clampedMax.maxDelaySeconds = 0.02f;  // custom max 20 ms = 960 frames
        clampedMax.delaySeconds = 10.0f;     // clamps to 0.02 s
        clampedMax.expect(clampedMax.setUp(), "max-clamped delay sets up");
        clampedMax.render(1200);
        clampedMax.expect(PeakFrame(clampedMax.captured()) == 960,
                          "delayTime above max clamps to maxDelayTime");
        clampedMax.tearDown();
        totalFailures += clampedMax.failures();

        DelayOracleFixture clampedNeg;
        clampedNeg.maxDelaySeconds = 0.02f;
        clampedNeg.delaySeconds = -1.0f;  // clamps to zero
        clampedNeg.expect(clampedNeg.setUp(), "negative-clamped delay sets up");
        clampedNeg.render(128);
        clampedNeg.expect(PeakFrame(clampedNeg.captured()) == 0,
                          "negative delayTime clamps to zero sample delay");
        clampedNeg.tearDown();
        totalFailures += clampedNeg.failures();
    }

    // Sample-rate delay conversion: 10 ms at 44.1 kHz = 441 frames exactly.
    {
        NodeFixtureConfig config;
        config.sampleRate = 44100.0f;
        config.outputChannels = 1;
        DelayOracleFixture fixture(config);
        fixture.sampleRate = 44100.0f;
        fixture.delaySeconds = 0.01f;
        fixture.expect(fixture.setUp(), "44.1k delay sets up");
        fixture.render(600);
        fixture.expect(PeakFrame(fixture.captured()) == 441,
                       "10 ms delay at 44.1 kHz lands at frame 441");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Midstream delay-time update stays finite/bounded; stop drains tail and
    // restart has no stale buffered audio.
    {
        DelayOracleFixture fixture;
        fixture.sourceKind = DelayOracleFixture::SourceKind::Constant;
        fixture.constantLevel = 1.0f;
        fixture.delaySeconds = 0.01f;
        fixture.expect(fixture.setUp(), "delay change fixture sets up");
        fixture.render(1024);
        fixture.expectCapturedFinite("constant delay finite");
        fixture.expect(PeakInRange(fixture.captured(), 600, 1024) > 0.99,
                       "constant fills delayed output");
        fixture.resetCapture();
        fixture.expect(fixture.setSettingFloat("delayTime", 0.02f),
                       "delayTime setting changed");
        fixture.render(2048);
        fixture.expectCapturedFinite("delay-time change finite");
        fixture.expect(fixture.capturedPeak(0) <= 1.01,
                       "delay-time change remains bounded");

        if (fixture.constant)
        {
            fixture.resetCapture();
            fixture.constant->stop(0.0f);
            fixture.render(2048);
            fixture.expectCapturedFinite("delay stop tail finite");
            fixture.expect(PeakInRange(fixture.captured(), 1024, 2048) < 1e-7,
                           "delay tail drains to silence");
        }
        fixture.tearDown();
        fixture.expect(fixture.restart(), "delay fixture restarts");
        fixture.render(1024);
        fixture.expectCapturedFinite("restarted delay finite");
        fixture.expect(PeakInRange(fixture.captured(), 0, 400) < 1e-7,
                       "restart clears stale delay buffer");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("delay_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "delay_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
