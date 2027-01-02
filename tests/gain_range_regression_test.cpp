// gain_range_regression_test.cpp
//
// Regression coverage for GainNode negative phase-inversion range:
//  - descriptor metadata permits negative gain in [-10000, 10000];
//  - negative gain renders exact phase/sign inversion without clamping;
//  - negative gain scales sine output as the negative of positive-gain output;
//  - zero/negative/positive gains remain finite and deterministic.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/Logging.h"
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

class GainRangeFixture : public NodeTestFixture
{
public:
    enum class SourceKind { Constant, Sine };

    explicit GainRangeFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Gain"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (sourceKind == SourceKind::Constant)
        {
            source = std::make_shared<ConstantSourceNode>(context());
            source->offset()->setValue(sourceValue);
            source->offset()->resetSmoothedValue();
            source->start(0.0f);
            connect(source, nodePtr(), 0, 0);
        }
        else
        {
            oscillator = std::make_shared<OscillatorNode>(context());
            oscillator->setType(SINE);
            oscillator->frequency()->setValue(440.0f);
            oscillator->frequency()->resetSmoothedValue();
            oscillator->amplitude()->setValue(sourceValue);
            oscillator->amplitude()->resetSmoothedValue();
            oscillator->start(0.0f);
            connect(oscillator, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & gain = static_cast<GainNode &>(node);
        gain.gain()->setValue(gainValue);
        gain.gain()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        source.reset();
        oscillator.reset();
    }

    SourceKind sourceKind = SourceKind::Constant;
    float sourceValue = 0.5f;
    float gainValue = 1.0f;
    std::shared_ptr<ConstantSourceNode> source;
    std::shared_ptr<OscillatorNode> oscillator;
};

bool AllSamplesNear(const CapturedAudio & audio, int channel, double expected,
                    double tolerance)
{
    if (channel < 0 || channel >= audio.channelCount() || audio.frames <= 0)
        return false;
    const float * data = audio.channelData(channel);
    if (!data)
        return false;
    for (int i = 0; i < audio.frames; ++i)
    {
        if (!std::isfinite(data[i]) ||
            std::fabs(double(data[i]) - expected) > tolerance)
            return false;
    }
    return true;
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    // Descriptor metadata: negative gain is a documented, supported range.
    {
        const AudioNodeDescriptor * desc = GainNode::desc();
        const AudioParamDescriptor * gain = desc ? desc->param("gain") : nullptr;
        const AudioNodeDescriptor * registryDesc =
            NodeRegistry::Instance().Descriptor("Gain");
        const AudioParamDescriptor * registryGain =
            registryDesc ? registryDesc->param("gain") : nullptr;
        if (!gain || !registryGain)
        {
            std::fprintf(stderr, "FAIL: Gain daft descriptor missing gain parameter\n");
            ++totalFailures;
        }
        else
        {
            auto expectParam = [&](const char * label, const AudioParamDescriptor * p) {
                if (!(std::fabs(p->defaultValue - 1.0) < 1e-9 &&
                      p->minValue <= -10000.0 + 1e-9 &&
                      p->maxValue >= 10000.0 - 1e-9))
                {
                    std::fprintf(stderr,
                                 "FAIL: %s gain descriptor expected default=1 range=[-10000,10000], got default=%g range=[%g,%g]\n",
                                 label, p->defaultValue, p->minValue, p->maxValue);
                    ++totalFailures;
                }
            };
            expectParam("static descriptor", gain);
            expectParam("registry descriptor", registryGain);
            if (!(std::string(gain->name) == "gain" &&
                  std::string(gain->shortName) == "GAIN"))
            {
                std::fprintf(stderr, "FAIL: gain descriptor name/shortName mismatch\n");
                ++totalFailures;
            }
        }
    }

    // Negative constant gain: exact sign inversion (-1) and scaling (-2).
    {
        struct Case
        {
            float gain;
            float expected;
            const char * label;
        };
        const Case cases[] = {
            { -1.0f, -0.5f, "gain -1 inverts 0.5 to -0.5" },
            { -2.0f, -1.0f, "gain -2 scales 0.5 to -1.0" },
            { 0.0f, 0.0f, "gain 0 silences" },
            { 1.0f, 0.5f, "gain +1 preserves 0.5" },
        };
        for (const Case & c : cases)
        {
            GainRangeFixture fixture;
            fixture.sourceKind = GainRangeFixture::SourceKind::Constant;
            fixture.sourceValue = 0.5f;
            fixture.gainValue = c.gain;
            const std::string label = c.label;
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.render(256);
            fixture.expectCapturedFrames(256, label + " exact frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(AllSamplesNear(fixture.captured(), 0, c.expected, 1e-6), label);
            fixture.expect(std::fabs(double(fixture.capturedPeak(0)) -
                                     std::fabs(double(c.expected))) < 1e-6,
                           label + " peak magnitude");
            if (c.expected == 0.0f)
                fixture.expectCapturedSilent(1e-7, label + " silent");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Sine phase inversion: gain -1 output is the exact negation of gain +1.
    {
        GainRangeFixture positive;
        positive.sourceKind = GainRangeFixture::SourceKind::Sine;
        positive.sourceValue = 0.4f;
        positive.gainValue = 1.0f;
        positive.expect(positive.setUp(), "positive sine gain fixture sets up");
        positive.render(1024);
        positive.expectCapturedFrames(1024, "positive sine frames");
        positive.expectCapturedFinite("positive sine finite");
        positive.expectCapturedAudible(1e-3, "positive sine audible");

        GainRangeFixture negative;
        negative.sourceKind = GainRangeFixture::SourceKind::Sine;
        negative.sourceValue = 0.4f;
        negative.gainValue = -1.0f;
        negative.expect(negative.setUp(), "negative sine gain fixture sets up");
        negative.render(1024);
        negative.expectCapturedFrames(1024, "negative sine frames");
        negative.expectCapturedFinite("negative sine finite");
        negative.expectCapturedAudible(1e-3, "negative sine audible");

        double maxError = 0.0;
        for (int c = 0; c < 1; ++c)
        {
            const float * pos = positive.captured().channelData(c);
            const float * neg = negative.captured().channelData(c);
            for (int i = 0; i < 1024 && pos && neg; ++i)
                maxError = std::max(maxError, std::fabs(double(neg[i]) + double(pos[i])));
        }
        negative.expect(maxError < 1e-6,
                        "gain -1 sine output is exact phase inversion of gain +1, maxErr=" +
                            std::to_string(maxError));
        negative.expectCapturedPeakNear(0.4, 2e-3, 0, "negative sine amplitude preserved");
        positive.tearDown();
        negative.tearDown();
        totalFailures += positive.failures();
        totalFailures += negative.failures();
    }

    // Descriptor boundary -10000 remains finite/bounded for a finite source.
    {
        GainRangeFixture fixture;
        fixture.sourceKind = GainRangeFixture::SourceKind::Constant;
        fixture.sourceValue = 0.5f;
        fixture.gainValue = -10000.0f;
        fixture.expect(fixture.setUp(), "gain -10000 fixture sets up");
        auto * gain = fixture.nodeAs<GainNode>();
        fixture.expect(gain && std::fabs(gain->gain()->value() + 10000.0f) < 1e-3f,
                       "gain -10000 accepted by AudioParam");
        fixture.render(128);
        fixture.expectCapturedFrames(128, "gain -10000 frames");
        fixture.expectCapturedFinite("gain -10000 finite");
        fixture.expect(AllSamplesNear(fixture.captured(), 0, -5000.0, 0.5),
                       "gain -10000 scales finite source");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("gain_range_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "gain_range_regression_test: %d failure(s)\n", totalFailures);
    return 1;
}
