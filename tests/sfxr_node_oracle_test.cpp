// sfxr_node_oracle_test.cpp
//
// Baseline-characterization tests for SfxrNode (SFXR_1_0).
//
// SFXR is an ad hoc "fantasy" sound-effect generator ported from DrPetter's
// sfxr/jsFXr. It is not a Web Audio node with a textbook contract: it has its
// own fixed 44.1 kHz-style envelope/frequency units, parameter quirks (for
// example p^2 envelope lengths, an always-on leaky highpass even at cutoff 0,
// and read-after-write phaser doubling at offset 0), and libc rand()-based
// presets/noise. Per project decision, current implementation behavior is
// adopted as the documented baseline contract and locked with characterization
// tests. Random/noise cases are checked only for documented invariants and
// bounds, never exact golden samples.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/SfxrNode.h"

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

class SfxrBaselineFixture : public NodeTestFixture
{
public:
    explicit SfxrBaselineFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "SFXR"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & sfxr = static_cast<SfxrNode &>(node);
        if (applyPreset)
            sfxr.preset()->setEnumeration(presetIndex);
        if (!waveTypeName.empty())
        {
            const int wave = sfxr.waveType()->enumFromName(waveTypeName.c_str());
            if (wave >= 0)
                sfxr.waveType()->setEnumeration(wave);
        }
        if (beforeStart)
            beforeStart(sfxr);
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<SfxrNode &>(node).start(startTime);
    }

    bool applyPreset = true;
    int presetIndex = 0;
    std::string waveTypeName;
    bool autoStart = true;
    float startTime = 0.0f;
    std::function<void(SfxrNode &)> beforeStart;
};

void SetParam(const std::shared_ptr<AudioParam> & param, float value)
{
    param->setValue(value);
    param->resetSmoothedValue();
}

int FirstNonzero(const CapturedAudio & audio, double eps = 1e-9)
{
    const float * data = audio.channelData(0);
    for (int i = 0; i < audio.frames && data; ++i)
        if (std::fabs(double(data[i])) > eps)
            return i;
    return -1;
}

int LastNonzero(const CapturedAudio & audio, double eps = 1e-9)
{
    const float * data = audio.channelData(0);
    if (!data)
        return -1;
    for (int i = audio.frames - 1; i >= 0; --i)
        if (std::fabs(double(data[i])) > eps)
            return i;
    return -1;
}

double PeakInRange(const CapturedAudio & audio, int begin, int end)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    const float * data = audio.channelData(0);
    double peak = 0.0;
    for (int i = start; i < stop && data; ++i)
        peak = std::max(peak, double(std::fabs(data[i])));
    return peak;
}

int SignChanges(const CapturedAudio & audio, int begin = 0, int end = -1, double eps = 1e-9)
{
    if (end < 0 || end > audio.frames)
        end = audio.frames;
    const float * data = audio.channelData(0);
    if (!data)
        return 0;
    int changes = 0;
    int previousSign = 0;
    for (int i = std::max(0, begin); i < end; ++i)
    {
        const double v = data[i];
        if (std::fabs(v) <= eps)
            continue;
        const int sign = v > 0.0 ? 1 : -1;
        if (previousSign != 0 && sign != previousSign)
            ++changes;
        previousSign = sign;
    }
    return changes;
}

int CountPositive(const CapturedAudio & audio, int begin, int end, double eps = 1e-9)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    const float * data = audio.channelData(0);
    int count = 0;
    for (int i = start; i < stop && data; ++i)
        if (data[i] > eps)
            ++count;
    return count;
}

int CountNonzero(const CapturedAudio & audio, double eps = 1e-9)
{
    const float * data = audio.channelData(0);
    int count = 0;
    for (int i = 0; i < audio.frames && data; ++i)
        if (std::fabs(double(data[i])) > eps)
            ++count;
    return count;
}

int CountNaN(const CapturedAudio & audio)
{
    const float * data = audio.channelData(0);
    int count = 0;
    for (int i = 0; i < audio.frames && data; ++i)
        if (std::isnan(data[i]))
            ++count;
    return count;
}

std::vector<float> CopyChannel(const CapturedAudio & audio)
{
    const float * data = audio.channelData(0);
    if (!data)
        return {};
    return std::vector<float>(data, data + audio.frames);
}

double MaxDiff(const std::vector<float> & a, const CapturedAudio & b, int frames = -1)
{
    const int count = std::min(frames < 0 ? static_cast<int>(a.size()) : frames, b.frames);
    const float * data = b.channelData(0);
    double maxDiff = 0.0;
    for (int i = 0; i < count && data; ++i)
        maxDiff = std::max(maxDiff, double(std::fabs(a[static_cast<size_t>(i)] - data[i])));
    return maxDiff;
}

double MaxDiff(const std::vector<float> & a, const std::vector<float> & b)
{
    const int count = std::min(a.size(), b.size());
    double maxDiff = 0.0;
    for (int i = 0; i < count; ++i)
        maxDiff = std::max(maxDiff, double(std::fabs(a[static_cast<size_t>(i)] - b[static_cast<size_t>(i)])));
    return maxDiff;
}

bool SfxrHasZeroLengthEnvelope(const SfxrNode & sfxr)
{
    const auto zeroLength = [](float p) { return p * p * 100000.0f < 1.0f; };
    return zeroLength(sfxr.sustainTime()->value()) ||
           zeroLength(sfxr.decayTime()->value());
}

// Presets/mutate/randomize use process-global libc rand(), whose sequence is
// platform-dependent. If a random draw yields a zero-length sustain or decay
// envelope, SFXR's documented zero-envelope quirk can emit NaN transition
// frames; allow that documented quirk while still requiring finite-safe,
// clamped output otherwise.
void ExpectRandomSfxrOutput(SfxrBaselineFixture & fixture, const std::string & label,
                            bool expectAudible = true)
{
    const AudioMetrics m = fixture.capturedMetrics();
    auto * sfxr = fixture.nodeAs<SfxrNode>();
    const bool zeroEnvelope = sfxr && SfxrHasZeroLengthEnvelope(*sfxr);
    if (zeroEnvelope)
    {
        fixture.expect(!m.hasInf,
                       label + " has no Inf (NaN transition allowed for zero envelope)");
        fixture.expect(m.allFinite || m.hasNaN,
                       label + " finite or documented zero-envelope NaN");
    }
    else
    {
        fixture.expect(m.allFinite && !m.hasNaN && !m.hasInf, label + " finite");
    }
    fixture.expect(m.peak <= 1.0, label + " bounded/clamped");
    if (expectAudible)
        fixture.expect(m.peak > 1e-3, label + " audible");
}

} // namespace

