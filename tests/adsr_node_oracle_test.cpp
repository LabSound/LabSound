// adsr_node_oracle_test.cpp
//
// Independent oracle tests for ADSRNode (ADSR_1_0):
//  - piecewise-linear analytic attack/decay/sustain/release envelope timing
//    and levels with a constant unit source;
//  - attackLevel/sustainLevel laws;
//  - oneShot=false gate-driven hold/release behavior;
//  - closed-gate silence, gate edges/retrigger, extreme timing stability,
//    and finite/bounded output.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/extended/ADSRNode.h"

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

class AdsrOracleFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "ADSR"; }

    void createDefaultInputs(AudioNode &) override
    {
        inputSource = std::make_shared<ConstantSourceNode>(context());
        inputSource->offset()->setValue(1.0f);
        inputSource->offset()->resetSmoothedValue();
        inputSource->start(0.0f);
        connect(inputSource, nodePtr(), 0, 0);

        if (gateDriven)
        {
            gateSource = std::make_shared<ConstantSourceNode>(context());
            gateSource->offset()->setValue(gateStart);
            gateSource->offset()->resetSmoothedValue();
            gateSource->start(0.0f);
            context().connectParam(static_cast<ADSRNode &>(*nodePtr()).gate(),
                                   gateSource, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & adsr = static_cast<ADSRNode &>(node);
        adsr.set(attackTime, attackLevel, decayTime, sustainTime, sustainLevel, releaseTime);
        adsr.oneShot()->setBool(oneShot);
        if (!gateDriven)
        {
            adsr.gate()->setValue(staticGate);
            adsr.gate()->resetSmoothedValue();
        }
    }

    void teardownGraph() override
    {
        inputSource.reset();
        gateSource.reset();
    }

    float attackTime = 0.01f;
    float attackLevel = 1.0f;
    float decayTime = 0.02f;
    float sustainTime = 0.03f;
    float sustainLevel = 0.5f;
    float releaseTime = 0.02f;
    bool oneShot = true;
    bool gateDriven = false;
    float staticGate = 1.0f;
    float gateStart = 1.0f;
    std::shared_ptr<ConstantSourceNode> inputSource;
    std::shared_ptr<ConstantSourceNode> gateSource;
};

double SampleAt(const CapturedAudio & audio, int frame)
{
    return double(audio.sample(0, frame));
}

} // namespace

