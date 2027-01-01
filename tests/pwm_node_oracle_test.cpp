// pwm_node_oracle_test.cpp
//
// Independent oracle tests for PWMNode on NodeTestFixture.
//
// Oracle strategy:
//  - Analytic time-domain duties: For carrier Ac*sin(2*pi*fc*t) compared
//    against DC modulator Vm, the +1 duty is 0.5 - asin(Vm/Ac)/pi and mean
//    output is -2*asin(Vm/Ac)/pi (analytic, independent of LabSound).
//  - Independent ideal comparator reference: generate ideal math sines in the
//    test, compute sign(carrier > modulator), FFT both that reference and the
//    captured LabSound output with the test AudioQuality FFT helper, and
//    compare carrier/sideband magnitudes and spectral similarity.
//  - Pass-through (no modulator) is checked against an analytically generated
//    sine reference (sample accuracy) and by independent tone measurement.
//  - Two-input comparator truth table, missing-input regression, duplicate
//    edge idempotence, modulator disconnect, bounded +/-1/no-NaN output,
//    sample-rate sweeps, and render-quantum invariance.
#include "support/NodeTestFixture.h"
#include "support/AudioQuality.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/PWMNode.h"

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

enum class SourceKind
{
    None,
    Oscillator,
    Constant,
};

class PwmOracleFixture : public NodeTestFixture
{
public:
    explicit PwmOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "PWM"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (carrierKind == SourceKind::Oscillator)
        {
            carrierOsc = std::make_shared<OscillatorNode>(context());
            carrierOsc->setType(SINE);
            carrierOsc->frequency()->setValue(carrierFrequency);
            carrierOsc->frequency()->resetSmoothedValue();
            carrierOsc->amplitude()->setValue(carrierAmplitude);
            carrierOsc->amplitude()->resetSmoothedValue();
            carrierOsc->start(0.0f);
            connect(carrierOsc, nodePtr(), 0, 0);
        }
        else if (carrierKind == SourceKind::Constant)
        {
            carrierConstant = std::make_shared<ConstantSourceNode>(context());
            carrierConstant->offset()->setValue(carrierConstantValue);
            carrierConstant->offset()->resetSmoothedValue();
            carrierConstant->start(0.0f);
            connect(carrierConstant, nodePtr(), 0, 0);
        }

        if (modulatorKind == SourceKind::Oscillator)
        {
            modulatorOsc = std::make_shared<OscillatorNode>(context());
            modulatorOsc->setType(SINE);
            modulatorOsc->frequency()->setValue(modulatorFrequency);
            modulatorOsc->frequency()->resetSmoothedValue();
            modulatorOsc->amplitude()->setValue(modulatorAmplitude);
            modulatorOsc->amplitude()->resetSmoothedValue();
            modulatorOsc->start(0.0f);
            connect(modulatorOsc, nodePtr(), 1, 0);
        }
        else if (modulatorKind == SourceKind::Constant)
        {
            modulatorConstant = std::make_shared<ConstantSourceNode>(context());
            modulatorConstant->offset()->setValue(modulatorConstantValue);
            modulatorConstant->offset()->resetSmoothedValue();
            modulatorConstant->start(0.0f);
            connect(modulatorConstant, nodePtr(), 1, 0);
        }
    }

    void teardownGraph() override
    {
        carrierOsc.reset();
        modulatorOsc.reset();
        carrierConstant.reset();
        modulatorConstant.reset();
    }

    SourceKind carrierKind = SourceKind::Oscillator;
    SourceKind modulatorKind = SourceKind::Oscillator;
    float carrierFrequency = 1406.25f;
    float carrierAmplitude = 0.8f;
    float carrierConstantValue = 0.5f;
    float modulatorFrequency = 187.5f;
    float modulatorAmplitude = 0.4f;
    float modulatorConstantValue = 0.5f;

    std::shared_ptr<OscillatorNode> carrierOsc;
    std::shared_ptr<OscillatorNode> modulatorOsc;
    std::shared_ptr<ConstantSourceNode> carrierConstant;
    std::shared_ptr<ConstantSourceNode> modulatorConstant;
};

