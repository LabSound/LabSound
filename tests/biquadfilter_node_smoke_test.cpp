// biquadfilter_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for BiquadFilter_1_0
// (BiquadFilterNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output; minimal graph is source
//    (OscillatorNode) -> filter -> destination. `type` is an enum AudioSetting
//    (None, Low Pass, High Pass, Band Pass, Low Shelf, High Shelf, Peaking,
//    Notch, All Pass, plus the LabSound Low Shelf Q/High Shelf Q extension);
//    frequency (350), Q (1), gain (0), and detune (0) are AudioParams. Type
//    None is the pass-through/bypass setting.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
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

class BiquadSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "BiquadFilter"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<OscillatorNode>(context());
        source->setType(SINE);
        source->frequency()->setValue(440.0f);
        source->frequency()->resetSmoothedValue();
        source->amplitude()->setValue(0.5f);
        source->amplitude()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void teardownGraph() override { source.reset(); }

    std::shared_ptr<OscillatorNode> source;
};

} // namespace

int main()
{
    int totalFailures = 0;

    BiquadSmokeFixture fixture;
    fixture.expect(fixture.setUp(), "biquad fixture sets up: " + fixture.error());
    auto * filter = fixture.nodeAs<BiquadFilterNode>();
    fixture.expect(filter != nullptr, "constructed node is BiquadFilterNode");
    if (filter)
    {
        fixture.expect(std::string(filter->name()) == "BiquadFilter",
                       "node name is BiquadFilter");
        fixture.expect(filter->numberOfInputs() == 1, "filter has one input");
        fixture.expect(filter->numberOfOutputs() == 1, "filter has one output");
        fixture.expect(filter->type() == LOWPASS, "default filter type is Low Pass");
        fixture.expect(fixture.findParam("frequency") != nullptr, "frequency param exists");
        fixture.expect(fixture.findParam("Q") != nullptr, "Q param exists");
        fixture.expect(fixture.findParam("gain") != nullptr, "gain param exists");
        fixture.expect(fixture.findParam("detune") != nullptr, "detune param exists");
        fixture.expect(fixture.findSetting("type") != nullptr, "type setting exists");
        fixture.expect(std::fabs(fixture.findParam("frequency")->defaultValue() - 350.0f) < 1e-6,
                       "default frequency is 350 Hz");
    }

    // Default low-pass output is finite, audible, bounded.
    fixture.render(2048);
    fixture.expectCapturedFrames(2048, "default filter frames");
    fixture.expectCapturedFinite("default filter finite");
    fixture.expectCapturedAudible(1e-3, "default filter audible");
    fixture.expect(fixture.capturedPeak(0) <= 1.0, "default filter bounded");

    // Type None is pass-through/bypass: output matches source sine.
    fixture.resetCapture();
    fixture.expect(fixture.setSettingEnum("type", "None"), "type None setting applied");
    fixture.expect(filter && filter->type() == FILTER_NONE, "filter type is None");
    fixture.render(1024);
    fixture.expectCapturedFinite("bypass filter finite");
    fixture.expectCapturedPeakNear(0.5, 0.02, 0, "bypass filter preserves source peak");
    fixture.expectCapturedRmsNear(0.5 / std::sqrt(2.0), 0.02, 0,
                                  "bypass filter preserves source RMS");

    // Q-shelf extension names resolve through the enum setting.
    fixture.expect(fixture.setSettingEnum("type", "Low Shelf Q"),
                   "Low Shelf Q setting applied");
    fixture.expect(filter && filter->type() == LOWSHELF_Q,
                   "filter type is Low Shelf Q");
    fixture.expect(fixture.setSettingEnum("type", "High Shelf Q"),
                   "High Shelf Q setting applied");
    fixture.expect(filter && filter->type() == HIGHSHELF_Q,
                   "filter type is High Shelf Q");

    // Change type/params and verify parameter clamping remains finite.
    fixture.resetCapture();
    fixture.expect(fixture.setSettingEnum("type", "High Pass"), "High Pass setting applied");
    fixture.expect(filter && filter->type() == HIGHPASS, "filter type is High Pass");
    fixture.expect(fixture.setParam("frequency", 1000.0f), "frequency param set");
    fixture.expect(fixture.setParam("Q", 5.0f), "Q param set");
    fixture.render(1024);
    fixture.expectCapturedFinite("configured filter finite");
    fixture.expectCapturedAudible(1e-3, "configured filter audible");

    fixture.resetCapture();
    fixture.expect(fixture.setParam("frequency", 100000.0f), "extreme frequency accepted");
    fixture.expect(fixture.setParam("Q", 1000.0f), "extreme Q accepted");
    fixture.expect(fixture.setParam("detune", 4800.0f), "extreme detune accepted");
    fixture.render(512);
    fixture.expectCapturedFinite("clamped filter finite");
    fixture.expectCapturedFrames(512, "clamped filter frames");

    fixture.tearDown();
    fixture.expect(!fixture.isSetUp(), "biquad fixture tears down");
    fixture.expect(fixture.restart(), "biquad fixture restarts: " + fixture.error());
    fixture.render(1024);
    fixture.expectCapturedFinite("restarted filter finite");
    fixture.expectCapturedAudible(1e-3, "restarted filter audible");
    fixture.expect(fixture.failures() == 0, "biquad checks pass");
    totalFailures += fixture.failures();

    // Stop-source tail smoke on a fresh default low-pass filter.
    {
        BiquadSmokeFixture tailFixture;
        tailFixture.expect(tailFixture.setUp(), "biquad tail fixture sets up");
        tailFixture.render(512);
        if (tailFixture.source)
        {
            tailFixture.resetCapture();
            tailFixture.source->stop(0.0f);
            tailFixture.render(16384);
            tailFixture.expectCapturedFinite("stopped-source filter finite");
            double tailPeak = 0.0;
            const float * data = tailFixture.captured().channelData(0);
            const int tailStart = tailFixture.captured().frames - 512;
            for (int i = tailStart; i < tailFixture.captured().frames && data; ++i)
                tailPeak = std::max(tailPeak, double(std::fabs(data[i])));
            tailFixture.expect(tailPeak < 1e-7,
                               "filter tail decays to silence after source stop");
        }
        tailFixture.tearDown();
        totalFailures += tailFixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("biquadfilter_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "biquadfilter_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