int main()
{
    int totalFailures = 0;
    const int sr = 48000;

    // Analytic piecewise-linear envelope with unit source.
    // attack 480, decay 960, sustain 1440, release 960 samples.
    {
        AdsrOracleFixture fixture;
        fixture.attackTime = 0.01f;
        fixture.attackLevel = 1.0f;
        fixture.decayTime = 0.02f;
        fixture.sustainTime = 0.03f;
        fixture.sustainLevel = 0.5f;
        fixture.releaseTime = 0.02f;
        fixture.oneShot = true;
        fixture.staticGate = 1.0f;
        fixture.expect(fixture.setUp(), "ADSR analytic fixture sets up");
        fixture.render(4500);
        fixture.expectCapturedFinite("ADSR analytic finite");
        fixture.expect(SampleAt(fixture.captured(), 0) < 0.02,
                       "envelope starts near zero");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 240) - 0.5) < 0.03,
                       "attack midpoint ~0.5");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 480) - 1.0) < 0.03,
                       "attack reaches attackLevel at 10 ms");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 960) - 0.75) < 0.04,
                       "decay midpoint ~0.75");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 1440) - 0.5) < 0.03,
                       "decay reaches sustainLevel");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 2140) - 0.5) < 0.02,
                       "sustain holds at sustainLevel");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 3360) - 0.25) < 0.04,
                       "release midpoint ~0.25");
        fixture.expect(fixture.capturedPeak(0) <= 1.02, "envelope bounded by attackLevel");
        double tail = 0.0;
        for (int i = 4100; i < 4500; ++i)
            tail = std::max(tail, std::fabs(SampleAt(fixture.captured(), i)));
        fixture.expect(tail < 1e-3, "release ends near silence");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // attackLevel and sustainLevel laws.
    {
        AdsrOracleFixture fixture;
        fixture.attackTime = 0.01f;
        fixture.attackLevel = 0.8f;
        fixture.decayTime = 0.01f;
        fixture.sustainTime = 0.02f;
        fixture.sustainLevel = 0.25f;
        fixture.releaseTime = 0.01f;
        fixture.expect(fixture.setUp(), "ADSR level fixture sets up");
        fixture.render(4000);
        fixture.expectCapturedFinite("ADSR level finite");
        fixture.expect(std::fabs(fixture.capturedPeak(0) - 0.8) < 0.04,
                       "peak follows attackLevel 0.8");
        // plateau lies after attack(480)+decay(480), around 1100-1300.
        for (int frame : {1100, 1200, 1300})
            fixture.expect(std::fabs(SampleAt(fixture.captured(), frame) - 0.25) < 0.03,
                           "sustain plateau follows sustainLevel 0.25");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // oneShot=false gate-driven envelope: holds sustain until gate closes,
    // then releases to silence.
    {
        AdsrOracleFixture fixture;
        fixture.attackTime = 0.005f;
        fixture.attackLevel = 1.0f;
        fixture.decayTime = 0.005f;
        fixture.sustainTime = 0.001f;
        fixture.sustainLevel = 0.5f;
        fixture.releaseTime = 0.01f;
        fixture.oneShot = false;
        fixture.gateDriven = true;
        fixture.gateStart = 1.0f;
        fixture.expect(fixture.setUp(), "ADSR gate-driven fixture sets up");
        fixture.render(4000);
        fixture.expectCapturedFinite("ADSR gate-driven finite");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 1500) - 0.5) < 0.03,
                       "oneShot=false holds sustain while gate high");
        fixture.expect(std::fabs(fixture.capturedPeak(0) - 1.0) < 0.04,
                       "gate-driven attack reaches attackLevel");

        if (fixture.gateSource)
        {
            fixture.gateSource->offset()->setValue(0.0f);
            fixture.gateSource->offset()->resetSmoothedValue();
        }
        fixture.resetCapture();
        fixture.render(2000);
        fixture.expectCapturedFinite("ADSR gate release finite");
        fixture.expect(std::fabs(SampleAt(fixture.captured(), 240) - 0.25) < 0.05,
                       "gate release midpoint ~0.25");
        double tail = 0.0;
        for (int i = 1400; i < 2000; ++i)
            tail = std::max(tail, std::fabs(SampleAt(fixture.captured(), i)));
        fixture.expect(tail < 1e-3, "gate release settles to silence");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Closed-gate silence then opening gate; retrigger edge behavior.
    {
        AdsrOracleFixture closed;
        closed.staticGate = 0.0f;
        closed.expect(closed.setUp(), "ADSR closed fixture sets up");
        closed.render(512);
        closed.expectCapturedFinite("closed ADSR finite");
        closed.expectCapturedSilent(1e-7, "closed gate silences output");
        auto * adsr = closed.nodeAs<ADSRNode>();
        if (adsr)
        {
            adsr->gate()->setValue(1.0f);
            adsr->gate()->resetSmoothedValue();
        }
        closed.resetCapture();
        closed.render(1000);
        closed.expectCapturedFinite("opened ADSR finite");
        closed.expectCapturedAudible(1e-3, "opening gate produces envelope");
        closed.tearDown();
        totalFailures += closed.failures();

        AdsrOracleFixture retrigger;
        retrigger.attackTime = 0.005f;
        retrigger.decayTime = 0.005f;
        retrigger.sustainTime = 0.01f;
        retrigger.releaseTime = 0.005f;
        retrigger.oneShot = false;
        retrigger.gateDriven = true;
        retrigger.gateStart = 1.0f;
        retrigger.expect(retrigger.setUp(), "ADSR retrigger fixture sets up");
        retrigger.render(800);
        if (retrigger.gateSource)
        {
            retrigger.gateSource->offset()->setValue(0.0f);
            retrigger.gateSource->offset()->resetSmoothedValue();
        }
        retrigger.render(300);
        if (retrigger.gateSource)
        {
            retrigger.gateSource->offset()->setValue(1.0f);
            retrigger.gateSource->offset()->resetSmoothedValue();
        }
        retrigger.resetCapture();
        retrigger.render(1200);
        retrigger.expectCapturedFinite("retriggered ADSR finite");
        retrigger.expectCapturedAudible(1e-3, "retriggered ADSR audible");
        retrigger.expect(retrigger.capturedPeak(0) <= 1.02, "retrigger bounded");
        retrigger.tearDown();
        totalFailures += retrigger.failures();
    }

    // Extreme timing/level values remain finite and bounded.
    {
        const float zeroTimes[] = {0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        AdsrOracleFixture extreme;
        extreme.attackTime = zeroTimes[0];
        extreme.attackLevel = zeroTimes[4];
        extreme.decayTime = zeroTimes[1];
        extreme.sustainTime = zeroTimes[2];
        extreme.sustainLevel = zeroTimes[4];
        extreme.releaseTime = zeroTimes[5];
        extreme.expect(extreme.setUp(), "zero-time ADSR sets up");
        extreme.render(512);
        extreme.expectCapturedFinite("zero-time ADSR finite");
        extreme.expect(extreme.capturedPeak(0) <= 1.02, "zero-time ADSR bounded");
        extreme.tearDown();
        totalFailures += extreme.failures();

        AdsrOracleFixture slow;
        slow.attackTime = 100.0f;
        slow.attackLevel = 1.0f;
        slow.decayTime = 100.0f;
        slow.sustainTime = 100.0f;
        slow.sustainLevel = 0.5f;
        slow.releaseTime = 100.0f;
        slow.expect(slow.setUp(), "slow ADSR sets up");
        slow.render(512);
        slow.expectCapturedFinite("slow ADSR finite");
        slow.expectCapturedAudible(1e-4, "slow ADSR begins attack");
        slow.expect(slow.capturedPeak(0) <= 1.02, "slow ADSR bounded");
        slow.tearDown();
        totalFailures += slow.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("adsr_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "adsr_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