int main()
{
    int totalFailures = 0;

    // ---------------------------------------------------------------------
    // Metadata, parameter defaults/ranges, enum names, and unit helpers.
    // ---------------------------------------------------------------------
    {
        SfxrBaselineFixture fixture;
        fixture.autoStart = false;
        fixture.applyPreset = false;
        fixture.expect(fixture.setUp(), "sfxr metadata fixture sets up: " + fixture.error());
        auto * sfxr = fixture.nodeAs<SfxrNode>();
        fixture.expect(sfxr != nullptr, "constructed node is SfxrNode");
        if (sfxr)
        {
            fixture.expect(std::string(sfxr->name()) == "SFXR", "node name is SFXR");
            fixture.expect(sfxr->numberOfInputs() == 0, "SFXR has no inputs");
            fixture.expect(sfxr->numberOfOutputs() == 1, "SFXR has one output");

            auto preset = sfxr->preset();
            auto wave = sfxr->waveType();
            fixture.expect(preset && preset->name() == "preset", "preset setting exists");
            fixture.expect(wave && wave->name() == "waveType", "waveType setting exists");
            if (preset)
            {
                fixture.expect(preset->enumFromName("Default") == 0, "Default preset index 0");
                fixture.expect(preset->enumFromName("Coin") == 1, "Coin preset index 1");
                fixture.expect(preset->enumFromName("Laser") == 2, "Laser preset index 2");
                fixture.expect(preset->enumFromName("Explosion") == 3, "Explosion preset index 3");
                fixture.expect(preset->enumFromName("Power Up") == 4, "Power Up preset index 4");
                fixture.expect(preset->enumFromName("Hit") == 5, "Hit preset index 5");
                fixture.expect(preset->enumFromName("Jump") == 6, "Jump preset index 6");
                fixture.expect(preset->enumFromName("Select") == 7, "Select preset index 7");
                fixture.expect(preset->enumFromName("Mutate") == 8, "Mutate preset index 8");
                fixture.expect(preset->enumFromName("Random") == 9, "Random preset index 9");
                fixture.expect(preset->enumFromName("Random") == 9 &&
                                   preset->enumFromName("NoSuchPreset") == -1,
                               "preset enum names resolve exactly");
                fixture.expect(preset->valueUint32() == 0, "default preset is Default (0)");
            }
            if (wave)
            {
                fixture.expect(wave->enumFromName("Square") == 0, "Square wave index 0");
                fixture.expect(wave->enumFromName("Sawtooth") == 1, "Sawtooth wave index 1");
                fixture.expect(wave->enumFromName("Sine") == 2, "Sine wave index 2");
                fixture.expect(wave->enumFromName("Noise") == 3, "Noise wave index 3");
                fixture.expect(wave->enumFromName("Bogus") == -1, "unknown wave enum rejected");
                fixture.expect(wave->valueUint32() == 0, "default waveType is Square (0)");
                wave->setEnumeration(4);
                fixture.expect(wave->valueUint32() == 0, "out-of-range wave type is ignored");
            }
            if (preset)
            {
                preset->setEnumeration(10);
                fixture.expect(preset->valueUint32() == 0, "out-of-range preset index is ignored");
            }

            struct ParamExpected
            {
                const char * name;
                float defaultValue;
                float minValue;
                float maxValue;
            };
            const ParamExpected expected[] = {
                {"attack", 0.0f, 0.0f, 1.0f},
                {"sustain", 0.3f, 0.0f, 1.0f},
                {"sustainPunch", 0.0f, 0.0f, 1.0f},
                {"startFrequency", 0.3f, 0.0f, 1.0f},
                {"minFrequency", 0.0f, 0.0f, 1.0f},
                {"decay", 0.4f, 0.0f, 1.0f},
                {"slide", 0.0f, -1.0f, 1.0f},
                {"deltaSlide", 0.0f, 0.0f, 1.0f},
                {"vibratoDepth", 0.0f, 0.0f, 1.0f},
                {"vibratoSpeed", 0.0f, 0.0f, 1.0f},
                {"changeAmount", 0.0f, -1.0f, 1.0f},
                {"changeSpeed", 0.0f, 0.0f, 1.0f},
                {"squareDuty", 0.0f, 0.0f, 1.0f},
                {"dutySweep", 0.0f, -1.0f, 1.0f},
                {"repeatSpeed", 0.0f, 0.0f, 1.0f},
                {"phaserOffset", 0.0f, -1.0f, 1.0f},
                {"phaserSweep", 0.0f, -1.0f, 1.0f},
                {"lpFilterCutoff", 1.0f, 0.0f, 1.0f},
                {"lpFilterCutoffSweep", 0.0f, -1.0f, 1.0f},
                {"lpFilterResonance", 0.0f, 0.0f, 1.0f},
                {"hpFilterCutoff", 0.0f, 0.0f, 1.0f},
                {"hpFilterCutoffSweep", 0.0f, -1.0f, 1.0f},
            };
            for (const ParamExpected & p : expected)
            {
                auto param = fixture.findParam(p.name);
                fixture.expect(param != nullptr, std::string("param exists: ") + p.name);
                if (!param)
                    continue;
                fixture.expect(std::fabs(param->defaultValue() - p.defaultValue) < 1e-6,
                               std::string("param default: ") + p.name);
                fixture.expect(std::fabs(param->minValue() - p.minValue) < 1e-6,
                               std::string("param min: ") + p.name);
                fixture.expect(std::fabs(param->maxValue() - p.maxValue) < 1e-6,
                               std::string("param max: ") + p.name);
            }

            // Unit conversion helpers (jsfxr-derived, 8x oversampling, 44100 Hz).
            auto near = [&](double got, double want, double tol, const std::string & label) {
                fixture.expect(std::fabs(got - want) < tol,
                               label + " got=" + std::to_string(got) +
                                   " want=" + std::to_string(want));
            };
            near(sfxr->envelopeTimeInSeconds(0.1f), 1000.0 / 44100.0, 1e-6,
                 "envelopeTimeInSeconds(.1)");
            near(sfxr->envelopeTimeInSfxrUnits(0.1f), std::sqrt(0.1f * 44100.0f / 100000.0f), 1e-5,
                 "envelopeTimeInSfxrUnits(.1)");
            near(sfxr->envelopeTimeInSeconds(sfxr->envelopeTimeInSfxrUnits(0.25f)), 0.25, 1e-5,
                 "envelope time round trip");
            near(sfxr->frequencyInHz(0.3f), 0.091 * 3528.0, 1e-3,
                 "frequencyInHz(.3)");
            near(sfxr->frequencyInHz(0.0f), 3.528, 1e-3, "frequencyInHz(0)");
            near(sfxr->frequencyInSfxrUnits(0.0f), 0.0, 1e-6, "frequencyInSfxrUnits(0)");
            near(sfxr->frequencyInHz(sfxr->frequencyInSfxrUnits(440.0f)), 440.0, 1e-3,
                 "frequency round trip 440 Hz");
            near(sfxr->vibratoInHz(0.5f), (44100.0 * 10.0 / 64.0) * 0.25 / 100.0, 1e-4,
                 "vibratoInHz(.5)");
            near(sfxr->vibratoInHz(sfxr->vibratoInSfxrUnits(20.0f)), 20.0, 1e-3,
                 "vibrato round trip 20 Hz");
            near(sfxr->filterFreqInHz(1.0f), 44100.0, 1e-3, "filterFreqInHz(1)=44100");
            // filterFreqInSfxrUnits omits the *10 inside the cube root
            // (inverse of flurp(cube(p)/10)), so a 1000 Hz round trip maps
            // to ~99.7 Hz rather than 1000 Hz (factor ~0.1, exact at 44100).
            const float filterRoundTrip =
                sfxr->filterFreqInHz(sfxr->filterFreqInSfxrUnits(1000.0f));
            fixture.expect(filterRoundTrip > 99.0f && filterRoundTrip < 101.0f,
                           "filter frequency inverse baseline maps 1000 Hz to ~99.7 Hz: " +
                               std::to_string(filterRoundTrip));
            sfxr->setStartFrequencyInHz(440.0f);
            near(sfxr->frequencyInHz(sfxr->startFrequency()->value()), 440.0, 1e-3,
                 "setStartFrequencyInHz(440)");
            sfxr->setVibratoSpeedInHz(20.0f);
            near(sfxr->vibratoInHz(sfxr->vibratoSpeed()->value()), 20.0, 1e-3,
                 "setVibratoSpeedInHz(20)");

            // Preset enum is an AudioSetting: setting the same value does not
            // re-run the callback. In particular, preset 0 on a fresh node is a
            // no-op even after parameters were edited directly.
            SetParam(sfxr->startFrequency(), 0.7f);
            sfxr->preset()->setEnumeration(0);
            near(sfxr->startFrequency()->value(), 0.7, 1e-6,
                 "setting preset 0 on fresh node is a no-op");
            sfxr->setDefaultBeep();
            near(sfxr->startFrequency()->value(), 0.3, 1e-6,
                 "setDefaultBeep restores documented defaults");
        }
        fixture.render(256);
        fixture.expectCapturedSilent(1e-7, "unstarted SFXR is silent");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // ---------------------------------------------------------------------
    // Deterministic default beep: duration, envelope, droop/overshoot quirks,
    // sample-rate independence, exact repeatability.
    // ---------------------------------------------------------------------
    {
        SfxrBaselineFixture fixture;
        fixture.expect(fixture.setUp(), "default beep fixture sets up: " + fixture.error());
        fixture.render(30000);
        fixture.expectCapturedFrames(30000, "default beep frames");
        fixture.expectCapturedFinite("default beep finite");
        const CapturedAudio & audio = fixture.captured();
        fixture.expect(FirstNonzero(audio) == 0, "default beep starts at frame 0");
        fixture.expect(LastNonzero(audio) == 25000,
                       "default beep nonzero through frame 25000 (0+9000+16000)");
        fixture.expect(CountNonzero(audio) == 25001,
                       "default beep has 25001 nonzero frames (sum lengths + 1)");
        fixture.expect(PeakInRange(audio, 25002, 30000) < 1e-7,
                       "default beep is silent after envelope end");
        fixture.expect(fixture.capturedPeak(0) <= 1.0, "default beep clamped <= 1");
        fixture.expect(fixture.capturedPeak(0) > 0.05 && fixture.capturedPeak(0) < 0.051,
                       "default beep peak ~0.05027 (hp edge overshoot)");
        fixture.expect(audio.sample(0, 0) > 0.0499 && audio.sample(0, 0) < 0.0501,
                       "default first sample ~+0.049998");
        fixture.expect(audio.sample(0, 0) > audio.sample(0, 1) &&
                           audio.sample(0, 1) > audio.sample(0, 2),
                       "default highpass droops inside a half cycle even at cutoff 0");
        const double droop = double(audio.sample(0, 0)) - double(audio.sample(0, 1));
        fixture.expect(droop > 3e-6 && droop < 5e-6,
                       "default hp=0 clamped leak gives ~4e-6/frame droop");

        // Default square tone: 8x oversampled period from p=0.3, i.e. ~321 Hz
        // at the assumed 44.1 kHz output rate.
        const double expectedHz = double(static_cast<SfxrNode *>(fixture.node())->frequencyInHz(0.3f));
        const int expectedCrossings = static_cast<int>(std::llround(2.0 * 4000.0 * expectedHz / 44100.0));
        const int crossings = SignChanges(audio, 0, 4000);
        fixture.expect(std::abs(crossings - expectedCrossings) <= 2,
                       "default square crossing count matches frequencyInHz(.3): " +
                           std::to_string(crossings) + " vs " + std::to_string(expectedCrossings));

        // Restart after stop reproduces the exact same 30000-sample sequence.
        const std::vector<float> first = CopyChannel(audio);
        auto * sfxr = fixture.nodeAs<SfxrNode>();
        sfxr->stop(0.0f);
        fixture.resetCapture();
        fixture.render(512);
        fixture.expectCapturedSilent(1e-7, "stopped SFXR is silent");
        sfxr->start(0.0f);
        fixture.resetCapture();
        fixture.render(30000);
        fixture.expectCapturedFinite("restarted default beep finite");
        fixture.expect(MaxDiff(first, fixture.captured(), 30000) < 1e-7,
                       "stop/start replays identical default beep");
        fixture.tearDown();
        totalFailures += fixture.failures();

        // A fresh node produces the identical deterministic default sequence.
        SfxrBaselineFixture repeat;
        repeat.expect(repeat.setUp(), "repeat default fixture sets up");
        repeat.render(30000);
        repeat.expect(MaxDiff(first, repeat.captured(), 30000) < 1e-7,
                      "fresh SFXR reproduces identical default beep");
        repeat.tearDown();
        totalFailures += repeat.failures();
    }

    // Sample-rate quirk: synthesis ignores context sample rate and emits the
    // same sample sequence (fixed 44.1 kHz-style timing/pitch) at 44.1 and 48k.
    {
        NodeFixtureConfig config44;
        config44.sampleRate = 44100.0f;
        SfxrBaselineFixture at44(config44);
        SfxrBaselineFixture at48;
        at44.expect(at44.setUp(), "44.1k sfxr sets up");
        at48.expect(at48.setUp(), "48k sfxr sets up");
        at44.render(30000);
        at48.render(30000);
        at44.expect(at44.capturedFinite() && at48.capturedFinite(),
                    "sample-rate comparison finite");
        at44.expect(MaxDiff(CopyChannel(at44.captured()), at48.captured(), 30000) < 1e-9,
                    "SFXR sample sequence is identical at 44.1k and 48k contexts");
        at44.tearDown();
        at48.tearDown();
        totalFailures += at44.failures() + at48.failures();
    }

    // ---------------------------------------------------------------------
    // Wave types: deterministic shapes for Square/Sawtooth/Sine; Noise is
    // rand()-backed and checked only for bounds/duration/audibility.
    // ---------------------------------------------------------------------
    {
        const char * waves[] = {"Square", "Sawtooth", "Sine"};
        for (int wi = 0; wi < 3; ++wi)
        {
            SfxrBaselineFixture fixture;
            fixture.waveTypeName = waves[wi];
            const std::string label = std::string("wave ") + waves[wi];
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            fixture.expect(sfxr && sfxr->waveType()->valueUint32() == static_cast<uint32_t>(wi),
                           label + " enum value");
            fixture.render(30000);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.expect(fixture.capturedPeak(0) > 0.02 &&
                               fixture.capturedPeak(0) < 0.2,
                           label + " deterministic peak in expected range");
            fixture.expect(fixture.capturedPeak(0) <= 1.0, label + " clamped");
            fixture.expect(FirstNonzero(fixture.captured()) == 0, label + " starts frame 0");
            fixture.expect(std::abs(LastNonzero(fixture.captured()) - 25000) <= 1,
                           label + " envelope duration same as default");
            fixture.expect(PeakInRange(fixture.captured(), 25002, 30000) < 1e-7,
                           label + " silent after envelope");
            if (wi == 0)
                fixture.expect(fixture.captured().sample(0, 0) > 0.0499f &&
                                   fixture.captured().sample(0, 0) < 0.0501f,
                               "square starts near +0.05");
            if (wi == 1)
                fixture.expect(fixture.captured().sample(0, 0) > 0.09f &&
                                   fixture.captured().sample(0, 0) < 0.11f,
                               "sawtooth starts near +0.099");
            if (wi == 2)
                fixture.expect(std::fabs(fixture.captured().sample(0, 0)) < 0.01f,
                               "sine starts near zero phase");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        // Verify waveform tone frequency and distinctness on fresh fixtures.
        for (int wi = 0; wi < 3; ++wi)
        {
            SfxrBaselineFixture fixture;
            fixture.waveTypeName = waves[wi];
            fixture.expect(fixture.setUp(), std::string("distinct ") + waves[wi] + " sets up");
            fixture.render(4000);
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            const double expectedHz = sfxr ? sfxr->frequencyInHz(0.3f) : 321.0f;
            const int expectedCrossings =
                static_cast<int>(std::llround(2.0 * 4000.0 * expectedHz / 44100.0));
            const int crossings = SignChanges(fixture.captured());
            // All three are the same fundamental tone from different shapes;
            // crossing counts are all close to 58 (harmonics can add a few for
            // square/saw due to 8x supersampling/threshold noise).
            fixture.expect(crossings >= expectedCrossings - 4 &&
                               crossings <= expectedCrossings + 4,
                           std::string(waves[wi]) + " tone crossings ~ expected");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }
    {
        // Noise: finite, audible, bounded, same envelope length, non-constant.
        SfxrBaselineFixture fixture;
        fixture.waveTypeName = "Noise";
        fixture.expect(fixture.setUp(), "noise fixture sets up");
        fixture.render(30000);
        fixture.expectCapturedFinite("noise finite");
        fixture.expectCapturedAudible(1e-3, "noise audible");
        fixture.expect(fixture.capturedPeak(0) > 0.01 && fixture.capturedPeak(0) <= 1.0,
                       "noise peak bounded and substantial");
        fixture.expect(FirstNonzero(fixture.captured()) == 0, "noise starts frame 0");
        fixture.expect(LastNonzero(fixture.captured()) >= 24950 &&
                           LastNonzero(fixture.captured()) <= 25001,
                       "noise envelope ends around frame 25000");
        fixture.expect(PeakInRange(fixture.captured(), 25200, 30000) < 1e-7,
                       "noise silent after envelope");
        fixture.expect(SignChanges(fixture.captured(), 0, 4000) > 300,
                       "noise is broadband (many sign changes)");
        std::vector<float> uniq = CopyChannel(fixture.captured());
        std::sort(uniq.begin(), uniq.end());
        const int uniqueValues = static_cast<int>(
            std::unique(uniq.begin(), uniq.end()) - uniq.begin());
        fixture.expect(uniqueValues > 1000, "noise produces many distinct sample values");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // ---------------------------------------------------------------------
    // Envelope parameter law: lengths are int(p^2 * 100000) frames,
    // independent of context sample rate; attack ramps, punch boosts sustain.
    // ---------------------------------------------------------------------
    {
        struct EnvCase
        {
            float attack, sustain, decay;
            int expectedLast;  // A + S + D = sum of env_length[]
        };
        const EnvCase cases[] = {
            {0.0f, 0.3f, 0.4f, 25000},
            {0.1f, 0.1f, 0.1f, 3000},
            {0.05f, 0.1f, 0.2f, 5250},
        };
        for (const EnvCase & c : cases)
        {
            SfxrBaselineFixture fixture;
            fixture.autoStart = false;
            fixture.expect(fixture.setUp(), "envelope fixture sets up");
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            SetParam(sfxr->attackTime(), c.attack);
            SetParam(sfxr->sustainTime(), c.sustain);
            SetParam(sfxr->decayTime(), c.decay);
            sfxr->start(0.0f);
            const int renderFrames = c.expectedLast + 2048;
            fixture.render(renderFrames);
            const std::string label = "env A=" + std::to_string(c.attack) +
                                      " S=" + std::to_string(c.sustain) +
                                      " D=" + std::to_string(c.decay);
            fixture.expectCapturedFinite(label + " finite");
            const int last = LastNonzero(fixture.captured());
            fixture.expect(last >= c.expectedLast - 3 && last <= c.expectedLast,
                           label + " last nonzero=" + std::to_string(last) +
                               " expected~" + std::to_string(c.expectedLast));
            fixture.expect(PeakInRange(fixture.captured(), c.expectedLast + 2, renderFrames) < 1e-7,
                           label + " silent after active envelope");
            fixture.expect(fixture.capturedPeak(0) <= 1.0, label + " bounded");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // Attack is a linear ramp env_time/len: frame 0 starts near 0.05/1000,
        // and the peak grows through the first 1000 frames to ~0.05.
        SfxrBaselineFixture ramp;
        ramp.autoStart = false;
        ramp.expect(ramp.setUp(), "attack ramp fixture sets up");
        auto * rs = ramp.nodeAs<SfxrNode>();
        SetParam(rs->attackTime(), 0.1f);
        SetParam(rs->sustainTime(), 0.1f);
        SetParam(rs->decayTime(), 0.1f);
        rs->start(0.0f);
        ramp.render(3000);
        ramp.expect(std::fabs(ramp.captured().sample(0, 0)) > 2e-5 &&
                        std::fabs(ramp.captured().sample(0, 0)) < 8e-5,
                    "attack starts near env 1/1000 of full scale");
        const double earlyPeak = PeakInRange(ramp.captured(), 0, 500);
        const double latePeak = PeakInRange(ramp.captured(), 900, 1000);
        ramp.expect(earlyPeak > 0.02 && earlyPeak < 0.03 &&
                        latePeak > 0.049 && latePeak < 0.051,
                    "attack ramps linearly to full scale");
        ramp.tearDown();
        totalFailures += ramp.failures();

        // Sustain punch: stage-1 gain is 1 + 2*punch*(1 - time/len), so the
        // peak/start amplitude is (1 + 2*punch) * base, falling to base at the
        // end of sustain.
        const float punches[] = {0.0f, 0.5f, 1.0f};
        double previousPeak = 0.0;
        for (float punch : punches)
        {
            SfxrBaselineFixture pfixture;
            pfixture.autoStart = false;
            pfixture.expect(pfixture.setUp(), "punch fixture sets up");
            auto * ps = pfixture.nodeAs<SfxrNode>();
            SetParam(ps->sustainPunch(), punch);
            SetParam(ps->sustainTime(), 0.1f);
            SetParam(ps->decayTime(), 0.1f);
            ps->start(0.0f);
            pfixture.render(3000);
            const double expectedPeak = 0.05 * (1.0 + 2.0 * punch);
            const double peak = PeakInRange(pfixture.captured(), 0, 1000);
            pfixture.expect(peak > expectedPeak * 0.98 && peak < expectedPeak * 1.04,
                            "punch=" + std::to_string(punch) +
                                " peak=" + std::to_string(peak) +
                                " expected~" + std::to_string(expectedPeak));
            pfixture.expect(peak > previousPeak, "sustain punch monotonically raises peak");
            const double endSustain = std::fabs(double(pfixture.captured().sample(0, 1000)));
            pfixture.expect(endSustain > 0.048 && endSustain < 0.052,
                            "punch decays back to base at end of sustain");
            previousPeak = peak;
            pfixture.tearDown();
            totalFailures += pfixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Pitch/duty controls: startFrequency, squareDuty mapping, slide,
    // minFrequency early stop, repeatSpeed, arpeggio, vibrato.
    // ---------------------------------------------------------------------
    {
        const float freqs[] = {0.1f, 0.3f, 0.6f};
        int previousCrossings = 0;
        for (float freq : freqs)
        {
            SfxrBaselineFixture fixture;
            fixture.autoStart = false;
            fixture.expect(fixture.setUp(), "startFrequency fixture sets up");
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            SetParam(sfxr->startFrequency(), freq);
            sfxr->start(0.0f);
            fixture.render(4000);
            const double expectedHz = sfxr->frequencyInHz(freq);
            const double expectedCross =
                2.0 * 4000.0 * expectedHz / 44100.0;
            const int got = SignChanges(fixture.captured());
            fixture.expect(std::fabs(got - expectedCross) <= 2.0,
                           "startFrequency=" + std::to_string(freq) +
                               " crossings=" + std::to_string(got) +
                               " expected=" + std::to_string(expectedCross));
            fixture.expect(got > previousCrossings, "higher startFrequency gives more crossings");
            previousCrossings = got;
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // squareDuty mapping: internal duty = 0.5 - 0.5*p, clamped [0,0.5].
        // Thus p=0 is a 50% square, p=0.5 a 25% duty, p=1 a 0% duty (negative DC).
        const struct DutyCase { float param; double positiveFraction; int crossings; } dutyCases[] = {
            {0.0f, 0.5, -1},
            {0.25f, 0.375, -1},
            {0.5f, 0.25, -1},
            {1.0f, 0.0, 0},
        };
        for (const auto & c : dutyCases)
        {
            SfxrBaselineFixture fixture;
            fixture.autoStart = false;
            fixture.expect(fixture.setUp(), "duty fixture sets up");
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            SetParam(sfxr->squareDuty(), c.param);
            sfxr->start(0.0f);
            fixture.render(4000);
            const int positives = CountPositive(fixture.captured(), 0, 4000);
            const double fraction = positives / 4000.0;
            fixture.expect(std::fabs(fraction - c.positiveFraction) < 0.03,
                           "squareDuty=" + std::to_string(c.param) +
                               " positive fraction=" + std::to_string(fraction) +
                               " expected=" + std::to_string(c.positiveFraction));
            if (c.crossings >= 0)
                fixture.expect(SignChanges(fixture.captured()) == c.crossings,
                               "squareDuty=" + std::to_string(c.param) +
                                   " crossing count matches clamped duty");
            fixture.expectCapturedFinite("duty finite");
            fixture.expect(fixture.capturedPeak(0) <= 1.0, "duty clamped");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // slide: fslide = 1 - p^3*0.01 per output frame. Positive raises pitch
        // (shrinks period), negative lowers pitch (grows period).
        const float slides[] = {-0.5f, 0.0f, 0.5f};
        int slideCrossings[3] = {0, 0, 0};
        for (int i = 0; i < 3; ++i)
        {
            SfxrBaselineFixture fixture;
            fixture.autoStart = false;
            fixture.expect(fixture.setUp(), "slide fixture sets up");
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            SetParam(sfxr->slide(), slides[i]);
            sfxr->start(0.0f);
            fixture.render(4000);
            slideCrossings[i] = SignChanges(fixture.captured());
            fixture.expectCapturedFinite("slide finite");
            fixture.expect(fixture.capturedPeak(0) <= 1.0, "slide clamped");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        {
            SfxrBaselineFixture check;
            check.expect(slideCrossings[0] < 30 &&
                             std::abs(slideCrossings[1] - 58) <= 2 &&
                             slideCrossings[2] > 500,
                         "slide direction: down=" + std::to_string(slideCrossings[0]) +
                             " none=" + std::to_string(slideCrossings[1]) +
                             " up=" + std::to_string(slideCrossings[2]));
            check.tearDown();
            totalFailures += check.failures();
        }

        // minFrequency acts as a period ceiling; with positive minFrequency the
        // sample stops when a downward slide passes it.
        {
            SfxrBaselineFixture stopped;
            stopped.autoStart = false;
            stopped.expect(stopped.setUp(), "minFrequency stop fixture sets up");
            auto * sfxr = stopped.nodeAs<SfxrNode>();
            SetParam(sfxr->slide(), -1.0f);
            SetParam(sfxr->minFrequency(), 0.2f);
            sfxr->start(0.0f);
            stopped.render(1000);
            const int last = LastNonzero(stopped.captured());
            stopped.expect(last >= 75 && last <= 90,
                           "minFrequency=0.2 stops downward slide near frame 80, got " +
                               std::to_string(last));
            stopped.expect(PeakInRange(stopped.captured(), 120, 1000) < 1e-7,
                           "minFrequency early stop leaves silence");
            stopped.tearDown();
            totalFailures += stopped.failures();

            SfxrBaselineFixture continues;
            continues.autoStart = false;
            continues.expect(continues.setUp(), "minFrequency=0 fixture sets up");
            auto * cs = continues.nodeAs<SfxrNode>();
            SetParam(cs->slide(), -1.0f);
            cs->start(0.0f);
            continues.render(1000);
            continues.expect(LastNonzero(continues.captured()) >= 999,
                             "minFrequency=0 does not early-stop within 1000 frames");
            continues.tearDown();
            totalFailures += continues.failures();
        }

        // repeatSpeed: reset period is int((1-r)^2*20000 + 32); with r=0 the
        // repeat timer is disabled. It changes the waveform but not envelope.
        {
            SfxrBaselineFixture none;
            none.autoStart = false;
            none.expect(none.setUp(), "repeat fixture sets up");
            auto * ns = none.nodeAs<SfxrNode>();
            SetParam(ns->slide(), 0.5f);
            ns->start(0.0f);
            none.render(12000);
            const int noneCrossings = SignChanges(none.captured());
            const std::vector<float> noneSeq = CopyChannel(none.captured());
            none.tearDown();
            totalFailures += none.failures();

            SfxrBaselineFixture repeat;
            repeat.autoStart = false;
            repeat.expect(repeat.setUp(), "repeat=0.5 fixture sets up");
            auto * rp = repeat.nodeAs<SfxrNode>();
            SetParam(rp->slide(), 0.5f);
            SetParam(rp->repeatSpeed(), 0.5f);
            rp->start(0.0f);
            repeat.render(12000);
            const int repeatCrossings = SignChanges(repeat.captured());
            repeat.expect(MaxDiff(noneSeq, repeat.captured()) > 0.01,
                          "repeatSpeed=0.5 changes output");
            repeat.expect(repeatCrossings > noneCrossings,
                          "repeatSpeed resets rising slide, adding crossings");
            repeat.tearDown();
            totalFailures += repeat.failures();
        }

        // changeSpeed/changeAmount arpeggio: after int((1-speed)^2*20000+32)
        // frames, fperiod *= arp_mod, where arp_mod = 1 - amount^2*0.9 for
        // amount>=0, else 1 + amount^2*10.
        {
            SfxrBaselineFixture arp;
            arp.autoStart = false;
            arp.expect(arp.setUp(), "arp fixture sets up");
            auto * as = arp.nodeAs<SfxrNode>();
            SetParam(as->changeSpeed(), 0.5f);
            SetParam(as->changeAmount(), 0.5f);
            as->start(0.0f);
            arp.render(12000);
            const int early = SignChanges(arp.captured(), 0, 5000);
            const int late = SignChanges(arp.captured(), 5500, 10500);
            arp.expect(late > early * 1.15,
                       "arp jump after 5032 frames raises crossing rate: early=" +
                           std::to_string(early) + " late=" + std::to_string(late));
            arp.expectCapturedFinite("arp finite");
            arp.tearDown();
            totalFailures += arp.failures();

            SfxrBaselineFixture noArp;
            noArp.autoStart = false;
            noArp.expect(noArp.setUp(), "no-arp fixture sets up");
            auto * nas = noArp.nodeAs<SfxrNode>();
            SetParam(nas->changeSpeed(), 0.0f);
            SetParam(nas->changeAmount(), 0.5f);
            nas->start(0.0f);
            noArp.render(12000);
            const int early0 = SignChanges(noArp.captured(), 0, 5000);
            const int late0 = SignChanges(noArp.captured(), 5500, 10500);
            noArp.expect(std::abs(late0 - early0) <= 3,
                         "changeSpeed=0 disables arp (no rate jump)");
            noArp.tearDown();
            totalFailures += noArp.failures();
        }

        // vibratoDepth/Speed modulate period via sin(vib_phase)*depth*0.5.
        {
            SfxrBaselineFixture flat;
            flat.autoStart = false;
            flat.expect(flat.setUp(), "vibrato flat sets up");
            auto * fs = flat.nodeAs<SfxrNode>();
            SetParam(fs->vibratoSpeed(), 0.5f);
            fs->start(0.0f);
            flat.render(12000);
            const std::vector<float> flatSeq = CopyChannel(flat.captured());
            const int flatCross = SignChanges(flat.captured());
            flat.tearDown();
            totalFailures += flat.failures();

            SfxrBaselineFixture vib;
            vib.autoStart = false;
            vib.expect(vib.setUp(), "vibrato sets up");
            auto * vs = vib.nodeAs<SfxrNode>();
            SetParam(vs->vibratoSpeed(), 0.5f);
            SetParam(vs->vibratoDepth(), 1.0f);
            vs->start(0.0f);
            vib.render(12000);
            vib.expect(MaxDiff(flatSeq, vib.captured()) > 1e-3,
                       "vibratoDepth=1 modulates output");
            vib.expect(SignChanges(vib.captured()) > flatCross,
                       "vibrato adds crossings vs unmodulated square");
            vib.expectCapturedFinite("vibrato finite");
            vib.expect(vib.capturedPeak(0) <= 1.0, "vibrato clamped");
            vib.tearDown();
            totalFailures += vib.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Filters, phaser quirks, and bounded parameter sweeps.
    // ---------------------------------------------------------------------
    {
        // Phaser offset 0 is read-after-write doubling (default sample0 ~0.05
        // from a +-0.5 square); nonzero offset starts from an empty delay line
        // (~0.025 at frame 0) and then mixes the delayed copy.
        SfxrBaselineFixture zero;
        zero.expect(zero.setUp(), "phaser zero sets up");
        zero.render(4000);
        const float zeroFirst = zero.captured().sample(0, 0);
        const std::vector<float> zeroSeq = CopyChannel(zero.captured());
        zero.tearDown();
        totalFailures += zero.failures();

        SfxrBaselineFixture offset;
        offset.autoStart = false;
        offset.expect(offset.setUp(), "phaser offset sets up");
        auto * os = offset.nodeAs<SfxrNode>();
        SetParam(os->phaserOffset(), 0.5f);
        os->start(0.0f);
        offset.render(4000);
        const float offsetFirst = offset.captured().sample(0, 0);
        offset.expect(offsetFirst > 0.02f && offsetFirst < 0.03f,
                      "phaserOffset=.5 first sample ~0.025 (no read-after-write double)");
        offset.expect(std::fabs(double(zeroFirst) / double(offsetFirst) - 2.0) < 0.02,
                      "phaserOffset=0 doubles first sample relative to delayed start");
        offset.expect(MaxDiff(zeroSeq, offset.captured()) > 0.005,
                      "phaserOffset changes output");
        const std::vector<float> offsetSeq = CopyChannel(offset.captured());
        offset.tearDown();
        totalFailures += offset.failures();

        // Low-pass cutoff 1 is a bypass branch; cutoff <1 applies the filter.
        // Resonance with cutoff 1 is ignored in synthesis (but a runtime change
        // still triggers the parameter-reset path; see runtime-change checks).
        SfxrBaselineFixture resonanceBypass;
        resonanceBypass.autoStart = false;
        resonanceBypass.expect(resonanceBypass.setUp(), "resonance bypass sets up");
        auto * rbs = resonanceBypass.nodeAs<SfxrNode>();
        SetParam(rbs->lpFilterResonance(), 0.5f);
        rbs->start(0.0f);
        resonanceBypass.render(4000);
        resonanceBypass.expect(MaxDiff(zeroSeq, resonanceBypass.captured()) < 1e-7,
                               "lpFilterResonance has no effect while cutoff=1 bypasses");
        resonanceBypass.tearDown();
        totalFailures += resonanceBypass.failures();

        SfxrBaselineFixture lowpass;
        lowpass.autoStart = false;
        lowpass.expect(lowpass.setUp(), "lowpass fixture sets up");
        auto * ls = lowpass.nodeAs<SfxrNode>();
        SetParam(ls->lpFilterCutoff(), 0.5f);
        SetParam(ls->lpFilterResonance(), 0.5f);
        ls->start(0.0f);
        lowpass.render(4000);
        lowpass.expectCapturedFinite("lowpass finite");
        lowpass.expect(lowpass.capturedPeak(0) > 0.1 && lowpass.capturedPeak(0) <= 1.0,
                       "lowpass resonance changes peak/gain");
        lowpass.expect(SignChanges(lowpass.captured()) > 100,
                       "lowpass/bandpass behavior changes zero crossings");
        lowpass.tearDown();
        totalFailures += lowpass.failures();

        SfxrBaselineFixture mute;
        mute.autoStart = false;
        mute.expect(mute.setUp(), "lp cutoff 0 sets up");
        auto * ms = mute.nodeAs<SfxrNode>();
        SetParam(ms->lpFilterCutoff(), 0.0f);
        ms->start(0.0f);
        mute.render(2000);
        mute.expectCapturedSilent(1e-7, "lpFilterCutoff=0 mutes output");
        mute.tearDown();
        totalFailures += mute.failures();

        SfxrBaselineFixture highpass;
        highpass.autoStart = false;
        highpass.expect(highpass.setUp(), "highpass fixture sets up");
        auto * hs = highpass.nodeAs<SfxrNode>();
        SetParam(hs->hpFilterCutoff(), 0.5f);
        hs->start(0.0f);
        highpass.render(4000);
        highpass.expectCapturedFinite("highpass finite");
        highpass.expect(highpass.capturedPeak(0) > 0.05 && highpass.capturedPeak(0) <= 1.0,
                        "highpass creates edge transients");
        const double hpRms = highpass.capturedRms(0);
        highpass.tearDown();
        totalFailures += highpass.failures();

        SfxrBaselineFixture defaultRms;
        defaultRms.expect(defaultRms.setUp(), "default rms fixture sets up");
        defaultRms.render(4000);
        defaultRms.expect(hpRms < defaultRms.capturedRms(0) * 0.5,
                          "highpass cutoff .5 reduces RMS substantially");
        defaultRms.tearDown();
        totalFailures += defaultRms.failures();

        // Sweeps (lpFilterCutoffSweep, hpFilterCutoffSweep, dutySweep,
        // phaserSweep, deltaSlide) stay finite/bounded and alter output.
        SfxrBaselineFixture sweeps;
        sweeps.autoStart = false;
        sweeps.expect(sweeps.setUp(), "sweeps fixture sets up");
        auto * ss = sweeps.nodeAs<SfxrNode>();
        SetParam(ss->lpFilterCutoff(), 0.5f);
        SetParam(ss->lpFilterCutoffSweep(), 0.5f);
        SetParam(ss->lpFilterResonance(), 0.5f);
        SetParam(ss->hpFilterCutoff(), 0.2f);
        SetParam(ss->hpFilterCutoffSweep(), -0.5f);
        SetParam(ss->squareDuty(), 0.2f);
        SetParam(ss->dutySweep(), 0.5f);
        SetParam(ss->phaserOffset(), 0.2f);
        SetParam(ss->phaserSweep(), 0.5f);
        SetParam(ss->deltaSlide(), 0.5f);
        ss->start(0.0f);
        sweeps.render(5000);
        sweeps.expectCapturedFinite("combined sweeps finite");
        sweeps.expect(sweeps.capturedPeak(0) <= 1.0, "combined sweeps bounded");
        sweeps.expect(MaxDiff(offsetSeq, sweeps.captured()) > 0.005,
                      "combined sweeps change output");
        sweeps.tearDown();
        totalFailures += sweeps.failures();
    }

    // ---------------------------------------------------------------------
    // Scheduling/lifecycle: delayed start, runtime param change resets the
    // sample (per-quantum parameter read), stop/start, teardown/restart.
    // ---------------------------------------------------------------------
    {
        SfxrBaselineFixture delayed;
        delayed.autoStart = false;
        delayed.expect(delayed.setUp(), "delayed start fixture sets up");
        auto * sfxr = delayed.nodeAs<SfxrNode>();
        sfxr->start(0.05f);  // 2400 frames at 48 kHz
        delayed.render(3000);
        delayed.expect(FirstNonzero(delayed.captured()) == 2400,
                       "start(0.05) begins firing at frame 2400 at 48k");
        delayed.expect(PeakInRange(delayed.captured(), 0, 2400) < 1e-7,
                       "pre-start frames are silent");
        delayed.expect(delayed.captured().sample(0, 2400) > 0.0499f &&
                           delayed.captured().sample(0, 2400) < 0.0501f,
                       "first onset frame matches fresh default sample");
        delayed.tearDown();
        totalFailures += delayed.failures();
    }
    {
        SfxrBaselineFixture change;
        change.expect(change.setUp(), "runtime change fixture sets up");
        change.render(512);
        auto * sfxr = change.nodeAs<SfxrNode>();
        change.resetCapture();
        SetParam(sfxr->startFrequency(), 0.6f);
        change.render(30000);
        change.expectCapturedFinite("post-change audio finite");
        change.expect(change.captured().sample(0, 0) > 0.0499f &&
                          change.captured().sample(0, 0) < 0.0501f,
                      "parameter change resets phase/filter/envelope (sample0 fresh)");
        const int last = LastNonzero(change.captured());
        change.expect(last >= 24997 && last <= 25000,
                      "parameter change restarts full envelope, last=" + std::to_string(last));
        change.expect(PeakInRange(change.captured(), 25002, 30000) < 1e-7,
                      "post-change envelope finishes on schedule");
        change.tearDown();
        totalFailures += change.failures();
    }
    {
        SfxrBaselineFixture lifecycle;
        lifecycle.autoStart = false;
        lifecycle.expect(lifecycle.setUp(), "lifecycle fixture sets up");
        auto * sfxr = lifecycle.nodeAs<SfxrNode>();
        lifecycle.render(256);
        lifecycle.expectCapturedSilent(1e-7, "scheduled-not-started silent");
        sfxr->start(0.0f);
        lifecycle.render(1024);
        lifecycle.expectCapturedAudible(1e-3, "started SFXR audible");
        sfxr->stop(0.0f);
        lifecycle.resetCapture();
        lifecycle.render(256);
        lifecycle.expectCapturedSilent(1e-7, "stop(0) silences immediately");
        sfxr->start(0.0f);
        lifecycle.resetCapture();
        lifecycle.render(4096);
        lifecycle.expectCapturedAudible(1e-3, "restarted SFXR audible");
        lifecycle.tearDown();
        lifecycle.expect(!lifecycle.isSetUp(), "lifecycle fixture tears down");
        lifecycle.expect(lifecycle.restart(), "lifecycle fixture restarts");
        lifecycle.expect(lifecycle.captured().empty(),
                          "restart clears prior capture until rendered");
        lifecycle.tearDown();
        totalFailures += lifecycle.failures();
    }

    // ---------------------------------------------------------------------
    // Presets and mutate/randomize: deterministic constraints and rand()-based
    // caveats. Random presets are never compared to exact golden samples.
    // ---------------------------------------------------------------------
    {
        for (int pr = 1; pr <= 9; ++pr)
        {
            SfxrBaselineFixture fixture;
            fixture.autoStart = false;
            fixture.applyPreset = false;
            fixture.expect(fixture.setUp(), "preset fixture sets up");
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            sfxr->preset()->setEnumeration(static_cast<uint32_t>(pr));
            fixture.expect(sfxr->preset()->valueUint32() == static_cast<uint32_t>(pr),
                           "preset " + std::to_string(pr) + " selected");
            const uint32_t wave = sfxr->waveType()->valueUint32();
            if (pr == 1)
                fixture.expect(wave == SfxrNode::SQUARE, "Coin preset is Square");
            if (pr == 2)
                fixture.expect(wave <= SfxrNode::SINE, "Laser preset waves 0..2");
            if (pr == 3)
                fixture.expect(wave == SfxrNode::NOISE, "Explosion preset is Noise");
            if (pr == 4)
                fixture.expect(wave <= SfxrNode::SAWTOOTH, "Power Up preset Square/Sawtooth");
            if (pr == 5)
                fixture.expect(wave == SfxrNode::SQUARE || wave == SfxrNode::SAWTOOTH ||
                                   wave == SfxrNode::NOISE,
                               "Hit preset Square/Sawtooth/Noise");
            if (pr == 6)
                fixture.expect(wave == SfxrNode::SQUARE, "Jump preset is Square");
            if (pr == 7)
                fixture.expect(wave <= SfxrNode::SAWTOOTH, "Select preset Square/Sawtooth");
            if (pr <= 7)
                fixture.expect(std::fabs(sfxr->attackTime()->value()) < 1e-7f,
                               "preset " + std::to_string(pr) + " has zero attack");
            sfxr->start(0.0f);
            fixture.render(40000);
            const std::string label = "preset " + std::to_string(pr);
            ExpectRandomSfxrOutput(fixture, label);
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // Same preset value does not re-run the callback/randomize.
        SfxrBaselineFixture same;
        same.autoStart = false;
        same.applyPreset = false;
        same.expect(same.setUp(), "same-preset fixture sets up");
        auto * ss = same.nodeAs<SfxrNode>();
        ss->preset()->setEnumeration(1);
        const float freq1 = ss->startFrequency()->value();
        const float decay1 = ss->decayTime()->value();
        const float punch1 = ss->sustainPunch()->value();
        ss->preset()->setEnumeration(1);
        same.expect(ss->startFrequency()->value() == freq1 &&
                        ss->decayTime()->value() == decay1 &&
                        ss->sustainPunch()->value() == punch1,
                    "re-selecting same preset value is a no-op");
        same.tearDown();
        totalFailures += same.failures();

        // mutate()/randomize() preserve the chosen waveform; randomize()
        // resets minFrequency to 0 and stays finite/bounded.
        SfxrBaselineFixture mutate;
        mutate.autoStart = false;
        mutate.applyPreset = false;
        mutate.expect(mutate.setUp(), "mutate fixture sets up");
        auto * ms = mutate.nodeAs<SfxrNode>();
        ms->waveType()->setEnumeration(SfxrNode::SAWTOOTH);
        ms->mutate();
        mutate.expect(ms->waveType()->valueUint32() == SfxrNode::SAWTOOTH,
                      "mutate preserves waveType");
        ms->start(0.0f);
        mutate.render(40000);
        ExpectRandomSfxrOutput(mutate, "mutated");
        mutate.tearDown();
        totalFailures += mutate.failures();

        SfxrBaselineFixture random;
        random.autoStart = false;
        random.applyPreset = false;
        random.expect(random.setUp(), "randomize fixture sets up");
        auto * rs = random.nodeAs<SfxrNode>();
        rs->waveType()->setEnumeration(SfxrNode::SINE);
        SetParam(rs->minFrequency(), 0.4f);
        rs->randomize();
        random.expect(rs->waveType()->valueUint32() == SfxrNode::SINE,
                      "randomize preserves waveType");
        random.expect(std::fabs(rs->minFrequency()->value()) < 1e-7f,
                      "randomize sets minFrequency to 0");
        rs->start(0.0f);
        random.render(60000);
        ExpectRandomSfxrOutput(random, "randomized");
        random.tearDown();
        totalFailures += random.failures();
    }

    // ---------------------------------------------------------------------
    // Extremes/edge values: full parameter corners, out-of-range finite
    // values, negative envelope parameters (p^2 quirk), NaN/Inf rejection.
    // ---------------------------------------------------------------------
    {
        SfxrBaselineFixture maxed;
        maxed.autoStart = false;
        maxed.expect(maxed.setUp(), "maxed fixture sets up");
        auto * sfxr = maxed.nodeAs<SfxrNode>();
        SetParam(sfxr->attackTime(), 1.0f);
        SetParam(sfxr->sustainTime(), 1.0f);
        SetParam(sfxr->sustainPunch(), 1.0f);
        SetParam(sfxr->startFrequency(), 1.0f);
        SetParam(sfxr->minFrequency(), 1.0f);
        SetParam(sfxr->decayTime(), 1.0f);
        SetParam(sfxr->slide(), 1.0f);
        SetParam(sfxr->deltaSlide(), 1.0f);
        SetParam(sfxr->vibratoDepth(), 1.0f);
        SetParam(sfxr->vibratoSpeed(), 1.0f);
        SetParam(sfxr->changeAmount(), 1.0f);
        SetParam(sfxr->changeSpeed(), 1.0f);
        SetParam(sfxr->squareDuty(), 1.0f);
        SetParam(sfxr->dutySweep(), 1.0f);
        SetParam(sfxr->repeatSpeed(), 1.0f);
        SetParam(sfxr->phaserOffset(), 1.0f);
        SetParam(sfxr->phaserSweep(), 1.0f);
        SetParam(sfxr->lpFilterCutoff(), 1.0f);
        SetParam(sfxr->lpFilterCutoffSweep(), 1.0f);
        SetParam(sfxr->lpFilterResonance(), 1.0f);
        SetParam(sfxr->hpFilterCutoff(), 1.0f);
        SetParam(sfxr->hpFilterCutoffSweep(), 1.0f);
        sfxr->start(0.0f);
        maxed.render(30000);
        maxed.expectCapturedFinite("max-parameter SFXR finite");
        maxed.expect(maxed.capturedPeak(0) <= 1.0, "max-parameter SFXR clamped");
        maxed.tearDown();
        totalFailures += maxed.failures();

        // Zero-length sustain/decay is a documented baseline division-by-zero
        // quirk: env_vol becomes NaN for the transition frames (3 NaN frames
        // for attack=sustain=decay=0), after which the sample ends in silence.
        SfxrBaselineFixture mined;
        mined.autoStart = false;
        mined.expect(mined.setUp(), "min fixture sets up");
        auto * mn = mined.nodeAs<SfxrNode>();
        SetParam(mn->attackTime(), 0.0f);
        SetParam(mn->sustainTime(), 0.0f);
        SetParam(mn->decayTime(), 0.0f);
        SetParam(mn->slide(), -1.0f);
        SetParam(mn->squareDuty(), 0.0f);
        SetParam(mn->lpFilterCutoff(), 0.0f);
        SetParam(mn->hpFilterCutoff(), 0.0f);
        mn->start(0.0f);
        mined.render(1024);
        const AudioMetrics minMetrics = mined.capturedMetrics();
        mined.expect(minMetrics.hasNaN, "zero envelope lengths produce NaN baseline frames");
        mined.expect(!minMetrics.hasInf, "zero envelope lengths produce no infinities");
        mined.expect(CountNaN(mined.captured()) == 3,
                     "all-zero envelope yields exactly 3 NaN frames");
        mined.expect(PeakInRange(mined.captured(), 3, 1024) < 1e-7,
                     "zero envelope is silent after its 3 NaN transition frames");
        mined.tearDown();
        totalFailures += mined.failures();

        // Negative envelope parameters are squared for env_length, so -0.1
        // behaves like +0.1 (sum length 2000); other out-of-range finite
        // values are accepted by AudioParam and synthesis stays finite/bounded.
        SfxrBaselineFixture negative;
        negative.autoStart = false;
        negative.expect(negative.setUp(), "negative envelope fixture sets up");
        auto * ng = negative.nodeAs<SfxrNode>();
        SetParam(ng->attackTime(), -0.1f);
        SetParam(ng->sustainTime(), 0.0f);
        SetParam(ng->decayTime(), -0.1f);
        SetParam(ng->startFrequency(), 2.0f);
        SetParam(ng->squareDuty(), 2.0f);
        ng->start(0.0f);
        negative.render(4000);
        const AudioMetrics negMetrics = negative.capturedMetrics();
        negative.expect(negMetrics.hasNaN,
                        "zero sustain length yields one NaN transition frame");
        negative.expect(CountNaN(negative.captured()) == 1,
                        "negative/out-of-range params have exactly 1 NaN frame");
        negative.expect(negative.capturedPeak(0) <= 1.0,
                        "finite samples of negative/out-of-range params bounded");
        const int negLast = LastNonzero(negative.captured());
        negative.expect(negLast >= 1997 && negLast <= 2000,
                        "negative envelope time squares to length 2000, last=" +
                            std::to_string(negLast));
        negative.tearDown();
        totalFailures += negative.failures();

        SfxrBaselineFixture invalid;
        invalid.autoStart = false;
        invalid.expect(invalid.setUp(), "invalid value fixture sets up");
        auto * iv = invalid.nodeAs<SfxrNode>();
        iv->attackTime()->setValue(std::numeric_limits<float>::quiet_NaN());
        iv->startFrequency()->setValue(std::numeric_limits<float>::infinity());
        iv->start(0.0f);
        invalid.render(1024);
        invalid.expectCapturedFinite("NaN/Inf parameter assignments leave finite audio");
        invalid.tearDown();
        totalFailures += invalid.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("sfxr_node_oracle_test: OK (baseline characterization)\n");
        return 0;
    }
    std::fprintf(stderr, "sfxr_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
