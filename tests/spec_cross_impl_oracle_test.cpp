// spec_cross_impl_oracle_test.cpp
//
// Cross-implementation / spec-derived reference comparisons for standard
// LabSound nodes using independently generated NumPy/analytic exports checked
// into tests/reference_data. Uses the reusable NodeTestFixture reference
// comparison helpers (compareCapturedToReference / expectCapturedMatches...).
//
// Reference categories:
//  - W3C Web Audio / analytic spec-derived: Gain linear law, Oscillator
//    ideal sine reference plus independent analytic PolyBLEP references for
//    band-limited square/sawtooth/triangle, Biquad W3C/WebKit coefficient
//    impulse responses, StereoPanner equal-power law, Panner equal-power +
//    inverse-distance law, Delay linear-interpolated delay, Convolver linear
//    convolution (compared after the documented LabSound 8192-frame partition
//    latency).
//  - LabSound-specific extensions/quirks (documented in tests/README.md, not
//    claimed as W3C behavior): PolyBLEP band-limited (not alias-free)
//    square/sawtooth/triangle oscillator approximations, Oscillator
//    FAST_SINE/FALLING_SAWTOOTH/Custom modes, Convolver normalization
//    calibration/partition latency, and all ad hoc nodes (ADSR, SFXR,
//    PeakComp, DynamicsCompressor, Noise, PolyBLEP, SuperSaw, PWM,
//    SampledAudio scheduling/resampling details, HRTF).
#include "support/NodeTestFixture.h"
#include "support/ReferenceOracle.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConvolverNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/Logging.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

std::string ExportPath(const std::string & name)
{
    return std::string(LABSOUND_REFERENCE_DATA_DIR) + "/" + name + ".csv";
}

ReferenceExport LoadExportOrEmpty(const std::string & name, int & failures)
{
    ReferenceExport reference;
    std::string error;
    const std::string path = ExportPath(name);
    if (!LoadReferenceExport(path, reference, error))
    {
        std::fprintf(stderr, "FAIL: could not load reference export %s: %s\n",
                     path.c_str(), error.c_str());
        ++failures;
    }
    return reference;
}

class OscillatorRefFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(type);
        osc.frequency()->setValue(frequency);
        osc.frequency()->resetSmoothedValue();
        osc.amplitude()->setValue(amplitude);
        osc.amplitude()->resetSmoothedValue();
        osc.bias()->setValue(bias);
        osc.bias()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<OscillatorNode &>(node).start(0.0f);
    }

    OscillatorType type = SINE;
    float frequency = 440.0f;
    float amplitude = 0.5f;
    float bias = 0.0f;
};

double Wrap01(double x)
{
    return x - std::floor(x);
}

double BandLimitedBlep(double t, double dt)
{
    if (t < dt)
        return -std::pow(t / dt - 1.0, 2.0);
    if (t > 1.0 - dt)
        return std::pow((t - 1.0) / dt + 1.0, 2.0);
    return 0.0;
}

double BandLimitedBlamp(double t, double dt)
{
    if (t < dt)
    {
        t = t / dt - 1.0;
        return -1.0 / 3.0 * t * t * t;
    }
    if (t > 1.0 - dt)
    {
        t = (t - 1.0) / dt + 1.0;
        return 1.0 / 3.0 * t * t * t;
    }
    return 0.0;
}

// Independent analytic PolyBLEP references for the OscillatorNode mapping:
// SQUARE -> PolyBLEP square, SAWTOOTH -> descending PolyBLEP ramp,
// TRIANGLE -> PolyBLEP triangle.
std::vector<float> BandLimitedOscillatorReference(OscillatorType type, double hz,
                                                  double amp, int frames, double sr)
{
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    const double dt = hz / sr;
    double t = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        double y = 0.0;
        if (type == SQUARE)
        {
            const double t2 = Wrap01(t + 0.5);
            y = (t < 0.5) ? 1.0 : -1.0;
            y += BandLimitedBlep(t, dt) - BandLimitedBlep(t2, dt);
        }
        else if (type == SAWTOOTH)
        {
            const double tt = Wrap01(t);
            y = 1.0 - 2.0 * tt;
            y += BandLimitedBlep(tt, dt);
        }
        else if (type == TRIANGLE)
        {
            const double t1 = Wrap01(t + 0.25);
            const double t2 = Wrap01(t + 0.75);
            y = t * 4.0;
            if (y >= 3.0)
                y -= 4.0;
            else if (y > 1.0)
                y = 2.0 - y;
            y += 4.0 * dt * (BandLimitedBlamp(t1, dt) - BandLimitedBlamp(t2, dt));
        }
        out[static_cast<size_t>(i)] = static_cast<float>(amp * y);
        t = Wrap01(t + dt);
    }
    return out;
}

class GainRefFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Gain"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<OscillatorNode>(context());
        source->setType(SINE);
        source->frequency()->setValue(1000.0f);
        source->frequency()->resetSmoothedValue();
        source->amplitude()->setValue(0.5f);
        source->amplitude()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & gain = static_cast<GainNode &>(node);
        gain.gain()->setValue(0.25f);
        gain.gain()->resetSmoothedValue();
    }

    void teardownGraph() override { source.reset(); }
    std::shared_ptr<OscillatorNode> source;
};

class BiquadRefFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "BiquadFilter"; }

    void createDefaultInputs(AudioNode &) override
    {
        impulseBus = std::make_shared<AudioBus>(1, 1);
        impulseBus->setSampleRate(48000.0f);
        impulseBus->channel(0)->mutableData()[0] = 1.0f;
        impulse = std::make_shared<SampledAudioNode>(context());
        impulse->setBus(impulseBus);
        impulse->start(0.0f);
        connect(impulse, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & filter = static_cast<BiquadFilterNode &>(node);
        filter.setType(type);
        filter.frequency()->setValue(frequency);
        filter.frequency()->resetSmoothedValue();
        filter.q()->setValue(q);
        filter.q()->resetSmoothedValue();
        filter.gain()->setValue(gainDb);
        filter.gain()->resetSmoothedValue();
        filter.detune()->setValue(0.0f);
        filter.detune()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        impulse.reset();
        impulseBus.reset();
    }

    FilterType type = LOWPASS;
    float frequency = 3000.0f;
    float q = 2.0f;
    float gainDb = 0.0f;
    std::shared_ptr<SampledAudioNode> impulse;
    std::shared_ptr<AudioBus> impulseBus;
};

class StereoPannerRefFixture : public NodeTestFixture
{
public:
    StereoPannerRefFixture()
        : NodeTestFixture([]() {
              NodeFixtureConfig config;
              config.sampleRate = 48000.0f;
              config.outputChannels = 2;
              return config;
          }())
    {
    }

    const char * nodeTypeId() const override { return "StereoPanner"; }

