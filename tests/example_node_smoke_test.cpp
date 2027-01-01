// example_node_smoke_test.cpp
//
// Minimal NodeTestFixture example. A real per-node smoke test overrides the
// same node-specific hooks and adds node-specific assertions.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"

#include <cmath>
#include <cstdio>

using namespace lab;
using namespace lab::testing;

namespace
{

class ExampleOscillatorFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(SINE);
        osc.frequency()->setValue(440.0f);
        osc.frequency()->resetSmoothedValue();
        osc.amplitude()->setValue(0.5f);
        osc.amplitude()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<OscillatorNode &>(node).start(0.0f);
    }
};

} // namespace

int main()
{
    ExampleOscillatorFixture fixture;
    fixture.expect(fixture.setUp(), "example oscillator fixture sets up: " + fixture.error());
    fixture.render(1024);

    fixture.expectCapturedFrames(1024, "example oscillator");
    fixture.expectCapturedFinite("example oscillator");
    fixture.expectCapturedAudible(1e-3, "example oscillator");
    fixture.expectCapturedRmsNear(0.5 / std::sqrt(2.0), 0.02, 0, "example oscillator");

    fixture.expect(fixture.failures() == 0, "example oscillator has no failures");
    if (fixture.failures() == 0)
        std::printf("example_node_smoke_test: OK\n");
    return fixture.failures() == 0 ? 0 : 1;
}
