// parameter_sweep_rigor_test.cpp
//
// Cross-node rigor matrix over the 17 stable v1 LabSound node types:
//  - sample rates 44.1 / 48 / 96 kHz;
//  - render quantum sizes 128 / 64 / 32 / 17 (including partial quanta);
//  - mono/stereo input+output and stereo-input/mono-output routing;
//  - AudioParam descriptor min/max and finite out-of-range values;
//  - numeric/enum setting edge values and invalid-setting handling;
//  - NaN/Inf AudioParam and audio-input injection, with documented
//    node-specific propagation/sanitization deviations;
//  - deterministic fresh-node renders, reset mid-render, and scheduled-source
//    stop/start boundaries (including non-finite schedule times).
//
// Assertions focus on exact frame/channel counts, finite/bounded/deterministic
// behavior, and documented deviations (not node-specific gain laws, which are
// covered by the oracle/baseline tests).
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/extended/ADSRNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/core/ConvolverNode.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/PeakCompNode.h"
#include "LabSound/extended/PolyBLEPNode.h"
#include "LabSound/extended/PWMNode.h"
#include "LabSound/extended/Registry.h"
#include "LabSound/extended/SfxrNode.h"
#include "LabSound/extended/SupersawNode.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

enum class SetupKind
{
    ScheduledSource,
    SampledSource,
    Processor,
    AdsrProcessor,
    ConvolverProcessor,
    TwoInputPwm,
    DestinationSink,
};

struct NodeSpec
{
    const char * id;
    SetupKind setup;
    bool stereoInputCapable;
    bool scheduledSource;
    int determinismFrames;
};

std::vector<NodeSpec> StableNodes()
{
    return {
        {"AudioDestination", SetupKind::DestinationSink, false, false, 512},
        {"Gain", SetupKind::Processor, true, false, 512},
        {"BiquadFilter", SetupKind::Processor, true, false, 512},
        {"Delay", SetupKind::Processor, true, false, 512},
        {"DynamicsCompressor", SetupKind::Processor, true, false, 512},
        {"Oscillator", SetupKind::ScheduledSource, false, true, 512},
        {"Noise", SetupKind::ScheduledSource, false, true, 512},
        {"SampledAudio", SetupKind::SampledSource, false, true, 512},
        {"StereoPanner", SetupKind::Processor, true, false, 512},
        {"Panner", SetupKind::Processor, true, false, 512},
        {"Convolver", SetupKind::ConvolverProcessor, true, false, 9000},
        {"ADSR", SetupKind::AdsrProcessor, true, false, 4096},
        {"PolyBLEP", SetupKind::ScheduledSource, false, true, 512},
        {"SuperSaw", SetupKind::ScheduledSource, false, true, 512},
        {"SFXR", SetupKind::ScheduledSource, false, true, 512},
        {"PWM", SetupKind::TwoInputPwm, false, false, 512},
        {"PeakComp", SetupKind::Processor, true, false, 512},
    };
}

const int kInjectedFrames[] = {32, 96, 160, 224};
constexpr float kMaxAllowedPeak = 5.0e6f;

std::shared_ptr<AudioBus> MakeContaminatedBus(float sampleRate)
{
    auto bus = std::make_shared<AudioBus>(1, 4096);
    bus->setSampleRate(sampleRate);
    float * data = bus->channel(0)->mutableData();
    const double twoPi = 6.283185307179586;
    for (int i = 0; i < bus->length(); ++i)
        data[i] = static_cast<float>(0.5 * std::sin(twoPi * 440.0 * i / sampleRate));
    data[32] = std::numeric_limits<float>::quiet_NaN();
    data[96] = std::numeric_limits<float>::infinity();
    data[160] = -std::numeric_limits<float>::infinity();
    data[224] = std::numeric_limits<float>::quiet_NaN();
    return bus;
}

class SweepFixture : public NodeTestFixture
{
public:
    SweepFixture(const NodeSpec & spec, const NodeFixtureConfig & config)
        : NodeTestFixture(config)
        , _spec(spec)
    {
    }

    const char * nodeTypeId() const override { return _spec.id; }

    std::shared_ptr<AudioNode> constructNode(AudioContext & ctx) override
    {
        if (_spec.setup == SetupKind::DestinationSink)
            return destination();
        return NodeTestFixture::constructNode(ctx);
    }

