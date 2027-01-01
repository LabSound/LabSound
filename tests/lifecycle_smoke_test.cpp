// lifecycle_smoke_test.cpp
//
// Fixture lifecycle smoke coverage:
//  - repeated context create -> graph build -> render -> stop -> restart ->
//    destroy loops, with deterministic output and no stale audio;
//  - stop/restart silence and teardown cleanliness;
//  - HRTF database loader create/destroy/recreate across contexts and sample
//    rates;
//  - missing-asset failure teardown and recovery;
//  - modest repeat-count memory-growth guard.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif

using namespace lab;
using namespace lab::testing;

namespace
{

class OscillatorLifecycleFixture : public NodeTestFixture
{
public:
    explicit OscillatorLifecycleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(SINE);
        osc.frequency()->setValue(440.0f);
        osc.frequency()->resetSmoothedValue();
        osc.amplitude()->setValue(0.5f);
        osc.amplitude()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (startOnBuild)
            static_cast<OscillatorNode &>(node).start(0.0f);
    }

    bool startOnBuild = true;
};

size_t MaxRssBytes()
{
#if defined(__APPLE__) || defined(__linux__)
    struct rusage usage { };
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0;
#if defined(__APPLE__)
    return static_cast<size_t>(usage.ru_maxrss);
#else
    return static_cast<size_t>(usage.ru_maxrss) * 1024u;
#endif
#else
    return 0;
#endif
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Stop/restart/teardown leaves no stale audio and restart is deterministic.
    {
        OscillatorLifecycleFixture fixture;
        fixture.expect(fixture.setUp(), "lifecycle fixture sets up: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedAudible(1e-3, "initial render is audible");
        std::unique_ptr<AudioBus> firstAudio = fixture.captureAsBus();
        fixture.expect(firstAudio != nullptr, "initial capture converts to AudioBus");

        fixture.resetCapture();
        fixture.startOnBuild = false;
        fixture.expect(fixture.restart(), "restart without scenario: " + fixture.error());
        fixture.render(512);
        fixture.expectCapturedFrames(512, "silent restart frames");
        fixture.expectCapturedFinite("silent restart finite");
        fixture.expectCapturedSilent(1e-7, "restart leaves no stale audio");
        fixture.expect(!fixture.capturedAudible(1e-4), "restarted unstarted graph is inaudible");

        fixture.startOnBuild = true;
        fixture.expect(fixture.restart(), "restart with scenario: " + fixture.error());
        fixture.render(1024);
        fixture.expectCapturedAudible(1e-3, "restarted audible graph");
        if (firstAudio)
        {
            const AudioDiffMetrics m = fixture.diffAgainst(*firstAudio, 1e-6, 1024);
            fixture.expect(m.formatMatch && m.sampleAccurate,
                           "restart renders deterministically with no stale samples");
        }

        auto * osc = fixture.nodeAs<OscillatorNode>();
        fixture.expect(osc != nullptr, "restarted node is an oscillator");
        if (osc)
        {
            fixture.resetCapture();
            osc->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedSilent(1e-7, "stop silences without stale audio");
        }

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "teardown releases context");
        fixture.expect(fixture.failures() == 0, "restart/stop lifecycle checks pass");
        totalFailures += fixture.failures();
    }

    // Repeated context create -> graph -> render -> stop -> restart -> destroy
    // loops; deterministic output and a generous RSS growth guard.
    {
        constexpr int kLoopIterations = 12;
        constexpr int kWarmupIterations = 2;
        std::unique_ptr<AudioBus> reference;
        size_t baselineRss = 0;
        int loopFailures = 0;

        for (int i = 0; i < kWarmupIterations + kLoopIterations; ++i)
        {
            OscillatorLifecycleFixture fixture;
            if (!fixture.setUp())
            {
                std::fprintf(stderr, "FAIL: loop %d setUp failed: %s\n", i, fixture.error().c_str());
                ++loopFailures;
                continue;
            }

            fixture.render(512);
            fixture.expectCapturedFrames(512, "loop initial frames");
            fixture.expectCapturedFinite("loop initial finite");
            fixture.expectCapturedAudible(1e-3, "loop initial audible");
            if (!reference)
                reference = fixture.captureAsBus();
            else
            {
                const AudioDiffMetrics m = fixture.diffAgainst(*reference, 1e-6, 1024);
                fixture.expect(m.formatMatch && m.sampleAccurate,
                               "repeated context render matches reference");
            }

            auto * osc = fixture.nodeAs<OscillatorNode>();
            fixture.expect(osc != nullptr, "loop node is oscillator");
            if (osc)
            {
                fixture.resetCapture();
                osc->stop(0.0f);
                fixture.render(256);
                fixture.expectCapturedSilent(1e-7, "loop stop leaves silence");
            }

            fixture.resetCapture();
            fixture.expect(fixture.restart(), "loop restart: " + fixture.error());
            fixture.render(512);
            fixture.expectCapturedAudible(1e-3, "loop restart audible");

            fixture.tearDown();
            fixture.expect(!fixture.isSetUp(), "loop teardown releases context");
            fixture.expect(fixture.failures() == 0, "loop fixture has no failures");
            loopFailures += fixture.failures();

            if (i == kWarmupIterations - 1)
                baselineRss = MaxRssBytes();
        }

        const size_t afterRss = MaxRssBytes();
        if (baselineRss > 0 && afterRss > baselineRss)
        {
            const size_t growth = afterRss - baselineRss;
            const size_t budget = 64u * 1024u * 1024u;
            if (growth > budget)
            {
                std::fprintf(stderr, "FAIL: RSS grew by %zu bytes across %d iterations\n",
                             growth, kLoopIterations);
                ++loopFailures;
            }
        }

        totalFailures += loopFailures;
    }

    // HRTF loader lifecycle: missing asset fails cleanly and tears down;
    // create -> load -> render -> destroy -> recreate succeeds repeatedly and
    // across sample rates.
    {
        const std::string hrtfDir = LABSOUND_TEST_HRTF_DIR;
        const std::string missingPath = hrtfDir + "/definitely_missing";

        // Missing-asset failure teardown, then fresh-context recovery.
        {
            NodeFixtureConfig config;
            config.sampleRate = 44100.0f;
            OscillatorLifecycleFixture fixture(config);
            fixture.expect(fixture.setUp(), "missing-HRTF fixture sets up: " + fixture.error());
            fixture.expect(!fixture.context().loadHrtfDatabase(missingPath),
                           "missing HRTF directory fails cleanly");
            fixture.render(256);
            fixture.expectCapturedFinite("graph survives failed HRTF load");
            fixture.tearDown();
            fixture.expect(!fixture.isSetUp(), "failed HRTF context tears down cleanly");
            fixture.expect(fixture.contextPtr() == nullptr, "failed HRTF context is released");

            fixture.expect(fixture.setUp(), "recovery fixture sets up: " + fixture.error());
            fixture.expect(fixture.context().loadHrtfDatabase(hrtfDir),
                           "valid HRTF directory loads after failure");
            fixture.expect(fixture.context().hrtfDatabaseLoader() != nullptr,
                           "recovery context owns an HRTF loader");
            fixture.render(256);
            fixture.expectCapturedFinite("HRTF-loaded graph renders finite");
            fixture.expectCapturedAudible(1e-3, "HRTF-loaded graph renders audible");
            fixture.tearDown();
            fixture.expect(!fixture.isSetUp(), "HRTF context tears down cleanly");
            fixture.expect(fixture.failures() == 0, "missing/valid HRTF lifecycle passes");
            totalFailures += fixture.failures();
        }

        // Recreate at the same sample rate (destroy must clear the process-wide
        // loader pointer safely), then recreate at a different sample rate.
        const float sampleRates[] = {44100.0f, 44100.0f, 48000.0f};
        for (float sampleRate : sampleRates)
        {
            NodeFixtureConfig config;
            config.sampleRate = sampleRate;
            OscillatorLifecycleFixture fixture(config);
            fixture.expect(fixture.setUp(), "HRTF recreate fixture sets up: " + fixture.error());
            fixture.expect(fixture.context().sampleRate() == sampleRate,
                           "fixture context reports configured sample rate");
            fixture.expect(fixture.context().loadHrtfDatabase(hrtfDir),
                           "HRTF database loads on create/recreate");
            fixture.expect(fixture.context().hrtfDatabaseLoader() != nullptr,
                           "recreated context owns an HRTF loader");
            fixture.render(256);
            fixture.expectCapturedFinite("HRTF recreate render finite");
            fixture.expectCapturedAudible(1e-3, "HRTF recreate render audible");
            fixture.tearDown();
            fixture.expect(!fixture.isSetUp(), "HRTF recreate context tears down");
            fixture.expect(fixture.failures() == 0, "HRTF recreate checks pass");
            totalFailures += fixture.failures();
        }
    }

    if (totalFailures == 0)
    {
        std::printf("lifecycle_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "lifecycle_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
