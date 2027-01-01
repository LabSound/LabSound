// graph_wiring_smoke_test.cpp
//
// Fixture-based smoke coverage for graph construction/execution:
//  - source -> processor -> destination graphs;
//  - fan-in (summing multiple sources into one input) and fan-out/fan-in;
//  - output -> AudioParam modulation and parameter changes;
//  - AudioSetting changes;
//  - exact rendered frame counts mid-stream;
//  - reset/stop silence;
//  - wiring failure reporting (null nodes, bad indices) without corrupting
//    the graph;
//  - offline null-device execution with no audio hardware.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class GraphSmokeFixture : public NodeTestFixture
{
public:
    enum class Scenario
    {
        SourceProcessor,
        FanIn,
        FanOutFanIn,
        ParamModulation,
        SettingSource,
    };

    explicit GraphSmokeFixture(Scenario scenario,
                               const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
        , _scenario(scenario)
    {
    }

    void buildGraph() override
    {
        switch (_scenario)
        {
        case Scenario::SourceProcessor:
        {
            sourceOsc = std::make_shared<OscillatorNode>(context());
            sourceOsc->setType(SINE);
            sourceOsc->frequency()->setValue(440.0f);
            sourceOsc->frequency()->resetSmoothedValue();
            sourceOsc->amplitude()->setValue(1.0f);
            sourceOsc->amplitude()->resetSmoothedValue();
            sourceOsc->start(0.0f);

            gain = std::make_shared<GainNode>(context());
            gain->gain()->setValue(0.5f);
            gain->gain()->resetSmoothedValue();

            connect(sourceOsc, gain, 0, 0);
            connect(gain, destination(), 0, 0);
            setNodeUnderTest(gain);
            break;
        }
        case Scenario::FanIn:
        {
            sourceA = std::make_shared<ConstantSourceNode>(context());
            sourceA->offset()->setValue(0.25f);
            sourceA->offset()->resetSmoothedValue();
            sourceA->start(0.0f);

            sourceB = std::make_shared<ConstantSourceNode>(context());
            sourceB->offset()->setValue(0.25f);
            sourceB->offset()->resetSmoothedValue();
            sourceB->start(0.0f);

            gain = std::make_shared<GainNode>(context());
            gain->gain()->setValue(1.0f);
            gain->gain()->resetSmoothedValue();

            connect(sourceA, gain, 0, 0);
            connect(sourceB, gain, 0, 0);
            connect(gain, destination(), 0, 0);
            setNodeUnderTest(gain);
            break;
        }
        case Scenario::FanOutFanIn:
        {
            sourceA = std::make_shared<ConstantSourceNode>(context());
            sourceA->offset()->setValue(0.5f);
            sourceA->offset()->resetSmoothedValue();
            sourceA->start(0.0f);

            gain = std::make_shared<GainNode>(context());
            gain->gain()->setValue(0.5f);
            gain->gain()->resetSmoothedValue();

            gainB = std::make_shared<GainNode>(context());
            gainB->gain()->setValue(0.25f);
            gainB->gain()->resetSmoothedValue();

            connect(sourceA, gain, 0, 0);   // source fan-out to branch A
            connect(sourceA, gainB, 0, 0);  // source fan-out to branch B
            connect(gain, destination(), 0, 0);   // fan-in at destination
            connect(gainB, destination(), 0, 0);
            setNodeUnderTest(gain);
            break;
        }
        case Scenario::ParamModulation:
        {
            sourceA = std::make_shared<ConstantSourceNode>(context());
            sourceA->offset()->setValue(0.5f);
            sourceA->offset()->resetSmoothedValue();
            sourceA->start(0.0f);

            modulator = std::make_shared<ConstantSourceNode>(context());
            modulator->offset()->setValue(0.25f);
            modulator->offset()->resetSmoothedValue();
            modulator->start(0.0f);

            gain = std::make_shared<GainNode>(context());
            gain->gain()->setValue(0.5f);
            gain->gain()->resetSmoothedValue();

            connect(sourceA, gain, 0, 0);
            context().connectParam(gain->gain(), modulator, 0);
            connect(gain, destination(), 0, 0);
            setNodeUnderTest(gain);
            break;
        }
        case Scenario::SettingSource:
        {
            sourceOsc = std::make_shared<OscillatorNode>(context());
            sourceOsc->setType(SINE);
            sourceOsc->frequency()->setValue(440.0f);
            sourceOsc->frequency()->resetSmoothedValue();
            sourceOsc->amplitude()->setValue(0.5f);
            sourceOsc->amplitude()->resetSmoothedValue();
            sourceOsc->start(0.0f);
            connect(sourceOsc, destination(), 0, 0);
            setNodeUnderTest(sourceOsc);
            break;
        }
        }
    }

    void teardownGraph() override
    {
        sourceA.reset();
        sourceB.reset();
        sourceOsc.reset();
        gain.reset();
        gainB.reset();
        modulator.reset();
    }

    std::shared_ptr<OscillatorNode> sourceOsc;
    std::shared_ptr<ConstantSourceNode> sourceA;
    std::shared_ptr<ConstantSourceNode> sourceB;
    std::shared_ptr<ConstantSourceNode> modulator;
    std::shared_ptr<GainNode> gain;
    std::shared_ptr<GainNode> gainB;

private:
    Scenario _scenario;
};

double RangeRms(const CapturedAudio & audio, int startFrame, int endFrame)
{
    const int begin = std::max(0, startFrame);
    const int end = std::min(audio.frames, endFrame);
    const int samples = std::max(0, end - begin);
    if (!samples || audio.channelCount() <= 0)
        return 0.0;
    double sum = 0.0;
    for (int c = 0; c < audio.channelCount(); ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = begin; i < end; ++i)
            sum += double(data[i]) * double(data[i]);
    }
    return std::sqrt(sum / (double(samples) * double(audio.channelCount())));
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Source -> processor -> destination, exact frame counts, param change,
    // stop silence, wiring failure reporting, and offline null-device check.
    {
        GraphSmokeFixture fixture(GraphSmokeFixture::Scenario::SourceProcessor);
        fixture.expect(fixture.setUp(), "source->processor fixture sets up: " + fixture.error());
        fixture.expect(fixture.context().isOfflineContext(),
                       "fixture context is an offline context");
        fixture.expect(dynamic_cast<AudioDevice_Null *>(fixture.destination()->device()) != nullptr,
                       "fixture uses the null audio device (no hardware)");
        fixture.expect(fixture.nodeAs<GainNode>() != nullptr,
                       "node under test is the processing GainNode");

        // Wiring failures are reported through the fixture and do not corrupt
        // the already-built graph.
        fixture.expect(!fixture.connect(nullptr, fixture.gain, 0, 0),
                       "null source wiring is rejected");
        fixture.expect(!fixture.error().empty(), "null source wiring reports error");
        fixture.expect(!fixture.connect(fixture.sourceOsc, fixture.gain, 5, 0),
                       "out-of-range destination input is rejected");
        fixture.expect(!fixture.error().empty(), "bad destination index reports error");
        fixture.expect(!fixture.connect(fixture.sourceOsc, fixture.gain, 0, 5),
                       "out-of-range source output is rejected");
        fixture.expect(!fixture.error().empty(), "bad source index reports error");

        fixture.render(1000);
        fixture.expectCapturedFrames(1000, "exact non-quantum source->processor frames");
        fixture.expectCapturedFinite("source->processor finite");
        fixture.expectCapturedAudible(1e-3, "source->processor audible");
        fixture.expectCapturedRmsNear(0.5 / std::sqrt(2.0), 0.02, 0,
                                      "sin(1.0) * gain(0.5) RMS");
        fixture.expectCapturedPeakNear(0.5, 0.02, 0, "sin(1.0) * gain(0.5) peak");
        fixture.expect(fixture.context().currentSampleFrame() == 1000,
                       "context frame counter matches rendered frames");

        // Multiple render calls accumulate exact frames.
        fixture.resetCapture();
        fixture.render(512);
        fixture.render(513);
        fixture.expectCapturedFrames(1025, "render calls accumulate exact frames");
        fixture.expect(fixture.context().currentSampleFrame() == 2025,
                       "context frame counter accumulates across render calls");

        // Parameter change: gain 0.5 -> 0.25.
        fixture.resetCapture();
        fixture.expect(fixture.setParam("gain", 0.25f), "setParam changes gain");
        fixture.render(2048);
        fixture.expectCapturedFinite("post-param-change finite");
        fixture.expectCapturedFrames(2048, "post-param-change exact frames");
        const double tailRms = RangeRms(fixture.captured(), 2048 - 512, 2048);
        fixture.expect(std::fabs(tailRms - 0.25 / std::sqrt(2.0)) < 0.02,
                       "gain parameter change converges to new level");

        // Reset/stop silence: stopping the source silences downstream processor.
        fixture.resetCapture();
        fixture.sourceOsc->stop(0.0f);
        fixture.render(512);
        fixture.expectCapturedFinite("stopped graph finite");
        fixture.expectCapturedSilent(1e-7, "stopped source leaves processor output silent");

        fixture.tearDown();
        fixture.expect(fixture.failures() == 0, "source->processor checks pass");
        totalFailures += fixture.failures();
    }

    // Fan-in: two sources sum into one processor input.
    {
        GraphSmokeFixture fixture(GraphSmokeFixture::Scenario::FanIn);
        fixture.expect(fixture.setUp(), "fan-in fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFrames(512, "fan-in frames");
        fixture.expectCapturedFinite("fan-in finite");
        fixture.expectCapturedRmsNear(0.5, 1e-3, 0, "fan-in sum of 0.25 + 0.25");
        fixture.expectCapturedPeakNear(0.5, 1e-3, 0, "fan-in peak 0.5");
        fixture.expect(fixture.failures() == 0, "fan-in checks pass");
        totalFailures += fixture.failures();
    }

    // Fan-out from one source to two branches, then fan-in at destination.
    {
        GraphSmokeFixture fixture(GraphSmokeFixture::Scenario::FanOutFanIn);
        fixture.expect(fixture.setUp(), "fan-out/fan-in fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFrames(512, "fan-out/fan-in frames");
        fixture.expectCapturedFinite("fan-out/fan-in finite");
        // 0.5 source * 0.5 branch A + 0.5 source * 0.25 branch B = 0.375.
        fixture.expectCapturedRmsNear(0.375, 1e-3, 0, "fan-out/fan-in summed DC");
        fixture.expectCapturedPeakNear(0.375, 1e-3, 0, "fan-out/fan-in peak");
        fixture.expect(fixture.failures() == 0, "fan-out/fan-in checks pass");
        totalFailures += fixture.failures();
    }

    // Output -> AudioParam modulation: effective gain = intrinsic 0.5 + mod 0.25.
    {
        GraphSmokeFixture fixture(GraphSmokeFixture::Scenario::ParamModulation);
        fixture.expect(fixture.setUp(), "param-mod fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFrames(512, "param-mod frames");
        fixture.expectCapturedFinite("param-mod finite");
        fixture.expectCapturedRmsNear(0.5 * 0.75, 1e-3, 0, "output->param summed gain 0.75");
        fixture.expectCapturedPeakNear(0.5 * 0.75, 1e-3, 0, "output->param peak 0.375");

        // Change the modulator parameter (targeted setParam helper).
        fixture.resetCapture();
        fixture.expect(fixture.setParam("offset", 0.5f, true, fixture.modulator.get()),
                       "targeted setParam changes modulator offset");
        fixture.render(512);
        fixture.expectCapturedFinite("param-mod changed finite");
        fixture.expectCapturedRmsNear(0.5 * 1.0, 1e-3, 0,
                                      "output->param summed gain 1.0 after change");
        fixture.expect(fixture.failures() == 0, "param-mod checks pass");
        totalFailures += fixture.failures();
    }

    // Setting change on the node under test: Sine -> Square.
    {
        GraphSmokeFixture fixture(GraphSmokeFixture::Scenario::SettingSource);
        fixture.expect(fixture.setUp(), "setting-change fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFinite("sine setting finite");
        const double sineRms = fixture.capturedRms(0);
        fixture.expect(std::fabs(sineRms - 0.5 / std::sqrt(2.0)) < 0.02,
                       "sine source RMS before setting change");
        fixture.expectCapturedPeakNear(0.5, 0.02, 0, "sine source peak");

        fixture.resetCapture();
        fixture.expect(fixture.setSettingEnum("type", "Square"),
                       "fixture updates oscillator type setting");
        fixture.render(512);
        fixture.expectCapturedFinite("square setting finite");
        fixture.expectCapturedPeakNear(0.5, 0.02, 0, "square source peak");
        fixture.expectCapturedRmsNear(0.5, 0.03, 0, "square source RMS after setting change");
        fixture.expect(fixture.capturedRms(0) > sineRms + 0.08,
                       "setting change audibly changes waveform");
        fixture.expect(fixture.failures() == 0, "setting-change checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("graph_wiring_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "graph_wiring_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
