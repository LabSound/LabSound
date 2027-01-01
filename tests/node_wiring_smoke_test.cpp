// node_wiring_smoke_test.cpp
//
// Table-driven smoke over the 17 stable v1 LabSound node types:
//   AudioDestination, Gain, BiquadFilter, Delay, DynamicsCompressor,
//   Oscillator, Noise, SampledAudio, StereoPanner, Panner, Convolver, ADSR,
//   PolyBLEP, SuperSaw, SFXR, PWM, PeakComp.
//
// For each entry: resolve the registry descriptor/name, construct the node
// (via registry, except AudioDestination whose registry factory intentionally
// needs an AudioDevice and is supplied by the fixture's offline destination),
// check pin/channel metadata, wire a minimal valid graph, render exact finite
// audible frames in the offline test context, and tear down.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/Registry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

enum class WiringSetup
{
    ScheduledSource,
    Processor,
    TwoInputPwm,
    SampledSource,
    AdsrProcessor,
    ConvolverProcessor,
    DestinationSink,
};

struct NodeWiringSpec
{
    const char * factoryId;
    const char * expectedName;
    int inputs;
    int outputs;
    WiringSetup setup;
    int frames;
    double audibleThreshold;
    int outputChannels;
};

class TableWiringFixture : public NodeTestFixture
{
public:
    TableWiringFixture(const NodeWiringSpec & spec, const NodeFixtureConfig & config)
        : NodeTestFixture(config)
        , _spec(spec)
    {
    }

    const char * nodeTypeId() const override { return _spec.factoryId; }

    std::shared_ptr<AudioNode> constructNode(AudioContext & ctx) override
    {
        if (_spec.setup == WiringSetup::DestinationSink)
            return destination();
        return NodeTestFixture::constructNode(ctx);
    }

    void createDefaultInputs(AudioNode &) override
    {
        switch (_spec.setup)
        {
        case WiringSetup::ScheduledSource:
        case WiringSetup::SampledSource:
            break;
        case WiringSetup::Processor:
        case WiringSetup::AdsrProcessor:
        case WiringSetup::ConvolverProcessor:
            createInputOscillator(0, 440.0f, 0.5f);
            break;
        case WiringSetup::TwoInputPwm:
            createInputOscillator(0, 2000.0f, 0.6f);
            createInputOscillator(1, 200.0f, 0.5f);
            break;
        case WiringSetup::DestinationSink:
        {
            sourceConstant = std::make_shared<ConstantSourceNode>(context());
            sourceConstant->offset()->setValue(0.25f);
            sourceConstant->offset()->resetSmoothedValue();
            sourceConstant->start(0.0f);
            connect(sourceConstant, nodePtr(), 0, 0);
            break;
        }
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        if (_spec.setup == WiringSetup::SampledSource)
        {
            sourceBus = std::make_shared<AudioBus>(1, 1024);
            sourceBus->setSampleRate(48000.0f);
            float * data = sourceBus->channel(0)->mutableData();
            const double twoPi = 6.283185307179586;
            for (int i = 0; i < 1024; ++i)
                data[i] = static_cast<float>(0.5 * std::sin(twoPi * 440.0 * i / 48000.0));
            static_cast<SampledAudioNode &>(node).setBus(sourceBus);
        }
        else if (_spec.setup == WiringSetup::AdsrProcessor)
        {
            auto & adsr = static_cast<ADSRNode &>(node);
            adsr.set(0.01f, 1.0f, 0.01f, 0.02f, 0.5f, 0.02f);
            adsr.oneShot()->setBool(true);
            adsr.gate()->setValue(1.0f);
            adsr.gate()->resetSmoothedValue();
        }
        else if (_spec.setup == WiringSetup::ConvolverProcessor)
        {
            impulse = std::make_shared<AudioBus>(1, 64);
            impulse->setSampleRate(48000.0f);
            float * data = impulse->channel(0)->mutableData();
            for (int i = 0; i < 64; ++i)
                data[i] = (i == 0) ? 1.0f : 0.0f;
            static_cast<ConvolverNode &>(node).setImpulse(impulse);
        }
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (_spec.setup == WiringSetup::ScheduledSource)
        {
            if (auto * scheduled = dynamic_cast<AudioScheduledSourceNode *>(&node))
                scheduled->start(0.0f);
        }
        else if (_spec.setup == WiringSetup::SampledSource)
        {
            static_cast<SampledAudioNode &>(node).start(0.0f);
        }
    }

    void teardownGraph() override
    {
        inputA.reset();
        inputB.reset();
        sourceConstant.reset();
        sourceBus.reset();
        impulse.reset();
    }

    void createInputOscillator(int inputIndex, float hz, float amp)
    {
        auto osc = std::make_shared<OscillatorNode>(context());
        osc->setType(SINE);
        osc->frequency()->setValue(hz);
        osc->frequency()->resetSmoothedValue();
        osc->amplitude()->setValue(amp);
        osc->amplitude()->resetSmoothedValue();
        osc->start(0.0f);
        connect(osc, nodePtr(), inputIndex, 0);
        if (inputIndex == 0)
            inputA = osc;
        else
            inputB = osc;
    }

    std::shared_ptr<OscillatorNode> inputA;
    std::shared_ptr<OscillatorNode> inputB;
    std::shared_ptr<ConstantSourceNode> sourceConstant;
    std::shared_ptr<AudioBus> sourceBus;
    std::shared_ptr<AudioBus> impulse;

private:
    const NodeWiringSpec & _spec;
};

std::vector<NodeWiringSpec> StableNodeTable()
{
    return {
        {"AudioDestination", "AudioDestination", 1, 1, WiringSetup::DestinationSink, 512, 1e-3, 2},
        {"Gain", "Gain", 1, 1, WiringSetup::Processor, 1024, 1e-3, 1},
        {"BiquadFilter", "BiquadFilter", 1, 1, WiringSetup::Processor, 1024, 1e-3, 1},
        {"Delay", "Delay", 1, 1, WiringSetup::Processor, 1024, 1e-3, 1},
        {"DynamicsCompressor", "DynamicsCompressor", 1, 1, WiringSetup::Processor, 1024, 1e-3, 1},
        {"Oscillator", "Oscillator", 0, 1, WiringSetup::ScheduledSource, 1024, 1e-3, 1},
        {"Noise", "Noise", 0, 1, WiringSetup::ScheduledSource, 1024, 1e-3, 1},
        {"SampledAudio", "SampledAudio", 0, 1, WiringSetup::SampledSource, 1024, 1e-3, 1},
        {"StereoPanner", "StereoPanner", 1, 1, WiringSetup::Processor, 1024, 1e-3, 2},
        {"Panner", "Panner", 1, 1, WiringSetup::Processor, 1024, 1e-3, 2},
        {"Convolver", "Convolver", 1, 1, WiringSetup::ConvolverProcessor, 18432, 1e-4, 1},
        {"ADSR", "ADSR", 1, 1, WiringSetup::AdsrProcessor, 4096, 1e-3, 1},
        {"PolyBLEP", "PolyBLEP", 0, 1, WiringSetup::ScheduledSource, 1024, 1e-3, 1},
        {"SuperSaw", "SuperSaw", 0, 1, WiringSetup::ScheduledSource, 1024, 1e-3, 1},
        {"SFXR", "SFXR", 0, 1, WiringSetup::ScheduledSource, 2048, 1e-3, 1},
        {"PWM", "PWM", 2, 1, WiringSetup::TwoInputPwm, 1024, 1e-3, 1},
        {"PeakComp", "PeakComp", 1, 1, WiringSetup::Processor, 1024, 1e-3, 1},
    };
}

} // namespace

