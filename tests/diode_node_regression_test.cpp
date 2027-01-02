// diode_node_regression_test.cpp
//
// Regression coverage for DiodeNode (Diode):
//  - registered node exposes one input and one bus output (the old descriptor
//    used initialChannelCount=0, leaving no output pin to connect downstream);
//  - output follows mono/stereo input channel counts and can feed a downstream
//    processor;
//  - the BBC ring-modulator diode curve baseline (vb/vl piecewise rectifying
//    curve) and distortion/vb/vl settings are preserved;
//  - exact frames, finite/bounded/deterministic output, teardown/restart.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/DiodeNode.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/Registry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class DiodeFixture : public NodeTestFixture
{
public:
    explicit DiodeFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Diode"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (stereoInput)
        {
            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            leftSource = std::make_shared<ConstantSourceNode>(context());
            leftSource->offset()->setValue(leftValue);
            leftSource->offset()->resetSmoothedValue();
            leftSource->start(0.0f);
            rightSource = std::make_shared<ConstantSourceNode>(context());
            rightSource->offset()->setValue(rightValue);
            rightSource->offset()->resetSmoothedValue();
            rightSource->start(0.0f);
            connect(leftSource, merger, 0, 0);
            connect(rightSource, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
        else
        {
            source = std::make_shared<ConstantSourceNode>(context());
            source->offset()->setValue(inputValue);
            source->offset()->resetSmoothedValue();
            source->start(0.0f);
            connect(source, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & diode = static_cast<DiodeNode &>(node);
        if (overrideDistortion)
            diode.setDistortion(distortion);
        if (overrideVb)
            diode.vb()->setFloat(vb);
        if (overrideVl)
            diode.vl()->setFloat(vl);
    }

    void buildDefaultWiring(AudioNode & node) override
    {
        if (useDownstreamGain)
        {
            downstreamGain = std::make_shared<GainNode>(context());
            downstreamGain->gain()->setValue(0.5f);
            downstreamGain->gain()->resetSmoothedValue();
            connect(nodePtr(), downstreamGain, 0, 0);
            connect(downstreamGain, destination(), 0, 0);
            return;
        }
        NodeTestFixture::buildDefaultWiring(node);
    }

    void teardownGraph() override
    {
        source.reset();
        leftSource.reset();
        rightSource.reset();
        merger.reset();
        downstreamGain.reset();
    }

    bool stereoInput = false;
    float inputValue = 0.5f;
    float leftValue = 0.5f;
    float rightValue = 0.25f;
    bool overrideDistortion = false;
    float distortion = 1.0f;
    bool overrideVb = false;
    bool overrideVl = false;
    float vb = 0.2f;
    float vl = 0.4f;
    bool useDownstreamGain = false;
    std::shared_ptr<ConstantSourceNode> source;
    std::shared_ptr<ConstantSourceNode> leftSource;
    std::shared_ptr<ConstantSourceNode> rightSource;
    std::shared_ptr<ChannelMergerNode> merger;
    std::shared_ptr<GainNode> downstreamGain;
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    // Construction, registry descriptor, pin counts, and output availability.
    {
        DiodeFixture fixture;
        fixture.expect(fixture.setUp(), "diode fixture sets up: " + fixture.error());
        auto * diode = fixture.nodeAs<DiodeNode>();
        fixture.expect(diode != nullptr, "constructed node is DiodeNode");
        fixture.expect(std::string(diode ? diode->name() : "") == "Diode",
                       "node name is Diode");
        fixture.expect(diode && diode->numberOfInputs() == 1,
                       "diode has one input pin");
        fixture.expect(diode && diode->numberOfOutputs() == 1,
                       "diode exposes one bus output pin");
        fixture.expect(diode && diode->output(0) != nullptr &&
                           diode->output(0)->numberOfChannels() == 1,
                       "diode output exists with initial mono channel");
        const AudioNodeDescriptor * desc = DiodeNode::desc();
        fixture.expect(desc != nullptr && desc->initialChannelCount == 1,
                       "Diode descriptor initialChannelCount is 1");
        fixture.expect(NodeRegistry::Instance().Descriptor("Diode") != nullptr,
                       "Diode is registered with a descriptor");
        fixture.expect(diode && diode->distortion() != nullptr &&
                           std::fabs(diode->distortion()->valueFloat() - 1.0f) < 1e-6f,
                       "default distortion setting is 1.0");
        fixture.expect(diode && diode->vb() != nullptr &&
                           std::fabs(diode->vb()->valueFloat() - 0.2f) < 1e-6f &&
                           diode->vl() != nullptr &&
                           std::fabs(diode->vl()->valueFloat() - 0.4f) < 1e-6f,
                       "default vb/vl settings are 0.2/0.4");
        fixture.render(256);
        fixture.expectCapturedFrames(256, "diode exact frames");
        fixture.expectCapturedFinite("diode finite");
        fixture.expectCapturedAudible(1e-3, "diode audible");
        fixture.tearDown();

        // Restart determinism after teardown.
        fixture.inputValue = 0.5f;
        fixture.expect(fixture.restart(), "diode restarts: " + fixture.error());
        fixture.render(256);
        fixture.expectCapturedFrames(256, "diode restart frames");
        fixture.expectCapturedFinite("diode restart finite");
        fixture.expectCapturedAudible(1e-3, "diode restart audible");
        fixture.expectCapturedPeakNear(0.2, 1e-4, 0, "diode restart preserves curve");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // BBC ring-modulator diode curve baseline values (default vb=0.2, vl=0.4,
    // distortion=1): index mapping in WaveShaperNode uses
    // floor(1024 * (input + 1) / 2) and DiodeNode precomputes 1024 curve samples.
    {
        struct CurveCase
        {
            float input;
            double expected;
            const char * label;
        };
        const CurveCase cases[] = {
            { 0.5f, 0.2, "input 0.5 -> linear region 0.2" },
            { -0.5f, 0.2, "input -0.5 -> symmetric rectifying 0.2" },
            { 0.25f, 0.00625, "input 0.25 -> quadratic region 0.00625" },
            { -0.25f, 0.00625, "input -0.25 -> quadratic region 0.00625" },
            { 0.1f, 0.0, "input 0.1 <= vb -> silence" },
            { 0.0f, 0.0, "input 0 -> silence" },
        };
        for (const CurveCase & c : cases)
        {
            DiodeFixture fixture;
            fixture.inputValue = c.input;
            const std::string label = c.label;
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(256);
            fixture.expectCapturedFrames(256, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedPeakNear(c.expected, 1e-4, 0, label + " curve value");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Settings preserve curve law: distortion scales the shaped region; vb/vl
    // move the piecewise break points.
    {
        DiodeFixture distortionFixture;
        distortionFixture.inputValue = 0.25f;
        distortionFixture.overrideDistortion = true;
        distortionFixture.distortion = 2.0f;
        distortionFixture.expect(distortionFixture.setUp(), "diode distortion fixture sets up");
        distortionFixture.render(256);
        distortionFixture.expectCapturedPeakNear(0.0125, 1e-4, 0,
                                                  "distortion=2 doubles quadratic curve output");
        distortionFixture.tearDown();
        totalFailures += distortionFixture.failures();

        DiodeFixture vbVlFixture;
        vbVlFixture.inputValue = 0.25f;
        vbVlFixture.overrideVb = true;
        vbVlFixture.vb = 0.1f;
        vbVlFixture.overrideVl = true;
        vbVlFixture.vl = 0.3f;
        vbVlFixture.expect(vbVlFixture.setUp(), "diode vb/vl fixture sets up");
        vbVlFixture.render(256);
        // v=0.25 between vb=0.1 and vl=0.3: (0.15^2)/(2*0.3-2*0.1)=0.05625
        vbVlFixture.expectCapturedPeakNear(0.05625, 1e-4, 0,
                                           "vb/vl breakpoints reshape diode curve");
        vbVlFixture.tearDown();
        totalFailures += vbVlFixture.failures();
    }

    // Output follows input channel count and can drive a downstream processor.
    {
        NodeFixtureConfig stereoConfig;
        stereoConfig.outputChannels = 2;
        DiodeFixture stereoFixture(stereoConfig);
        stereoFixture.stereoInput = true;
        stereoFixture.leftValue = 0.5f;
        stereoFixture.rightValue = 0.25f;
        stereoFixture.expect(stereoFixture.setUp(), "stereo diode fixture sets up");
        stereoFixture.render(256);
        stereoFixture.expectCapturedFrames(256, "stereo diode frames");
        stereoFixture.expectCapturedFinite("stereo diode finite");
        stereoFixture.expect(stereoFixture.captured().channelCount() == 2,
                             "stereo diode captures two channels");
        stereoFixture.expectCapturedPeakNear(0.2, 1e-4, 0, "stereo diode left curve");
        stereoFixture.expectCapturedPeakNear(0.00625, 1e-4, 1, "stereo diode right curve");
        auto * diode = stereoFixture.nodeAs<DiodeNode>();
        stereoFixture.expect(diode && diode->output(0)->numberOfChannels() == 2,
                             "diode output channel count follows stereo input");
        stereoFixture.tearDown();
        totalFailures += stereoFixture.failures();

        NodeFixtureConfig monoConfig;
        monoConfig.outputChannels = 2;
        DiodeFixture downstreamFixture(monoConfig);
        downstreamFixture.useDownstreamGain = true;
        downstreamFixture.inputValue = 0.5f;
        downstreamFixture.expect(downstreamFixture.setUp(),
                                 "diode downstream fixture sets up");
        downstreamFixture.render(256);
        downstreamFixture.expectCapturedFrames(256, "diode downstream frames");
        downstreamFixture.expectCapturedFinite("diode downstream finite");
        // Diode 0.5 -> 0.2, downstream Gain 0.5 -> 0.1 on both stereo channels.
        downstreamFixture.expectCapturedPeakNear(0.1, 1e-4, 0,
                                                 "diode drives downstream gain left");
        downstreamFixture.expectCapturedPeakNear(0.1, 1e-4, 1,
                                                 "diode drives downstream gain right");
        downstreamFixture.tearDown();
        totalFailures += downstreamFixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("diode_node_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "diode_node_regression_test: %d failure(s)\n", totalFailures);
    return 1;
}
