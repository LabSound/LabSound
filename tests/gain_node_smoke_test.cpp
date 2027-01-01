// gain_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for Gain_1_0 (GainNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output and a single `gain` AudioParam
//    (default 1.0, unity). Minimal graph is source -> gain -> destination;
//    parameter modulation uses connectParam(gain->gain(), modulator, 0), so
//    the effective gain is the intrinsic gain summed with the audio-rate
//    modulation signal.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class GainSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Gain"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (useConstantSource)
        {
            sourceConstant = std::make_shared<ConstantSourceNode>(context());
            sourceConstant->offset()->setValue(sourceLevel);
            sourceConstant->offset()->resetSmoothedValue();
            sourceConstant->start(0.0f);
            connect(sourceConstant, nodePtr(), 0, 0);
        }
        else
        {
            sourceOsc = std::make_shared<OscillatorNode>(context());
            sourceOsc->setType(SINE);
            sourceOsc->frequency()->setValue(440.0f);
            sourceOsc->frequency()->resetSmoothedValue();
            sourceOsc->amplitude()->setValue(sourceLevel);
            sourceOsc->amplitude()->resetSmoothedValue();
            sourceOsc->start(0.0f);
            connect(sourceOsc, nodePtr(), 0, 0);
        }
        if (withModulator)
        {
            modulator = std::make_shared<ConstantSourceNode>(context());
            modulator->offset()->setValue(modulationOffset);
            modulator->offset()->resetSmoothedValue();
            modulator->start(0.0f);
            context().connectParam(static_cast<GainNode &>(*nodePtr()).gain(), modulator, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        if (!pinGain)
            return;
        auto & gain = static_cast<GainNode &>(node);
        gain.gain()->setValue(gainValue);
        gain.gain()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        sourceConstant.reset();
        sourceOsc.reset();
        modulator.reset();
    }

    bool useConstantSource = false;
    float sourceLevel = 0.5f;
    float gainValue = 1.0f;
    bool pinGain = true;
    bool withModulator = false;
    float modulationOffset = 0.0f;
    std::shared_ptr<ConstantSourceNode> sourceConstant;
    std::shared_ptr<OscillatorNode> sourceOsc;
    std::shared_ptr<ConstantSourceNode> modulator;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Defaults, unity gain, attenuation, stop silence, teardown, and restart.
    {
        GainSmokeFixture fixture;
        fixture.useConstantSource = true;
        fixture.sourceLevel = 0.5f;
        fixture.pinGain = false;
        fixture.expect(fixture.setUp(), "gain fixture sets up: " + fixture.error());
        auto * gain = fixture.nodeAs<GainNode>();
        fixture.expect(gain != nullptr, "constructed node is GainNode");
        if (gain)
        {
            fixture.expect(std::string(gain->name()) == "Gain", "node name is Gain");
            fixture.expect(gain->numberOfInputs() == 1, "gain has one input");
            fixture.expect(gain->numberOfOutputs() == 1, "gain has one output");
            fixture.expect(fixture.findParam("gain") != nullptr, "gain param exists");
            fixture.expect(std::fabs(fixture.findParam("gain")->defaultValue() - 1.0f) < 1e-6,
                           "default gain is unity");
        }
        fixture.render(512);
        fixture.expectCapturedFrames(512, "gain unity frames");
        fixture.expectCapturedFinite("gain unity finite");
        fixture.expectCapturedPeakNear(0.5, 1e-3, 0, "unity gain preserves source level");
        fixture.expectCapturedRmsNear(0.5, 1e-3, 0, "unity gain RMS");

        fixture.resetCapture();
        fixture.expect(fixture.setParam("gain", 0.25f), "setParam updates gain");
        fixture.render(2048);
        fixture.expectCapturedFinite("gain attenuated finite");
        // GainNode de-zippers toward the new target; check settled tail.
        const int tailStart = fixture.captured().frames - 256;
        double tailPeak = 0.0;
        const float * data = fixture.captured().channelData(0);
        if (data)
            for (int i = tailStart; i < fixture.captured().frames; ++i)
                tailPeak = std::max(tailPeak, double(std::fabs(data[i])));
        fixture.expect(std::fabs(tailPeak - 0.125) < 3e-3,
                       "gain 0.25 settles to 0.125 of source level");

        // Modulation input: intrinsic 0.5 + modulation 0.25 = 0.75.
        GainSmokeFixture modFixture;
        modFixture.useConstantSource = true;
        modFixture.sourceLevel = 0.5f;
        modFixture.gainValue = 0.5f;
        modFixture.withModulator = true;
        modFixture.modulationOffset = 0.25f;
        modFixture.expect(modFixture.setUp(), "gain mod fixture sets up: " + modFixture.error());
        modFixture.render(512);
        modFixture.expectCapturedFinite("gain modulated finite");
        modFixture.expectCapturedPeakNear(0.5 * 0.75, 2e-3, 0,
                                         "gain modulation sums intrinsic and modulator");

        if (fixture.sourceConstant)
        {
            fixture.resetCapture();
            fixture.sourceConstant->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped gain finite");
            fixture.expectCapturedSilent(1e-7, "gain output silent after source stop");
        }
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "gain fixture tears down");
        fixture.expect(fixture.restart(), "gain fixture restarts: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFinite("restarted gain finite");
        fixture.expectCapturedAudible(1e-3, "restarted gain audible");
        fixture.expect(fixture.failures() == 0, "gain checks pass");
        totalFailures += fixture.failures();
        totalFailures += modFixture.failures();
    }

    // Sine source through gain (frequency/amplitude smoke).
    {
        GainSmokeFixture fixture;
        fixture.sourceLevel = 0.5f;
        fixture.gainValue = 0.5f;
        fixture.expect(fixture.setUp(), "gain sine fixture sets up: " + fixture.error());
        fixture.render(2048);
        fixture.expectCapturedFinite("gain sine finite");
        fixture.expectCapturedAudible(1e-3, "gain sine audible");
        fixture.expectCapturedRmsNear(0.25 / std::sqrt(2.0), 0.01, 0,
                                      "sine * gain RMS");
        fixture.expect(fixture.failures() == 0, "gain sine checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("gain_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "gain_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
