// pwm_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for PWM_1_0 (PWMNode).
//
// Node-specific wiring notes:
//  - PWM has two inputs and one output: input 0 is the carrier, input 1 is the
//    modulator. Both are optional at runtime:
//      * no carrier connected (even if modulator is) -> silent output;
//      * carrier only -> output passes the carrier through unchanged;
//      * carrier + modulator -> comparator output (+/-1 depending on whether
//        carrier > modulator).
//  - The minimal fixture scenario uses scheduled OscillatorNodes for the
//    carrier/modulator and starts them at time 0. With feedthrough comparator
//    semantics, stopping only the carriers of a two-input graph would leave a
//    DC output; silence after stop is checked on the carrier-only graph.
//
// Covered smoke focus: registry defaults, two-input carrier/modulator wiring,
// no-modulator pass-through, capture/diff smoke, missing-carrier silence,
// carrier start/stop silence, teardown, and restart.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/PWMNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class PwmSmokeFixture : public NodeTestFixture
{
public:
    enum class Scenario
    {
        NoInputs,
        CarrierOnly,
        CarrierAndModulator,
        ModulatorOnly,
    };

    explicit PwmSmokeFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "PWM"; }

    void createDefaultInputs(AudioNode &) override
    {
        const bool wantCarrier =
            scenario == Scenario::CarrierOnly || scenario == Scenario::CarrierAndModulator;
        const bool wantModulator =
            scenario == Scenario::ModulatorOnly || scenario == Scenario::CarrierAndModulator;

        if (wantCarrier)
        {
            carrier = std::make_shared<OscillatorNode>(context());
            carrier->setType(SINE);
            carrier->frequency()->setValue(carrierHz);
            carrier->frequency()->resetSmoothedValue();
            carrier->amplitude()->setValue(carrierAmp);
            carrier->amplitude()->resetSmoothedValue();
            connect(carrier, nodePtr(), 0, 0);
        }
        if (wantModulator)
        {
            modulator = std::make_shared<OscillatorNode>(context());
            modulator->setType(SINE);
            modulator->frequency()->setValue(modulatorHz);
            modulator->frequency()->resetSmoothedValue();
            modulator->amplitude()->setValue(modulatorAmp);
            modulator->amplitude()->resetSmoothedValue();
            connect(modulator, nodePtr(), 1, 0);
        }
    }

    void scheduleScenario(AudioNode &) override
    {
        if (carrier && autoStartSources)
            carrier->start(0.0f);
        if (modulator && autoStartSources)
            modulator->start(0.0f);
    }

    void teardownGraph() override
    {
        carrier.reset();
        modulator.reset();
    }

    Scenario scenario = Scenario::CarrierAndModulator;
    float carrierHz = 2000.0f;
    float carrierAmp = 0.6f;
    float modulatorHz = 200.0f;
    float modulatorAmp = 0.5f;
    bool autoStartSources = true;
    std::shared_ptr<OscillatorNode> carrier;
    std::shared_ptr<OscillatorNode> modulator;
};

