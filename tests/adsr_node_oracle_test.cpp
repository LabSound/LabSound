// adsr_node_oracle_test.cpp
//
// Independent oracle tests for ADSRNode (ADSR_1_0):
//  - piecewise-linear analytic attack/decay/sustain/release envelope timing
//    and levels with a constant unit source;
//  - attackLevel/sustainLevel laws;
//  - oneShot=false gate-driven hold/release behavior;
//  - explicit ADSRState tracking, finished() completion semantics, reset(),
//    closed-gate silence, gate edges/retrigger, and arithmetic edge cases
//    (zero/negative/non-finite times and levels, zero-level attack);
//  - finite/bounded output across extreme timing configurations.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/extended/ADSRNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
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

bool IsFinished(AdsrOracleFixture & fixture)
{
    if (!fixture.node())
        return true;
    ContextRenderLock lock(&fixture.context(), "adsr finished check");
    return static_cast<ADSRNode *>(fixture.node())->finished(lock);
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

    // Explicit state tracking and finished() lifecycle for an auto-release
    // one-shot envelope: IDLE -> ATTACK -> DECAY -> SUSTAIN -> RELEASE -> IDLE.
    {
        AdsrOracleFixture fixture;
        fixture.attackTime = 0.01f;     // 480 samples
        fixture.attackLevel = 1.0f;
        fixture.decayTime = 0.02f;      // 960 samples
        fixture.sustainTime = 0.03f;    // 1440 samples
        fixture.sustainLevel = 0.5f;
        fixture.releaseTime = 0.02f;    // 960 samples
        fixture.oneShot = true;
        fixture.staticGate = 1.0f;
        fixture.expect(fixture.setUp(), "ADSR state fixture sets up");
        auto * adsr = fixture.nodeAs<ADSRNode>();
        fixture.expect(adsr != nullptr, "ADSR state node exists");
        if (adsr)
        {
            fixture.expect(adsr->state() == ADSRState::IDLE,
                           "ADSR starts in IDLE state");
            fixture.expect(IsFinished(fixture),
                           "initial idle envelope reports finished");
        }

        fixture.render(100);
        if (adsr)
        {
            fixture.expect(adsr->state() == ADSRState::ATTACK,
                           "gate rise enters ATTACK state");
            fixture.expect(!IsFinished(fixture),
                           "active ATTACK envelope is not finished");
        }

        fixture.render(400);    // total 500: past 480-sample attack, in decay
        if (adsr)
        {
            fixture.expect(adsr->state() == ADSRState::DECAY,
                           "attack completion enters DECAY state");
            fixture.expect(!IsFinished(fixture),
                           "active DECAY envelope is not finished");
        }

        fixture.render(1000);   // total 1500: past 1440-sample attack+decay
        if (adsr)
        {
            fixture.expect(adsr->state() == ADSRState::SUSTAIN,
                           "decay completion enters SUSTAIN state");
            fixture.expect(!IsFinished(fixture),
                           "timed SUSTAIN envelope is not finished");
        }

        fixture.render(1400);   // total 2900: sustain elapsed, in release
        if (adsr)
        {
            fixture.expect(adsr->state() == ADSRState::RELEASE,
                           "sustain elapse enters RELEASE state");
            fixture.expect(!IsFinished(fixture),
                           "active RELEASE envelope is not finished");
        }

        fixture.render(1000);   // total 3900: past release completion
        if (adsr)
        {
            fixture.expect(adsr->state() == ADSRState::IDLE,
                           "release completion returns to IDLE state");
            fixture.expect(IsFinished(fixture),
                           "finished() is true after release completion");
            fixture.expect(SampleAt(fixture.captured(), 3899) == 0.0,
                           "released envelope holds zero");
        }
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
        auto * adsr = fixture.nodeAs<ADSRNode>();
        fixture.expect(adsr && adsr->state() == ADSRState::SUSTAIN,
                       "gate-held envelope stays in SUSTAIN state");
        fixture.expect(!IsFinished(fixture),
                       "gate-held sustain is not finished");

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
        fixture.expect(adsr && adsr->state() == ADSRState::IDLE,
                       "gate release completion enters IDLE state");
        fixture.expect(IsFinished(fixture),
                       "gate release completion reports finished");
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
        auto * retriggerNode = retrigger.nodeAs<ADSRNode>();
        retrigger.expect(retriggerNode && retriggerNode->state() == ADSRState::SUSTAIN,
                         "retrigger fixture reaches SUSTAIN");
        if (retrigger.gateSource)
        {
            retrigger.gateSource->offset()->setValue(0.0f);
            retrigger.gateSource->offset()->resetSmoothedValue();
        }
        retrigger.render(100);
        retrigger.expect(retriggerNode && retriggerNode->state() == ADSRState::RELEASE,
                         "gate fall during sustain enters RELEASE");
        retrigger.expect(!IsFinished(retrigger), "active release is not finished");
        if (retrigger.gateSource)
        {
            retrigger.gateSource->offset()->setValue(1.0f);
            retrigger.gateSource->offset()->resetSmoothedValue();
        }
        retrigger.resetCapture();
        retrigger.render(1);
        retrigger.expect(retriggerNode && retriggerNode->state() == ADSRState::ATTACK,
                         "gate rise during release retriggers ATTACK");
        retrigger.expect(!IsFinished(retrigger), "retriggered envelope is not finished");
        retrigger.expectCapturedAudible(1e-3, "retrigger output resumes without a zero gap");
        retrigger.render(1200);
        retrigger.expectCapturedFinite("retriggered ADSR finite");
        retrigger.expectCapturedAudible(1e-3, "retriggered ADSR audible");
        retrigger.expect(retrigger.capturedPeak(0) <= 1.02, "retrigger bounded");
        retrigger.expect(retriggerNode && retriggerNode->state() == ADSRState::SUSTAIN,
                         "retrigger settles back into SUSTAIN");
        retrigger.tearDown();
        totalFailures += retrigger.failures();
    }

    // reset() clears both gate and state/finished tracking.
    {
        AdsrOracleFixture fixture;
        fixture.attackTime = 0.05f;
        fixture.decayTime = 0.05f;
        fixture.sustainTime = 0.05f;
        fixture.releaseTime = 0.05f;
        fixture.oneShot = true;
        fixture.staticGate = 1.0f;
        fixture.expect(fixture.setUp(), "ADSR reset fixture sets up");
        fixture.render(128);
        auto * adsr = fixture.nodeAs<ADSRNode>();
        fixture.expect(adsr && adsr->state() == ADSRState::ATTACK,
                       "reset fixture enters ATTACK");
        if (adsr)
        {
            ContextRenderLock lock(&fixture.context(), "adsr reset");
            adsr->reset(lock);
        }
        fixture.expect(adsr && adsr->state() == ADSRState::IDLE,
                       "reset() returns envelope to IDLE");
        fixture.expect(IsFinished(fixture), "reset() reports finished");
        fixture.expect(adsr && adsr->gate()->value() == 0.0f,
                       "reset() closes gate");
        fixture.resetCapture();
        fixture.render(128);
        fixture.expectCapturedFinite("post-reset ADSR finite");
        fixture.expectCapturedSilent(1e-7, "post-reset ADSR silent");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Arithmetic edge cases: zero, negative, and non-finite settings must not
    // produce NaN/Inf or leave the envelope stuck in a non-idle state.
    {
        AdsrOracleFixture zeroAttackLevel;
        zeroAttackLevel.attackTime = 0.01f;
        zeroAttackLevel.attackLevel = 0.0f;
        zeroAttackLevel.decayTime = 0.01f;
        zeroAttackLevel.sustainTime = 0.01f;
        zeroAttackLevel.sustainLevel = 0.5f;
        zeroAttackLevel.releaseTime = 0.01f;
        zeroAttackLevel.expect(zeroAttackLevel.setUp(), "zero attackLevel fixture sets up");
        zeroAttackLevel.render(3000);
        zeroAttackLevel.expectCapturedFinite("zero attackLevel finite");
        zeroAttackLevel.expect(zeroAttackLevel.capturedPeak(0) <= 1.02,
                               "zero attackLevel bounded");
        auto * zeroNode = zeroAttackLevel.nodeAs<ADSRNode>();
        zeroAttackLevel.expect(zeroNode && zeroNode->state() == ADSRState::IDLE,
                               "zero attackLevel completes to IDLE");
        zeroAttackLevel.expect(IsFinished(zeroAttackLevel),
                               "zero attackLevel reports finished");
        zeroAttackLevel.tearDown();
        totalFailures += zeroAttackLevel.failures();

        AdsrOracleFixture negativeTimes;
        negativeTimes.attackTime = -1.0f;
        negativeTimes.attackLevel = 1.0f;
        negativeTimes.decayTime = -1.0f;
        negativeTimes.sustainTime = -1.0f;
        negativeTimes.sustainLevel = 0.5f;
        negativeTimes.releaseTime = -1.0f;
        negativeTimes.oneShot = true;
        negativeTimes.staticGate = 1.0f;
        negativeTimes.expect(negativeTimes.setUp(), "negative-time fixture sets up");
        negativeTimes.render(512);
        negativeTimes.expectCapturedFinite("negative-time ADSR finite");
        negativeTimes.expect(negativeTimes.capturedPeak(0) <= 1.02,
                             "negative-time ADSR bounded");
        auto * negativeNode = negativeTimes.nodeAs<ADSRNode>();
        negativeTimes.expect(negativeNode && negativeNode->state() == ADSRState::IDLE,
                             "negative-time ADSR completes to IDLE");
        negativeTimes.expect(IsFinished(negativeTimes),
                             "negative-time ADSR reports finished");
        negativeTimes.tearDown();
        totalFailures += negativeTimes.failures();

        AdsrOracleFixture nonFiniteSettings;
        nonFiniteSettings.attackTime = std::numeric_limits<float>::quiet_NaN();
        nonFiniteSettings.attackLevel = std::numeric_limits<float>::infinity();
        nonFiniteSettings.decayTime = std::numeric_limits<float>::infinity();
        nonFiniteSettings.sustainTime = std::numeric_limits<float>::quiet_NaN();
        nonFiniteSettings.sustainLevel = std::numeric_limits<float>::infinity();
        nonFiniteSettings.releaseTime = -std::numeric_limits<float>::infinity();
        nonFiniteSettings.oneShot = true;
        nonFiniteSettings.staticGate = 1.0f;
        nonFiniteSettings.expect(nonFiniteSettings.setUp(), "non-finite settings fixture sets up");
        nonFiniteSettings.render(512);
        nonFiniteSettings.expectCapturedFinite("non-finite ADSR settings finite");
        nonFiniteSettings.expect(nonFiniteSettings.capturedPeak(0) <= 1.02,
                                 "non-finite ADSR settings bounded");
        auto * nonFiniteNode = nonFiniteSettings.nodeAs<ADSRNode>();
        nonFiniteSettings.expect(nonFiniteNode && nonFiniteNode->state() == ADSRState::IDLE,
                                 "non-finite ADSR settings complete to IDLE");
        nonFiniteSettings.expect(IsFinished(nonFiniteSettings),
                                 "non-finite ADSR settings report finished");
        nonFiniteSettings.tearDown();
        totalFailures += nonFiniteSettings.failures();

        AdsrOracleFixture zeroRelease;
        zeroRelease.attackTime = 0.005f;
        zeroRelease.decayTime = 0.005f;
        zeroRelease.sustainTime = 0.02f;
        zeroRelease.sustainLevel = 0.5f;
        zeroRelease.releaseTime = 0.0f;
        zeroRelease.oneShot = false;
        zeroRelease.gateDriven = true;
        zeroRelease.gateStart = 1.0f;
        zeroRelease.expect(zeroRelease.setUp(), "zero-release fixture sets up");
        zeroRelease.render(1000);
        if (zeroRelease.gateSource)
        {
            zeroRelease.gateSource->offset()->setValue(0.0f);
            zeroRelease.gateSource->offset()->resetSmoothedValue();
        }
        zeroRelease.resetCapture();
        zeroRelease.render(2);
        zeroRelease.expectCapturedFinite("zero-release ADSR finite");
        auto * zeroReleaseNode = zeroRelease.nodeAs<ADSRNode>();
        zeroRelease.expect(zeroReleaseNode && zeroReleaseNode->state() == ADSRState::IDLE,
                           "zero-release completes to IDLE immediately");
        zeroRelease.expect(IsFinished(zeroRelease), "zero-release reports finished");
        zeroRelease.expect(std::fabs(SampleAt(zeroRelease.captured(), 1)) <= 1e-7,
                           "zero-release reaches silence");
        zeroRelease.tearDown();
        totalFailures += zeroRelease.failures();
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
        auto * extremeNode = extreme.nodeAs<ADSRNode>();
        extreme.expect(extremeNode && extremeNode->state() == ADSRState::IDLE,
                       "zero-time ADSR completes to IDLE");
        extreme.expect(IsFinished(extreme), "zero-time ADSR reports finished");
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
        auto * slowNode = slow.nodeAs<ADSRNode>();
        slow.expect(slowNode && slowNode->state() == ADSRState::ATTACK,
                    "slow ADSR remains in ATTACK state");
        slow.expect(!IsFinished(slow), "slow ADSR is not finished");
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
