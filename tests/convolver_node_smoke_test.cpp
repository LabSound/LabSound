// convolver_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for Convolver_1_0 (ConvolverNode).
//
// Node-specific wiring notes:
//  - Processor with one input and one output; minimal graph is a source
//    (ConstantSourceNode) -> convolver -> destination. A synthetic mono impulse
//    response is supplied by the fixture via setImpulse() (which also starts
//    the scheduled convolver); `normalize` is a Bool AudioSetting (default
//    true) that scales the impulse response. The convolver kernel has an
//    internal partition latency, so smoke renders past the first partition.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/ConvolverNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class ConvolverSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Convolver"; }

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
        auto & convolver = static_cast<ConvolverNode &>(node);
        if (pinNormalize)
            convolver.setNormalize(normalizeEnabled);
        if (useImpulse)
        {
            impulse = std::make_shared<AudioBus>(1, impulseLength);
            impulse->setSampleRate(48000.0f);
            float * data = impulse->channel(0)->mutableData();
            for (int i = 0; i < impulseLength; ++i)
                data[i] = 0.0f;
            data[0] = 1.0f;
            convolver.setImpulse(impulse);
        }
    }

    void teardownGraph() override
    {
        source.reset();
        impulse.reset();
    }

    std::shared_ptr<ConstantSourceNode> source;
    std::shared_ptr<AudioBus> impulse;
    float level = 0.5f;
    bool pinNormalize = true;
    bool normalizeEnabled = true;
    bool useImpulse = true;
    int impulseLength = 64;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // No impulse: defaults, attributes, finite silence, teardown.
    {
        ConvolverSmokeFixture fixture;
        fixture.useImpulse = false;
        fixture.expect(fixture.setUp(), "convolver empty fixture sets up: " + fixture.error());
        auto * conv = fixture.nodeAs<ConvolverNode>();
        fixture.expect(conv != nullptr, "constructed node is ConvolverNode");
        if (conv)
        {
            fixture.expect(std::string(conv->name()) == "Convolver",
                           "node name is Convolver");
            fixture.expect(conv->numberOfInputs() == 1, "convolver has one input");
            fixture.expect(conv->numberOfOutputs() == 1, "convolver has one output");
            fixture.expect(conv->normalize() == true, "default normalize is true");
            fixture.expect(fixture.findSetting("normalize") != nullptr,
                           "normalize setting exists");
            fixture.expect(fixture.findSetting("impulseResponse") != nullptr,
                           "impulseResponse setting exists");
            fixture.expect(conv->getImpulse() == nullptr, "no impulse initially");
        }
        fixture.render(512);
        fixture.expectCapturedFinite("no-impulse convolver finite");
        fixture.expectCapturedSilent(1e-7, "no-impulse convolver silent");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Synthetic impulse: normalized output past internal partition latency.
    {
        ConvolverSmokeFixture fixture;
        fixture.useImpulse = true;
        fixture.pinNormalize = true;
        fixture.normalizeEnabled = true;
        fixture.expect(fixture.setUp(), "convolver fixture sets up: " + fixture.error());
        auto * conv = fixture.nodeAs<ConvolverNode>();
        fixture.expect(conv && conv->getImpulse() != nullptr, "impulse assigned");
        fixture.expect(conv && conv->normalize() == true, "normalize remains true");

        fixture.render(18432);  // > 8192 partition latency + settle
        fixture.expectCapturedFrames(18432, "convolver normalized frames");
        fixture.expectCapturedFinite("convolver normalized finite");
        fixture.expectCapturedAudible(1e-4, "convolver normalized audible");

        // Tail/silence smoke after source stop: output drains eventually.
        if (fixture.source)
        {
            fixture.resetCapture();
            fixture.source->stop(0.0f);
            fixture.render(18432);
            fixture.expectCapturedFinite("convolver tail finite");
        }

        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Normalize toggle: disabled normalization preserves impulse gain (0.5),
    // greater than the normalized level.
    {
        ConvolverSmokeFixture normalized;
        normalized.normalizeEnabled = true;
        normalized.expect(normalized.setUp(), "convolver norm fixture sets up");
        normalized.render(16384);
        const double normalizedPeak = normalized.capturedPeak(0);

        ConvolverSmokeFixture unnormalized;
        unnormalized.normalizeEnabled = false;
        unnormalized.expect(unnormalized.setUp(), "convolver unnorm fixture sets up");
        auto * convUn = unnormalized.nodeAs<ConvolverNode>();
        unnormalized.expect(convUn && convUn->normalize() == false,
                            "normalize=false setting applied");
        unnormalized.render(16384);
        const double unnormalizedPeak = unnormalized.capturedPeak(0);
        unnormalized.expectCapturedFinite("convolver unnormalized finite");
        unnormalized.expect(unnormalizedPeak > 0.4,
                            "unnormalized impulse preserves source level");
        unnormalized.expect(unnormalizedPeak > normalizedPeak * 2.0,
                            "disabling normalize increases output level");

        normalized.tearDown();
        unnormalized.tearDown();
        totalFailures += normalized.failures();
        totalFailures += unnormalized.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("convolver_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "convolver_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