int main()
{
    int totalFailures = 0;
    const std::vector<NodeWiringSpec> table = StableNodeTable();
    const std::vector<std::string> registryNames = NodeRegistry::Instance().Names();

    for (const NodeWiringSpec & spec : table)
    {
        const std::string label = std::string("node ") + spec.factoryId;
        const bool registered =
            std::find(registryNames.begin(), registryNames.end(), spec.factoryId) != registryNames.end();

        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = spec.outputChannels;
        TableWiringFixture fixture(spec, config);

        fixture.expect(registered, label + " is registered in NodeRegistry");
        fixture.expect(NodeRegistry::Instance().Descriptor(spec.factoryId) != nullptr,
                       label + " has a registry descriptor");
        fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
        auto * node = fixture.node();
        fixture.expect(node != nullptr, label + " constructed");
        if (node)
        {
            fixture.expect(std::string(node->name()) == spec.expectedName,
                           label + " name matches expected");
            fixture.expect(node->numberOfInputs() == spec.inputs,
                           label + " input pin count matches");
            fixture.expect(node->numberOfOutputs() == spec.outputs,
                           label + " output pin count matches");
            if (spec.outputs > 0)
            {
                auto out = node->output(0);
                fixture.expect(out != nullptr && out->numberOfChannels() > 0,
                               label + " output channel metadata is known");
            }
        }

        fixture.render(spec.frames);
        fixture.expectCapturedFrames(spec.frames, label + " frames");
        fixture.expectCapturedFinite(label + " finite");
        fixture.expectCapturedAudible(spec.audibleThreshold, label + " audible");
        fixture.expect(fixture.capturedPeak(0) <= 2.5, label + " bounded peak");
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), label + " tears down");
        fixture.expect(fixture.failures() == 0, label + " wiring smoke checks pass");
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("node_wiring_smoke_test: OK (%d nodes)\n", int(table.size()));
        return 0;
    }
    std::fprintf(stderr, "node_wiring_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
