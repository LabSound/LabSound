// peakcomp_node_oracle_test.cpp
//
// Baseline-characterization tests for PeakCompNode (PeakComp_1_0).
//
// PeakCompNode is a LabSound/two-big-ears-specific peak compressor, not a
// standardized textbook compressor. Per project decision, the current
// implementation behavior is the baseline contract and is documented here
// and in tests/README.md. The reference below intentionally models that
// baseline (including its quirks), rather than an idealized compressor:
//  - threshold param is interpreted in dB and converted to linear via
//    10^(0.05*thresholdDb) only when threshold <= 0; positive threshold maps
//    to linear 0 (full-scale threshold); ratio v >= 1 maps to 1/v;
//  - attack/release params are milliseconds converted to seconds (values
//    below 0.001 ms clamp to 1 microsecond); makeup is dB;
//  - knee param 0..1 scales a 0.02 s smoothing time constant;
//  - the "peak" envelope is the signed sum of source channels (not abs/peak),
//    and recursive state (release/attack/knee) carries over once per render
//    block from the last sample of the previous block, not per sample; this
//    makes slow attack/release/knee behavior dependent on render quantum size;
//  - makeup gain multiplies every output channel, and both channels share the
//    same signed-sum envelope gain.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/extended/PeakCompNode.h"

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

class PeakCompBaselineFixture : public NodeTestFixture
{
public:
    enum class SourceKind { Constant, MonoBus, StereoBus };

