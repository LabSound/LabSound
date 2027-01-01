// dynamicscompressor_node_oracle_test.cpp
//
// Baseline-characterization tests for DynamicsCompressorNode
// (DynamicsCompressor_1_0).
//
// DynamicsCompressor is a LabSound/WebKit-derived ad hoc compressor with
// several internal/perceptual details (4-stage pre/post emphasis filters,
// exponential knee + iterative slope-matched curve, 6 ms look-ahead pre-delay,
// 32-frame detector divisions, adaptive 4-zone release polynomial, metering
// release 0.325 s, fixed full-range makeup). Per project decision, current
// implementation behavior is adopted as the baseline contract. The static
// transfer curve and pre-delay are characterized with independent math
// below; dynamic/reduction behavior is characterized against documented
// baseline expectations.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/core/SampledAudioNode.h"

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

constexpr double kPi = 3.14159265358979323846;

double LinToDb(double x) { return 20.0 * std::log10(std::max(x, 1e-30)); }
double DbToLin(double db) { return std::pow(10.0, db / 20.0); }

// Independent test-side model of the documented static compression curve:
// exponential knee up to kneeThreshold, constant slope 1/ratio afterward,
// iterative geometric-mean search for knee stiffness, and the fixed
// full-range makeup exponent 0.6 used by the kernel.
struct StaticCurve
{
    double dbThreshold = 0.0;
    double dbKnee = 0.0;
    double ratio = 1.0;
    double slope = 1.0;
    double linearThreshold = 1.0;
    double kneeThreshold = 1.0;
    double kneeThresholdDb = 0.0;
    double yKneeThresholdDb = 0.0;
    double kStiffness = 1.0;
    double fullRangeMakeup = 1.0;

    double kneeCurve(double x, double k) const
    {
        if (x < linearThreshold)
            return x;
        return linearThreshold + (1.0 - std::exp(-k * (x - linearThreshold))) / k;
    }

    double saturate(double x, double k) const
    {
        if (x < kneeThreshold)
            return kneeCurve(x, k);
        const double xDb = LinToDb(x);
        const double yDb = yKneeThresholdDb + slope * (xDb - kneeThresholdDb);
        return DbToLin(yDb);
    }

    double slopeAt(double x, double k) const
    {
        if (x < linearThreshold)
            return 1.0;
        const double x2 = x * 1.001;
        const double xDb = LinToDb(x);
        const double x2Db = LinToDb(x2);
        const double yDb = LinToDb(kneeCurve(x, k));
        const double y2Db = LinToDb(kneeCurve(x2, k));
        return (y2Db - yDb) / (x2Db - xDb);
    }

    double kAtSlope(double desiredSlope) const
    {
        const double x = DbToLin(dbThreshold + dbKnee);
        double minK = 0.1;
        double maxK = 10000.0;
        double k = 5.0;
        for (int i = 0; i < 15; ++i)
        {
            const double slope = slopeAt(x, k);
            if (slope < desiredSlope)
                maxK = k;
            else
                minK = k;
            k = std::sqrt(minK * maxK);
        }
        return k;
    }

    explicit StaticCurve(double thresholdDb, double kneeDb, double ratioValue)
        : dbThreshold(thresholdDb), dbKnee(kneeDb), ratio(ratioValue)
    {
        linearThreshold = DbToLin(dbThreshold);
        slope = 1.0 / ratio;
        kneeThresholdDb = dbThreshold + dbKnee;
        kneeThreshold = DbToLin(kneeThresholdDb);
        kStiffness = kAtSlope(slope);
        yKneeThresholdDb = LinToDb(kneeCurve(kneeThreshold, kStiffness));
        const double fullRangeGain = saturate(1.0, kStiffness);
        fullRangeMakeup = std::pow(1.0 / fullRangeGain, 0.6);
    }

    // Steady-state output for a constant DC channel value given the maximum
    // absolute channel magnitude `absMax` (stereo-linked detector).
    double OutputFor(double channelValue, double absMax) const
    {
        if (absMax <= 0.0)
            return 0.0;
        const double attenuation = absMax <= 0.0001 ? 1.0
                                                    : saturate(absMax, kStiffness) / absMax;
        return channelValue * attenuation * fullRangeMakeup;
    }

