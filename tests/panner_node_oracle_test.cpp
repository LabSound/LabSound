// panner_node_oracle_test.cpp
//
// Independent oracle tests for PannerNode (Panner_1_0):
//  - EqualPower position/azimuth/panning laws for mono source -> stereo output;
//  - Linear/Inverse/Exponential distance model laws and max-distance clamp;
//  - cone inner/outer angle gain and distanceGain/coneGain readbacks;
//  - moving source, listener offset, HRTF-unavailable fallback and invalid
//    panning-model diagnostics;
//  - bounded/no-NaN output.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/PannerNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class PannerOracleFixture : public NodeTestFixture
{
public:
    explicit PannerOracleFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(1.0f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<PannerNode &>(node);
        panner.setPanningModel(panningModel);
        panner.setDistanceModel(distanceModel);
        panner.setRefDistance(refDistance);
        panner.setMaxDistance(maxDistance);
        panner.setRolloffFactor(rolloffFactor);
        panner.setConeInnerAngle(coneInner);
        panner.setConeOuterAngle(coneOuter);
        panner.setConeOuterGain(coneOuterGain);
        panner.setPosition(positionX, positionY, positionZ);
        panner.setOrientation({orientationX, orientationY, orientationZ});
        if (listenerX != 0.0f || listenerY != 0.0f || listenerZ != 0.0f)
            context().listener()->setPosition(listenerX, listenerY, listenerZ);
        if (usePerPannerListener)
        {
            customListener = std::make_shared<AudioListener>();
            customListener->setPosition(perListenerX, perListenerY, perListenerZ);
            panner.setListener(customListener);
        }
    }

    void teardownGraph() override { source.reset(); }

    PanningModel panningModel = EQUALPOWER;
    PannerNode::DistanceModel distanceModel = PannerNode::INVERSE_DISTANCE;
    float refDistance = 1.0f;
    float maxDistance = 10000.0f;
    float rolloffFactor = 1.0f;
    float coneInner = 360.0f;
    float coneOuter = 360.0f;
    float coneOuterGain = 0.0f;
    float positionX = 0.0f, positionY = 0.0f, positionZ = 0.0f;
    float orientationX = 0.0f, orientationY = 0.0f, orientationZ = 0.0f;
    float listenerX = 0.0f, listenerY = 0.0f, listenerZ = 0.0f;
    bool usePerPannerListener = false;
    float perListenerX = 0.0f, perListenerY = 0.0f, perListenerZ = 0.0f;
    std::shared_ptr<AudioListener> customListener;
    std::shared_ptr<ConstantSourceNode> source;
};

NodeFixtureConfig StereoConfig()
{
    NodeFixtureConfig config;
    config.sampleRate = 48000.0f;
    config.outputChannels = 2;
    return config;
}

} // namespace