    void createDefaultInputs(AudioNode &) override
    {
        switch (_spec.setup)
        {
        case SetupKind::ScheduledSource:
        case SetupKind::SampledSource:
            break;

        case SetupKind::Processor:
        case SetupKind::AdsrProcessor:
        case SetupKind::ConvolverProcessor:
            createProcessorInput();
            break;

        case SetupKind::TwoInputPwm:
            if (nonFiniteInput)
            {
                contaminated = MakeContaminatedBus(config().sampleRate);
                auto sampled = std::make_shared<SampledAudioNode>(context());
                sampled->setBus(contaminated);
                sampled->start(0.0f);
                inputA = sampled;
                connect(inputA, nodePtr(), 0, 0);
                createOscillator(1, 200.0f, 0.5f);
            }
            else
            {
                createOscillator(0, 2000.0f, 0.6f);
                createOscillator(1, 200.0f, 0.5f);
            }
            break;

        case SetupKind::DestinationSink:
            if (nonFiniteInput)
            {
                contaminated = MakeContaminatedBus(config().sampleRate);
                auto sampled = std::make_shared<SampledAudioNode>(context());
                sampled->setBus(contaminated);
                sampled->start(0.0f);
                sourceConstant = sampled;
                connect(sourceConstant, nodePtr(), 0, 0);
            }
            else
            {
                auto constant = std::make_shared<ConstantSourceNode>(context());
                constant->offset()->setValue(0.25f);
                constant->offset()->resetSmoothedValue();
                constant->start(0.0f);
                sourceConstant = constant;
                connect(sourceConstant, nodePtr(), 0, 0);
            }
            break;
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        if (_spec.setup == SetupKind::SampledSource)
        {
            sourceBus = std::make_shared<AudioBus>(1, 4096);
            sourceBus->setSampleRate(config().sampleRate);
            float * data = sourceBus->channel(0)->mutableData();
            const double twoPi = 6.283185307179586;
            for (int i = 0; i < sourceBus->length(); ++i)
                data[i] = static_cast<float>(
                    0.5 * std::sin(twoPi * 440.0 * i / config().sampleRate));
            static_cast<SampledAudioNode &>(node).setBus(sourceBus);
        }
        else if (_spec.setup == SetupKind::AdsrProcessor)
        {
            auto & adsr = static_cast<ADSRNode &>(node);
            adsr.set(0.01f, 1.0f, 0.01f, 0.02f, 0.5f, 0.02f);
            adsr.oneShot()->setBool(true);
            adsr.gate()->setValue(1.0f);
            adsr.gate()->resetSmoothedValue();
        }
        else if (_spec.setup == SetupKind::ConvolverProcessor)
        {
            const int channels = stereoInput ? 2 : 1;
            impulse = std::make_shared<AudioBus>(channels, 64);
            impulse->setSampleRate(config().sampleRate);
            impulse->channel(0)->mutableData()[0] = 0.5f;
            if (channels == 2)
                impulse->channel(1)->mutableData()[0] = 0.25f;
            auto & conv = static_cast<ConvolverNode &>(node);
            conv.setNormalize(false);
            conv.setImpulse(impulse);
        }
        else if (_spec.id == std::string("Delay"))
        {
            node.setting("delayTime")->setFloat(0.01f);
        }
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (!autoStart)
            return;
        if (_spec.setup == SetupKind::SampledSource)
            static_cast<SampledAudioNode &>(node).start(0.0f);
        else if (_spec.setup == SetupKind::ScheduledSource)
        {
            if (auto * scheduled = dynamic_cast<AudioScheduledSourceNode *>(&node))
                scheduled->start(0.0f);
        }
    }

    void teardownGraph() override
    {
        inputA.reset();
        inputB.reset();
        leftOsc.reset();
        rightOsc.reset();
        merger.reset();
        sourceConstant.reset();
        sourceBus.reset();
        impulse.reset();
        contaminated.reset();
    }

    void createOscillator(int inputIndex, float hz, float amplitude)
    {
        auto osc = std::make_shared<OscillatorNode>(context());
        osc->setType(SINE);
        osc->frequency()->setValue(hz);
        osc->frequency()->resetSmoothedValue();
        osc->amplitude()->setValue(amplitude);
        osc->amplitude()->resetSmoothedValue();
        osc->start(0.0f);
        connect(osc, nodePtr(), inputIndex, 0);
        if (inputIndex == 0)
            inputA = osc;
        else
            inputB = osc;
    }

    void createProcessorInput()
    {
        if (nonFiniteInput)
        {
            contaminated = MakeContaminatedBus(config().sampleRate);
            auto sampled = std::make_shared<SampledAudioNode>(context());
            sampled->setBus(contaminated);
            sampled->start(0.0f);
            inputA = sampled;
            connect(inputA, nodePtr(), 0, 0);
            return;
        }
        if (stereoInput)
        {
            leftOsc = std::make_shared<OscillatorNode>(context());
            leftOsc->setType(SINE);
            leftOsc->frequency()->setValue(440.0f);
            leftOsc->frequency()->resetSmoothedValue();
            leftOsc->amplitude()->setValue(0.5f);
            leftOsc->amplitude()->resetSmoothedValue();
            leftOsc->start(0.0f);

            rightOsc = std::make_shared<OscillatorNode>(context());
            rightOsc->setType(SINE);
            rightOsc->frequency()->setValue(660.0f);
            rightOsc->frequency()->resetSmoothedValue();
            rightOsc->amplitude()->setValue(0.3f);
            rightOsc->amplitude()->resetSmoothedValue();
            rightOsc->start(0.0f);

            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            connect(leftOsc, merger, 0, 0);
            connect(rightOsc, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
        else
        {
            createOscillator(0, 440.0f, 0.5f);
        }
    }

    bool stereoInput = false;
    bool nonFiniteInput = false;
    bool autoStart = true;
    std::shared_ptr<OscillatorNode> leftOsc;
    std::shared_ptr<OscillatorNode> rightOsc;
    std::shared_ptr<ChannelMergerNode> merger;
    std::shared_ptr<AudioNode> inputA;
    std::shared_ptr<AudioNode> inputB;
    std::shared_ptr<AudioNode> sourceConstant;
    std::shared_ptr<AudioBus> sourceBus;
    std::shared_ptr<AudioBus> impulse;
    std::shared_ptr<AudioBus> contaminated;

private:
    const NodeSpec & _spec;
};

NodeFixtureConfig Config(float sampleRate, int outputChannels, int quantum = 128)
{
    NodeFixtureConfig config;
    config.sampleRate = sampleRate;
    config.outputChannels = outputChannels;
    config.renderQuantumFrames = quantum;
    return config;
}

double PeakInRange(const CapturedAudio & audio, int begin, int end, int channel = -1)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    const int firstChannel = channel < 0 ? 0 : channel;
    const int lastChannel = channel < 0 ? audio.channelCount() : channel + 1;
    double peak = 0.0;
    for (int c = firstChannel; c < lastChannel; ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = start; i < stop && data; ++i)
        {
            if (std::isfinite(data[i]))
                peak = std::max(peak, double(std::fabs(data[i])));
        }
    }
    return peak;
}

int CountNonFiniteInRange(const CapturedAudio & audio, int begin, int end, int channel)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    const float * data = audio.channelData(channel);
    int count = 0;
    for (int i = start; i < stop && data; ++i)
        if (!std::isfinite(data[i]))
            ++count;
    return count;
}

