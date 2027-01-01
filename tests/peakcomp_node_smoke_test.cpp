// peakcomp_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for PeakComp_1_0 (PeakCompNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output; minimal graph is source
//    (OscillatorNode) -> PeakComp -> destination. Params: threshold (dB),
//    ratio, attack (ms), release (ms), makeup (dB), knee (0..1). Defaults are
//    neutral compression (threshold 0, ratio 1, makeup 0) so output stays
//    finite and bounded.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/PeakCompNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class PeakCompSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "PeakComp"; }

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

    PeakCompSmokeFixture fixture;
    fixture.expect(fixture.setUp(), "peakcomp fixture sets up: " + fixture.error());
    auto * comp = fixture.nodeAs<PeakCompNode>();
    fixture.expect(comp != nullptr, "constructed node is PeakCompNode");
    if (comp)
    {
        fixture.expect(std::string(comp->name()) == "PeakComp", "node name is PeakComp");
        fixture.expect(comp->numberOfInputs() == 1, "peakcomp has one input");
        fixture.expect(comp->numberOfOutputs() == 1, "peakcomp has one output");
        fixture.expect(fixture.findParam("threshold") != nullptr, "threshold param exists");
        fixture.expect(fixture.findParam("ratio") != nullptr, "ratio param exists");
        fixture.expect(fixture.findParam("attack") != nullptr, "attack param exists");
        fixture.expect(fixture.findParam("release") != nullptr, "release param exists");
        fixture.expect(fixture.findParam("makeup") != nullptr, "makeup param exists");
        fixture.expect(fixture.findParam("knee") != nullptr, "knee param exists");
        fixture.expect(std::fabs(fixture.findParam("threshold")->defaultValue()) < 1e-6,
                       "default threshold is 0 dB");
        fixture.expect(std::fabs(fixture.findParam("ratio")->defaultValue() - 1.0f) < 1e-6,
                       "default ratio is 1:1");
        fixture.expect(std::fabs(fixture.findParam("makeup")->defaultValue()) < 1e-6,
                       "default makeup is 0 dB");
    }

    // Default compression is finite, audible, bounded.
    fixture.render(2048);
    fixture.expectCapturedFrames(2048, "peakcomp default frames");
    fixture.expectCapturedFinite("peakcomp default finite");
    fixture.expectCapturedAudible(1e-3, "peakcomp default audible");
    fixture.expect(fixture.capturedPeak(0) <= 1.0, "peakcomp default bounded");

    // Parameter changes: stronger ratio + makeup remain finite and bounded.
    fixture.resetCapture();
    fixture.expect(fixture.setParam("threshold", -12.0f), "threshold param set");
    fixture.expect(fixture.setParam("ratio", 4.0f), "ratio param set");
    fixture.expect(fixture.setParam("attack", 5.0f), "attack param set");
    fixture.expect(fixture.setParam("release", 50.0f), "release param set");
    fixture.expect(fixture.setParam("makeup", 6.0f), "makeup param set");
    fixture.expect(fixture.setParam("knee", 0.5f), "knee param set");
    fixture.render(2048);
    fixture.expectCapturedFinite("peakcomp configured finite");
    fixture.expectCapturedAudible(1e-3, "peakcomp configured audible");
    fixture.expect(fixture.capturedPeak(0) <= 2.5, "peakcomp configured bounded");

    if (fixture.source)
    {
        fixture.resetCapture();
        fixture.source->stop(0.0f);
        fixture.render(1024);
        fixture.expectCapturedFinite("stopped-source peakcomp finite");
        fixture.expectCapturedSilent(1e-7, "peakcomp silent after source stop");
    }

    fixture.tearDown();
    fixture.expect(!fixture.isSetUp(), "peakcomp fixture tears down");
    fixture.expect(fixture.restart(), "peakcomp fixture restarts: " + fixture.error());
    fixture.render(1024);
    fixture.expectCapturedFinite("restarted peakcomp finite");
    fixture.expectCapturedAudible(1e-3, "restarted peakcomp audible");
    fixture.expect(fixture.failures() == 0, "peakcomp checks pass");
    totalFailures += fixture.failures();

    if (totalFailures == 0)
    {
        std::printf("peakcomp_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "peakcomp_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