int main()
{
    int totalFailures = 0;
    const double halfPi = 3.14159265358979323846 * 0.5;

    // EqualPower positions: origin center, +X right, -X left, -Z front center,
    // elevated +X projection with inverse-distance attenuation.
    {
        struct PosCase
        {
            float x, y, z;
            double expectedL, expectedR;
            const char * name;
        };
        const double center = std::cos(halfPi * 0.5);  // sqrt(2)/2
        const PosCase cases[] = {
            {0.0f, 0.0f, 0.0f, center, center, "origin center"},
            {1.0f, 0.0f, 0.0f, 0.0, 1.0, "+X hard right"},
            {-1.0f, 0.0f, 0.0f, 1.0, 0.0, "-X hard left"},
            {0.0f, 0.0f, -1.0f, center, center, "front center"},
            {1.0f, 1.0f, 0.0f, 0.0, std::sqrt(0.5), "elevated +X projection + distance"},
        };
        for (const PosCase & c : cases)
        {
            PannerOracleFixture fixture(StereoConfig());
            fixture.positionX = c.x;
            fixture.positionY = c.y;
            fixture.positionZ = c.z;
            const std::string label = std::string("panner position ") + c.name;
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(512);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(std::fabs(fixture.capturedPeak(0) - c.expectedL) < 4e-3,
                           label + " left channel gain matches EqualPower law");
            fixture.expect(std::fabs(fixture.capturedPeak(1) - c.expectedR) < 4e-3,
                           label + " right channel gain matches EqualPower + distance law");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Distance model laws at source x=2 (distance 2, ref 1, rolloff 1, max 10).
    {
        struct DistCase
        {
            PannerNode::DistanceModel model;
            double expectedGain;
            const char * name;
        };
        const DistCase cases[] = {
            {PannerNode::INVERSE_DISTANCE, 0.5, "inverse"},
            {PannerNode::LINEAR_DISTANCE, 1.0 - 1.0 * (2.0 - 1.0) / (10.0 - 1.0), "linear"},
            {PannerNode::EXPONENTIAL_DISTANCE, 0.5, "exponential"},
        };
        for (const DistCase & c : cases)
        {
            PannerOracleFixture fixture(StereoConfig());
            fixture.positionX = 2.0f;
            fixture.distanceModel = c.model;
            fixture.refDistance = 1.0f;
            fixture.maxDistance = 10.0f;
            fixture.rolloffFactor = 1.0f;
            const std::string label = std::string("panner distance ") + c.name;
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(512);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(std::fabs(fixture.capturedPeak(1) - c.expectedGain) < 4e-3,
                           label + " right channel follows distance model");
            fixture.expect(fixture.capturedPeak(0) < 1e-4, label + " left channel silent");
            auto * panner = fixture.nodeAs<PannerNode>();
            fixture.expect(panner &&
                               std::fabs(panner->distanceGain()->value() - c.expectedGain) < 3e-3,
                           label + " distanceGain readback matches");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // maxDistance clamp: distance 20 clamps to 10 -> inverse gain 1/10.
        PannerOracleFixture clamped(StereoConfig());
        clamped.positionX = 20.0f;
        clamped.distanceModel = PannerNode::INVERSE_DISTANCE;
        clamped.refDistance = 1.0f;
        clamped.maxDistance = 10.0f;
        clamped.rolloffFactor = 1.0f;
        clamped.expect(clamped.setUp(), "max-distance clamp sets up");
        clamped.render(512);
        clamped.expect(std::fabs(clamped.capturedPeak(1) - 0.1) < 2e-3,
                       "distance effect clamps to maxDistance");
        clamped.tearDown();
        totalFailures += clamped.failures();
    }

    // Cone gain: inner unity vs outside outer gain, combined with distance.
    {
        PannerOracleFixture outer(StereoConfig());
        outer.positionX = 2.0f;
        outer.orientationX = 1.0f;  // facing away from listener at origin
        outer.coneInner = 60.0f;
        outer.coneOuter = 120.0f;
        outer.coneOuterGain = 0.25f;
        outer.expect(outer.setUp(), "cone outer fixture sets up");
        outer.render(512);
        outer.expectCapturedFinite("cone outer finite");
        outer.expect(std::fabs(outer.capturedPeak(1) - (0.5 * 0.25)) < 3e-3,
                     "outside cone applies outer gain * distance gain");
        auto * panner = outer.nodeAs<PannerNode>();
        outer.expect(panner && std::fabs(panner->coneGain()->value() - 0.25f) < 2e-2,
                     "coneGain readback matches outer gain");
        outer.tearDown();
        totalFailures += outer.failures();

        PannerOracleFixture inner(StereoConfig());
        inner.positionX = 2.0f;
        inner.orientationX = -1.0f;  // facing listener
        inner.coneInner = 60.0f;
        inner.coneOuter = 120.0f;
        inner.coneOuterGain = 0.25f;
        inner.expect(inner.setUp(), "cone inner fixture sets up");
        inner.render(512);
        inner.expect(std::fabs(inner.capturedPeak(1) - 0.5) < 3e-3,
                     "inside cone preserves distance gain");
        auto * innerPanner = inner.nodeAs<PannerNode>();
        inner.expect(innerPanner && std::fabs(innerPanner->coneGain()->value() - 1.0f) < 0.02f,
                     "inside cone gain readback is 1");
        inner.tearDown();
        totalFailures += inner.failures();
    }

    // Moving source and listener offset: source +X -> -X and listener offset
    // changes relative position/distance.
    {
        PannerOracleFixture moving(StereoConfig());
        moving.positionX = 1.0f;
        moving.expect(moving.setUp(), "moving panner sets up");
        moving.render(512);
        moving.expect(moving.capturedPeak(1) > 0.95 && moving.capturedPeak(0) < 0.01,
                      "moving panner starts hard right");
        moving.resetCapture();
        moving.expect(moving.setParam("positionX", -1.0f, true),
                      "positionX param updated");
        moving.render(48000);
        moving.expectCapturedFinite("moving panner finite");
        double tailL = 0.0, tailR = 0.0;
        const float * ml = moving.captured().channelData(0);
        const float * mr = moving.captured().channelData(1);
        for (int i = 48000 - 256; i < 48000; ++i)
        {
            tailL = std::max(tailL, std::fabs(double(ml[i])));
            tailR = std::max(tailR, std::fabs(double(mr[i])));
        }
        moving.expect(tailL > 0.95 && tailR < 0.05,
                      "moving panner settles hard left L=" + std::to_string(tailL) +
                          " R=" + std::to_string(tailR));
        moving.tearDown();
        totalFailures += moving.failures();

        PannerOracleFixture offset(StereoConfig());
        offset.positionX = -1.0f;
        offset.listenerX = 1.0f;  // relative distance 2, source left
        offset.expect(offset.setUp(), "listener offset sets up");
        offset.render(512);
        offset.expect(std::fabs(offset.capturedPeak(0) - 0.5) < 3e-3,
                      "listener offset gives relative left distance 2 gain 0.5");
        offset.expect(offset.capturedPeak(1) < 1e-4,
                      "listener offset right channel silent");
        offset.tearDown();
        totalFailures += offset.failures();
    }

    // Per-panner listener override: same source/context, independent listener
    // placement changes panning; context listener remains untouched; clearing
    // the override falls back to the context listener.
    {
        PannerOracleFixture contextDefault(StereoConfig());
        contextDefault.positionX = 1.0f;
        contextDefault.expect(contextDefault.setUp(), "context listener fixture sets up");
        contextDefault.render(512);
        contextDefault.expect(contextDefault.capturedPeak(1) > 0.95 &&
                                  contextDefault.capturedPeak(0) < 0.01,
                              "context listener pans +X source right");

        PannerOracleFixture perPanner(StereoConfig());
        perPanner.positionX = 1.0f;
        perPanner.usePerPannerListener = true;
        perPanner.perListenerX = 2.0f;  // source is left of this listener
        perPanner.expect(perPanner.setUp(), "per-panner listener fixture sets up");
        auto * panner = perPanner.nodeAs<PannerNode>();
        perPanner.expect(panner && panner->listener() != nullptr,
                         "per-panner listener getter returns override");
        perPanner.expect(std::fabs(perPanner.context().listener()->positionX()->value()) < 1e-6f,
                         "setting per-panner listener leaves context listener untouched");
        perPanner.render(512);
        perPanner.expect(perPanner.capturedPeak(0) > 0.95 &&
                             perPanner.capturedPeak(1) < 0.01,
                         "per-panner listener places +X source to its left");

        perPanner.resetCapture();
        if (panner)
            panner->setListener(nullptr);
        perPanner.render(48000);
        double fallbackL = 0.0, fallbackR = 0.0;
        const float * fl = perPanner.captured().channelData(0);
        const float * fr = perPanner.captured().channelData(1);
        for (int i = 48000 - 256; i < 48000 && fl && fr; ++i)
        {
            fallbackL = std::max(fallbackL, std::fabs(double(fl[i])));
            fallbackR = std::max(fallbackR, std::fabs(double(fr[i])));
        }
        perPanner.expect(fallbackR > 0.95 && fallbackL < 0.05,
                         "clearing per-panner listener falls back to context listener");

        contextDefault.tearDown();
        perPanner.tearDown();
        totalFailures += contextDefault.failures();
        totalFailures += perPanner.failures();
    }

    // HRTF without loaded database falls back to finite silence; invalid
    // panning model reports an exception without crashing.
    {
        PannerOracleFixture hrtf(StereoConfig());
        hrtf.panningModel = HRTF;
        hrtf.positionX = 1.0f;
        hrtf.expect(hrtf.setUp(), "HRTF-unavailable panner sets up");
        hrtf.render(512);
        hrtf.expectCapturedFinite("HRTF-unavailable output finite");
        hrtf.expectCapturedSilent(1e-7, "HRTF without database safely falls back to silence");
        auto * panner = hrtf.nodeAs<PannerNode>();
        bool threw = false;
        try
        {
            if (panner)
                panner->setPanningModel(static_cast<PanningModel>(99));
        }
        catch (const std::invalid_argument &)
        {
            threw = true;
        }
        hrtf.expect(threw, "invalid panning model throws invalid_argument");
        hrtf.tearDown();
        totalFailures += hrtf.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("panner_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "panner_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