    double GainDbFor(double absMax) const
    {
        if (absMax <= 0.0)
            return 0.0;
        const double attenuation = absMax <= 0.0001 ? 1.0
                                                    : saturate(absMax, kStiffness) / absMax;
        return LinToDb(attenuation * fullRangeMakeup);
    }
};

class DynamicsBaselineFixture : public NodeTestFixture
{
public:
    enum class SourceKind { Constant, Impulse };

    explicit DynamicsBaselineFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "DynamicsCompressor"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (sourceKind == SourceKind::Constant)
        {
            constant = std::make_shared<ConstantSourceNode>(context());
            constant->offset()->setValue(level);
            constant->offset()->resetSmoothedValue();
            constant->start(0.0f);
            connect(constant, nodePtr(), 0, 0);
        }
        else
        {
            impulseSource = std::make_shared<SampledAudioNode>(context());
            impulseSource->setBus(impulseBus);
            impulseSource->start(0.0f);
            connect(impulseSource, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & comp = static_cast<DynamicsCompressorNode &>(node);
        comp.threshold()->setValue(thresholdDb);
        comp.threshold()->resetSmoothedValue();
        comp.knee()->setValue(kneeDb);
        comp.knee()->resetSmoothedValue();
        comp.ratio()->setValue(ratio);
        comp.ratio()->resetSmoothedValue();
        comp.attack()->setValue(attackSec);
        comp.attack()->resetSmoothedValue();
        comp.release()->setValue(releaseSec);
        comp.release()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        constant.reset();
        impulseSource.reset();
        impulseBus.reset();
    }

    SourceKind sourceKind = SourceKind::Constant;
    float level = 0.1f;
    float thresholdDb = -24.0f;
    float kneeDb = 30.0f;
    float ratio = 12.0f;
    float attackSec = 0.003f;
    float releaseSec = 0.250f;
    std::shared_ptr<AudioBus> impulseBus;
    std::shared_ptr<ConstantSourceNode> constant;
    std::shared_ptr<SampledAudioNode> impulseSource;
};

double TailPeak(const CapturedAudio & audio, int channel, int begin, int end)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    double peak = 0.0;
    const float * data = audio.channelData(channel);
    for (int i = start; i < stop && data; ++i)
        peak = std::max(peak, double(std::fabs(data[i])));
    return peak;
}