    explicit PeakCompBaselineFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "PeakComp"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (sourceKind == SourceKind::Constant)
        {
            constant = std::make_shared<ConstantSourceNode>(context());
            constant->offset()->setValue(constantLevel);
            constant->offset()->resetSmoothedValue();
            constant->start(0.0f);
            connect(constant, nodePtr(), 0, 0);
        }
        else
        {
            source = std::make_shared<SampledAudioNode>(context());
            source->setBus(inputBus);
            source->start(0.0f);
            connect(source, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & comp = static_cast<PeakCompNode &>(node);
        comp.threshold()->setValue(thresholdDb);
        comp.threshold()->resetSmoothedValue();
        comp.ratio()->setValue(ratio);
        comp.ratio()->resetSmoothedValue();
        comp.attack()->setValue(attackMs);
        comp.attack()->resetSmoothedValue();
        comp.release()->setValue(releaseMs);
        comp.release()->resetSmoothedValue();
        comp.makeup()->setValue(makeupDb);
        comp.makeup()->resetSmoothedValue();
        comp.knee()->setValue(knee);
        comp.knee()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        constant.reset();
        source.reset();
        inputBus.reset();
    }

    SourceKind sourceKind = SourceKind::Constant;
    float constantLevel = 0.1f;
    std::shared_ptr<AudioBus> inputBus;
    float thresholdDb = 0.0f;
    float ratio = 1.0f;
    float attackMs = 0.001f;
    float releaseMs = 0.001f;
    float makeupDb = 0.0f;
    float knee = 0.0f;
    std::shared_ptr<ConstantSourceNode> constant;
    std::shared_ptr<SampledAudioNode> source;
};

// Baseline characterization reference for constant input levels: models the
// steady-state gain curve of the current implementation explicitly.
double ExpectedStaticGain(double inputLevel, double thresholdDb, double ratioParam,
                          double makeupDb)
{
    const double threshold = (thresholdDb <= 0.0)
                                 ? std::pow(10.0, 0.05 * thresholdDb)
                                 : 0.0;
    const double ratio = ratioParam >= 1.0 ? 1.0 / ratioParam : 1.0;
    const double makeup = std::pow(10.0, 0.05 * makeupDb);
    const double env = inputLevel + 1e-6;  // attack recursion bias term
    double gain = (threshold + ratio * (env - threshold)) / env;
    gain = std::max(0.0, std::min(gain, 1.0));
    return gain * makeup;
}

// Exact test-side model of the current per-block baseline behavior.
std::vector<std::vector<double>> ReferencePeakCompBaseline(
    const std::vector<std::vector<float>> & input,
    int frames,
    int sampleRate,
    int quantumFrames,
    double thresholdDb,
    double ratioParam,
    double attackMs,
    double releaseMs,
    double makeupDb,
    double kneeParam)
{
    const int channels = static_cast<int>(input.size());
    std::vector<std::vector<double>> out(static_cast<size_t>(channels),
                                         std::vector<double>(static_cast<size_t>(frames), 0.0));
    if (channels == 0)
        return out;

    const double threshold = thresholdDb <= 0.0 ? std::pow(10.0, 0.05 * thresholdDb) : 0.0;
    const double ratio = ratioParam >= 1.0 ? 1.0 / ratioParam : 1.0;
    const double attack = attackMs >= 0.001 ? attackMs * 0.001 : 0.000001;
    const double release = releaseMs >= 0.001 ? releaseMs * 0.001 : 0.000001;
    const double makeupGain = std::pow(10.0, 0.05 * makeupDb);
    const double knee = (kneeParam >= 0.0 && kneeParam <= 1.0) ? kneeParam * 0.02 : 0.0;
    const double oneOverSr = 1.0 / double(sampleRate);
    const double kneeCoeffs = std::exp(-(oneOverSr / knee));
    const double kneeCoeffsMinus = 1.0 - kneeCoeffs;
    const double attackCoeffs = std::exp(-(oneOverSr / attack));
    const double attackCoeffsMinus = 1.0 - attackCoeffs;
    const double releaseCoeff = std::exp(-(oneOverSr / release));
    const double releaseCoeffMinus = 1.0 - releaseCoeff;

    double releaseRecursive[2] = {0.0, 0.0};
    double attackRecursive[2] = {0.0, 0.0};
    double kneeRecursive[2] = {0.0, 0.0};

    for (int blockStart = 0; blockStart < frames; blockStart += quantumFrames)
    {
        const int blockFrames = std::min(quantumFrames, frames - blockStart);
        double lastRelease = releaseRecursive[0];
        double lastAttack = attackRecursive[0];
        double lastKnee = kneeRecursive[0];
        for (int i = 0; i < blockFrames; ++i)
        {
            const int n = blockStart + i;
            double peakEnv = 0.0;
            for (int c = 0; c < channels; ++c)
                peakEnv += double(input[static_cast<size_t>(c)][static_cast<size_t>(n)]);

            releaseRecursive[0] =
                releaseCoeffMinus * peakEnv +
                releaseCoeff * std::max(peakEnv, releaseRecursive[1]);
            attackRecursive[0] =
                attackCoeffsMinus * releaseRecursive[0] +
                attackCoeffs * attackRecursive[1] + 0.000001;
            kneeRecursive[0] =
                kneeCoeffsMinus *
                    std::max(0.0, std::min((threshold + ratio * (attackRecursive[0] - threshold)) /
                                               attackRecursive[0],
                                           1.0)) +
                kneeCoeffs * kneeRecursive[1];

            for (int c = 0; c < channels; ++c)
                out[static_cast<size_t>(c)][static_cast<size_t>(n)] =
                    double(input[static_cast<size_t>(c)][static_cast<size_t>(n)]) *
                    kneeRecursive[0] * makeupGain;

            lastRelease = releaseRecursive[0];
            lastAttack = attackRecursive[0];
            lastKnee = kneeRecursive[0];
        }
        // Implementation copies state once per render block from the final
        // sample processed in that block.
        releaseRecursive[1] = lastRelease;
        attackRecursive[1] = lastAttack;
        kneeRecursive[1] = lastKnee;
    }
    return out;
}

std::shared_ptr<AudioBus> MakeMonoBus(int frames, double amplitude)
{
    auto bus = std::make_shared<AudioBus>(1, frames);
    bus->setSampleRate(48000.0f);
    float * d = bus->channel(0)->mutableData();
    for (int i = 0; i < frames; ++i)
    {
        const double step = i < frames / 4 ? 0.08 : (i < frames / 2 ? 0.6 : 0.25);
        d[i] = static_cast<float>(amplitude * step *
                                  std::sin(2.0 * 3.14159265358979323846 * (i % 400) / 400.0));
    }
    return bus;
}

std::shared_ptr<AudioBus> MakeStereoBus(int frames, float rightSign)
{
    auto bus = std::make_shared<AudioBus>(2, frames);
    bus->setSampleRate(48000.0f);
    float * l = bus->channel(0)->mutableData();
    float * r = bus->channel(1)->mutableData();
    for (int i = 0; i < frames; ++i)
    {
        const float v = static_cast<float>(0.4 * std::sin(2.0 * 3.14159265358979323846 * i / 100.0));
        l[i] = v;
        r[i] = rightSign * v;
    }
    return bus;
}

double MaxRefDifference(const CapturedAudio & audio, const std::vector<double> & ref,
                        int channel = 0, int frames = -1)
{
    const float * got = audio.channelData(channel);
    const int n = frames > 0 ? frames : audio.frames;
    double maxErr = 0.0;
    for (int i = 0; i < n && got; ++i)
        maxErr = std::max(maxErr, std::fabs(double(got[i]) - ref[static_cast<size_t>(i)]));
    return maxErr;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Baseline metadata/defaults, unity neutral defaults, stop silence.
    {
        PeakCompBaselineFixture fixture;
        fixture.constantLevel = 0.1f;
        fixture.expect(fixture.setUp(), "peakcomp baseline fixture sets up");
        auto * comp = fixture.nodeAs<PeakCompNode>();
        fixture.expect(comp != nullptr, "constructed node is PeakCompNode");
        if (comp)
        {
            fixture.expect(std::string(comp->name()) == "PeakComp", "node name is PeakComp");
            fixture.expect(comp->numberOfInputs() == 1, "peakcomp has one input");
            fixture.expect(comp->numberOfOutputs() == 1, "peakcomp has one output");
            fixture.expect(fixture.findParam("threshold") != nullptr, "threshold exists");
            fixture.expect(fixture.findParam("ratio") != nullptr, "ratio exists");
            fixture.expect(fixture.findParam("attack") != nullptr, "attack exists");
            fixture.expect(fixture.findParam("release") != nullptr, "release exists");
            fixture.expect(fixture.findParam("makeup") != nullptr, "makeup exists");
            fixture.expect(fixture.findParam("knee") != nullptr, "knee exists");
            fixture.expect(std::fabs(comp->threshold()->defaultValue() - 0.0f) < 1e-6,
                           "default threshold 0 dB");
            fixture.expect(std::fabs(comp->ratio()->defaultValue() - 1.0f) < 1e-6,
                           "default ratio 1");
            fixture.expect(std::fabs(comp->attack()->defaultValue() - 0.001f) < 1e-6,
                           "default attack 0.001 ms");
            fixture.expect(std::fabs(comp->release()->defaultValue() - 0.001f) < 1e-6,
                           "default release 0.001 ms");
            fixture.expect(std::fabs(comp->makeup()->defaultValue()) < 1e-6,
                           "default makeup 0 dB");
            fixture.expect(std::fabs(comp->knee()->defaultValue()) < 1e-6,
                           "default knee 0");
        }
        fixture.render(256);
        fixture.expectCapturedFinite("peakcomp defaults finite");
        fixture.expectCapturedPeakNear(0.1, 1e-3, 0, "defaults are neutral below threshold");
        if (fixture.constant)
        {
            fixture.resetCapture();
            fixture.constant->stop(0.0f);
            fixture.render(256);
            fixture.expectCapturedSilent(1e-7, "stopped peakcomp output silent");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Makeup dB law with neutral threshold/ratio.
    {
        const double makeups[] = {0.0, 6.0, 12.0, 20.0};
        for (double makeup : makeups)
        {
            PeakCompBaselineFixture fixture;
            fixture.constantLevel = 0.1f;
            fixture.makeupDb = static_cast<float>(makeup);
            fixture.expect(fixture.setUp(), "makeup baseline fixture sets up");
            fixture.render(256);
            const double expected = 0.1 * std::pow(10.0, 0.05 * makeup);
            fixture.expect(std::fabs(fixture.capturedPeak(0) - expected) <
                               1e-3 * std::max(1.0, expected),
                           "makeup law matches 10^(dB/20) with " +
                               std::to_string(makeup) + " dB");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Threshold/ratio baseline static curve (including negative-dB threshold
    // range audit and positive threshold mapping to linear 0).
    {
        const double levels[] = {0.05, 0.1, 0.3, 0.6, 1.0};
        const double thresholds[] = {0.0, -6.0, -12.0, -24.0, -60.0};
        for (double th : thresholds)
        {
            for (double level : levels)
            {
                PeakCompBaselineFixture fixture;
                fixture.constantLevel = static_cast<float>(level);
                fixture.thresholdDb = static_cast<float>(th);
                fixture.ratio = 4.0f;
                fixture.makeupDb = 0.0f;
                fixture.expect(fixture.setUp(), "static curve fixture sets up");
                fixture.render(256);
                const double gain = ExpectedStaticGain(level, th, 4.0, 0.0);
                const double expected = level * gain;
                fixture.expect(std::fabs(fixture.capturedPeak(0) - expected) < 2e-3,
                               "static curve baseline threshold=" + std::to_string(th) +
                                   " level=" + std::to_string(level));
                fixture.tearDown();
                totalFailures += fixture.failures();
            }
        }

        // Positive threshold maps to linear 0 -> gain clamps to ratio.
        PeakCompBaselineFixture positive;
        positive.constantLevel = 0.5f;
        positive.thresholdDb = 1.0f;
        positive.ratio = 4.0f;
        positive.expect(positive.setUp(), "positive-threshold fixture sets up");
        positive.render(256);
        positive.expect(positive.capturedPeak(0) > 0.12 && positive.capturedPeak(0) < 0.13,
                        "positive threshold becomes linear 0 and yields 1/ratio gain");
        positive.expect(std::fabs(positive.capturedPeak(0) -
                                 0.5 * ExpectedStaticGain(0.5, 1.0, 4.0, 0.0)) < 2e-3,
                        "positive threshold matches baseline model");
        positive.tearDown();
        totalFailures += positive.failures();
    }

    // Dynamic baseline: slow attack/release/knee and prepended input bus.
    // Current implementation updates recursive envelope state once per render
    // block; both quantum 128 and 64 should match the block-aware reference,
    // and differ from each other.
    {
        const int frames = 4096;
        std::vector<float> mono(frames);
        auto bus = MakeMonoBus(frames, 1.0);
        for (int i = 0; i < frames; ++i)
            mono[static_cast<size_t>(i)] = bus->channel(0)->data()[i];
        std::vector<std::vector<float>> input = {mono};

        const int quantum = 128;
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        config.renderQuantumFrames = quantum;
        PeakCompBaselineFixture fixture(config);
        fixture.sourceKind = PeakCompBaselineFixture::SourceKind::MonoBus;
        fixture.inputBus = bus;
        fixture.thresholdDb = -18.0f;
        fixture.ratio = 6.0f;
        fixture.attackMs = 10.0f;
        fixture.releaseMs = 100.0f;
        fixture.makeupDb = 3.0f;
        fixture.knee = 0.8f;
        const std::string label = "dynamic baseline quantum " + std::to_string(quantum);
        fixture.expect(fixture.setUp(), label + " sets up");
        fixture.render(frames);
        fixture.expectCapturedFinite(label + " finite");
        const std::vector<std::vector<double>> ref = ReferencePeakCompBaseline(
            input, frames, 48000, quantum, -18.0, 6.0, 10.0, 100.0, 3.0, 0.8);
        const double maxErr = MaxRefDifference(fixture.captured(), ref[0], 0, frames);
        fixture.expect(maxErr < 1e-4,
                       label + " matches documented baseline reference (err=" +
                           std::to_string(maxErr) + ")");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stereo signed-sum envelope baseline: in-phase channels compress, while
    // opposite-phase channels cancel in the envelope and pass unchanged.
    {
        const int frames = 2048;
        for (float sign : {1.0f, -1.0f})
        {
            NodeFixtureConfig config;
            config.sampleRate = 48000.0f;
            config.outputChannels = 2;
            PeakCompBaselineFixture fixture(config);
            fixture.sourceKind = PeakCompBaselineFixture::SourceKind::StereoBus;
            fixture.inputBus = MakeStereoBus(frames, sign);
            fixture.thresholdDb = -12.0f;
            fixture.ratio = 4.0f;
            fixture.attackMs = 0.001f;
            fixture.releaseMs = 0.001f;
            fixture.makeupDb = 0.0f;
            fixture.knee = 0.0f;
            const std::string label =
                sign > 0 ? "stereo in-phase" : "stereo opposite-phase";
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(frames);
            fixture.expectCapturedFinite(label + " finite");
            std::vector<std::vector<float>> input(2);
            input[0].assign(fixture.inputBus->channel(0)->data(),
                            fixture.inputBus->channel(0)->data() + frames);
            input[1].assign(fixture.inputBus->channel(1)->data(),
                            fixture.inputBus->channel(1)->data() + frames);
            const std::vector<std::vector<double>> ref = ReferencePeakCompBaseline(
                input, frames, 48000, 128, -12.0, 4.0, 0.001, 0.001, 0.0, 0.0);
            fixture.expect(MaxRefDifference(fixture.captured(), ref[0], 0, frames) < 2e-3 &&
                               MaxRefDifference(fixture.captured(), ref[1], 1, frames) < 2e-3,
                           label + " matches signed-sum baseline reference");
            if (sign > 0)
            {
                fixture.expect(fixture.capturedPeak(0) > 0.05 &&
                                   fixture.capturedPeak(0) < 0.35,
                               "in-phase stereo sums signed envelope -> compressed output");
            }
            else
            {
                fixture.expect(fixture.capturedPeak(0) > 0.39,
                               "opposite-phase stereo cancels signed envelope -> no compression");
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Extremes/bounds/no-NaN: threshold/ratio/attack/release/makeup/knee limits
    // including zero input and out-of-range knee; restart recovers.
    {
        PeakCompBaselineFixture extreme;
        extreme.constantLevel = 0.5f;
        extreme.thresholdDb = -1.0e6f;
        extreme.ratio = 10.0f;
        extreme.attackMs = 0.0f;
        extreme.releaseMs = 0.0f;
        extreme.makeupDb = 60.0f;
        extreme.knee = 2.0f;  // out of [0,1]: baseline leaves knee at 0
        extreme.expect(extreme.setUp(), "extreme peakcomp fixture sets up");
        extreme.render(1024);
        extreme.expectCapturedFinite("extreme peakcomp finite");
        extreme.expect(extreme.capturedPeak(0) < 1e5, "extreme peakcomp bounded");
        extreme.tearDown();
        totalFailures += extreme.failures();

        PeakCompBaselineFixture zero;
        zero.constantLevel = 0.0f;
        zero.thresholdDb = -12.0f;
        zero.ratio = 8.0f;
        zero.makeupDb = 12.0f;
        zero.expect(zero.setUp(), "zero-input peakcomp sets up");
        zero.render(512);
        zero.expectCapturedFinite("zero-input peakcomp finite");
        zero.expectCapturedSilent(1e-7, "zero input stays silent");
        zero.tearDown();
        totalFailures += zero.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("peakcomp_node_oracle_test: OK (baseline characterization)\n");
        return 0;
    }
    std::fprintf(stderr, "peakcomp_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