    void createDefaultInputs(AudioNode &) override
    {
        left = std::make_shared<ConstantSourceNode>(context());
        left->offset()->setValue(leftLevel);
        left->offset()->resetSmoothedValue();
        left->start(0.0f);
        if (stereoInput)
        {
            right = std::make_shared<ConstantSourceNode>(context());
            right->offset()->setValue(rightLevel);
            right->offset()->resetSmoothedValue();
            right->start(0.0f);
            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            connect(left, merger, 0, 0);
            connect(right, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
        else
        {
            connect(left, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<StereoPannerNode &>(node);
        panner.pan()->setValue(pan);
        panner.pan()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        left.reset();
        right.reset();
        merger.reset();
    }

    bool stereoInput = false;
    float leftLevel = 1.0f;
    float rightLevel = 1.0f;
    float pan = 0.0f;
    std::shared_ptr<ConstantSourceNode> left;
    std::shared_ptr<ConstantSourceNode> right;
    std::shared_ptr<ChannelMergerNode> merger;
};

class DelayRefFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Delay"; }

    void createDefaultInputs(AudioNode &) override
    {
        impulseBus = std::make_shared<AudioBus>(1, 1);
        impulseBus->setSampleRate(48000.0f);
        impulseBus->channel(0)->mutableData()[0] = 1.0f;
        impulse = std::make_shared<SampledAudioNode>(context());
        impulse->setBus(impulseBus);
        impulse->start(0.0f);
        connect(impulse, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        static_cast<DelayNode &>(node).delayTime()->setFloat(delaySeconds);
    }

    void teardownGraph() override
    {
        impulse.reset();
        impulseBus.reset();
    }

    float delaySeconds = 100.5f / 48000.0f;
    std::shared_ptr<SampledAudioNode> impulse;
    std::shared_ptr<AudioBus> impulseBus;
};

class PannerRefFixture : public NodeTestFixture
{
public:
    PannerRefFixture()
        : NodeTestFixture([]() {
              NodeFixtureConfig config;
              config.sampleRate = 48000.0f;
              config.outputChannels = 2;
              return config;
          }())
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
        panner.setPanningModel(EQUALPOWER);
        panner.setDistanceModel(PannerNode::INVERSE_DISTANCE);
        panner.setRefDistance(1.0f);
        panner.setMaxDistance(10000.0f);
        panner.setRolloffFactor(1.0f);
        panner.setPosition(1.0f, 1.0f, 0.0f);
    }

    void teardownGraph() override { source.reset(); }
    std::shared_ptr<ConstantSourceNode> source;
};

class ConvolverRefFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Convolver"; }

    void createDefaultInputs(AudioNode &) override
    {
        inputBus = std::make_shared<AudioBus>(1, 64);
        inputBus->setSampleRate(48000.0f);
        float * data = inputBus->channel(0)->mutableData();
        for (int n = 0; n < 64; ++n)
            data[n] = static_cast<float>(0.25 * std::sin(0.17 * n) +
                                         0.1 * std::cos(0.03 * n));
        input = std::make_shared<SampledAudioNode>(context());
        input->setBus(inputBus);
        input->start(0.0f);
        connect(input, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        impulse = std::make_shared<AudioBus>(1, 16);
        impulse->setSampleRate(48000.0f);
        float * taps = impulse->channel(0)->mutableData();
        for (int i = 0; i < 16; ++i)
            taps[i] = 0.0f;
        taps[0] = 0.5f;
        taps[1] = -0.25f;
        taps[2] = 0.125f;
        taps[3] = 0.0625f;
        auto & conv = static_cast<ConvolverNode &>(node);
        conv.setNormalize(false);
        conv.setImpulse(impulse);
    }

    void teardownGraph() override
    {
        input.reset();
        inputBus.reset();
        impulse.reset();
    }

    std::shared_ptr<SampledAudioNode> input;
    std::shared_ptr<AudioBus> inputBus;
    std::shared_ptr<AudioBus> impulse;
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    // Reusable loader failure path + metadata sanity.
    {
        ReferenceExport missing;
        std::string error;
        const bool loaded = LoadReferenceExport(ExportPath("does_not_exist"), missing, error);
        if (loaded || error.empty())
        {
            std::fprintf(stderr, "FAIL: missing reference export should fail with error\n");
            ++totalFailures;
        }
        ReferenceExport probe;
        if (!LoadReferenceExport(ExportPath("osc_sine_440_48000"), probe, error) ||
            probe.sampleRate != 48000 || probe.channels != 1 || probe.frames() != 256 ||
            probe.source.empty())
        {
            std::fprintf(stderr, "FAIL: loaded reference export metadata mismatch\n");
            ++totalFailures;
        }
    }

    // Oscillator references: sine matches the checked-in ideal spec export;
    // square/sawtooth/triangle match independent band-limited analytic PolyBLEP
    // references (OscillatorNode is a PolyBLEPNode subclass for issue #195).
    {
        struct WaveCase
        {
            OscillatorType type;
            const char * exportName;
            const char * label;
        };
        const WaveCase waves[] = {
            {SINE, "osc_sine_440_48000", "spec reference sine"},
            {SQUARE, nullptr, "band-limited reference square"},
            {SAWTOOTH, nullptr, "band-limited reference sawtooth"},
            {TRIANGLE, nullptr, "band-limited reference triangle"},
        };
        for (const WaveCase & w : waves)
        {
            int loadFailures = 0;
            OscillatorRefFixture fixture;
            fixture.type = w.type;
            fixture.frequency = 440.0f;
            fixture.amplitude = 0.5f;
            fixture.expect(fixture.setUp(),
                           std::string(w.label) + " fixture sets up: " + fixture.error());
            fixture.render(256);
            fixture.expectCapturedFinite(std::string(w.label) + " finite");
            if (w.exportName)
            {
                const ReferenceExport reference =
                    LoadExportOrEmpty(w.exportName, loadFailures);
                totalFailures += loadFailures;
                fixture.expectCapturedMatchesReference(reference, 2e-3f, w.label);
            }
            else
            {
                const std::vector<float> reference =
                    BandLimitedOscillatorReference(w.type, 440.0, 0.5, 256, 48000.0);
                const float * got = fixture.captured().channelData(0);
                double maxErr = 0.0;
                for (int n = 0; n < 256 && got; ++n)
                    maxErr = std::max(maxErr, std::fabs(double(got[n]) -
                                                       double(reference[static_cast<size_t>(n)])));
                fixture.expect(maxErr <= 2e-3,
                               std::string(w.label) + " maxAbsError=" +
                                   std::to_string(maxErr));
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Gain linear reference export + helper negative comparison check.
    {
        int loadFailures = 0;
        const ReferenceExport reference =
            LoadExportOrEmpty("gain_sine_1000_gain025_48000", loadFailures);
        totalFailures += loadFailures;
        GainRefFixture fixture;
        fixture.expect(fixture.setUp(), "gain reference fixture sets up: " + fixture.error());
        fixture.render(256);
        fixture.expectCapturedFinite("gain reference finite");
        fixture.expectCapturedMatchesReference(reference, 2e-3f, "spec reference gain sine");
        if (!reference.samples.empty())
        {
            const ReferenceExport wrong =
                LoadExportOrEmpty("osc_square_440_48000", loadFailures);
            const ReferenceComparison comparison =
                fixture.compareCapturedToReference(wrong, 1e-4);
            fixture.expect(comparison.formatMatch && !comparison.passed &&
                               comparison.maxAbsError > 1e-4 &&
                               !comparison.error.empty(),
                           "reference helper rejects mismatched reference with error metrics");
        }
        totalFailures += loadFailures;
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Biquad W3C/WebKit coefficient reference impulse responses.
    {
        struct BiquadCase
        {
            FilterType type;
            float frequency;
            float q;
            float gainDb;
            const char * exportName;
            const char * label;
        };
        const BiquadCase cases[] = {
            {LOWPASS, 3000.0f, 2.0f, 0.0f, "biquad_lowpass_3000_q2_48000",
             "spec reference biquad lowpass"},
            {PEAKING, 2000.0f, 1.5f, 6.0f, "biquad_peaking_2000_q1p5_gain6_48000",
             "spec reference biquad peaking"},
        };
        for (const BiquadCase & c : cases)
        {
            int loadFailures = 0;
            const ReferenceExport reference = LoadExportOrEmpty(c.exportName, loadFailures);
            totalFailures += loadFailures;
            BiquadRefFixture fixture;
            fixture.type = c.type;
            fixture.frequency = c.frequency;
            fixture.q = c.q;
            fixture.gainDb = c.gainDb;
            fixture.expect(fixture.setUp(),
                           std::string(c.label) + " fixture sets up: " + fixture.error());
            fixture.render(256);
            fixture.expectCapturedFinite(std::string(c.label) + " finite");
            fixture.expectCapturedMatchesReference(reference, 4e-3f, c.label);
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // StereoPanner W3C equal-power mono/stereo formulas.
    {
        int loadFailures = 0;
        const ReferenceExport monoRef =
            LoadExportOrEmpty("stereopanner_mono_pan_m0p5_48000", loadFailures);
        StereoPannerRefFixture mono;
        mono.stereoInput = false;
        mono.leftLevel = 0.6f;
        mono.pan = -0.5f;
        mono.expect(mono.setUp(), "stereo panner mono reference sets up");
        mono.render(64);
        mono.expectCapturedMatchesReference(monoRef, 2e-3f,
                                            "spec reference stereo panner mono pan");
        mono.tearDown();
        totalFailures += loadFailures + mono.failures();

        loadFailures = 0;
        const ReferenceExport stereoRef =
            LoadExportOrEmpty("stereopanner_stereo_pan_p0p5_48000", loadFailures);
        StereoPannerRefFixture stereo;
        stereo.stereoInput = true;
        stereo.leftLevel = 0.8f;
        stereo.rightLevel = 0.2f;
        stereo.pan = 0.5f;
        stereo.expect(stereo.setUp(), "stereo panner stereo reference sets up");
        stereo.render(64);
        stereo.expectCapturedMatchesReference(stereoRef, 2e-3f,
                                              "spec reference stereo panner stereo pan");
        stereo.tearDown();
        totalFailures += loadFailures + stereo.failures();
    }

    // Delay fractional linear interpolation reference.
    {
        int loadFailures = 0;
        const ReferenceExport reference =
            LoadExportOrEmpty("delay_impulse_100p5_48000", loadFailures);
        totalFailures += loadFailures;
        DelayRefFixture fixture;
        fixture.delaySeconds = 100.5f / 48000.0f;
        fixture.expect(fixture.setUp(), "delay reference fixture sets up");
        fixture.render(256);
        fixture.expectCapturedFinite("delay reference finite");
        fixture.expectCapturedMatchesReference(reference, 2e-2f,
                                               "spec reference fractional delay");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Panner equal-power + inverse-distance reference.
    {
        int loadFailures = 0;
        const ReferenceExport reference =
            LoadExportOrEmpty("panner_inverse_x1_y1_48000", loadFailures);
        totalFailures += loadFailures;
        PannerRefFixture fixture;
        fixture.expect(fixture.setUp(), "panner reference fixture sets up");
        fixture.render(64);
        fixture.expectCapturedFinite("panner reference finite");
        fixture.expectCapturedMatchesReference(reference, 4e-3f,
                                               "spec reference panner equal-power/distance");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Convolver direct NumPy convolution, compared after documented latency.
    {
        int loadFailures = 0;
        const ReferenceExport reference = LoadExportOrEmpty("convolver_direct_48000", loadFailures);
        totalFailures += loadFailures;
        constexpr int kConvolverLatency = 8192;
        ConvolverRefFixture fixture;
        fixture.expect(fixture.setUp(), "convolver reference fixture sets up");
        fixture.render(kConvolverLatency + reference.frames());
        fixture.expectCapturedFinite("convolver reference finite");
        fixture.expectCapturedMatchesReference(reference, 1e-3f,
                                               "cross-impl NumPy convolution reference",
                                               kConvolverLatency);
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("spec_cross_impl_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "spec_cross_impl_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
