// nodeoutput_scratch_regression_test.cpp
//
// Regression coverage for AudioNodeOutput::pull in-place scratch/render bus
// handling across consecutive offline renders:
//  - destination-owned render buses are reused across calls and replaced/freed
//    between calls without stale in-place pointer writes or corruption;
//  - sample rate is applied to the active render bus on every pull;
//  - mono source -> mono destination uses the in-place destination bus;
//  - mono source -> stereo destination and multi-fanout output fall back to the
//    output's internal bus (with correct sample rate) and copy/render correctly.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioContext.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/AudioContextLock.h"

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

class OutputScratchFixture : public NodeTestFixture
{
public:
    explicit OutputScratchFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    std::shared_ptr<AudioNode> constructNode(AudioContext & context) override
    {
        return std::make_shared<ConstantSourceNode>(context);
    }

    void createDefaultInputs(AudioNode &) override
    {
        if (addExtraFanout)
        {
            extraFanout = std::make_shared<GainNode>(context());
            connect(nodePtr(), extraFanout, 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & source = static_cast<ConstantSourceNode &>(node);
        source.offset()->setValue(constantValue);
        source.offset()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<ConstantSourceNode &>(node).start(0.0f);
    }

    void teardownGraph() override { extraFanout.reset(); }

    float constantValue = 0.25f;
    bool addExtraFanout = false;
    std::shared_ptr<GainNode> extraFanout;
};

struct DirectRenderer
{
    NodeTestFixture & fixture;
    uint64_t frame = 0;

    void into(AudioBus * bus, int frames)
    {
        SamplingInfo info {};
        info.sampling_rate = fixture.config().sampleRate;
        info.current_sample_frame = frame + static_cast<uint64_t>(frames);
        info.current_time = static_cast<double>(info.current_sample_frame) /
                            static_cast<double>(info.sampling_rate);
        fixture.destination()->render(nullptr, nullptr, bus, frames, info);
        frame += static_cast<uint64_t>(frames);
    }
};

bool FirstFramesNear(const AudioBus * bus, int channel, int frames, float expected,
                     float tol = 1e-5f)
{
    if (!bus || channel < 0 || channel >= bus->numberOfChannels() || bus->length() < frames)
        return false;
    const float * data = bus->channel(channel)->data();
    for (int i = 0; i < frames; ++i)
        if (std::fabs(data[i] - expected) > tol)
            return false;
    return true;
}

void FillSentinel(AudioBus * bus, float value)
{
    for (int c = 0; c < bus->numberOfChannels(); ++c)
    {
        float * data = bus->channel(c)->mutableData();
        for (int i = 0; i < bus->length(); ++i)
            data[i] = value;
    }
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Mono destination: in-place destination bus reused, then replaced/freed.
    // Every fresh caller bus is processed correctly with context sample rate.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        OutputScratchFixture fixture(config);
        fixture.expect(fixture.setUp(), "mono scratch fixture sets up: " + fixture.error());
        DirectRenderer renderer {fixture};

        // Reuse one destination bus across consecutive pulls.
        AudioBus reused(1, 128);
        reused.setSampleRate(12345.0f);
        for (int call = 0; call < 4; ++call)
        {
            FillSentinel(&reused, -7.0f);
            reused.setSampleRate(12345.0f);
            renderer.into(&reused, 128);
            fixture.expect(std::fabs(reused.sampleRate() - 48000.0f) < 1e-3f,
                           "reused destination bus sample rate updated on call " +
                               std::to_string(call));
            fixture.expect(FirstFramesNear(&reused, 0, 128, 0.25f),
                           "reused destination bus exact output on call " +
                               std::to_string(call));
        }

        // Stack-local destination bus reused then destroyed.
        {
            AudioBus stackBus(1, 128);
            stackBus.setSampleRate(0.0f);
            FillSentinel(&stackBus, 9.0f);
            renderer.into(&stackBus, 64);
            fixture.expect(std::fabs(stackBus.sampleRate() - 48000.0f) < 1e-3f,
                           "stack destination bus gets context sample rate");
            fixture.expect(FirstFramesNear(&stackBus, 0, 64, 0.25f),
                           "stack destination bus gets exact output");
        }

        // Heap-allocated destination bus destroyed/freed between renders; a
        // stale in-place pointer would write to freed storage here.
        {
            std::unique_ptr<AudioBus> freedBus(new AudioBus(1, 128));
            freedBus->setSampleRate(0.0f);
            FillSentinel(freedBus.get(), -3.0f);
            renderer.into(freedBus.get(), 96);
            fixture.expect(std::fabs(freedBus->sampleRate() - 48000.0f) < 1e-3f &&
                               FirstFramesNear(freedBus.get(), 0, 96, 0.25f),
                           "first heap destination bus rendered correctly");
            freedBus.reset();

            // Churn heap so freed bus storage is likely reused.
            std::vector<unsigned char> churn(256 * 1024, 0x5A);
            std::fill(churn.begin(), churn.end(), 0xA5);

            std::unique_ptr<AudioBus> nextBus(new AudioBus(1, 128));
            nextBus->setSampleRate(0.0f);
            FillSentinel(nextBus.get(), 4.0f);
            renderer.into(nextBus.get(), 48);
            fixture.expect(std::fabs(nextBus->sampleRate() - 48000.0f) < 1e-3f &&
                               FirstFramesNear(nextBus.get(), 0, 48, 0.25f),
                           "new destination bus after freed one renders correctly");
            // Tail beyond requested frames was not part of the pull.
            fixture.expect(std::fabs(nextBus->channel(0)->data()[100] - 4.0f) < 1e-6f,
                           "render only touches requested destination frames");
        }

        // Repeated alternating stack buses: no stale in-place pointer.
        for (int i = 0; i < 8; ++i)
        {
            AudioBus bus(1, 128);
            FillSentinel(&bus, static_cast<float>(i + 10));
            renderer.into(&bus, 32);
            fixture.expect(std::fabs(bus.sampleRate() - 48000.0f) < 1e-3f &&
                               FirstFramesNear(&bus, 0, 32, 0.25f),
                           "alternating stack bus " + std::to_string(i) + " correct");
        }

        fixture.expect(fixture.captured().empty(),
                       "direct destination rendering did not invoke fixture capture");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Mono source -> stereo destination: output cannot process in-place into
    // the stereo destination bus; the internal bus must be used, get the
    // context sample rate, and destination upmix to both channels correctly.
    {
        NodeFixtureConfig config;
        config.sampleRate = 44100.0f;
        config.outputChannels = 2;
        OutputScratchFixture fixture(config);
        fixture.expect(fixture.setUp(), "stereo scratch fixture sets up: " + fixture.error());
        DirectRenderer renderer {fixture};

        std::unique_ptr<AudioBus> stereoBus(new AudioBus(2, 128));
        FillSentinel(stereoBus.get(), 17.0f);
        stereoBus->setSampleRate(0.0f);
        renderer.into(stereoBus.get(), 128);
        fixture.expect(std::fabs(stereoBus->sampleRate() - 44100.0f) < 1e-3f,
                       "stereo destination bus gets 44.1k rate");
        fixture.expect(FirstFramesNear(stereoBus.get(), 0, 128, 0.25f) &&
                           FirstFramesNear(stereoBus.get(), 1, 128, 0.25f),
                       "mono source upmixes to both destination channels");

        {
            ContextRenderLock lock(&fixture.context(), "check internal output bus");
            auto * source = fixture.nodeAs<ConstantSourceNode>();
            AudioBus * internalBus = source ? source->output(0)->bus(lock) : nullptr;
            fixture.expect(internalBus != nullptr && internalBus != stereoBus.get(),
                           "mono->stereo output falls back to internal bus");
            fixture.expect(internalBus &&
                               std::fabs(internalBus->sampleRate() - 44100.0f) < 1e-3f,
                           "internal fallback bus gets context sample rate");
        }

        stereoBus.reset();
        std::vector<unsigned char> churn(128 * 1024, 0x33);
        std::unique_ptr<AudioBus> stereoBus2(new AudioBus(2, 128));
        FillSentinel(stereoBus2.get(), -11.0f);
        stereoBus2->setSampleRate(0.0f);
        renderer.into(stereoBus2.get(), 64);
        fixture.expect(std::fabs(stereoBus2->sampleRate() - 44100.0f) < 1e-3f &&
                           FirstFramesNear(stereoBus2.get(), 0, 64, 0.25f) &&
                           FirstFramesNear(stereoBus2.get(), 1, 64, 0.25f),
                       "stereo bus replacement after free renders correctly");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Multi-fanout output (connected to destination plus an unconnected Gain):
    // in-place processing is disabled; internal bus rate and destination copy
    // remain correct across consecutive renders.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        OutputScratchFixture fixture(config);
        fixture.addExtraFanout = true;
        fixture.expect(fixture.setUp(), "fanout scratch fixture sets up: " + fixture.error());
        DirectRenderer renderer {fixture};
        for (int i = 0; i < 3; ++i)
        {
            AudioBus destinationBus(1, 128);
            FillSentinel(&destinationBus, 33.0f);
            destinationBus.setSampleRate(0.0f);
            renderer.into(&destinationBus, 128);
            fixture.expect(std::fabs(destinationBus.sampleRate() - 48000.0f) < 1e-3f &&
                               FirstFramesNear(&destinationBus, 0, 128, 0.25f),
                           "fanout>1 destination copy correct call " + std::to_string(i));
            ContextRenderLock lock(&fixture.context(), "check fanout output bus");
            auto * source = fixture.nodeAs<ConstantSourceNode>();
            AudioBus * internalBus = source ? source->output(0)->bus(lock) : nullptr;
            fixture.expect(internalBus != nullptr && internalBus != &destinationBus &&
                               std::fabs(internalBus->sampleRate() - 48000.0f) < 1e-3f,
                           "fanout>1 uses internal bus with context sample rate");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("nodeoutput_scratch_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "nodeoutput_scratch_regression_test: %d failure(s)\n", totalFailures);
    return 1;
}