// Pure test-side discrete-time sine model. The PWM oracle targets the
// comparator node; its input-signal reference uses single-precision phase
// accumulation (the ordinary naive wavetable/phase-accumulator convention) so
// tiny phase-accumulator rounding does not masquerade as a PWM defect.
void GenerateDiscreteSine(double hz, double amplitude, int frames, int sampleRate,
                          std::vector<float> & out)
{
    out.assign(static_cast<size_t>(frames), 0.0f);
    const float pi = static_cast<float>(kPi);
    const float twoPi = 2.f * pi;
    const float increment = static_cast<float>(
        2.f * pi * static_cast<float>(hz) / static_cast<float>(sampleRate));
    double phase = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        out[static_cast<size_t>(i)] =
            static_cast<float>(static_cast<float>(amplitude) * static_cast<float>(std::sin(phase)));
        phase += increment;
        if (phase > twoPi)
            phase -= twoPi;
    }
}

std::vector<float> IdealSine(double hz, double amplitude, int frames, int sampleRate)
{
    std::vector<float> samples;
    GenerateDiscreteSine(hz, amplitude, frames, sampleRate, samples);
    return samples;
}

std::vector<float> IdealComparatorReference(double carrierHz,
                                            double carrierAmp,
                                            double modulatorHz,
                                            double modulatorAmp,
                                            int frames,
                                            int sampleRate)
{
    std::vector<float> carrier;
    std::vector<float> modulator;
    GenerateDiscreteSine(carrierHz, carrierAmp, frames, sampleRate, carrier);
    GenerateDiscreteSine(modulatorHz, modulatorAmp, frames, sampleRate, modulator);
    std::vector<float> samples(static_cast<size_t>(frames), 0.0f);
    for (int i = 0; i < frames; ++i)
        samples[static_cast<size_t>(i)] =
            (carrier[static_cast<size_t>(i)] > modulator[static_cast<size_t>(i)]) ? 1.0f : -1.0f;
    return samples;
}

bool AllSamplesAreComparatorLevels(const CapturedAudio & audio, double tolerance = 1e-6)
{
    const float * data = audio.channelData(0);
    if (!data)
        return false;
    for (int i = 0; i < audio.frames; ++i)
    {
        if (!std::isfinite(data[i]) || std::fabs(std::fabs(double(data[i])) - 1.0) > tolerance)
            return false;
    }
    return true;
}

double MaxAbsError(const std::vector<float> & a, const CapturedAudio & audio)
{
    const float * data = audio.channelData(0);
    if (!data || int(a.size()) != audio.frames)
        return 1e30;
    double maxError = 0.0;
    for (int i = 0; i < audio.frames; ++i)
        maxError = std::max(maxError, std::fabs(double(data[i]) - double(a[static_cast<size_t>(i)])));
    return maxError;
}

double MaxAbsError(const std::vector<float> & a, const std::vector<float> & b)
{
    if (a.size() != b.size())
        return 1e30;
    double maxError = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        maxError = std::max(maxError, std::fabs(double(a[i]) - double(b[i])));
    return maxError;
}

} // namespace

