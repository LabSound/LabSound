// dynamicscompressor_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for DynamicsCompressor_1_0
// (DynamicsCompressorNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output; minimal graph is source
//    (OscillatorNode) -> compressor -> destination. Params: threshold (-24 dB),
//    knee (30 dB), ratio (12), attack (0.003 s), release (0.250 s), and a
//    readback `reduction` param updated during processing.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/core/OscillatorNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class DynamicsSmokeFixture : public NodeTestFixture
{
public:
    explicit DynamicsSmokeFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "DynamicsCompressor"; }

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

    NodeFixtureConfig config;
    config.sampleRate = 48000.0f;
    config.outputChannels = 1;
    DynamicsSmokeFixture fixture(config);
    fixture.expect(fixture.setUp(), "dynamics fixture sets up: " + fixture.error());
    auto * comp = fixture.nodeAs<DynamicsCompressorNode>();
    fixture.expect(comp != nullptr, "constructed node is DynamicsCompressorNode");
    if (comp)
    {
        fixture.expect(std::string(comp->name()) == "DynamicsCompressor",
                       "node name is DynamicsCompressor");
        fixture.expect(comp->numberOfInputs() == 1, "compressor has one input");
        fixture.expect(comp->numberOfOutputs() == 1, "compressor has one output");
        fixture.expect(fixture.findParam("threshold") != nullptr, "threshold param exists");
        fixture.expect(fixture.findParam("knee") != nullptr, "knee param exists");
        fixture.expect(fixture.findParam("ratio") != nullptr, "ratio param exists");
        fixture.expect(fixture.findParam("attack") != nullptr, "attack param exists");
        fixture.expect(fixture.findParam("release") != nullptr, "release param exists");
        fixture.expect(fixture.findParam("reduction") != nullptr, "reduction param exists");
        fixture.expect(std::fabs(fixture.findParam("threshold")->defaultValue() - (-24.0f)) < 1e-6,
                       "default threshold is -24 dB");
        fixture.expect(std::fabs(fixture.findParam("knee")->defaultValue() - 30.0f) < 1e-6,
                       "default knee is 30 dB");
        fixture.expect(std::fabs(fixture.findParam("ratio")->defaultValue() - 12.0f) < 1e-6,
                       "default ratio is 12");
    }

    // Default processing produces finite, audible, bounded output.
    fixture.render(2048);
    fixture.expectCapturedFrames(2048, "compressor default frames");
    fixture.expectCapturedFinite("compressor default finite");
    fixture.expectCapturedAudible(1e-3, "compressor default audible");
    fixture.expect(fixture.capturedPeak(0) <= 1.0, "compressor default bounded");
    if (auto reduction = fixture.findParam("reduction"))
        fixture.expect(std::isfinite(reduction->value()),
                       "compressor reduction param stays finite");

    // Parameter changes remain finite and bounded.
    fixture.resetCapture();
    fixture.expect(fixture.setParam("threshold", -12.0f), "threshold param set");
    fixture.expect(fixture.setParam("knee", 12.0f), "knee param set");
    fixture.expect(fixture.setParam("ratio", 4.0f), "ratio param set");
    fixture.expect(fixture.setParam("attack", 0.01f), "attack param set");
    fixture.expect(fixture.setParam("release", 0.1f), "release param set");
    fixture.render(2048);
    fixture.expectCapturedFrames(2048, "compressor configured frames");
    fixture.expectCapturedFinite("compressor configured finite");
    fixture.expectCapturedAudible(1e-3, "compressor configured audible");
    fixture.expect(fixture.capturedPeak(0) <= 1.0, "compressor configured bounded");

    if (fixture.source)
    {
        fixture.resetCapture();
        fixture.source->stop(0.0f);
        fixture.render(2048);
        fixture.expectCapturedFinite("stopped-source compressor finite");
    }

    fixture.tearDown();
    fixture.expect(!fixture.isSetUp(), "compressor fixture tears down");
    fixture.expect(fixture.restart(), "compressor fixture restarts: " + fixture.error());
    fixture.render(1024);
    fixture.expectCapturedFinite("restarted compressor finite");
    fixture.expectCapturedAudible(1e-3, "restarted compressor audible");
    fixture.expect(fixture.failures() == 0, "dynamics compressor checks pass");
    totalFailures += fixture.failures();

    if (totalFailures == 0)
    {
        std::printf("dynamicscompressor_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "dynamicscompressor_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