std::unique_ptr<AudioBus> MakeSineReference(float hz, float amp, int frames, float sampleRate)
{
    std::unique_ptr<AudioBus> bus(new AudioBus(1, frames));
    bus->setSampleRate(sampleRate);
    float * dst = bus->channel(0)->mutableData();
    double phase = 0.0;
    const double twoPi = 2.0 * 3.14159265358979323846;
    const float increment = static_cast<float>(twoPi * double(hz) / double(sampleRate));
    for (int i = 0; i < frames; ++i)
    {
        dst[i] = static_cast<float>(amp * std::sin(phase));
        phase += increment;
        if (phase > twoPi)
            phase -= twoPi;
    }
    return bus;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Registry defaults, carrier-only pass-through, diff smoke, start/stop,
    // teardown, and restart.
    {
        PwmSmokeFixture fixture;
        fixture.scenario = PwmSmokeFixture::Scenario::CarrierOnly;
        fixture.expect(fixture.setUp(), "pwm carrier fixture sets up: " + fixture.error());
        auto * pwm = fixture.nodeAs<PWMNode>();
        fixture.expect(pwm != nullptr, "constructed node is PWMNode");
        if (pwm)
        {
            fixture.expect(std::string(pwm->name()) == "PWM", "node name is PWM");
            fixture.expect(pwm->numberOfInputs() == 2, "PWM has two inputs");
            fixture.expect(pwm->numberOfOutputs() == 1, "PWM has one output");
        }

        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "carrier-only pwm frames");
        fixture.expectCapturedFinite("carrier-only pwm finite");
        fixture.expectCapturedAudible(1e-3, "carrier-only pwm audible");
        fixture.expectCapturedPeakNear(fixture.carrierAmp, 0.02, 0, "carrier-only pass-through peak");
        fixture.expectCapturedRmsNear(fixture.carrierAmp / std::sqrt(2.0), 0.02, 0,
                                      "carrier-only pass-through RMS");

        std::unique_ptr<AudioBus> reference =
            MakeSineReference(fixture.carrierHz, fixture.carrierAmp, 2048, 48000.0f);
        const AudioDiffMetrics diff = fixture.diffAgainst(*reference, 1e-3, 512);
        fixture.expect(diff.formatMatch && diff.sampleAccurate,
                       "carrier-only output matches reference sine within tolerance");

        if (fixture.carrier)
        {
            fixture.resetCapture();
            fixture.carrier->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped carrier pwm finite");
            fixture.expectCapturedSilent(1e-7, "carrier-only pass-through silence after stop");
        }

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "pwm fixture tears down");
        fixture.expect(fixture.restart(), "pwm fixture restarts: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedFinite("restarted pwm finite");
        fixture.expectCapturedAudible(1e-3, "restarted pwm audible");
        fixture.expect(fixture.failures() == 0, "pwm carrier-only checks pass");
        totalFailures += fixture.failures();
    }

    // Two-input carrier + modulator comparator output is finite, bounded +/-1.
    {
        PwmSmokeFixture fixture;
        fixture.scenario = PwmSmokeFixture::Scenario::CarrierAndModulator;
        fixture.expect(fixture.setUp(), "pwm modulated fixture sets up: " + fixture.error());
        fixture.render(2048);
        fixture.expectCapturedFrames(2048, "modulated pwm frames");
        fixture.expectCapturedFinite("modulated pwm finite");
        fixture.expectCapturedPeakNear(1.0, 0.02, 0, "modulated comparator peak near 1");
        fixture.expectCapturedRmsNear(1.0, 0.02, 0, "modulated comparator RMS near 1");
        bool comparatorLevels = true;
        const float * data = fixture.captured().channelData(0);
        if (data)
        {
            for (int i = 0; i < fixture.captured().frames; ++i)
            {
                if (std::fabs(std::fabs(data[i]) - 1.0f) > 1e-6f)
                {
                    comparatorLevels = false;
                    break;
                }
            }
        }
        fixture.expect(comparatorLevels, "modulated PWM output is always +1 or -1");
        fixture.expect(fixture.failures() == 0, "pwm modulated checks pass");
        totalFailures += fixture.failures();
    }

    // Missing carrier (even with modulator wired) is silent; no inputs silent.
    {
        PwmSmokeFixture modOnly;
        modOnly.scenario = PwmSmokeFixture::Scenario::ModulatorOnly;
        modOnly.expect(modOnly.setUp(), "pwm modulator-only sets up: " + modOnly.error());
        modOnly.render(512);
        modOnly.expectCapturedFinite("pwm modulator-only finite");
        modOnly.expectCapturedSilent(1e-7, "modulator without carrier is silent");
        modOnly.expect(modOnly.failures() == 0, "pwm modulator-only checks pass");
        totalFailures += modOnly.failures();

        PwmSmokeFixture empty;
        empty.scenario = PwmSmokeFixture::Scenario::NoInputs;
        empty.expect(empty.setUp(), "pwm no-inputs sets up: " + empty.error());
        empty.render(512);
        empty.expectCapturedFinite("pwm no-inputs finite");
        empty.expectCapturedSilent(1e-7, "unconnected PWM is silent");
        empty.expect(empty.failures() == 0, "pwm no-inputs checks pass");
        totalFailures += empty.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("pwm_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "pwm_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