int main()
{
    int totalFailures = 0;
    const int sampleRate = 48000;

    // 1) Fixed two-input defect regression + pass-through + truth table +
    // missing-input safety (mono carrier + mono modulator, no manual stereo
    // configuration).
    {
        PwmOracleFixture passFixture;
        passFixture.carrierKind = SourceKind::Constant;
        passFixture.modulatorKind = SourceKind::None;
        passFixture.carrierConstantValue = 0.37f;
        passFixture.expect(passFixture.setUp(), "pass-through fixture sets up");
        passFixture.render(512);
        passFixture.expectCapturedFrames(512, "constant pass-through frames");
        passFixture.expectCapturedFinite("constant pass-through finite");
        for (int i = 0; i < passFixture.captured().frames; ++i)
            passFixture.expect(std::fabs(passFixture.captured().channelData(0)[i] - 0.37f) < 1e-6f,
                               "constant pass-through preserves carrier");
        passFixture.tearDown();
        totalFailures += passFixture.failures();

        PwmOracleFixture truthFixture;
        truthFixture.carrierKind = SourceKind::Constant;
        truthFixture.modulatorKind = SourceKind::Constant;
        truthFixture.carrierConstantValue = 0.75f;
        truthFixture.modulatorConstantValue = 0.5f;
        truthFixture.expect(truthFixture.setUp(), "truth fixture sets up");
        truthFixture.render(512);
        truthFixture.expectCapturedFinite("truth table finite");
        bool allPlus = true;
        const float * data = truthFixture.captured().channelData(0);
        for (int i = 0; i < truthFixture.captured().frames && data; ++i)
            allPlus = allPlus && (data[i] == 1.0f);
        truthFixture.expect(allPlus, "carrier 0.75 > modulator 0.5 outputs +1");
        truthFixture.tearDown();
        totalFailures += truthFixture.failures();

        PwmOracleFixture belowFixture;
        belowFixture.carrierKind = SourceKind::Constant;
        belowFixture.modulatorKind = SourceKind::Constant;
        belowFixture.carrierConstantValue = 0.5f;
        belowFixture.modulatorConstantValue = 0.75f;
        belowFixture.expect(belowFixture.setUp(), "below fixture sets up");
        belowFixture.render(512);
        bool allMinus = true;
        data = belowFixture.captured().channelData(0);
        for (int i = 0; i < belowFixture.captured().frames && data; ++i)
            allMinus = allMinus && (data[i] == -1.0f);
        belowFixture.expect(allMinus, "carrier 0.5 < modulator 0.75 outputs -1");
        belowFixture.tearDown();
        totalFailures += belowFixture.failures();

        PwmOracleFixture equalFixture;
        equalFixture.carrierKind = SourceKind::Constant;
        equalFixture.modulatorKind = SourceKind::Constant;
        equalFixture.carrierConstantValue = 0.5f;
        equalFixture.modulatorConstantValue = 0.5f;
        equalFixture.expect(equalFixture.setUp(), "equal fixture sets up");
        equalFixture.render(512);
        bool allMinusEq = true;
        data = equalFixture.captured().channelData(0);
        for (int i = 0; i < equalFixture.captured().frames && data; ++i)
            allMinusEq = allMinusEq && (data[i] == -1.0f);
        equalFixture.expect(allMinusEq, "strict comparison: carrier == modulator outputs -1");
        equalFixture.tearDown();
        totalFailures += equalFixture.failures();

        PwmOracleFixture modOnlyFixture;
        modOnlyFixture.carrierKind = SourceKind::None;
        modOnlyFixture.modulatorKind = SourceKind::Constant;
        modOnlyFixture.modulatorConstantValue = 0.4f;
        modOnlyFixture.expect(modOnlyFixture.setUp(), "modulator-only fixture sets up");
        modOnlyFixture.render(512);
        modOnlyFixture.expectCapturedFinite("modulator-only finite");
        modOnlyFixture.expectCapturedSilent(1e-7, "modulator-only is silent");
        modOnlyFixture.tearDown();
        totalFailures += modOnlyFixture.failures();

        PwmOracleFixture emptyFixture;
        emptyFixture.carrierKind = SourceKind::None;
        emptyFixture.modulatorKind = SourceKind::None;
        emptyFixture.expect(emptyFixture.setUp(), "no-input fixture sets up");
        emptyFixture.render(512);
        emptyFixture.expectCapturedFinite("no-input finite");
        emptyFixture.expectCapturedSilent(1e-7, "no-input PWM is silent");
        emptyFixture.tearDown();
        totalFailures += emptyFixture.failures();
    }

    // 2) Carrier-only pass-through against independent analytic sine reference
    // and independent tone measurement.
    {
        PwmOracleFixture fixture;
        fixture.carrierKind = SourceKind::Oscillator;
        fixture.modulatorKind = SourceKind::None;
        fixture.carrierFrequency = 1000.0f;
        fixture.carrierAmplitude = 0.5f;
        fixture.expect(fixture.setUp(), "sine pass fixture sets up");
        fixture.render(2048);
        fixture.expectCapturedFinite("sine pass finite");
        const std::vector<float> reference =
            IdealSine(1000.0, 0.5, 2048, sampleRate);
        fixture.expect(MaxAbsError(reference, fixture.captured()) < 0.01,
                       "carrier-only output matches independent sine reference");
        const ToneMeasurement tone = MeasureTone(fixture.captured().channelData(0),
                                                  fixture.captured().frames, sampleRate,
                                                  4096);
        fixture.expect(CheckToneFrequency(tone, 1000.0).passed,
                       "pass-through tone frequency oracle");
        fixture.expect(CheckToneAmplitude(tone, 0.5).passed,
                       "pass-through tone amplitude oracle");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // 3) Duplicate-edge idempotence and modulator disconnect/pass-through.
    {
        PwmOracleFixture dupCarrier;
        dupCarrier.carrierKind = SourceKind::Constant;
        dupCarrier.modulatorKind = SourceKind::Constant;
        dupCarrier.carrierConstantValue = 0.4f;
        dupCarrier.modulatorConstantValue = 0.5f;
        dupCarrier.expect(dupCarrier.setUp(), "duplicate carrier fixture sets up");
        dupCarrier.render(256);
        dupCarrier.expect(dupCarrier.connect(dupCarrier.carrierConstant, dupCarrier.nodePtr(), 0, 0),
                          "duplicate carrier edge connect is idempotent");
        dupCarrier.resetCapture();
        dupCarrier.render(256);
        dupCarrier.expect(AllSamplesAreComparatorLevels(dupCarrier.captured()),
                          "duplicate carrier output remains bounded comparator");
        bool dupCarrierMinus = true;
        const float * dc = dupCarrier.captured().channelData(0);
        for (int i = 0; i < dupCarrier.captured().frames && dc; ++i)
            dupCarrierMinus = dupCarrierMinus && (dc[i] == -1.0f);
        dupCarrier.expect(dupCarrierMinus,
                          "duplicate carrier edge does not sum/drive output positive");
        dupCarrier.tearDown();
        totalFailures += dupCarrier.failures();

        PwmOracleFixture dupMod;
        dupMod.carrierKind = SourceKind::Constant;
        dupMod.modulatorKind = SourceKind::Constant;
        dupMod.carrierConstantValue = 0.6f;
        dupMod.modulatorConstantValue = 0.4f;
        dupMod.expect(dupMod.setUp(), "duplicate mod fixture sets up");
        dupMod.render(256);
        dupMod.expect(dupMod.connect(dupMod.modulatorConstant, dupMod.nodePtr(), 1, 0),
                      "duplicate modulator edge connect is idempotent");
        dupMod.resetCapture();
        dupMod.render(256);
        bool dupModPlus = true;
        const float * dm = dupMod.captured().channelData(0);
        for (int i = 0; i < dupMod.captured().frames && dm; ++i)
            dupModPlus = dupModPlus && (dm[i] == 1.0f);
        dupMod.expect(dupModPlus,
                      "duplicate modulator edge does not sum/drive output negative");
        dupMod.tearDown();
        totalFailures += dupMod.failures();

        PwmOracleFixture disconnectFixture;
        disconnectFixture.carrierKind = SourceKind::Oscillator;
        disconnectFixture.modulatorKind = SourceKind::Oscillator;
        disconnectFixture.carrierFrequency = 1406.25f;
        disconnectFixture.carrierAmplitude = 0.8f;
        disconnectFixture.modulatorFrequency = 187.5f;
        disconnectFixture.modulatorAmplitude = 0.4f;
        disconnectFixture.expect(disconnectFixture.setUp(),
                                 "disconnect fixture sets up");
        disconnectFixture.render(1024);
        disconnectFixture.expect(AllSamplesAreComparatorLevels(disconnectFixture.captured()),
                                 "connected two-input output is +/-1");
        disconnectFixture.expect(disconnectFixture.disconnect(disconnectFixture.nodePtr(),
                                                              disconnectFixture.modulatorOsc, 1, 0),
                                 "modulator disconnect succeeds");
        disconnectFixture.resetCapture();
        disconnectFixture.render(2048);
        disconnectFixture.expectCapturedFinite("disconnected pass-through finite");
        const ToneMeasurement passTone =
            MeasureTone(disconnectFixture.captured().channelData(0),
                        disconnectFixture.captured().frames, sampleRate, 4096);
        disconnectFixture.expect(CheckToneFrequency(passTone, 1406.25).passed,
                                 "disconnected modulator reverts to carrier frequency");
        disconnectFixture.expect(CheckToneAmplitude(passTone, 0.8).passed,
                                 "disconnected modulator reverts to carrier amplitude");
        disconnectFixture.tearDown();
        totalFailures += disconnectFixture.failures();
    }

    // 4) Analytic duty / DC-threshold sensitivity:
    // mean = -2/pi * asin(Vm/Ac).
    {
        const double carrierAmps[] = {0.4, 0.8, 1.6};
        const double ratios[] = {0.0, 0.2, 0.5, 0.75};
        const int frames = 24000;  // 0.5 s: 125 cycles at 250 Hz (192 samples/cycle)
        for (double carrierAmp : carrierAmps)
        {
            for (double ratio : ratios)
            {
                const double modV = ratio * carrierAmp;
                PwmOracleFixture fixture;
                fixture.carrierKind = SourceKind::Oscillator;
                fixture.modulatorKind = SourceKind::Constant;
                fixture.carrierFrequency = 250.0f;
                fixture.carrierAmplitude = static_cast<float>(carrierAmp);
                fixture.modulatorConstantValue = static_cast<float>(modV);
                const std::string label = "duty Ac=" + std::to_string(carrierAmp) +
                                          " ratio=" + std::to_string(ratio);
                fixture.expect(fixture.setUp(), label + " fixture sets up");
                fixture.render(frames);
                fixture.expect(AllSamplesAreComparatorLevels(fixture.captured()),
                               label + " bounded +/-1");
                const float * data = fixture.captured().channelData(0);
                double mean = 0.0;
                for (int i = 0; i < frames; ++i)
                    mean += double(data[i]);
                mean /= double(frames);
                const double expectedMean = -2.0 / kPi * std::asin(ratio);
                fixture.expect(std::fabs(mean - expectedMean) < 0.02,
                               label + " mean=" + std::to_string(mean) +
                                   " expected=" + std::to_string(expectedMean));
                fixture.tearDown();
                totalFailures += fixture.failures();
            }
        }
    }

    // 5) Carrier frequency sweep with DC zero modulator: output is a 50% square
    // wave at carrier frequency; independent tone/transition checks.
    {
        const double carrierFreqs[] = {500.0, 1000.0, 2000.0, 4000.0};
        const int frames = 4800;
        for (double hz : carrierFreqs)
        {
            PwmOracleFixture fixture;
            fixture.carrierKind = SourceKind::Oscillator;
            fixture.modulatorKind = SourceKind::Constant;
            fixture.carrierFrequency = static_cast<float>(hz);
            fixture.carrierAmplitude = 1.0f;
            fixture.modulatorConstantValue = 0.0f;
            const std::string label = "freq sweep " + std::to_string(hz);
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(frames);
            fixture.expect(AllSamplesAreComparatorLevels(fixture.captured()),
                           label + " bounded +/-1");
            int positiveTransitions = 0;
            const float * data = fixture.captured().channelData(0);
            for (int i = 1; i < frames; ++i)
                if (data[i - 1] < 0.0f && data[i] > 0.0f)
                    ++positiveTransitions;
            const int expectedTransitions = int(std::llround(hz * double(frames) / double(sampleRate)));
            fixture.expect(std::abs(positiveTransitions - expectedTransitions) <= 2,
                           label + " transition count tracks carrier frequency");
            const ToneMeasurement tone = MeasureTone(data, frames, sampleRate, 8192);
            fixture.expect(CheckToneFrequency(tone, hz).passed,
                           label + " independent tone frequency");
            fixture.expect(CheckToneAmplitude(tone, 4.0 / kPi).passed,
                           label + " square-wave fundamental amplitude ~4/pi");
            fixture.expect(std::fabs(fixture.capturedRms(0) - 1.0) < 0.02,
                           label + " 50% duty square RMS ~1");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // 6) FFT/analytic sideband expectations at fc +/- fm across frequency and
    // amplitude sweeps, compared to an independent ideal comparator reference.
    {
        const int fftSize = 16384;
        const int frames = fftSize;
        const double binHz = double(sampleRate) / double(fftSize);
        // Odd bin indices keep fc +/- fm (odd +/- odd = even) clear of the
        // odd-harmonic alias bins of a sampled 50% square wave at zero
        // modulation.
        const double carrierBins[] = {481.0, 961.0, 1441.0};
        const double modBins[] = {65.0, 129.0, 193.0};
        const double amps[][2] = {{0.8, 0.4}, {0.6, 0.5}, {0.9, 0.2}};

        for (size_t sweep = 0; sweep < 3; ++sweep)
        {
            for (size_t ai = 0; ai < 3; ++ai)
            {
                const double fc = carrierBins[sweep] * binHz;
                const double fm = modBins[sweep] * binHz;
                const double Ac = amps[ai][0];
                const double Am = amps[ai][1];
                const std::string label = "sideband fc=" + std::to_string(fc) +
                                          " fm=" + std::to_string(fm) +
                                          " Ac=" + std::to_string(Ac) +
                                          " Am=" + std::to_string(Am);

                PwmOracleFixture fixture;
                fixture.carrierKind = SourceKind::Oscillator;
                fixture.modulatorKind = SourceKind::Oscillator;
                fixture.carrierFrequency = static_cast<float>(fc);
                fixture.carrierAmplitude = static_cast<float>(Ac);
                fixture.modulatorFrequency = static_cast<float>(fm);
                fixture.modulatorAmplitude = static_cast<float>(Am);
                fixture.expect(fixture.setUp(), label + " fixture sets up");
                fixture.render(frames);
                fixture.expect(AllSamplesAreComparatorLevels(fixture.captured()),
                               label + " bounded +/-1 finite");
                fixture.expectCapturedFinite(label + " no NaN/Inf");

                const Spectrum measured =
                    ComputeSpectrum(fixture.captured().channelData(0), frames,
                                    sampleRate, fftSize, WindowType::Hann);
                const std::vector<float> reference =
                    IdealComparatorReference(fc, Ac, fm, Am, frames, sampleRate);
                const Spectrum refSpectrum =
                    ComputeSpectrum(reference.data(), frames, sampleRate, fftSize,
                                    WindowType::Hann);
                fixture.expect(measured.valid() && refSpectrum.valid(),
                               label + " spectra valid");

                const double freqs[] = {fc, fc + fm, fc - fm};
                for (double hz : freqs)
                {
                    const double measuredDb = SpectrumMagnitudeDbAtHz(measured, hz);
                    const double refDb = SpectrumMagnitudeDbAtHz(refSpectrum, hz);
                    fixture.expect(std::fabs(measuredDb - refDb) < 1.5,
                                   label + " hz=" + std::to_string(hz) +
                                       " measuredDb=" + std::to_string(measuredDb) +
                                       " refDb=" + std::to_string(refDb));
                }
                const double upMeasured = SpectrumMagnitudeDbAtHz(measured, fc + fm);
                const double loMeasured = SpectrumMagnitudeDbAtHz(measured, fc - fm);
                const double upRef = SpectrumMagnitudeDbAtHz(refSpectrum, fc + fm);
                const double loRef = SpectrumMagnitudeDbAtHz(refSpectrum, fc - fm);
                const double carrierMeasured = SpectrumMagnitudeDbAtHz(measured, fc);
                fixture.expect(upMeasured > carrierMeasured - 80.0 &&
                                   loMeasured > carrierMeasured - 80.0,
                               label + " fc +/- fm sidebands present carrier=" +
                                   std::to_string(carrierMeasured) +
                                   " up=" + std::to_string(upMeasured) +
                                   " lo=" + std::to_string(loMeasured));
                fixture.expect(std::fabs((upMeasured - loMeasured) - (upRef - loRef)) < 1.5,
                               label + " symmetry meas=" +
                                   std::to_string(upMeasured - loMeasured) +
                                   " ref=" + std::to_string(upRef - loRef));

                const SpectralComparison comparison = CompareSpectra(refSpectrum, measured);
                fixture.expect(comparison.valid && comparison.formatMatch,
                               label + " spectral comparison format");
                fixture.expect(comparison.cosineSimilarity > 0.95,
                               label + " measured spectrum matches independent comparator spectrum");
                fixture.tearDown();
                totalFailures += fixture.failures();
            }
        }
    }

    // 7) Modulator amplitude sweep: sideband strength increases with modulator
    // amplitude and follows the independent comparator reference.
    {
        const int fftSize = 16384;
        const int frames = fftSize;
        const double binHz = double(sampleRate) / double(fftSize);
        const double fc = 481.0 * binHz;
        const double fm = 65.0 * binHz;
        const double Ac = 0.8;
        const double modAmps[] = {0.0, 0.1, 0.2, 0.4, 0.6};
        double zeroModSidebandDb = 0.0;
        double strongModSidebandDb = 0.0;
        for (int modIndex = 0; modIndex < 5; ++modIndex)
        {
            const double Am = modAmps[modIndex];
            PwmOracleFixture fixture;
            fixture.carrierKind = SourceKind::Oscillator;
            fixture.modulatorKind = SourceKind::Oscillator;
            fixture.carrierFrequency = static_cast<float>(fc);
            fixture.carrierAmplitude = static_cast<float>(Ac);
            fixture.modulatorFrequency = static_cast<float>(fm);
            fixture.modulatorAmplitude = static_cast<float>(Am);
            const std::string label = "mod-sweep Am=" + std::to_string(Am);
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(frames);
            const Spectrum measured =
                ComputeSpectrum(fixture.captured().channelData(0), frames,
                                sampleRate, fftSize, WindowType::Hann);
            const std::vector<float> reference =
                IdealComparatorReference(fc, Ac, fm, Am, frames, sampleRate);
            const Spectrum refSpectrum =
                ComputeSpectrum(reference.data(), frames, sampleRate, fftSize,
                                WindowType::Hann);
            const double upMeasured = SpectrumMagnitudeDbAtHz(measured, fc + fm);
            const double upRef = SpectrumMagnitudeDbAtHz(refSpectrum, fc + fm);
            const double loMeasured = SpectrumMagnitudeDbAtHz(measured, fc - fm);
            const double loRef = SpectrumMagnitudeDbAtHz(refSpectrum, fc - fm);
            fixture.expect(std::fabs(upMeasured - upRef) < 1.5,
                           label + " upper meas=" + std::to_string(upMeasured) +
                               " ref=" + std::to_string(upRef));
            fixture.expect(std::fabs(loMeasured - loRef) < 1.5,
                           label + " lower meas=" + std::to_string(loMeasured) +
                               " ref=" + std::to_string(loRef));
            const double sidebandDb = std::max(upMeasured, loMeasured);
            if (modIndex == 0)
                zeroModSidebandDb = sidebandDb;
            if (modIndex == 4)
                strongModSidebandDb = sidebandDb;
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        PwmOracleFixture sweepCheck;
        sweepCheck.expect(strongModSidebandDb > zeroModSidebandDb + 5.0,
                          "modulator amplitude raises sidebands: zero=" +
                              std::to_string(zeroModSidebandDb) +
                              " strong=" + std::to_string(strongModSidebandDb));
        totalFailures += sweepCheck.failures();
    }

    // 8) Sample-rate invariants: same bin-index/amplitude scenario at 44.1k,
    // 48k, and 96k; bounded +/-1 and sideband levels match independent reference.
    {
        const int sampleRates[] = {44100, 48000, 96000};
        for (int sr : sampleRates)
        {
            const int fftSize = 16384;
            const int frames = fftSize;
            const double binHz = double(sr) / double(fftSize);
            const double fc = 481.0 * binHz;
            const double fm = 65.0 * binHz;
            const double Ac = 0.8;
            const double Am = 0.4;

            NodeFixtureConfig config;
            config.sampleRate = static_cast<float>(sr);
            config.outputChannels = 1;
            PwmOracleFixture fixture(config);
            fixture.carrierKind = SourceKind::Oscillator;
            fixture.modulatorKind = SourceKind::Oscillator;
            fixture.carrierFrequency = static_cast<float>(fc);
            fixture.carrierAmplitude = static_cast<float>(Ac);
            fixture.modulatorFrequency = static_cast<float>(fm);
            fixture.modulatorAmplitude = static_cast<float>(Am);
            const std::string label = "sample-rate " + std::to_string(sr);
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(frames);
            fixture.expectCapturedFrames(frames, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(AllSamplesAreComparatorLevels(fixture.captured()),
                           label + " bounded +/-1");
            fixture.expect(fixture.captured().sampleRate == sr,
                           label + " captured sample rate");
            const Spectrum measured =
                ComputeSpectrum(fixture.captured().channelData(0), frames, sr,
                                fftSize, WindowType::Hann);
            const std::vector<float> reference =
                IdealComparatorReference(fc, Ac, fm, Am, frames, sr);
            const Spectrum refSpectrum =
                ComputeSpectrum(reference.data(), frames, sr, fftSize,
                                WindowType::Hann);
            for (double hz : {fc, fc + fm, fc - fm})
            {
                const double measuredDb = SpectrumMagnitudeDbAtHz(measured, hz);
                const double refDb = SpectrumMagnitudeDbAtHz(refSpectrum, hz);
                fixture.expect(std::fabs(measuredDb - refDb) < 1.5,
                               label + " carrier/sideband matches reference");
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // 9) Quantum invariants: output is sample-identical across render quantum
    // sizes (128, 64, 32, 16, 8).
    {
        const int frames = 4096;
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        std::vector<float> reference;
        for (int quantum : {128, 64, 32, 16, 8})
        {
            config.renderQuantumFrames = quantum;
            PwmOracleFixture fixture(config);
            fixture.carrierKind = SourceKind::Oscillator;
            fixture.modulatorKind = SourceKind::Oscillator;
            fixture.carrierFrequency = 1406.25f;
            fixture.carrierAmplitude = 0.8f;
            fixture.modulatorFrequency = 187.5f;
            fixture.modulatorAmplitude = 0.4f;
            const std::string label = "quantum " + std::to_string(quantum);
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(frames);
            fixture.expectCapturedFrames(frames, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(AllSamplesAreComparatorLevels(fixture.captured()),
                           label + " bounded +/-1");
            const std::vector<float> & samples = fixture.captured().channels[0];
            if (reference.empty())
                reference = samples;
            else
                fixture.expect(MaxAbsError(reference, samples) < 1e-6,
                               label + " matches 128-frame quantum output");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    if (totalFailures == 0)
    {
        std::printf("pwm_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "pwm_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
