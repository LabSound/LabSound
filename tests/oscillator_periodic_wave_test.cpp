// oscillator_periodic_wave_test.cpp
//
// Coverage for W3C-style custom oscillator waveforms (issue #180):
//  - AudioContext::createPeriodicWave and direct PeriodicWave construction
//  - OscillatorNode::setPeriodicWave selects CUSTOM and renders the tables
//  - missing (null) CUSTOM wave renders finite silence
//  - frequency/detune/amplitude/bias laws
//  - normalization disable option and waveform shape/phase continuity
//  - band-limited table alias reduction and invalid coefficient validation
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PeriodicWave.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;

class PeriodicWaveFixture : public NodeTestFixture
{
public:
    using WaveFactory = std::function<std::shared_ptr<PeriodicWave>(AudioContext &)>;

    explicit PeriodicWaveFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(initialType);
        osc.frequency()->setValue(frequency);
        osc.frequency()->resetSmoothedValue();
        osc.detune()->setValue(detune);
        osc.detune()->resetSmoothedValue();
        osc.amplitude()->setValue(amplitude);
        osc.amplitude()->resetSmoothedValue();
        osc.bias()->setValue(bias);
        osc.bias()->resetSmoothedValue();
        if (waveFactory)
            osc.setPeriodicWave(waveFactory(context()));
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<OscillatorNode &>(node).start(0.0f);
    }

    OscillatorType initialType = CUSTOM;
    float frequency = 440.0f;
    float detune = 0.0f;
    float amplitude = 0.5f;
    float bias = 0.0f;
    bool autoStart = true;
    WaveFactory waveFactory;
};

PeriodicWaveFixture::WaveFactory ContextSineWave(float amplitude = 1.0f)
{
    return [amplitude](AudioContext & ac) {
        std::vector<float> real(2, 0.0f);
        std::vector<float> imag(2, 0.0f);
        imag[1] = amplitude;
        return ac.createPeriodicWave(real, imag);
    };
}

PeriodicWaveFixture::WaveFactory DirectSineWave(float amplitude = 1.0f)
{
    return [amplitude](AudioContext & ac) {
        std::vector<float> real(2, 0.0f);
        std::vector<float> imag(2, 0.0f);
        imag[1] = amplitude;
        return std::make_shared<PeriodicWave>(ac.sampleRate(), real, imag);
    };
}

double MeanOf(const CapturedAudio & audio)
{
    const float * data = audio.channelData(0);
    double sum = 0.0;
    for (int i = 0; i < audio.frames && data; ++i)
        sum += double(data[i]);
    return audio.frames > 0 ? sum / double(audio.frames) : 0.0;
}

double MaxAbsErrorAnalyticSine(const CapturedAudio & audio,
                               double hz,
                               double amp,
                               double bias,
                               int sampleRate,
                               int begin = 0,
                               int end = -1)
{
    const float * data = audio.channelData(0);
    if (end < 0)
        end = audio.frames;
    const double omega = 2.0 * kPi * hz / double(sampleRate);
    double maxErr = 0.0;
    for (int i = begin; i < end && data; ++i)
    {
        const double expected = bias + amp * std::sin(omega * double(i));
        maxErr = std::max(maxErr, std::fabs(double(data[i]) - expected));
    }
    return maxErr;
}

