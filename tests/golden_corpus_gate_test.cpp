// golden_corpus_gate_test.cpp
//
// Versioned golden regression corpus gate for all stable v1 nodes plus
// representative multi-node graphs. Each scenario renders deterministically at
// 48 kHz/quantum 64, captures a short (512-frame) window, and is compared to
// checked-in golden WAV + JSON metrics under tests/golden/v1 with the manifest
// tolerance policy.
//
// Refresh workflow (review the resulting golden diff before committing):
//   LABSOUND_GOLDEN_REFRESH=1 LABSOUND_GOLDEN_COMMIT=$(git rev-parse HEAD) \
//     <build>/bin/golden_corpus_gate_test
//
// The gate also runs negative self-checks proving that intentional DSP changes
// (gain, pitch/spectral shifts) and accidental defects (single-sample clicks or
// dropped frames) are rejected by the comparison helpers.
#include "support/GoldenCorpus.h"
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/ConvolverNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/ADSRNode.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/NoiseNode.h"
#include "LabSound/extended/PWMNode.h"
#include "LabSound/extended/PeakCompNode.h"
#include "LabSound/extended/PolyBLEPNode.h"
#include "LabSound/extended/SfxrNode.h"
#include "LabSound/extended/SupersawNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

enum class ScenarioKind { Node, Graph };
enum class NodeSetup
{
    ScheduledSource,
    SampledSource,
    Processor,
    AdsrProcessor,
    ConvolverProcessor,
    TwoInputPwm,
    DestinationSink,
};

struct GoldenScenario
{
    const char * id;
    const char * description;
    ScenarioKind kind;
    const char * nodeId;
    NodeSetup setup;
    int channels;
    int warmupFrames;
    int captureFrames;
    int graphId;  // valid for ScenarioKind::Graph
};

constexpr int kSampleRate = 48000;
constexpr int kQuantum = 64;

std::vector<GoldenScenario> Scenarios()
{
    return {
        {"node_audiodestination", "AudioDestination constant source 0.25 stereo",
         ScenarioKind::Node, "AudioDestination", NodeSetup::DestinationSink, 2, 0, 512, -1},
        {"node_gain", "Gain oscillator*0.35",
         ScenarioKind::Node, "Gain", NodeSetup::Processor, 1, 0, 512, -1},
        {"node_biquadfilter", "Biquad lowpass 800 Hz Q=2 oscillator",
         ScenarioKind::Node, "BiquadFilter", NodeSetup::Processor, 1, 0, 512, -1},
        {"node_delay", "Delay 5 ms oscillator",
         ScenarioKind::Node, "Delay", NodeSetup::Processor, 1, 0, 512, -1},
        {"node_dynamicscompressor", "DynamicsCompressor oscillator explicit settings",
         ScenarioKind::Node, "DynamicsCompressor", NodeSetup::Processor, 1, 0, 512, -1},
        {"node_oscillator", "Oscillator sine 440 Hz amplitude 0.5",
         ScenarioKind::Node, "Oscillator", NodeSetup::ScheduledSource, 1, 0, 512, -1},
        {"node_noise", "Noise white deterministic PRNG",
         ScenarioKind::Node, "Noise", NodeSetup::ScheduledSource, 1, 0, 512, -1},
        {"node_sampledaudio", "SampledAudio sine buffer playback",
         ScenarioKind::Node, "SampledAudio", NodeSetup::SampledSource, 1, 0, 512, -1},
        {"node_stereopanner", "StereoPanner pan=0.3 oscillator",
         ScenarioKind::Node, "StereoPanner", NodeSetup::Processor, 2, 0, 512, -1},
        {"node_panner", "Panner EqualPower inverse distance position(0.75,0.25,-1)",
         ScenarioKind::Node, "Panner", NodeSetup::Processor, 2, 0, 512, -1},
        {"node_convolver", "Convolver dry impulse after 8192-frame latency",
         ScenarioKind::Node, "Convolver", NodeSetup::ConvolverProcessor, 1, 8192, 512, -1},
        {"node_adsr", "ADSR short envelope oscillator",
         ScenarioKind::Node, "ADSR", NodeSetup::AdsrProcessor, 1, 0, 512, -1},
        {"node_polyblep", "PolyBLEP square 440 Hz",
         ScenarioKind::Node, "PolyBLEP", NodeSetup::ScheduledSource, 1, 0, 512, -1},
        {"node_supersaw", "SuperSaw 4 saws 220 Hz detune 20",
         ScenarioKind::Node, "SuperSaw", NodeSetup::ScheduledSource, 1, 0, 512, -1},
        {"node_sfxr", "SFXR deterministic default beep",
         ScenarioKind::Node, "SFXR", NodeSetup::ScheduledSource, 1, 0, 512, -1},
        {"node_pwm", "PWM carrier 2000 Hz modulator 200 Hz",
         ScenarioKind::Node, "PWM", NodeSetup::TwoInputPwm, 1, 0, 512, -1},
        {"node_peakcomp", "PeakComp oscillator explicit settings",
         ScenarioKind::Node, "PeakComp", NodeSetup::Processor, 1, 0, 512, -1},
        {"graph_sine_gain_panner", "Oscillator -> Gain -> StereoPanner -> stereo destination",
         ScenarioKind::Graph, nullptr, NodeSetup::Processor, 2, 0, 512, 0},
        {"graph_noise_filter_delay", "Noise -> BandPass Biquad -> Delay -> mono destination",
         ScenarioKind::Graph, nullptr, NodeSetup::Processor, 1, 0, 512, 1},
        {"graph_pwm_mod", "Oscillator carrier/modulator -> PWM -> Gain -> mono destination",
         ScenarioKind::Graph, nullptr, NodeSetup::Processor, 1, 0, 512, 2},
        {"graph_sfxr_peakcomp", "SFXR default beep -> PeakComp -> mono destination",
         ScenarioKind::Graph, nullptr, NodeSetup::Processor, 1, 0, 512, 3},
    };
}

