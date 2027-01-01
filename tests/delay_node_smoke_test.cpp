// delay_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for Delay_1_0 (DelayNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output; minimal graph is source
//    (ConstantSourceNode) -> delay -> destination. `delayTime` is a Float
//    AudioSetting in seconds, clamped to [0, maxDelayTime] (default max 2 s).
//    The kernel delays buffered input and de-zippers delay-time changes.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class DelaySmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Delay"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(level);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        if (!setDelayTime)
            return;
        auto & delay = static_cast<DelayNode &>(node);
        delay.delayTime()->setFloat(delaySeconds);
    }

    void teardownGraph() override { source.reset(); }

    std::shared_ptr<ConstantSourceNode> source;
    float level = 0.5f;
    bool setDelayTime = true;
    float delaySeconds = 0.01f;  // 480 frames at 48 kHz
};

double RangePeak(const CapturedAudio & audio, int begin, int end)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    double peak = 0.0;
    const float * data = audio.channelData(0);
    for (int i = start; i < stop && data; ++i)
        peak = std::max(peak, double(std::fabs(data[i])));
    return peak;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Defaults (delayTime default 0 -> pass-through), attributes, tail,
    // reset/restart.
    {
        DelaySmokeFixture fixture;
        fixture.setDelayTime = false;
        fixture.expect(fixture.setUp(), "delay default fixture sets up: " + fixture.error());
        auto * delay = fixture.nodeAs<DelayNode>();
        fixture.expect(delay != nullptr, "constructed node is DelayNode");
        if (delay)
        {
            fixture.expect(std::string(delay->name()) == "Delay", "node name is Delay");
            fixture.expect(delay->numberOfInputs() == 1, "delay has one input");
            fixture.expect(delay->numberOfOutputs() == 1, "delay has one output");
            fixture.expect(delay->delayTime() != nullptr, "delayTime setting exists");
            fixture.expect(std::fabs(delay->delayTime()->valueFloat()) < 1e-6,
                           "default delayTime is 0 s");
        }
        fixture.render(512);
        fixture.expectCapturedFrames(512, "zero-delay frames");
        fixture.expectCapturedFinite("zero-delay finite");
        fixture.expectCapturedPeakNear(0.5, 2e-3, 0, "zero delay passes constant through");
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "delay fixture tears down");
        totalFailures += fixture.failures();
    }

    // Configured delay shifts a constant step by the delay time (480 frames).
    {
        DelaySmokeFixture fixture;
        fixture.delaySeconds = 0.01f;
        fixture.expect(fixture.setUp(), "delay 10ms fixture sets up: " + fixture.error());
        auto * delay = fixture.nodeAs<DelayNode>();
        fixture.expect(delay && std::fabs(delay->delayTime()->valueFloat() - 0.01f) < 1e-6,
                       "delayTime setting is 0.01 s");

        // First render: silent before 480 frames, then steady 0.5.
        fixture.render(1024);
        fixture.expectCapturedFrames(1024, "delay frames");
        fixture.expectCapturedFinite("delay finite");
        fixture.expect(RangePeak(fixture.captured(), 0, 440) < 1e-7,
                       "delay output silent before delay boundary");
        fixture.expect(RangePeak(fixture.captured(), 600, 1024) > 0.49,
                       "delayed step appears after 480 frames");
        fixture.expectCapturedPeakNear(0.5, 2e-3, 0, "delayed output level preserved");

        // Tail smoke: stop source, buffered content drains then goes silent.
        if (fixture.source)
        {
            fixture.resetCapture();
            fixture.source->stop(0.0f);
            fixture.render(1024);
            fixture.expectCapturedFinite("delay tail finite");
            fixture.expect(RangePeak(fixture.captured(), 0, 300) > 0.49,
                           "delay tail still emits buffered audio");
            fixture.expect(RangePeak(fixture.captured(), 700, 1024) < 1e-7,
                           "delay tail drains to silence");
        }

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "delay tail fixture tears down");
        fixture.expect(fixture.failures() == 0, "delay checks pass");
        totalFailures += fixture.failures();
    }

    // Zero delayTime explicitly and restart freshness (no stale buffered audio).
    {
        DelaySmokeFixture fixture;
        fixture.setDelayTime = false;
        fixture.expect(fixture.setUp(), "delay restart fixture sets up: " + fixture.error());
        auto * delay = fixture.nodeAs<DelayNode>();
        if (delay)
            delay->delayTime()->setFloat(0.0f);
        fixture.render(512);
        fixture.expectCapturedAudible(1e-3, "zero-delay audible");
        fixture.tearDown();
        fixture.expect(fixture.restart(), "delay fixture restarts: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFinite("restarted delay finite");
        fixture.expectCapturedAudible(1e-3, "restarted delay audible");
        fixture.expect(fixture.failures() == 0, "delay restart checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("delay_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "delay_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