bool ExpectThrows(const std::function<void()> & fn)
{
    try
    {
        fn();
    }
    catch (const std::exception &)
    {
        return true;
    }
    catch (...)
    {
        return true;
    }
    return false;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // CUSTOM without a wave remains silence; setPeriodicWave selects CUSTOM and
    // installs the wave. Context factory and direct construction both work.
    {
        PeriodicWaveFixture noWave;
        noWave.initialType = SINE;
        noWave.expect(noWave.setUp(), "custom-without-wave fixture sets up");
        auto * osc = noWave.nodeAs<OscillatorNode>();
        noWave.expect(osc != nullptr, "custom-without-wave node constructed");
        if (osc)
            osc->setPeriodicWave(nullptr);
        noWave.expect(osc && osc->periodicWave() == nullptr, "null setPeriodicWave leaves wave null");
        noWave.expect(osc && osc->type() == CUSTOM, "setPeriodicWave(nullptr) selects CUSTOM");
        noWave.render(512);
        noWave.expectCapturedFinite("custom-without-wave finite");
        noWave.expectCapturedSilent(1e-7, "custom-without-wave silent");
        noWave.tearDown();
        totalFailures += noWave.failures();

        PeriodicWaveFixture contextFactory;
        contextFactory.waveFactory = ContextSineWave();
        contextFactory.frequency = 1000.0f;
        contextFactory.amplitude = 0.5f;
        contextFactory.expect(contextFactory.setUp(), "context PeriodicWave fixture sets up");
        osc = contextFactory.nodeAs<OscillatorNode>();
        contextFactory.expect(osc && osc->periodicWave() != nullptr,
                              "context createPeriodicWave installs a wave");
        contextFactory.expect(osc && osc->type() == CUSTOM,
                              "setPeriodicWave selects CUSTOM");
        contextFactory.render(2048);
        contextFactory.expectCapturedFinite("context periodic wave finite");
        contextFactory.expect(MaxAbsErrorAnalyticSine(contextFactory.captured(), 1000.0, 0.5, 0.0, 48000) < 0.01,
                              "context-created PeriodicWave sine shape");
        const ToneMeasurement tone = MeasureTone(contextFactory.captured().channelData(0), 2048, 48000, 4096);
        contextFactory.expect(CheckToneFrequency(tone, 1000.0).passed,
                              "context periodic wave frequency");
        contextFactory.expect(CheckToneAmplitude(tone, 0.5).passed,
                              "context periodic wave amplitude");
        contextFactory.tearDown();
        totalFailures += contextFactory.failures();

        PeriodicWaveFixture directCtor;
        directCtor.waveFactory = DirectSineWave();
        directCtor.frequency = 1000.0f;
        directCtor.amplitude = 0.5f;
        directCtor.expect(directCtor.setUp(), "direct PeriodicWave fixture sets up");
        directCtor.render(2048);
        directCtor.expectCapturedFinite("direct periodic wave finite");
        directCtor.expect(MaxAbsErrorAnalyticSine(directCtor.captured(), 1000.0, 0.5, 0.0, 48000) < 0.01,
                          "directly-constructed PeriodicWave sine shape");
        directCtor.tearDown();
        totalFailures += directCtor.failures();

        // Real coefficients produce a cosine waveform (phase 0 = +1).
        PeriodicWaveFixture cosine;
        cosine.waveFactory = [](AudioContext & ac) {
            std::vector<float> real(2, 0.0f);
            std::vector<float> imag(2, 0.0f);
            real[1] = 1.0f;
            return ac.createPeriodicWave(real, imag);
        };
        cosine.frequency = 1000.0f;
        cosine.amplitude = 0.5f;
        cosine.expect(cosine.setUp(), "cosine PeriodicWave fixture sets up");
        cosine.render(1024);
        cosine.expectCapturedFinite("cosine periodic wave finite");
        {
            const float * samples = cosine.captured().channelData(0);
            const double omega = 2.0 * kPi * 1000.0 / 48000.0;
            double maxErr = 0.0;
            for (int i = 0; i < 1024 && samples; ++i)
                maxErr = std::max(maxErr, std::fabs(double(samples[i]) - 0.5 * std::cos(omega * double(i))));
            cosine.expect(maxErr < 0.01, "real Fourier coefficients produce cosine waveform");
        }
        cosine.tearDown();
        totalFailures += cosine.failures();

        // Basic waveform PeriodicWave factory path.
        PeriodicWaveFixture basic;
        basic.waveFactory = [](AudioContext & ac) { return ac.createPeriodicWave(SINE); };
        basic.frequency = 1000.0f;
        basic.amplitude = 0.5f;
        basic.expect(basic.setUp(), "basic PeriodicWave fixture sets up");
        basic.render(1024);
        basic.expectCapturedFinite("basic periodic wave finite");
        basic.expect(MaxAbsErrorAnalyticSine(basic.captured(), 1000.0, 0.5, 0.0, 48000) < 0.01,
                     "basic PeriodicWave factory renders sine");
        basic.tearDown();
        totalFailures += basic.failures();

        // PeriodicWave rendering works at every tested context sample rate.
        for (float rate : {44100.0f, 48000.0f, 96000.0f})
        {
            NodeFixtureConfig config;
            config.sampleRate = rate;
            PeriodicWaveFixture rateFixture(config);
            rateFixture.waveFactory = ContextSineWave();
            rateFixture.frequency = 1000.0f;
            rateFixture.amplitude = 0.5f;
            const std::string label = "PeriodicWave at " + std::to_string(int(rate)) + " Hz";
            rateFixture.expect(rateFixture.setUp(), label + " fixture sets up");
            rateFixture.render(2048);
            rateFixture.expectCapturedFinite(label + " finite");
            rateFixture.expect(MaxAbsErrorAnalyticSine(rateFixture.captured(), 1000.0, 0.5, 0.0,
                                                       int(rate)) < 0.015,
                               label + " sine shape");
            rateFixture.tearDown();
            totalFailures += rateFixture.failures();
        }
    }

    // Frequency, detune, amplitude, and bias laws apply to CUSTOM waves.
    {
        PeriodicWaveFixture fixture;
        fixture.waveFactory = ContextSineWave();
        fixture.frequency = 500.0f;
        fixture.detune = 1200.0f;
        fixture.amplitude = 0.25f;
        fixture.bias = 0.1f;
        fixture.expect(fixture.setUp(), "custom law fixture sets up");
        fixture.render(4800);
        fixture.expectCapturedFinite("custom law finite");
        fixture.expectCapturedPeakNear(0.35, 0.02, 0, "custom amplitude+bias peak");
        const double expectedRms = std::sqrt(0.1 * 0.1 + (0.25 * 0.25) / 2.0);
        fixture.expectCapturedRmsNear(expectedRms, 0.02, 0, "custom amplitude+bias RMS");
        const ToneMeasurement tone = MeasureTone(fixture.captured().channelData(0), 4800, 48000, 8192);
        fixture.expect(CheckToneFrequency(tone, 1000.0).passed,
                       "custom detune +1200 doubles frequency");
        fixture.expect(std::fabs(MeanOf(fixture.captured()) - 0.1) < 0.01,
                       "custom bias adds expected DC offset");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // disableNormalization leaves the Fourier coefficient scale intact; the
    // default normalizes the waveform peak to 1.
    {
        PeriodicWaveFixture normalized;
        normalized.waveFactory = ContextSineWave(2.0f);
        normalized.frequency = 440.0f;
        normalized.amplitude = 1.0f;
        normalized.bias = 0.0f;
        normalized.expect(normalized.setUp(), "normalized fixture sets up");
        normalized.render(1024);
        normalized.expectCapturedFinite("normalized finite");
        normalized.expectCapturedPeakNear(1.0, 0.01, 0, "normalized peak is 1");

        PeriodicWaveFixture unnormalized;
        unnormalized.waveFactory = [](AudioContext & ac) {
            std::vector<float> real(2, 0.0f);
            std::vector<float> imag(2, 0.0f);
            imag[1] = 2.0f;
            return ac.createPeriodicWave(real, imag, true);
        };
        unnormalized.frequency = 440.0f;
        unnormalized.amplitude = 1.0f;
        unnormalized.bias = 0.0f;
        unnormalized.expect(unnormalized.setUp(), "unnormalized fixture sets up");
        unnormalized.render(1024);
        unnormalized.expectCapturedFinite("unnormalized finite");
        unnormalized.expectCapturedPeakNear(2.0, 0.02, 0, "disableNormalization preserves coefficient scale");
        normalized.tearDown();
        unnormalized.tearDown();
        totalFailures += normalized.failures();
        totalFailures += unnormalized.failures();
    }

    // Switching between a PolyBLEP waveform and a CUSTOM PeriodicWave retains
    // phase continuity in both directions.
    {
        PeriodicWaveFixture fixture;
        fixture.initialType = SINE;
        fixture.frequency = 1000.0f;
        fixture.amplitude = 0.5f;
        fixture.expect(fixture.setUp(), "phase continuity fixture sets up");
        fixture.render(1024);
        fixture.expectCapturedFinite("phase continuity first segment finite");

        auto * osc = fixture.nodeAs<OscillatorNode>();
        std::vector<float> real(2, 0.0f);
        std::vector<float> imag(2, 0.0f);
        imag[1] = 1.0f;
        auto wave = fixture.context().createPeriodicWave(real, imag);
        if (osc)
            osc->setPeriodicWave(wave);
        fixture.render(1024);
        fixture.expectCapturedFinite("phase continuity custom segment finite");
        fixture.expect(MaxAbsErrorAnalyticSine(fixture.captured(), 1000.0, 0.5, 0.0, 48000, 0, 2048) < 0.01,
                       "PolyBLEP-sine to custom-sine transition preserves phase");

        if (osc)
            osc->setType(SINE);
        fixture.render(1024);
        fixture.expectCapturedFinite("phase continuity returned-sine segment finite");
        fixture.expect(MaxAbsErrorAnalyticSine(fixture.captured(), 1000.0, 0.5, 0.0, 48000) < 0.01,
                       "custom-to-PolyBLEP-sine transition preserves phase");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Band-limited tables reduce high-frequency alias peaks relative to a
    // naive band-unlimited square/saw waveform.
    {
        PeriodicWaveFixture fixture;
        fixture.waveFactory = [](AudioContext & ac) {
            std::vector<float> real(129, 0.0f);
            std::vector<float> imag(129, 0.0f);
            for (int n = 1; n < 129; ++n)
                imag[static_cast<size_t>(n)] =
                    static_cast<float>((2.0 / (double(n) * kPi)) * ((n & 1) ? 1.0 : -1.0));
            return ac.createPeriodicWave(real, imag);
        };
        fixture.frequency = 5000.0f;
        fixture.amplitude = 0.5f;
        fixture.expect(fixture.setUp(), "custom alias fixture sets up");
        fixture.render(16384);
        fixture.expectCapturedFinite("custom alias finite");
        const AliasResult customAlias =
            MeasureAlias(fixture.captured().channelData(0), 16384, 48000, 5000.0, 10, 16384);
        fixture.expect(customAlias.valid, "custom alias measurement valid");

        // Naive sawtooth reference using the same phase convention.
        std::vector<float> naive(16384);
        double phase = 0.0;
        for (int i = 0; i < 16384; ++i)
        {
            naive[static_cast<size_t>(i)] = static_cast<float>(0.5 * (1.0 - 2.0 * phase));
            phase += 5000.0 / 48000.0;
            phase -= std::floor(phase);
        }
        const AliasResult naiveAlias =
            MeasureAlias(naive.data(), 16384, 48000, 5000.0, 10, 16384);
        fixture.expect(naiveAlias.valid, "naive alias measurement valid");
        fixture.expect(customAlias.aliasPeakDbRelative < naiveAlias.aliasPeakDbRelative - 3.0,
                       "custom PeriodicWave band-limits aliasing (wave=" +
                           std::to_string(customAlias.aliasPeakDbRelative) +
                           " naive=" + std::to_string(naiveAlias.aliasPeakDbRelative) + ")");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Validation: coefficient arrays must be non-empty and equal length,
    // sample rate must be valid, and basic waveform types must be supported.
    {
        const bool rejectsEmpty = ExpectThrows([]() {
            std::vector<float> empty;
            PeriodicWave wave(48000.0f, empty, empty);
        });
        const bool rejectsMismatch = ExpectThrows([]() {
            std::vector<float> real(2, 0.0f);
            std::vector<float> imag(3, 0.0f);
            PeriodicWave wave(48000.0f, real, imag);
        });
        const bool rejectsSampleRate = ExpectThrows([]() {
            std::vector<float> real(2, 0.0f);
            std::vector<float> imag(2, 0.0f);
            PeriodicWave wave(0.0f, real, imag);
        });
        const bool rejectsBasic = ExpectThrows([]() {
            PeriodicWave wave(48000.0f, CUSTOM);
        });
        if (!rejectsEmpty)
            std::fprintf(stderr, "FAIL: PeriodicWave accepts empty coefficients\n");
        if (!rejectsMismatch)
            std::fprintf(stderr, "FAIL: PeriodicWave accepts mismatched coefficients\n");
        if (!rejectsSampleRate)
            std::fprintf(stderr, "FAIL: PeriodicWave accepts non-positive sample rate\n");
        if (!rejectsBasic)
            std::fprintf(stderr, "FAIL: PeriodicWave accepts unsupported basic waveform\n");
        totalFailures += (!rejectsEmpty) + (!rejectsMismatch) + (!rejectsSampleRate) + (!rejectsBasic);
    }

    if (totalFailures == 0)
    {
        std::printf("oscillator_periodic_wave_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "oscillator_periodic_wave_test: %d failure(s)\n", totalFailures);
    return 1;
}