int LastNonFinite(const CapturedAudio & audio)
{
    int last = -1;
    for (int c = 0; c < audio.channelCount(); ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = 0; i < audio.frames && data; ++i)
            if (!std::isfinite(data[i]) && i > last)
                last = i;
    }
    return last;
}

double MaxDiff(const std::vector<float> & a, const std::vector<float> & b)
{
    double diff = 0.0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (std::isfinite(a[i]) && std::isfinite(b[i]))
            diff = std::max(diff, double(std::fabs(a[i] - b[i])));
    return diff;
}

bool SameNonFinitePattern(const CapturedAudio & a, const CapturedAudio & b)
{
    if (a.channelCount() != b.channelCount() || a.frames != b.frames)
        return false;
    for (int c = 0; c < a.channelCount(); ++c)
    {
        const float * da = a.channelData(c);
        const float * db = b.channelData(c);
        if (!da || !db)
            return false;
        for (int i = 0; i < a.frames; ++i)
        {
            const bool fa = std::isfinite(da[i]);
            const bool fb = std::isfinite(db[i]);
            if (fa != fb)
                return false;
            if (fa)
            {
                if (std::fabs(double(da[i] - db[i])) > 1e-6)
                    return false;
            }
            else
            {
                const bool na = std::isnan(da[i]);
                const bool nb = std::isnan(db[i]);
                if (na != nb)
                    return false;
                if (!na && (da[i] > 0) != (db[i] > 0))
                    return false;
            }
        }
    }
    return true;
}

std::vector<float> CopyChannel(const CapturedAudio & audio, int channel)
{
    const float * data = audio.channelData(channel);
    if (!data)
        return {};
    return std::vector<float>(data, data + audio.frames);
}

const NodeSpec * FindSpec(const std::vector<NodeSpec> & specs, const char * id)
{
    for (const NodeSpec & spec : specs)
        if (std::string(spec.id) == id)
            return &spec;
    return nullptr;
}

struct ParamCase
{
    std::string name;
    double defaultValue;
    double minValue;
    double maxValue;
};

std::vector<ParamCase> ParamsForNode(const char * id)
{
    std::vector<ParamCase> out;
    const AudioNodeDescriptor * desc = NodeRegistry::Instance().Descriptor(id);
    if (!desc || !desc->params)
        return out;
    for (AudioParamDescriptor * p = desc->params; p->name; ++p)
        out.push_back({p->name, p->defaultValue, p->minValue, p->maxValue});
    return out;
}

std::vector<const char *> ScheduledSourceIds()
{
    return {"Oscillator", "Noise", "SampledAudio", "PolyBLEP", "SuperSaw", "SFXR"};
}

enum class NonFiniteClass
{
    InjectedOffset,
    StickyFromOffset,
    FiniteSanitized,
};

