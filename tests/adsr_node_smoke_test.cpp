// adsr_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for ADSR_1_0 (ADSRNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output; input -> ADSR -> destination.
//    The fixture's source is a ConstantSourceNode (DC offset 0.5), started at
//    time 0. `gate` is an AudioParam; envelope times/levels and oneShot are
//    AudioSettings. Gate starts closed (0), producing silence; opening gate to
//    1 runs attack/decay/sustain/release. The fixture uses short pinned
//    envelope times so smoke renders complete within a few thousand frames.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/extended/ADSRNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class AdsrSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "ADSR"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(0.5f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        if (!pinEnvelope)
            return;
        auto & adsr = static_cast<ADSRNode &>(node);
        adsr.set(0.01f, 1.0f, 0.01f, 0.02f, 0.5f, 0.02f);
        adsr.oneShot()->setBool(true);
        adsr.gate()->setValue(0.0f);
        adsr.gate()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (openGate)
        {
            static_cast<ADSRNode &>(node).gate()->setValue(1.0f);
            static_cast<ADSRNode &>(node).gate()->resetSmoothedValue();
        }
    }

    void teardownGraph() override { source.reset(); }

    std::shared_ptr<ConstantSourceNode> source;
    bool pinEnvelope = true;
    bool openGate = true;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Default settings inspection plus closed-gate silence, gate-open
    // envelope, release tail, teardown, and restart.
    {
        AdsrSmokeFixture defaults;
        defaults.pinEnvelope = false;
        defaults.openGate = false;
        defaults.expect(defaults.setUp(), "adsr defaults fixture sets up: " + defaults.error());
        auto * adsrDefault = defaults.nodeAs<ADSRNode>();
        defaults.expect(adsrDefault != nullptr, "constructed node is ADSRNode");
        if (adsrDefault)
        {
            defaults.expect(std::string(adsrDefault->name()) == "ADSR", "node name is ADSR");
            defaults.expect(adsrDefault->numberOfInputs() == 1, "ADSR has one input");
            defaults.expect(adsrDefault->numberOfOutputs() == 1, "ADSR has one output");
            defaults.expect(adsrDefault->oneShot()->valueBool() == true,
                            "default oneShot is true");
            defaults.expect(std::fabs(adsrDefault->attackLevel()->valueFloat() - 1.0f) < 1e-6,
                            "default attackLevel is 1");
            defaults.expect(std::fabs(adsrDefault->sustainLevel()->valueFloat() - 0.5f) < 1e-6,
                            "default sustainLevel is 0.5");
            defaults.expect(defaults.findParam("gate") != nullptr, "gate param exists");
        }
        defaults.render(512);
        defaults.expectCapturedFinite("closed-gate ADSR finite");
        defaults.expectCapturedSilent(1e-7, "closed-gate ADSR is silent");
        defaults.expect(defaults.failures() == 0, "ADSR default checks pass");
        totalFailures += defaults.failures();

        AdsrSmokeFixture fixture;
        fixture.expect(fixture.setUp(), "adsr fixture sets up: " + fixture.error());
        fixture.render(4096);
        fixture.expectCapturedFrames(4096, "ADSR frames");
        fixture.expectCapturedFinite("ADSR finite");
        fixture.expectCapturedAudible(1e-3, "ADSR envelope output audible");
        // Envelope should close to zero after attack(480)+decay(480)+sustain(960)+release(960).
        fixture.expect(fixture.capturedPeak(0) <= 0.51, "ADSR output bounded by envelope");

        // Reset/stop smoke: stopping the source silences the ADSR output.
        if (fixture.source)
        {
            fixture.resetCapture();
            fixture.source->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("source-stopped ADSR finite");
            fixture.expectCapturedSilent(1e-7, "source-stopped ADSR silent");
        }
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "adsr fixture tears down");
        fixture.expect(fixture.restart(), "adsr fixture restarts: " + fixture.error());
        fixture.render(4096);
        fixture.expectCapturedFinite("restarted ADSR finite");
        fixture.expectCapturedAudible(1e-3, "restarted ADSR audible");
        fixture.expect(fixture.failures() == 0, "ADSR lifecycle checks pass");
        totalFailures += fixture.failures();
    }

    // Gate-closed render then opening gate from the test body.
    {
        AdsrSmokeFixture fixture;
        fixture.openGate = false;
        fixture.expect(fixture.setUp(), "adsr gated fixture sets up: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedSilent(1e-7, "ADSR initially silent before gate opens");
        fixture.resetCapture();
        auto * adsr = fixture.nodeAs<ADSRNode>();
        if (adsr)
        {
            adsr->gate()->setValue(1.0f);
            adsr->gate()->resetSmoothedValue();
        }
        fixture.render(1024);
        fixture.expectCapturedFinite("ADSR post-gate finite");
        fixture.expectCapturedAudible(1e-3, "ADSR audible after gate opens");
        fixture.expect(fixture.failures() == 0, "ADSR gate checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("adsr_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "adsr_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