int FirstNonzeroFrame(const CapturedAudio & audio, double eps = 1e-8)
{
    const float * data = audio.channelData(0);
    for (int i = 0; i < audio.frames && data; ++i)
        if (std::fabs(double(data[i])) > eps)
            return i;
    return -1;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Metadata/defaults and neutral setup with ratio=1 (statically transparent
    // apart from internal fixed full-range makeup/exponent and filters).
    {
        DynamicsBaselineFixture fixture;
        fixture.level = 0.1f;
        fixture.expect(fixture.setUp(), "dynamics baseline fixture sets up");
        auto * comp = fixture.nodeAs<DynamicsCompressorNode>();
        fixture.expect(comp != nullptr, "constructed node is DynamicsCompressorNode");
        if (comp)
        {
            fixture.expect(std::string(comp->name()) == "DynamicsCompressor",
                           "node name is DynamicsCompressor");
            fixture.expect(comp->numberOfInputs() == 1, "compressor has one input");
            fixture.expect(comp->numberOfOutputs() == 1, "compressor has one output");
            fixture.expect(std::fabs(comp->threshold()->defaultValue() - (-24.0f)) < 1e-6,
                           "default threshold -24 dB");
            fixture.expect(std::fabs(comp->knee()->defaultValue() - 30.0f) < 1e-6,
                           "default knee 30 dB");
            fixture.expect(std::fabs(comp->ratio()->defaultValue() - 12.0f) < 1e-6,
                           "default ratio 12");
            fixture.expect(std::fabs(comp->attack()->defaultValue() - 0.003f) < 1e-6,
                           "default attack 0.003 s");
            fixture.expect(std::fabs(comp->release()->defaultValue() - 0.250f) < 1e-6,
                           "default release 0.250 s");
            fixture.expect(std::fabs(comp->reduction()->defaultValue()) < 1e-6,
                           "default reduction 0 dB");
        }
        fixture.render(512);
        fixture.expectCapturedFinite("defaults finite");
        fixture.tearDown();
        totalFailures += fixture.failures();

        DynamicsBaselineFixture neutral;
        neutral.level = 0.25f;
        neutral.ratio = 1.0f;  // no slope compression
        neutral.kneeDb = 0.0f;
        neutral.expect(neutral.setUp(), "ratio-1 baseline fixture sets up");
        neutral.render(48000);
        neutral.expectCapturedFinite("ratio-1 finite");
        const StaticCurve curve(neutral.thresholdDb, neutral.kneeDb, neutral.ratio);
        const double expected = curve.OutputFor(0.25, 0.25);
        const double measured = double(neutral.captured().channelData(0)[47999]);
        neutral.expect(std::fabs(measured - expected) < 2e-3,
                       "ratio=1 static baseline matches analytic curve");
        neutral.tearDown();
        totalFailures += neutral.failures();
    }

    // Static transfer curve baseline for DC constants across levels and
    // parameter sweeps (threshold/knee/ratio).
    {
        struct ParamSet { float threshold; float knee; float ratio; };
        const ParamSet params[] = {
            {-24.0f, 30.0f, 12.0f},   // node defaults
            {-12.0f, 12.0f, 4.0f},
            {-6.0f, 0.0f, 8.0f},
            {-36.0f, 24.0f, 20.0f},
        };
        const double levels[] = {0.001, 0.01, 0.1, 0.25, 0.5, 1.0};
        for (const ParamSet & p : params)
        {
            const StaticCurve curve(p.threshold, p.knee, p.ratio);
            for (double level : levels)
            {
                DynamicsBaselineFixture fixture;
                fixture.level = static_cast<float>(level);
                fixture.thresholdDb = p.threshold;
                fixture.kneeDb = p.knee;
                fixture.ratio = p.ratio;
                const std::string label = "static curve th=" + std::to_string(p.threshold) +
                                          " knee=" + std::to_string(p.knee) +
                                          " ratio=" + std::to_string(p.ratio) +
                                          " level=" + std::to_string(level);
                fixture.expect(fixture.setUp(), label + " sets up");
                fixture.render(48000);  // 1 s: settle detector, attack, metering
                fixture.expectCapturedFinite(label + " finite");
                const double expected = curve.OutputFor(level, std::fabs(level));
                const double measured = double(fixture.captured().channelData(0)[47999]);
                const double tolerance = 2e-3 * std::max(1.0, std::fabs(expected));
                fixture.expect(std::fabs(measured - expected) < tolerance,
                               label + " measured=" + std::to_string(measured) +
                                   " expected=" + std::to_string(expected));
                if (auto reduction = fixture.findParam("reduction"))
                {
                    // Metering reflects post-warp detector gain (attenuation
                    // only) with a 0.325 s release and a startup attack dip;
                    // after 1 s it is close to the static value but not fully
                    // settled for low thresholds.
                    const double expectedReduction =
                        curve.GainDbFor(std::fabs(level)) - LinToDb(curve.fullRangeMakeup);
                    fixture.expect(std::isfinite(reduction->value()) &&
                                       reduction->value() <= 1e-4,
                                   label + " reduction stays <= 0 dB");
                    fixture.expect(std::fabs(reduction->value() - expectedReduction) < 1.0,
                                   label + " reduction=" + std::to_string(reduction->value()) +
                                       " expected~" + std::to_string(expectedReduction));
                }
                fixture.tearDown();
                totalFailures += fixture.failures();
            }
        }
    }

    // Metering readback settled baseline: after a long constant input
    // (default params, level 1.0), reduction matches the static detector gain
    // in dB (post-warp attenuation only, excluding fixed full-range makeup).
    {
        DynamicsBaselineFixture fixture;
        fixture.level = 1.0f;
        fixture.expect(fixture.setUp(), "settled metering fixture sets up");
        fixture.render(240000);  // 5 s >> 0.325 s metering release
        fixture.expectCapturedFinite("settled metering finite");
        const StaticCurve curve(-24.0, 30.0, 12.0);
        const double expectedReduction =
            curve.GainDbFor(1.0) - LinToDb(curve.fullRangeMakeup);
        if (auto reduction = fixture.findParam("reduction"))
            fixture.expect(std::fabs(reduction->value() - expectedReduction) < 0.15,
                           "settled reduction=" + std::to_string(reduction->value()) +
                               " expected=" + std::to_string(expectedReduction));
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Fixed look-ahead pre-delay baseline: default 6 ms -> 288 frames at 48k.
    {
        DynamicsBaselineFixture fixture;
        fixture.sourceKind = DynamicsBaselineFixture::SourceKind::Impulse;
        fixture.impulseBus = std::make_shared<AudioBus>(1, 1);
        fixture.impulseBus->setSampleRate(48000.0f);
        fixture.impulseBus->channel(0)->mutableData()[0] = 0.5f;
        fixture.expect(fixture.setUp(), "impulse latency fixture sets up");
        fixture.render(512);
        fixture.expectCapturedFinite("impulse latency finite");
        fixture.expect(FirstNonzeroFrame(fixture.captured()) == 288,
                       "default pre-delay places impulse at frame 288");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stereo-linked detector uses max(abs(L),abs(R)) and applies one gain:
    // left 0.5 / right 0.1 constant -> ratio preserved; L=-R still linked.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        DynamicsBaselineFixture fixture(config);
        // Use custom two-constant source through ChannelMerger? Simpler
        // construct Stereo via two source nodes is done in a local subclass
        // below; here use constant mono? Skip direct in this fixture; handled
        // by StereoDynamicsFixture.
        (void)fixture;
    }
    {
        class StereoDynamicsFixture : public NodeTestFixture
        {
        public:
            StereoDynamicsFixture(const NodeFixtureConfig & config, float left, float right,
                                  float threshold, float ratio)
                : NodeTestFixture(config)
                , leftValue(left)
                , rightValue(right)
                , thresholdDb(threshold)
                , ratioValue(ratio)
            {
            }
            const char * nodeTypeId() const override { return "DynamicsCompressor"; }
            void createDefaultInputs(AudioNode &) override
            {
                l = std::make_shared<ConstantSourceNode>(context());
                l->offset()->setValue(leftValue);
                l->offset()->resetSmoothedValue();
                l->start(0.0f);
                r = std::make_shared<ConstantSourceNode>(context());
                r->offset()->setValue(rightValue);
                r->offset()->resetSmoothedValue();
                r->start(0.0f);
                merger = std::make_shared<ChannelMergerNode>(context(), 2);
                merger->setOutputChannelCount(2);
                connect(l, merger, 0, 0);
                connect(r, merger, 1, 0);
                connect(merger, nodePtr(), 0, 0);
            }
            void pinDefaults(AudioNode & node) override
            {
                auto & comp = static_cast<DynamicsCompressorNode &>(node);
                comp.threshold()->setValue(thresholdDb);
                comp.threshold()->resetSmoothedValue();
                comp.knee()->setValue(12.0f);
                comp.knee()->resetSmoothedValue();
                comp.ratio()->setValue(ratioValue);
                comp.ratio()->resetSmoothedValue();
                comp.attack()->setValue(0.003f);
                comp.attack()->resetSmoothedValue();
                comp.release()->setValue(0.250f);
                comp.release()->resetSmoothedValue();
            }
            void teardownGraph() override
            {
                l.reset();
                r.reset();
                merger.reset();
            }
            float leftValue, rightValue, thresholdDb, ratioValue;
            std::shared_ptr<ConstantSourceNode> l, r;
            std::shared_ptr<ChannelMergerNode> merger;
        };

        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;

        StereoDynamicsFixture linked(config, 0.5f, 0.1f, -12.0f, 4.0f);
        linked.expect(linked.setUp(), "linked stereo fixture sets up");
        linked.render(48000);
        linked.expectCapturedFinite("linked stereo finite");
        const StaticCurve curve(-12.0, 12.0, 4.0);
        // Detector max abs = 0.5; both channels get same gain.
        const double expectedGain = curve.OutputFor(1.0, 0.5);
        linked.expect(std::fabs(linked.capturedPeak(0) - 0.5 * expectedGain) < 3e-3,
                      "linked stereo left got=" + std::to_string(linked.capturedPeak(0)) +
                          " expected=" + std::to_string(0.5 * expectedGain) +
                          " gain=" + std::to_string(expectedGain));
        linked.expect(std::fabs(linked.capturedPeak(1) - 0.1 * expectedGain) < 1e-3,
                      "linked stereo right got=" + std::to_string(linked.capturedPeak(1)) +
                          " expected=" + std::to_string(0.1 * expectedGain));
        linked.tearDown();
        totalFailures += linked.failures();

        StereoDynamicsFixture opposite(config, 0.5f, -0.5f, -12.0f, 4.0f);
        opposite.expect(opposite.setUp(), "opposite stereo fixture sets up");
        opposite.render(48000);
        opposite.expectCapturedFinite("opposite stereo finite");
        const double expectedOpp = 0.5 * expectedGain;
        opposite.expect(std::fabs(opposite.capturedPeak(0) - expectedOpp) < 3e-3 &&
                            std::fabs(opposite.capturedPeak(1) - expectedOpp) < 3e-3,
                        "opposite stereo L=" + std::to_string(opposite.capturedPeak(0)) +
                            " R=" + std::to_string(opposite.capturedPeak(1)) +
                            " expected=" + std::to_string(expectedOpp));
        opposite.tearDown();
        totalFailures += opposite.failures();
    }

    // Dynamic step baseline: silence -> loud constant -> silence, with
    // pre-delay, reduction negative during compression, recovery toward 0,
    // and bounded finite output.
    {
        DynamicsBaselineFixture fixture;
        fixture.level = 0.0f;
        fixture.thresholdDb = -18.0f;
        fixture.kneeDb = 12.0f;
        fixture.ratio = 6.0f;
        fixture.expect(fixture.setUp(), "dynamic step fixture sets up");
        fixture.render(512);
        fixture.expectCapturedSilent(1e-7, "zero input baseline is silent");
        if (fixture.constant)
        {
            fixture.constant->offset()->setValue(0.8f);
            fixture.constant->offset()->resetSmoothedValue();
        }
        fixture.resetCapture();
        fixture.render(8192);
        fixture.expectCapturedFinite("step response finite");
        const int first = FirstNonzeroFrame(fixture.captured(), 1e-4);
        fixture.expect(first >= 288 && first <= 289,
                       "step output begins after fixed 288-frame pre-delay");
        fixture.expect(fixture.capturedPeak(0) <= 1.5, "step response bounded");
        auto reduction = fixture.findParam("reduction");
        double reductionDuring = reduction ? reduction->value() : 0.0;
        fixture.expect(reductionDuring < -0.5,
                       "metering reduction is negative during loud compression");
        fixture.render(8192);
        reductionDuring = reduction ? reduction->value() : 0.0;
        fixture.expect(reductionDuring < -0.5,
                       "reduction remains negative under sustained loud input");

        if (fixture.constant)
        {
            fixture.constant->offset()->setValue(0.0f);
            fixture.constant->offset()->resetSmoothedValue();
        }
        fixture.resetCapture();
        fixture.render(96000);  // 2 s > 0.325 s metering release
        fixture.expectCapturedFinite("release response finite");
        fixture.expect(TailPeak(fixture.captured(), 0, 96000 - 512, 96000) < 1e-4,
                       "output returns to silence after input stops");
        const double recovered = reduction ? reduction->value() : 0.0;
        fixture.expect(recovered > reductionDuring && recovered > -0.5,
                       "recovery reduction during=" + std::to_string(reductionDuring) +
                           " recovered=" + std::to_string(recovered));
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Extremes/bounds and silence: supported range extremes remain finite.
    {
        DynamicsBaselineFixture extreme;
        extreme.level = 0.5f;
        extreme.thresholdDb = -100.0f;
        extreme.kneeDb = 0.0f;
        extreme.ratio = 20.0f;
        extreme.attackSec = 0.0f;   // kernel clamps attack to >= 1 ms
        extreme.releaseSec = 0.0f;  // baseline zero-release edge
        extreme.expect(extreme.setUp(), "extreme dynamics fixture sets up");
        extreme.render(4096);
        extreme.expectCapturedFinite("extreme dynamics finite");
        extreme.expect(extreme.capturedPeak(0) < 10.0, "extreme dynamics bounded");
        extreme.tearDown();
        totalFailures += extreme.failures();

        DynamicsBaselineFixture silent;
        silent.level = 0.0f;
        silent.thresholdDb = -100.0f;
        silent.kneeDb = 0.0f;
        silent.ratio = 20.0f;
        silent.expect(silent.setUp(), "silent extreme dynamics sets up");
        silent.render(1024);
        silent.expectCapturedFinite("silent extreme dynamics finite");
        silent.expectCapturedSilent(1e-7, "silent extreme dynamics silent");
        silent.tearDown();
        totalFailures += silent.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("dynamicscompressor_node_oracle_test: OK (baseline characterization)\n");
        return 0;
    }
    std::fprintf(stderr, "dynamicscompressor_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