struct NonFiniteCase
{
    const char * id;
    int frames;
    NonFiniteClass cls;
    int offset;
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;
    const std::vector<NodeSpec> specs = StableNodes();
    const float sampleRates[] = {44100.0f, 48000.0f, 96000.0f};
    const int quanta[] = {64, 32, 17};

    // ---------------------------------------------------------------------
    // Sample-rate sweep: every stable node at 44.1/48/96 kHz.
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        for (float sr : sampleRates)
        {
            SweepFixture fixture(spec, Config(sr, 1, 128));
            const std::string label = std::string(spec.id) + " sampleRate=" + std::to_string(sr);
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.render(301);
            fixture.expectCapturedFrames(301, label + " exact frames");
            fixture.expect(fixture.captured().channelCount() == 1, label + " mono output capture");
            fixture.expect(fixture.captured().sampleRate == int(std::lround(sr)),
                           label + " capture sampleRate");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Render-quantum sweep: 64/32/17 frames including partial quanta.
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        for (int quantum : quanta)
        {
            SweepFixture fixture(spec, Config(48000.0f, 1, quantum));
            const std::string label = std::string(spec.id) + " quantum=" + std::to_string(quantum);
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.render(301);
            fixture.expectCapturedFrames(301, label + " exact frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Mono/stereo channel sweep at 48 kHz: mono-in/mono-out, stereo-in/out
    // where supported, and stereo-in/mono-out downmix for processors.
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        {
            SweepFixture fixture(spec, Config(48000.0f, 1, 64));
            fixture.stereoInput = false;
            const std::string label = std::string(spec.id) + " mono->mono";
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.render(301);
            fixture.expectCapturedFrames(301, label + " frames");
            fixture.expect(fixture.captured().channelCount() == 1, label + " one channel");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        {
            SweepFixture fixture(spec, Config(48000.0f, 2, 64));
            fixture.stereoInput = spec.stereoInputCapable;
            const std::string label = std::string(spec.id) + " stereo";
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.render(301);
            fixture.expectCapturedFrames(301, label + " frames");
            fixture.expect(fixture.captured().channelCount() == 2, label + " two channels");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak &&
                               fixture.capturedPeak(1) <= kMaxAllowedPeak,
                           label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        if (spec.stereoInputCapable)
        {
            SweepFixture fixture(spec, Config(48000.0f, 1, 64));
            fixture.stereoInput = true;
            const std::string label = std::string(spec.id) + " stereo->mono";
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.render(301);
            fixture.expectCapturedFrames(301, label + " frames");
            fixture.expect(fixture.captured().channelCount() == 1, label + " mono output");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Determinism: two fresh identical fixtures produce matching output.
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        std::vector<float> first;
        {
            SweepFixture fixture(spec, Config(48000.0f, 1, 64));
            const std::string label = std::string(spec.id) + " determinism";
            fixture.expect(fixture.setUp(), label + " first setUp: " + fixture.error());
            fixture.render(spec.determinismFrames);
            fixture.expectCapturedFrames(spec.determinismFrames, label + " first frames");
            fixture.expectCapturedFinite(label + " first finite");
            fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " first bounded");
            first = CopyChannel(fixture.captured(), 0);
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        {
            SweepFixture fixture(spec, Config(48000.0f, 1, 64));
            const std::string label = std::string(spec.id) + " determinism";
            fixture.expect(fixture.setUp(), label + " second setUp: " + fixture.error());
            fixture.render(spec.determinismFrames);
            fixture.expectCapturedFrames(spec.determinismFrames, label + " second frames");
            fixture.expectCapturedFinite(label + " second finite");
            const std::vector<float> second = CopyChannel(fixture.captured(), 0);
            fixture.expect(MaxDiff(first, second) <= 1e-7,
                           label + " fresh renders match exactly");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // AudioParam min/max and finite out-of-range sweep (48 kHz).
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        const std::vector<ParamCase> params = ParamsForNode(spec.id);
        if (params.empty())
            continue;

        for (const ParamCase & p : params)
        {
            const double numericMin = std::min(p.minValue, p.maxValue);
            const double numericMax = std::max(p.minValue, p.maxValue);
            const double span = std::max(1.0, numericMax - numericMin);
            const double values[4] = {p.minValue, p.maxValue, numericMin - span,
                                      numericMax + span};

            for (int vi = 0; vi < 4; ++vi)
            {
                SweepFixture fixture(spec, Config(48000.0f, 1, 128));
                const std::string label = std::string(spec.id) + " param " + p.name +
                                          " value=" + std::to_string(values[vi]);
                fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
                auto param = fixture.node()->param(p.name.c_str());
                fixture.expect(param != nullptr, label + " param lookup");
                if (param)
                {
                    const float val = static_cast<float>(values[vi]);
                    param->setValue(val);
                    param->resetSmoothedValue();
                    fixture.expect(std::fabs(double(param->value()) - double(val)) <=
                                       1e-4 * std::max(1.0, std::fabs(double(val))),
                                   label + " value accepted/read back");
                }
                const bool sfxrZeroEnvelopeDeviation =
                    std::string(spec.id) == "SFXR" &&
                    (p.name == "sustain" || p.name == "decay") && values[vi] == 0.0;
                const int frames = std::string(spec.id) == "SFXR" ? 10000 : 384;
                fixture.render(frames);
                fixture.expectCapturedFrames(frames, label + " exact frames");

                const AudioMetrics metrics = fixture.capturedMetrics();
                if (sfxrZeroEnvelopeDeviation)
                {
                    // Documented SFXR baseline deviation: zero sustain/decay
                    // lengths divide by zero and emit NaN transition frames.
                    fixture.expect(metrics.hasNaN && !metrics.hasInf,
                                   label + " documented SFXR NaN transition deviation");
                    const int expectedNaN = p.name == "sustain" ? 1 : 2;
                    fixture.expect(CountNonFiniteInRange(fixture.captured(), 0, frames, 0) ==
                                       expectedNaN,
                                   label + " exact documented NaN frame count");
                    fixture.expect(PeakInRange(fixture.captured(), 0, frames, 0) <= 1.0,
                                   label + " finite samples clamped");
                }
                else
                {
                    fixture.expect(metrics.allFinite && !metrics.hasNaN && !metrics.hasInf,
                                   label + " finite");
                    fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak,
                                   label + " bounded");
                    if (std::string(spec.id) == "SFXR")
                        fixture.expect(fixture.capturedPeak(0) <= 1.0,
                                       label + " SFXR clamped to <=1");
                }
                fixture.tearDown();
                totalFailures += fixture.failures();
            }
        }
    }

    // ---------------------------------------------------------------------
    // NaN/Inf AudioParam assignments are rejected and leave parameters/output
    // unchanged and finite.
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        const std::vector<ParamCase> params = ParamsForNode(spec.id);
        if (params.empty())
            continue;

        SweepFixture fixture(spec, Config(48000.0f, 1, 128));
        const std::string label = std::string(spec.id) + " nonfinite params";
        fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
        for (const ParamCase & p : params)
        {
            auto param = fixture.node()->param(p.name.c_str());
            if (!param)
                continue;
            const float original = param->value();
            const float nonfinite[3] = {
                std::numeric_limits<float>::quiet_NaN(),
                std::numeric_limits<float>::infinity(),
                -std::numeric_limits<float>::infinity()};
            for (float v : nonfinite)
            {
                param->setValue(v);
                param->resetSmoothedValue();
                fixture.expect(std::isfinite(param->value()) && param->value() == original,
                               label + " " + p.name + " rejects non-finite assignment");
            }
        }
        fixture.render(512);
        fixture.expectCapturedFinite(label + " output finite");
        fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " output bounded");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // ---------------------------------------------------------------------
    // Numeric/enum setting edge sweeps and invalid-setting behavior.
    // ---------------------------------------------------------------------
    auto runSettingCase = [&](const NodeSpec & spec, const std::string & label,
                              int frames, std::function<void(AudioNode &)> apply,
                              float peakLimit = kMaxAllowedPeak) {
        SweepFixture fixture(spec, Config(48000.0f, 1, 128));
        fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
        apply(*fixture.node());
        fixture.render(frames);
        fixture.expectCapturedFrames(frames, label + " exact frames");
        fixture.expectCapturedFinite(label + " finite");
        fixture.expect(fixture.capturedPeak(0) <= peakLimit, label + " bounded");
        fixture.tearDown();
        totalFailures += fixture.failures();
    };

    const NodeSpec * delaySpec = FindSpec(specs, "Delay");
    const NodeSpec * superSawSpec = FindSpec(specs, "SuperSaw");
    const NodeSpec * oscSpec = FindSpec(specs, "Oscillator");
    const NodeSpec * noiseSpec = FindSpec(specs, "Noise");
    const NodeSpec * biquadSpec = FindSpec(specs, "BiquadFilter");
    const NodeSpec * sfxrSpec = FindSpec(specs, "SFXR");
    const NodeSpec * pannerSpec = FindSpec(specs, "Panner");
    const NodeSpec * adsrSpec = FindSpec(specs, "ADSR");
    const NodeSpec * convSpec = FindSpec(specs, "Convolver");

    if (delaySpec)
    {
        for (float delay : {-1.0f, 0.0f, 0.5f, 2.0f, 10.0f})
        {
            runSettingCase(*delaySpec, "Delay delayTime=" + std::to_string(delay), 512,
                           [delay](AudioNode & n) {
                               n.setting("delayTime")->setFloat(delay);
                           });
        }
    }
    if (superSawSpec)
    {
        for (uint32_t count : {0u, 1u, 4u, 16u})
        {
            runSettingCase(*superSawSpec, "SuperSaw sawCount=" + std::to_string(count), 512,
                           [count](AudioNode & n) {
                               n.setting("sawCount")->setUint32(count);
                           });
        }
    }
    if (oscSpec)
    {
        for (uint32_t type = 0; type <= 7; ++type)
        {
            runSettingCase(*oscSpec, "Oscillator type=" + std::to_string(type), 512,
                           [type](AudioNode & n) {
                               n.setting("type")->setUint32(type);
                           });
        }
    }
    if (noiseSpec)
    {
        for (uint32_t type = 0; type < 3; ++type)
        {
            runSettingCase(*noiseSpec, "Noise type=" + std::to_string(type), 512,
                           [type](AudioNode & n) {
                               n.setting("type")->setUint32(type);
                           });
        }
    }
    if (biquadSpec)
    {
        for (uint32_t type = 0; type < static_cast<uint32_t>(_FilterTypeCount); ++type)
        {
            runSettingCase(*biquadSpec, "BiquadFilter type=" + std::to_string(type), 512,
                           [type](AudioNode & n) {
                               n.setting("type")->setUint32(type);
                           });
        }
    }
    if (sfxrSpec)
    {
        for (uint32_t wave = 0; wave <= 3; ++wave)
        {
            runSettingCase(*sfxrSpec, "SFXR waveType=" + std::to_string(wave), 512,
                           [wave](AudioNode & n) {
                               n.setting("waveType")->setUint32(wave);
                           },
                           1.0f);
        }
        for (uint32_t preset = 0; preset <= 9; ++preset)
        {
            // Presets/mutate/randomize use libc rand(); assert finite/bounded/
            // clamped invariants. A random draw can yield a zero-length
            // sustain/decay envelope, whose documented baseline quirk can emit
            // NaN transition frames (platform-dependent rand sequences).
            const std::string label = "SFXR preset=" + std::to_string(preset);
            SweepFixture fixture(*sfxrSpec, Config(48000.0f, 1, 128));
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.node()->setting("preset")->setUint32(preset);
            fixture.render(512);
            fixture.expectCapturedFrames(512, label + " exact frames");
            auto * sfxr = static_cast<SfxrNode *>(fixture.node());
            const auto zeroLength = [](float p) { return p * p * 100000.0f < 1.0f; };
            const bool zeroEnvelope =
                zeroLength(sfxr->sustainTime()->value()) ||
                zeroLength(sfxr->decayTime()->value());
            const AudioMetrics metrics = fixture.capturedMetrics();
            if (zeroEnvelope)
            {
                fixture.expect(!metrics.hasInf,
                               label + " no Inf (zero-envelope NaN quirk allowed)");
                fixture.expect(PeakInRange(fixture.captured(), 0, 512, 0) <= 1.0,
                               label + " finite samples clamped");
            }
            else
            {
                fixture.expectCapturedFinite(label + " finite");
                fixture.expect(fixture.capturedPeak(0) <= 1.0, label + " bounded/clamped");
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }
    if (pannerSpec)
    {
        for (uint32_t model = 0; model < 3; ++model)
        {
            runSettingCase(*pannerSpec, "Panner distanceModel=" + std::to_string(model), 512,
                           [model](AudioNode & n) {
                               n.setting("distanceModel")->setUint32(model);
                           });
        }
        for (uint32_t model : {1u, 2u})
        {
            runSettingCase(*pannerSpec, "Panner panningMode=" + std::to_string(model), 512,
                           [model](AudioNode & n) {
                               n.setting("panningMode")->setUint32(model);
                           });
        }
        runSettingCase(*pannerSpec, "Panner float settings extreme", 512,
                       [](AudioNode & n) {
                           n.setting("refDistance")->setFloat(0.0f);
                           n.setting("maxDistance")->setFloat(0.0f);
                           n.setting("rolloffFactor")->setFloat(100.0f);
                           n.setting("coneInnerAngle")->setFloat(-90.0f);
                           n.setting("coneOuterAngle")->setFloat(720.0f);
                       });
        // Panner panningMode enum index 0 maps to unsupported PANNING_NONE and
        // throws from the setting callback; verify rejection is catchable and
        // does not crash (documented node-specific setting risk).
        {
            SweepFixture fixture(*pannerSpec, Config(48000.0f, 1, 128));
            fixture.expect(fixture.setUp(), "Panner panningMode=0 setUp");
            bool threw = false;
            try
            {
                fixture.node()->setting("panningMode")->setUint32(0);
            }
            catch (const std::invalid_argument &)
            {
                threw = true;
            }
            fixture.expect(threw, "Panner unsupported panningMode enum 0 throws invalid_argument");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }
    if (adsrSpec)
    {
        for (const char * settingName :
             {"attackTime", "attackLevel", "decayTime", "sustainTime", "sustainLevel", "releaseTime"})
        {
            runSettingCase(*adsrSpec, std::string("ADSR ") + settingName + "=0", 512,
                           [settingName](AudioNode & n) {
                               n.setting(settingName)->setFloat(0.0f);
                           });
        }
        runSettingCase(*adsrSpec, "ADSR oneShot=false", 512, [](AudioNode & n) {
            n.setting("oneShot")->setBool(false);
        });
    }
    if (convSpec)
    {
        runSettingCase(*convSpec, "Convolver normalize=true", 512, [](AudioNode & n) {
            n.setting("normalize")->setBool(true);
        });
    }

    // ---------------------------------------------------------------------
    // reset() mid-render: exact frames, finite/bounded, no crash across nodes.
    // ---------------------------------------------------------------------
    for (const NodeSpec & spec : specs)
    {
        SweepFixture fixture(spec, Config(48000.0f, 1, 64));
        const std::string label = std::string(spec.id) + " reset mid-render";
        fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
        fixture.render(256);
        {
            ContextRenderLock lock(&fixture.context(), "parameter sweep reset");
            fixture.node()->reset(lock);
        }
        fixture.render(256);
        fixture.expectCapturedFrames(512, label + " exact accumulated frames");
        fixture.expectCapturedFinite(label + " finite");
        fixture.expect(fixture.capturedPeak(0) <= kMaxAllowedPeak, label + " bounded");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // ---------------------------------------------------------------------
    // Scheduled-source stop boundaries: exact quantum boundary (256) and
    // mid-quantum (300), plus non-finite start time leaving silence until a
    // valid start.
    // ---------------------------------------------------------------------
    for (const char * id : ScheduledSourceIds())
    {
        const NodeSpec * spec = FindSpec(specs, id);
        if (!spec)
            continue;
        for (int stopFrame : {256, 300})
        {
            SweepFixture fixture(*spec, Config(48000.0f, 1, 128));
            std::string label = std::string(id) + " stop@" + std::to_string(stopFrame);
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            auto * scheduled = dynamic_cast<AudioScheduledSourceNode *>(fixture.node());
            fixture.expect(scheduled != nullptr, label + " is scheduled source");
            if (scheduled)
                scheduled->stop(static_cast<float>(stopFrame) / 48000.0f);
            fixture.render(512);
            fixture.expectCapturedFrames(512, label + " exact frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(PeakInRange(fixture.captured(), 0, stopFrame) > 1e-4,
                           label + " audible before stop boundary");
            fixture.expect(PeakInRange(fixture.captured(), stopFrame, 512) < 1e-7,
                           label + " silent from exact stop boundary onward");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        {
            SweepFixture fixture(*spec, Config(48000.0f, 1, 64));
            fixture.autoStart = false;
            const std::string label = std::string(id) + " start(NaN)";
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            auto * scheduled = dynamic_cast<AudioScheduledSourceNode *>(fixture.node());
            fixture.expect(scheduled != nullptr, label + " is scheduled source");
            if (scheduled)
            {
                const float nan = std::numeric_limits<float>::quiet_NaN();
                if (std::string(id) == "SampledAudio")
                {
                    auto * sampled = static_cast<SampledAudioNode *>(fixture.node());
                    sampled->start(nan);
                    fixture.render(256);
                    fixture.expectCapturedFinite(label + " finite");
                    fixture.expectCapturedSilent(1e-7, label + " non-finite start leaves silence");
                    fixture.resetCapture();
                    sampled->start(0.0f);
                }
                else
                {
                    scheduled->start(nan);
                    fixture.render(256);
                    fixture.expectCapturedFinite(label + " finite");
                    fixture.expectCapturedSilent(1e-7, label + " non-finite start leaves silence");
                    fixture.resetCapture();
                    scheduled->start(0.0f);
                }
                fixture.render(256);
                fixture.expectCapturedFinite(label + " recovered finite");
                fixture.expectCapturedAudible(1e-4, label + " valid start after NaN recovers");
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Non-finite audio input injection (NaN/+Inf/-Inf samples in input bus):
    // process completes deterministically without crashes. Node-specific
    // propagation behavior is asserted and documented:
    //  - linear/time-domain nodes propagate non-finite samples only at the
    //    affected frames (Delay shifts them by its delay time);
    //  - BiquadFilter IIR state becomes sticky non-finite from first injection;
    //  - DynamicsCompressor pre-delays and then becomes sticky non-finite;
    //  - Convolver latency/partitioning makes output non-finite from latency;
    //  - PeakComp converts non-finite inputs to NaN at those frames only;
    //  - PWM sanitizes/clamps non-finite modulation inputs to finite output.
    // ---------------------------------------------------------------------
    const NonFiniteCase nfCases[] = {
        {"AudioDestination", 512, NonFiniteClass::InjectedOffset, 0},
        {"Gain", 512, NonFiniteClass::InjectedOffset, 0},
        {"BiquadFilter", 512, NonFiniteClass::StickyFromOffset, 32},
        {"Delay", 800, NonFiniteClass::InjectedOffset, 480},
        {"DynamicsCompressor", 512, NonFiniteClass::StickyFromOffset, 320},
        {"StereoPanner", 512, NonFiniteClass::InjectedOffset, 0},
        {"Panner", 512, NonFiniteClass::InjectedOffset, 0},
        {"Convolver", 9000, NonFiniteClass::StickyFromOffset, 8192},
        {"ADSR", 512, NonFiniteClass::InjectedOffset, 0},
        {"PeakComp", 512, NonFiniteClass::InjectedOffset, 0},
        {"PWM", 512, NonFiniteClass::FiniteSanitized, 0},
    };

    for (const NonFiniteCase & c : nfCases)
    {
        const NodeSpec * spec = FindSpec(specs, c.id);
        if (!spec)
            continue;
        const std::string label = std::string(c.id) + " nonfinite input";
        CapturedAudio first;
        {
            SweepFixture fixture(*spec, Config(48000.0f, 1, 128));
            fixture.nonFiniteInput = true;
            fixture.expect(fixture.setUp(), label + " first setUp: " + fixture.error());
            fixture.render(c.frames);
            fixture.expectCapturedFrames(c.frames, label + " exact frames");
            first = fixture.captured();
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        {
            SweepFixture fixture(*spec, Config(48000.0f, 1, 128));
            fixture.nonFiniteInput = true;
            fixture.expect(fixture.setUp(), label + " second setUp: " + fixture.error());
            fixture.render(c.frames);
            fixture.expect(SameNonFinitePattern(first, fixture.captured()),
                           label + " deterministic non-finite output pattern");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        if (c.cls == NonFiniteClass::FiniteSanitized)
        {
            const AudioMetrics m = AnalyzeAudio(first, 0);
            // Reuse helper scanning for finiteness (AnalyzeAudio reports flags).
            bool finite = !m.hasNaN && !m.hasInf;
            if (!finite)
            {
                std::fprintf(stderr, "FAIL: %s expected finite sanitized output\n", label.c_str());
                ++totalFailures;
            }
            if (m.peak > kMaxAllowedPeak)
            {
                std::fprintf(stderr, "FAIL: %s sanitized output bounded\n", label.c_str());
                ++totalFailures;
            }
        }
        else if (c.cls == NonFiniteClass::InjectedOffset)
        {
            // Linear/time-domain nodes propagate non-finite samples at the
            // injected frames (shifted by Delay's 480-frame delay). Delay's
            // fractional interpolation can spread a bad sample to one adjacent
            // frame; allow a +/-1 frame window around each injection.
            bool ok = true;
            for (int injected : kInjectedFrames)
            {
                const int expectedFrame = injected + c.offset;
                bool found = false;
                for (int f = expectedFrame - 1; f <= expectedFrame + 1; ++f)
                    if (f >= 0 && f < first.frames && !std::isfinite(first.sample(0, f)))
                        found = true;
                if (!found)
                    ok = false;
            }
            // No non-finite samples outside the +/-1 windows around injections.
            for (int f = 0; f < first.frames; ++f)
            {
                if (std::isfinite(first.sample(0, f)))
                    continue;
                bool nearInjection = false;
                for (int injected : kInjectedFrames)
                {
                    const int expectedFrame = injected + c.offset;
                    if (std::abs(f - expectedFrame) <= 1)
                        nearInjection = true;
                }
                if (!nearInjection)
                    ok = false;
            }
            if (!ok)
            {
                std::fprintf(stderr, "FAIL: %s expected non-finite only near shifted injected frames\n",
                             label.c_str());
                ++totalFailures;
            }
        }
        else // StickyFromOffset
        {
            if (CountNonFiniteInRange(first, 0, c.offset, 0) != 0)
            {
                std::fprintf(stderr, "FAIL: %s expected finite frames before offset %d\n",
                             label.c_str(), c.offset);
                ++totalFailures;
            }
            if (CountNonFiniteInRange(first, c.offset, c.frames, 0) !=
                std::max(0, c.frames - c.offset))
            {
                std::fprintf(stderr, "FAIL: %s expected sticky non-finite from frame %d\n",
                             label.c_str(), c.offset);
                ++totalFailures;
            }
            if (LastNonFinite(first) < c.offset)
            {
                std::fprintf(stderr, "FAIL: %s missing non-finite output\n", label.c_str());
                ++totalFailures;
            }
        }
    }

    if (totalFailures == 0)
    {
        std::printf("parameter_sweep_rigor_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "parameter_sweep_rigor_test: %d failure(s)\n", totalFailures);
    return 1;
}
