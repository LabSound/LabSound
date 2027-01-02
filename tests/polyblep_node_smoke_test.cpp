// polyblep_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for PolyBLEP_1_0 (PolyBLEPNode).
//
// Node-specific wiring notes:
//  - Scheduled source with one output and no inputs; must be started with
//    start(when). `type` is an enum setting whose names match PolyBLEPType
//    (Triangle, Square, Rectangle, Sawtooth, Ramp, Modified_Triangle,
//    Modified_Square, Half Wave Rectified Sine, Full Wave Rectified Sine,
//    Triangular Pulse, Trapezoid Fixed, Trapezoid Variable, Sine). Frequency,
//    detune, amplitude, and bias are AudioParams with defaults 440 Hz, 0 cents,
//    1.0, and 0.0.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/PolyBLEPNode.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class PolyBlepSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "PolyBLEP"; }

    void pinDefaults(AudioNode & node) override
    {
        if (pinType)
            static_cast<PolyBLEPNode &>(node).setType(type);
        setParam("frequency", frequency);
        setParam("amplitude", amplitude);
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<PolyBLEPNode &>(node).start(0.0f);
    }

    PolyBLEPType type = PolyBLEPType::TRIANGLE;
    float frequency = 440.0f;
    float amplitude = 1.0f;
    bool pinType = true;
    bool autoStart = true;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Registry defaults, attributes, start/stop, teardown, and restart.
    {
        PolyBlepSmokeFixture fixture;
        fixture.pinType = false;
        fixture.expect(fixture.setUp(), "polyblep fixture sets up: " + fixture.error());
        auto * node = fixture.nodeAs<PolyBLEPNode>();
        fixture.expect(node != nullptr, "constructed node is PolyBLEPNode");
        if (node)
        {
            fixture.expect(std::string(node->name()) == "PolyBLEP", "node name is PolyBLEP");
            fixture.expect(node->numberOfInputs() == 0, "polyblep source has no inputs");
            fixture.expect(node->numberOfOutputs() == 1, "polyblep source has one output");
            fixture.expect(node->type() == PolyBLEPType::TRIANGLE,
                           "default waveform is Triangle");
            fixture.expect(fixture.findParam("frequency") != nullptr, "frequency param exists");
            fixture.expect(fixture.findParam("detune") != nullptr, "detune param exists");
            fixture.expect(fixture.findParam("amplitude") != nullptr, "amplitude param exists");
            fixture.expect(fixture.findParam("bias") != nullptr, "bias param exists");
            fixture.expect(std::fabs(fixture.findParam("frequency")->defaultValue() - 440.0f) < 1e-6,
                           "default frequency is 440 Hz");
            fixture.expect(std::fabs(fixture.findParam("detune")->defaultValue()) < 1e-6,
                           "default detune is 0 cents");
            fixture.expect(std::fabs(fixture.findParam("amplitude")->defaultValue() - 1.0f) < 1e-6,
                           "default amplitude is 1");
            fixture.expect(std::fabs(fixture.findParam("bias")->defaultValue()) < 1e-6,
                           "default bias is 0");
            fixture.expect(fixture.findSetting("type") != nullptr, "type setting exists");
        }

        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "polyblep frames");
        fixture.expectCapturedFinite("polyblep finite");
        fixture.expectCapturedAudible(1e-3, "polyblep audible");
        fixture.expect(fixture.capturedPeak(0) <= 1.5, "polyblep peak bounded");

        if (node)
        {
            fixture.resetCapture();
            node->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped polyblep finite");
            fixture.expectCapturedSilent(1e-7, "stopped polyblep silent");
            node->start(0.0f);
            fixture.resetCapture();
            fixture.render(512);
            fixture.expectCapturedAudible(1e-3, "restarted polyblep audible after stop");
        }

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "polyblep fixture tears down");
        fixture.pinType = true;
        fixture.expect(fixture.restart(), "polyblep fixture restarts: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedFinite("restarted polyblep finite");
        fixture.expectCapturedAudible(1e-3, "restarted polyblep audible");
        fixture.expect(fixture.failures() == 0, "polyblep default/start/stop checks pass");
        totalFailures += fixture.failures();
    }

    // Every type via direct setType renders finite/audible bounded output.
    {
        for (int i = 0; i < static_cast<int>(PolyBLEPType::_PolyBLEPCount); ++i)
        {
            PolyBlepSmokeFixture fixture;
            fixture.type = static_cast<PolyBLEPType>(i);
            fixture.amplitude = 0.5f;
            fixture.frequency = 440.0f;
            const std::string label = "polyblep type " + std::to_string(i);
            fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
            auto * node = fixture.nodeAs<PolyBLEPNode>();
            fixture.expect(node && node->type() == fixture.type, label + " selected");
            fixture.render(2048);
            fixture.expectCapturedFrames(2048, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.expect(fixture.capturedPeak(0) <= 1.0, label + " bounded");
            fixture.expect(fixture.failures() == 0, label + " smoke checks pass");
            totalFailures += fixture.failures();
        }
    }

    // Enum setting names align with PolyBLEPType indices (Rectangle included).
    {
        PolyBlepSmokeFixture fixture;
        fixture.pinType = false;
        fixture.expect(fixture.setUp(), "polyblep enum fixture sets up: " + fixture.error());
        fixture.expect(fixture.setSettingEnum("type", "Rectangle"),
                       "fixture sets Rectangle setting");
        auto * node = fixture.nodeAs<PolyBLEPNode>();
        fixture.expect(node && node->type() == PolyBLEPType::RECTANGLE,
                       "Rectangle name maps to RECTANGLE");
        fixture.expect(fixture.setSettingEnum("type", "Sawtooth"),
                       "fixture sets Sawtooth setting");
        fixture.expect(node && node->type() == PolyBLEPType::SAWTOOTH,
                       "Sawtooth name maps to SAWTOOTH");
        fixture.expect(fixture.setSettingEnum("type", "Sine"),
                       "fixture sets Sine setting");
        fixture.expect(node && node->type() == PolyBLEPType::SINE,
                       "Sine name maps to SINE");
        fixture.render(512);
        fixture.expectCapturedFinite("polyblep setting render finite");
        fixture.expectCapturedAudible(1e-3, "polyblep setting render audible");
        fixture.expect(fixture.failures() == 0, "polyblep enum checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("polyblep_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "polyblep_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