NodeFixtureConfig ScenarioConfig(const GoldenScenario & spec)
{
    NodeFixtureConfig config;
    config.sampleRate = static_cast<float>(kSampleRate);
    config.outputChannels = spec.channels;
    config.renderQuantumFrames = kQuantum;
    return config;
}

class GoldenFixture : public NodeTestFixture
{
public:
    explicit GoldenFixture(const GoldenScenario & spec)
        : NodeTestFixture(ScenarioConfig(spec))
        , _spec(spec)
    {
    }

    const char * nodeTypeId() const override
    {
        return _spec.nodeId ? _spec.nodeId : "AudioDestination";
    }

    std::shared_ptr<AudioNode> constructNode(AudioContext & ctx) override
    {
        if (_spec.kind == ScenarioKind::Graph)
            return destination();
        if (_spec.setup == NodeSetup::DestinationSink)
            return destination();
        return NodeTestFixture::constructNode(ctx);
    }

    void buildGraph() override
    {
        if (_spec.kind == ScenarioKind::Graph)
        {
            setNodeUnderTest(destination());
            buildScenarioGraph();
            return;
        }
        NodeTestFixture::buildGraph();
    }

    void createDefaultInputs(AudioNode &) override
    {
        const std::string id = _spec.nodeId ? _spec.nodeId : "";
        switch (_spec.setup)
        {
        case NodeSetup::ScheduledSource:
        case NodeSetup::SampledSource:
            break;
        case NodeSetup::DestinationSink:
        {
            auto constant = std::make_shared<ConstantSourceNode>(context());
            constant->offset()->setValue(0.25f);
            constant->offset()->resetSmoothedValue();
            constant->start(0.0f);
            inputA = constant;
            connect(inputA, nodePtr(), 0, 0);
            break;
        }
        case NodeSetup::TwoInputPwm:
            createOscillator(0, 2000.0f, 0.6f);
            createOscillator(1, 200.0f, 0.5f);
            break;
        case NodeSetup::Processor:
        case NodeSetup::AdsrProcessor:
        case NodeSetup::ConvolverProcessor:
            if (id == "Panner")
            {
                auto constant = std::make_shared<ConstantSourceNode>(context());
                constant->offset()->setValue(1.0f);
                constant->offset()->resetSmoothedValue();
                constant->start(0.0f);
                inputA = constant;
                connect(inputA, nodePtr(), 0, 0);
            }
            else if (id == "StereoPanner")
            {
                auto constant = std::make_shared<ConstantSourceNode>(context());
                constant->offset()->setValue(0.5f);
                constant->offset()->resetSmoothedValue();
                constant->start(0.0f);
                inputA = constant;
                connect(inputA, nodePtr(), 0, 0);
            }
            else
            {
                createOscillator(0, 440.0f, 0.5f);
            }
            break;
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        const std::string id = _spec.nodeId ? _spec.nodeId : "";
        if (id == "Gain")
        {
            auto & gain = static_cast<GainNode &>(node);
            gain.gain()->setValue(0.35f);
            gain.gain()->resetSmoothedValue();
        }
        else if (id == "BiquadFilter")
        {
            auto & filter = static_cast<BiquadFilterNode &>(node);
            filter.setType(LOWPASS);
            filter.frequency()->setValue(800.0f);
            filter.frequency()->resetSmoothedValue();
            filter.q()->setValue(2.0f);
            filter.q()->resetSmoothedValue();
            filter.gain()->setValue(0.0f);
            filter.gain()->resetSmoothedValue();
            filter.detune()->setValue(0.0f);
            filter.detune()->resetSmoothedValue();
        }
        else if (id == "Delay")
        {
            static_cast<DelayNode &>(node).delayTime()->setFloat(0.005f);
        }
        else if (id == "DynamicsCompressor")
        {
            auto & comp = static_cast<DynamicsCompressorNode &>(node);
            comp.threshold()->setValue(-18.0f);
            comp.threshold()->resetSmoothedValue();
            comp.knee()->setValue(12.0f);
            comp.knee()->resetSmoothedValue();
            comp.ratio()->setValue(4.0f);
            comp.ratio()->resetSmoothedValue();
            comp.attack()->setValue(0.002f);
            comp.attack()->resetSmoothedValue();
            comp.release()->setValue(0.100f);
            comp.release()->resetSmoothedValue();
        }
        else if (id == "Oscillator")
        {
            auto & osc = static_cast<OscillatorNode &>(node);
            osc.setType(SINE);
            osc.frequency()->setValue(440.0f);
            osc.frequency()->resetSmoothedValue();
            osc.amplitude()->setValue(0.5f);
            osc.amplitude()->resetSmoothedValue();
            osc.bias()->setValue(0.0f);
            osc.bias()->resetSmoothedValue();
        }
        else if (id == "Noise")
        {
            node.setting("type")->setUint32(0);  // White
        }
        else if (id == "SampledAudio")
        {
            sourceBus = std::make_shared<AudioBus>(1, 1024);
            sourceBus->setSampleRate(static_cast<float>(kSampleRate));
            float * data = sourceBus->channel(0)->mutableData();
            const double twoPi = 6.283185307179586;
            for (int i = 0; i < 1024; ++i)
                data[i] = static_cast<float>(0.5 * std::sin(twoPi * 440.0 * i / kSampleRate));
            static_cast<SampledAudioNode &>(node).setBus(sourceBus);
        }
        else if (id == "StereoPanner")
        {
            auto & panner = static_cast<StereoPannerNode &>(node);
            panner.pan()->setValue(0.3f);
            panner.pan()->resetSmoothedValue();
        }
        else if (id == "Panner")
        {
            auto & panner = static_cast<PannerNode &>(node);
            panner.setPanningModel(EQUALPOWER);
            panner.setDistanceModel(PannerNode::INVERSE_DISTANCE);
            panner.setRefDistance(1.0f);
            panner.setMaxDistance(10000.0f);
            panner.setRolloffFactor(1.0f);
            panner.setPosition(0.75f, 0.25f, -1.0f);
        }
        else if (id == "Convolver")
        {
            impulse = std::make_shared<AudioBus>(1, 64);
            impulse->setSampleRate(static_cast<float>(kSampleRate));
            float * taps = impulse->channel(0)->mutableData();
            for (int i = 0; i < 64; ++i)
                taps[i] = 0.0f;
            taps[0] = 0.5f;
            taps[1] = -0.25f;
            taps[2] = 0.125f;
            auto & conv = static_cast<ConvolverNode &>(node);
            conv.setNormalize(false);
            conv.setImpulse(impulse);
        }
        else if (id == "ADSR")
        {
            auto & adsr = static_cast<ADSRNode &>(node);
            adsr.set(0.01f, 1.0f, 0.02f, 0.02f, 0.4f, 0.03f);
            adsr.oneShot()->setBool(true);
            adsr.gate()->setValue(1.0f);
            adsr.gate()->resetSmoothedValue();
        }
        else if (id == "PolyBLEP")
        {
            node.setting("type")->setUint32(1);  // Square
            for (const char * name : {"frequency", "amplitude"})
            {
                if (auto p = node.param(name))
                {
                    p->setValue(std::strcmp(name, "frequency") == 0 ? 440.0f : 0.5f);
                    p->resetSmoothedValue();
                }
            }
        }
        else if (id == "SuperSaw")
        {
            node.setting("sawCount")->setUint32(4);
            for (const char * name : {"frequency", "detune"})
            {
                if (auto p = node.param(name))
                {
                    p->setValue(std::strcmp(name, "frequency") == 0 ? 220.0f : 20.0f);
                    p->resetSmoothedValue();
                }
            }
        }
        else if (id == "PeakComp")
        {
            auto & comp = static_cast<PeakCompNode &>(node);
            comp.threshold()->setValue(-6.0f);
            comp.threshold()->resetSmoothedValue();
            comp.ratio()->setValue(4.0f);
            comp.ratio()->resetSmoothedValue();
            comp.attack()->setValue(0.001f);
            comp.attack()->resetSmoothedValue();
            comp.release()->setValue(0.05f);
            comp.release()->resetSmoothedValue();
            comp.makeup()->setValue(3.0f);
            comp.makeup()->resetSmoothedValue();
            comp.knee()->setValue(0.2f);
            comp.knee()->resetSmoothedValue();
        }
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (_spec.setup == NodeSetup::SampledSource)
            static_cast<SampledAudioNode &>(node).start(0.0f);
        else if (_spec.setup == NodeSetup::ScheduledSource)
        {
            if (auto * scheduled = dynamic_cast<AudioScheduledSourceNode *>(&node))
                scheduled->start(0.0f);
        }
    }

    void teardownGraph() override
    {
        inputA.reset();
        inputB.reset();
        sourceBus.reset();
        impulse.reset();
        graphNodes.clear();
        leftOsc.reset();
        rightOsc.reset();
        pwmNeg.reset();
        biquad.reset();
        delay.reset();
        gain.reset();
        stereoPanner.reset();
        panner.reset();
        peakComp.reset();
        sfxr.reset();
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

    void buildScenarioGraph()
    {
        if (_spec.graphId == 0)
        {
            auto osc = std::make_shared<OscillatorNode>(context());
            osc->setType(SINE);
            osc->frequency()->setValue(330.0f);
            osc->frequency()->resetSmoothedValue();
            osc->amplitude()->setValue(0.6f);
            osc->amplitude()->resetSmoothedValue();
            osc->start(0.0f);

            auto g = std::make_shared<GainNode>(context());
            g->gain()->setValue(0.5f);
            g->gain()->resetSmoothedValue();

            auto sp = std::make_shared<StereoPannerNode>(context());
            sp->pan()->setValue(-0.35f);
            sp->pan()->resetSmoothedValue();

            connect(osc, g, 0, 0);
            connect(g, sp, 0, 0);
            connect(sp, nodePtr(), 0, 0);
            leftOsc = osc;
            gain = g;
            stereoPanner = sp;
        }
        else if (_spec.graphId == 1)
        {
            auto noise = std::make_shared<NoiseNode>(context());
            noise->setType(NoiseNode::WHITE);
            noise->start(0.0f);

            auto bq = std::make_shared<BiquadFilterNode>(context());
            bq->setType(BANDPASS);
            bq->frequency()->setValue(1000.0f);
            bq->frequency()->resetSmoothedValue();
            bq->q()->setValue(1.5f);
            bq->q()->resetSmoothedValue();

            auto d = std::make_shared<DelayNode>(context());
            d->delayTime()->setFloat(0.003f);

            connect(noise, bq, 0, 0);
            connect(bq, d, 0, 0);
            connect(d, nodePtr(), 0, 0);
            leftOsc = noise;
            biquad = bq;
            delay = d;
        }
        else if (_spec.graphId == 2)
        {
            auto carrier = std::make_shared<OscillatorNode>(context());
            carrier->setType(SINE);
            carrier->frequency()->setValue(2200.0f);
            carrier->frequency()->resetSmoothedValue();
            carrier->amplitude()->setValue(0.7f);
            carrier->amplitude()->resetSmoothedValue();
            carrier->start(0.0f);

            auto modulator = std::make_shared<OscillatorNode>(context());
            modulator->setType(SINE);
            modulator->frequency()->setValue(180.0f);
            modulator->frequency()->resetSmoothedValue();
            modulator->amplitude()->setValue(0.4f);
            modulator->amplitude()->resetSmoothedValue();
            modulator->start(0.0f);

            auto pwm = std::make_shared<PWMNode>(context());
            auto g = std::make_shared<GainNode>(context());
            g->gain()->setValue(0.8f);
            g->gain()->resetSmoothedValue();

            connect(carrier, pwm, 0, 0);
            connect(modulator, pwm, 1, 0);
            connect(pwm, g, 0, 0);
            connect(g, nodePtr(), 0, 0);
            leftOsc = carrier;
            rightOsc = modulator;
            pwmNeg = pwm;
            gain = g;
        }
        else if (_spec.graphId == 3)
        {
            auto sfxrNode = std::make_shared<SfxrNode>(context());
            sfxrNode->setDefaultBeep();
            sfxrNode->start(0.0f);

            auto pc = std::make_shared<PeakCompNode>(context());
            pc->threshold()->setValue(-6.0f);
            pc->threshold()->resetSmoothedValue();
            pc->ratio()->setValue(3.0f);
            pc->ratio()->resetSmoothedValue();
            pc->attack()->setValue(0.002f);
            pc->attack()->resetSmoothedValue();
            pc->release()->setValue(0.05f);
            pc->release()->resetSmoothedValue();
            pc->makeup()->setValue(0.0f);
            pc->makeup()->resetSmoothedValue();
            pc->knee()->setValue(0.0f);
            pc->knee()->resetSmoothedValue();

            connect(sfxrNode, pc, 0, 0);
            connect(pc, nodePtr(), 0, 0);
            sfxr = sfxrNode;
            peakComp = pc;
        }
    }

    std::shared_ptr<AudioNode> inputA;
    std::shared_ptr<AudioNode> inputB;
    std::shared_ptr<AudioBus> sourceBus;
    std::shared_ptr<AudioBus> impulse;
    std::vector<std::shared_ptr<AudioNode>> graphNodes;

    std::shared_ptr<AudioNode> leftOsc;
    std::shared_ptr<AudioNode> rightOsc;
    std::shared_ptr<AudioNode> pwmNeg;
    std::shared_ptr<BiquadFilterNode> biquad;
    std::shared_ptr<DelayNode> delay;
    std::shared_ptr<GainNode> gain;
    std::shared_ptr<StereoPannerNode> stereoPanner;
    std::shared_ptr<PannerNode> panner;
    std::shared_ptr<PeakCompNode> peakComp;
    std::shared_ptr<SfxrNode> sfxr;

private:
    const GoldenScenario & _spec;
};

bool RenderScenario(const GoldenScenario & spec, NodeTestFixture * & outFixture,
                    std::unique_ptr<GoldenFixture> & holder, std::string & error)
{
    holder.reset(new GoldenFixture(spec));
    if (!holder->setUp())
    {
        error = holder->error();
        return false;
    }
    if (spec.warmupFrames > 0)
        holder->render(spec.warmupFrames);
    if (holder->failures() != 0)
    {
        error = "warmup failed";
        return false;
    }
    holder->resetCapture();
    holder->render(spec.captureFrames);
    if (holder->failures() != 0)
    {
        error = "render failed";
        return false;
    }
    if (holder->captured().frames != spec.captureFrames ||
        holder->captured().channelCount() != spec.channels)
    {
        error = "captured topology mismatch";
        return false;
    }
    outFixture = holder.get();
    return true;
}

bool IsGitHash(const std::string & value)
{
    if (value.size() != 40)
        return false;
    for (char c : value)
    {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                         (c >= 'A' && c <= 'F');
        if (!hex)
            return false;
    }
    return true;
}

std::string JoinFailures(const std::vector<std::string> & failures)
{
    std::string joined;
    for (size_t i = 0; i < failures.size(); ++i)
    {
        if (i)
            joined += "; ";
        joined += failures[i];
    }
    return joined;
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    const std::vector<GoldenScenario> scenarios = Scenarios();
    const bool refresh = std::getenv("LABSOUND_GOLDEN_REFRESH") &&
                         std::string(std::getenv("LABSOUND_GOLDEN_REFRESH")) == "1";
    std::string goldenDir = LABSOUND_GOLDEN_DIR;
    if (const char * overrideDir = std::getenv("LABSOUND_GOLDEN_DIR"))
        if (*overrideDir)
            goldenDir = overrideDir;

    if (refresh)
    {
        const char * envCommit = std::getenv("LABSOUND_GOLDEN_COMMIT");
        GoldenManifest manifest;
        manifest.corpusVersion = 1;
        manifest.sampleRate = kSampleRate;
        manifest.labSoundCommit =
            (envCommit && *envCommit) ? envCommit : LABSOUND_GOLDEN_PINNED_COMMIT;
        manifest.tolerance = GoldenTolerancePolicy();

        std::error_code ec;
        std::filesystem::create_directories(goldenDir, ec);
        if (ec)
        {
            std::fprintf(stderr, "golden refresh: could not create %s: %s\n",
                         goldenDir.c_str(), ec.message().c_str());
            return 1;
        }
        std::vector<std::pair<std::string, GoldenMetrics>> allMetrics;
        for (const GoldenScenario & spec : scenarios)
        {
            NodeTestFixture * raw = nullptr;
            std::unique_ptr<GoldenFixture> fixture;
            std::string error;
            if (!RenderScenario(spec, raw, fixture, error))
            {
                std::fprintf(stderr, "golden refresh failed for %s: %s\n", spec.id,
                             error.c_str());
                return 1;
            }
            const std::string wavName = std::string(spec.id) + ".wav";
            const std::string wavPath = goldenDir + "/" + wavName;
            if (!fixture->writeCapturedWav(wavPath, false))
            {
                std::fprintf(stderr, "golden refresh could not write %s\n", wavPath.c_str());
                return 1;
            }
            const GoldenMetrics metrics =
                ComputeGoldenMetrics(fixture->captured().channels, kSampleRate);
            allMetrics.push_back({spec.id, metrics});
            manifest.scenarios.push_back(
                {spec.id, spec.description, wavName, spec.captureFrames, spec.channels,
                 kSampleRate});
            fixture->tearDown();
            std::printf("refreshed %s (%d frames, %d ch)\n", spec.id, spec.captureFrames,
                        spec.channels);
            if (fixture->failures() != 0)
                return 1;
        }
        std::string error;
        const std::string manifestPath = goldenDir + "/manifest.json";
        const std::string metricsPath = goldenDir + "/metrics.json";
        if (!WriteGoldenManifest(manifestPath, manifest, error) ||
            !WriteGoldenMetrics(metricsPath, allMetrics, error))
        {
            std::fprintf(stderr, "golden refresh write failed: %s\n", error.c_str());
            return 1;
        }
        std::printf("golden corpus refreshed: %s (commit %s)\n", goldenDir.c_str(),
                    manifest.labSoundCommit.c_str());
        return 0;
    }

    int totalFailures = 0;
    const std::string manifestPath = goldenDir + "/manifest.json";
    const std::string metricsPath = goldenDir + "/metrics.json";
    GoldenManifest manifest;
    std::string error;
    if (!LoadGoldenManifest(manifestPath, manifest, error))
    {
        std::fprintf(stderr, "FAIL: golden manifest load: %s\n", error.c_str());
        return 1;
    }
    if (manifest.corpusVersion != 1)
    {
        std::fprintf(stderr, "FAIL: unsupported golden corpus version %d\n",
                     manifest.corpusVersion);
        return 1;
    }
    if (!IsGitHash(manifest.labSoundCommit))
    {
        std::fprintf(stderr, "FAIL: manifest labsound_commit is not a 40-char git hash: %s\n",
                     manifest.labSoundCommit.c_str());
        ++totalFailures;
    }
    std::map<std::string, GoldenMetrics> goldenMetrics;
    if (!LoadGoldenMetrics(metricsPath, goldenMetrics, error))
    {
        std::fprintf(stderr, "FAIL: golden metrics load: %s\n", error.c_str());
        return 1;
    }

    std::map<std::string, const GoldenScenarioHeader *> manifestById;
    for (const GoldenScenarioHeader & header : manifest.scenarios)
        manifestById[header.id] = &header;
    if (manifest.scenarios.size() != scenarios.size())
    {
        std::fprintf(stderr,
                     "FAIL: manifest scenario count=%zu expected=%zu (refresh corpus?)\n",
                     manifest.scenarios.size(), scenarios.size());
        ++totalFailures;
    }

    // Keep one loaded probe for negative gate self-tests.
    bool haveProbe = false;
    std::vector<std::vector<float>> probeCurrent;
    std::function<GoldenAudioComparison(const std::vector<std::vector<float>> &)>
        probeCompareAudio;
    GoldenMetrics probeGoldenMetrics;
    GoldenMetrics probeCurrentMetrics;
    GoldenTolerancePolicy probePolicy = manifest.tolerance;

    for (const GoldenScenario & spec : scenarios)
    {
        const std::string label = std::string("golden ") + spec.id;
        auto itHeader = manifestById.find(spec.id);
        if (itHeader == manifestById.end())
        {
            std::fprintf(stderr, "FAIL: %s missing from manifest (refresh corpus?)\n",
                         label.c_str());
            ++totalFailures;
            continue;
        }
        const GoldenScenarioHeader & header = *itHeader->second;
        auto itMetrics = goldenMetrics.find(spec.id);
        if (itMetrics == goldenMetrics.end())
        {
            std::fprintf(stderr, "FAIL: %s missing from metrics.json\n", label.c_str());
            ++totalFailures;
            continue;
        }

        NodeTestFixture * raw = nullptr;
        std::unique_ptr<GoldenFixture> fixture;
        if (!RenderScenario(spec, raw, fixture, error))
        {
            std::fprintf(stderr, "FAIL: %s render failed: %s\n", label.c_str(),
                         error.c_str());
            ++totalFailures;
            continue;
        }
        if (header.frames != spec.captureFrames || header.channels != spec.channels ||
            header.sampleRate != kSampleRate)
        {
            std::fprintf(stderr, "FAIL: %s manifest metadata mismatch\n", label.c_str());
            ++totalFailures;
        }

        const std::string wavPath = goldenDir + "/" + header.wav;
        std::shared_ptr<AudioBus> goldenBus = fixture->loadAudioAsset(wavPath, false);
        if (!goldenBus)
        {
            std::fprintf(stderr, "FAIL: %s could not load golden WAV %s\n", label.c_str(),
                         wavPath.c_str());
            ++totalFailures;
            fixture->tearDown();
            continue;
        }
        const GoldenAudioComparison audio =
            CompareGoldenAudio(fixture->captured().channels, *goldenBus, kSampleRate,
                               manifest.tolerance);
        if (!audio.passed)
        {
            std::fprintf(stderr, "FAIL: %s audio regression: %s\n", label.c_str(),
                         audio.error.c_str());
            ++totalFailures;
        }

        const GoldenMetrics current =
            ComputeGoldenMetrics(fixture->captured().channels, kSampleRate);
        const GoldenMetricsComparison metricCmp =
            CompareGoldenMetrics(itMetrics->second, current, manifest.tolerance);
        if (!metricCmp.passed)
        {
            std::fprintf(stderr, "FAIL: %s metrics regression: %s\n", label.c_str(),
                         JoinFailures(metricCmp.failures).c_str());
            ++totalFailures;
        }
        if (spec.id == std::string("node_gain"))
        {
            haveProbe = true;
            probeCurrent = fixture->captured().channels;
            probeGoldenMetrics = itMetrics->second;
            probeCurrentMetrics = current;
            std::shared_ptr<AudioBus> goldenProbe = goldenBus;
            const GoldenTolerancePolicy policy = manifest.tolerance;
            probeCompareAudio = [goldenProbe, policy](
                                    const std::vector<std::vector<float>> & channels) {
                return CompareGoldenAudio(channels, *goldenProbe, kSampleRate, policy);
            };
        }

        fixture->tearDown();
        if (fixture->failures() != 0)
            totalFailures += fixture->failures();
    }

    // Negative gate self-checks: prove the comparison policy detects both
    // intentional DSP mutations and accidental defects.
    if (!haveProbe || probeCurrent.empty() || probeCurrent[0].empty())
    {
        std::fprintf(stderr, "FAIL: missing node_gain probe for negative gate checks\n");
        ++totalFailures;
    }
    else
    {
        auto expectRejected = [&](const char * name, GoldenAudioComparison cmp) {
            if (cmp.passed)
            {
                std::fprintf(stderr, "FAIL: negative gate check '%s' was NOT rejected\n",
                             name);
                ++totalFailures;
            }
        };
        auto mutated = probeCurrent;
        // Intentional +1% gain change.
        for (auto & channel : mutated)
            for (float & sample : channel)
                sample *= 1.01f;
        expectRejected("intentional 1% gain change", probeCompareAudio(mutated));

        // Accidental single-sample click.
        mutated = probeCurrent;
        const int clickFrame = static_cast<int>(mutated[0].size() / 2);
        mutated[0][static_cast<size_t>(clickFrame)] += 0.01f;
        expectRejected("accidental single-sample click", probeCompareAudio(mutated));

        // Accidental dropped/rotated frame boundary.
        mutated = probeCurrent;
        std::rotate(mutated[0].begin(), mutated[0].begin() + 1, mutated[0].end());
        expectRejected("accidental one-frame shift", probeCompareAudio(mutated));

        // Metrics-only corruption (peak/dominant/band energy changes).
        GoldenMetrics alteredMetrics = probeGoldenMetrics;
        alteredMetrics.peak += 0.05;
        if (CompareGoldenMetrics(alteredMetrics, probeCurrentMetrics, probePolicy).passed)
        {
            std::fprintf(stderr, "FAIL: negative gate check 'metered peak drift' not rejected\n");
            ++totalFailures;
        }
        alteredMetrics = probeGoldenMetrics;
        alteredMetrics.dominantHz += 25.0;
        if (CompareGoldenMetrics(alteredMetrics, probeCurrentMetrics, probePolicy).passed)
        {
            std::fprintf(stderr, "FAIL: negative gate check 'dominant frequency drift' not rejected\n");
            ++totalFailures;
        }
        alteredMetrics = probeGoldenMetrics;
        alteredMetrics.bandEnergy[3] += 0.05;
        if (CompareGoldenMetrics(alteredMetrics, probeCurrentMetrics, probePolicy).passed)
        {
            std::fprintf(stderr, "FAIL: negative gate check 'band-energy drift' not rejected\n");
            ++totalFailures;
        }

        // Format mismatch (wrong channel count) is rejected.
        mutated = probeCurrent;
        mutated.push_back(mutated[0]);
        expectRejected("channel-count mismatch", probeCompareAudio(mutated));
    }

    if (totalFailures == 0)
    {
        std::printf("golden_corpus_gate_test: OK (%zu scenarios, corpus v%d, commit %s)\n",
                    scenarios.size(), manifest.corpusVersion,
                    manifest.labSoundCommit.c_str());
        return 0;
    }
    std::fprintf(stderr, "golden_corpus_gate_test: %d failure(s)\n", totalFailures);
    return 1;
}
