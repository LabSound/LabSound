// audio_quality_test.cpp
//
// Self-test for the shared AudioQuality measurement helpers and deterministic
// threshold/report configuration.
#include "support/AudioQuality.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;
int g_failures = 0;

void check(bool condition, const std::string & what)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

std::vector<float> MakeSine(double hz, double amplitude, int frames, int sampleRate,
                            double phase = 0.0)
{
    std::vector<float> samples(static_cast<size_t>(frames), 0.0f);
    const double omega = 2.0 * kPi * hz / double(sampleRate);
    for (int i = 0; i < frames; ++i)
        samples[static_cast<size_t>(i)] =
            static_cast<float>(amplitude * std::sin(omega * double(i) + phase));
    return samples;
}

void AddSine(std::vector<float> & samples, double hz, double amplitude, int sampleRate)
{
    const double omega = 2.0 * kPi * hz / double(sampleRate);
    for (size_t i = 0; i < samples.size(); ++i)
        samples[i] += static_cast<float>(amplitude * std::sin(omega * double(i)));
}

void AddDeterministicNoise(std::vector<float> & samples, double amplitude)
{
    uint32_t state = 0x12345678u;
    for (size_t i = 0; i < samples.size(); ++i)
    {
        state = state * 1664525u + 1013904223u;
        const double u = (double((state >> 8) & 0xFFFFFFu) / double(0x1000000u)) - 0.5;
        samples[i] += static_cast<float>(u * 2.0 * amplitude);
    }
}

std::vector<float> MakeNaiveSquare(double hz, double amplitude, int frames, int sampleRate)
{
    std::vector<float> samples(static_cast<size_t>(frames), 0.0f);
    const double omega = 2.0 * kPi * hz / double(sampleRate);
    for (int i = 0; i < frames; ++i)
        samples[static_cast<size_t>(i)] =
            static_cast<float>(std::sin(omega * double(i)) >= 0.0 ? amplitude : -amplitude);
    return samples;
}

} // namespace

int main()
{
    const int sr = 48000;

    // FFT spectrum and tone frequency/amplitude accuracy.
    {
        const int frames = 4800;
        std::vector<float> sine = MakeSine(1000.0, 0.5, frames, sr);
        ToneMeasurement tone = MeasureTone(sine, sr);
        check(tone.valid, "tone measurement valid");
        check(std::fabs(tone.frequencyHz - 1000.0) < 0.5,
              "1000 Hz tone frequency within 0.5 Hz");
        check(std::fabs(tone.amplitude - 0.5) < 0.005,
              "1000 Hz amplitude 0.5 within 0.005");
        check(std::fabs(tone.amplitudeDb - (-6.0206)) < 0.1,
              "tone amplitude dB matches 0.5 amplitude");

        ToleranceCheck freqCheck = CheckToneFrequency(tone, 1000.0);
        ToleranceCheck ampCheck = CheckToneAmplitude(tone, 0.5);
        check(freqCheck.passed, "tone frequency check passes");
        check(ampCheck.passed, "tone amplitude check passes");
        check(FormatToleranceCheck(freqCheck).find("PASS") != std::string::npos,
              "tolerance report contains PASS");
        check(!CheckToneFrequency(tone, 1100.0).passed,
              "tone frequency wrong expectation fails");
        check(!CheckToneAmplitude(tone, 0.75).passed,
              "tone amplitude wrong expectation fails");

        std::vector<float> offBin = MakeSine(997.3, 0.25, frames, sr);
        ToneMeasurement offTone = MeasureTone(offBin, sr, 8192);
        check(offTone.valid && std::fabs(offTone.frequencyHz - 997.3) < 0.5,
              "off-bin tone frequency accuracy");
        check(std::fabs(offTone.amplitude - 0.25) < 0.005,
              "off-bin tone amplitude accuracy");
        check(CheckToneFrequency(offTone, 997.3).passed &&
                  CheckToneAmplitude(offTone, 0.25).passed,
              "off-bin tone tolerance checks pass");

        Spectrum spectrum = ComputeSpectrum(sine, sr, 8192, WindowType::Hann);
        check(spectrum.valid() && spectrum.binCount() == 8192 / 2 + 1,
              "spectrum dimensions");
        check(std::fabs(spectrum.binHz() - double(sr) / 8192.0) < 1e-9,
              "spectrum bin width");
        check(SpectrumMagnitudeAtHz(spectrum, -1.0) == 0.0 &&
                  SpectrumMagnitudeAtHz(spectrum, 30000.0) == 0.0,
              "out-of-range spectrum queries return 0");
    }

    // Frequency response error against expected dB points (bin-centered tones).
    {
        const int fftSize = 4096;
        const double binHz = double(sr) / double(fftSize);
        const double f1 = 100.0 * binHz;
        const double f2 = 200.0 * binHz;
        std::vector<float> signal(static_cast<size_t>(fftSize), 0.0f);
        AddSine(signal, f1, 0.5, sr);
        AddSine(signal, f2, 0.25, sr);
        Spectrum spectrum = ComputeSpectrum(signal, sr, fftSize, WindowType::Hann);
        const double db1 = 20.0 * std::log10(0.5);
        const double db2 = 20.0 * std::log10(0.25);
        std::vector<ExpectedResponsePoint> expected = {
            {f1, db1},
            {f2, db2},
        };
        FrequencyResponseError response = CompareFrequencyResponse(spectrum, expected);
        check(response.valid && response.points.size() == 2, "frequency response valid");
        check(response.maxAbsErrorDb < 0.1, "frequency response max error < 0.1 dB");
        check(response.rmsErrorDb < 0.1, "frequency response RMS error < 0.1 dB");
        check(CheckFrequencyResponse(response).passed,
              "frequency response check passes");
        expected[1].expectedMagnitudeDb += 6.0;
        check(!CheckFrequencyResponse(CompareFrequencyResponse(spectrum, expected)).passed,
              "frequency response wrong expectation fails");
    }

    // THD, alias, SNR checks and deterministic threshold overrides.
    {
        const int frames = 4800;
        std::vector<float> sine = MakeSine(1000.0, 0.5, frames, sr);
        ThdResult pureThd = MeasureThd(sine.data(), frames, sr, 1000.0, 10);
        check(pureThd.valid, "pure THD valid");
        check(pureThd.thdPercent < 0.1, "pure sine THD < 0.1%");
        check(CheckThd(pureThd).passed, "pure sine THD passes default threshold");

        std::vector<float> square = MakeNaiveSquare(1000.0, 0.5, frames, sr);
        ThdResult squareThd = MeasureThd(square.data(), frames, sr, 1000.0, 20);
        check(squareThd.valid, "square THD valid");
        check(squareThd.thdPercent > 10.0, "square wave has measurable THD");
        check(squareThd.harmonicAmplitudes.size() > 3 &&
                  squareThd.harmonicAmplitudes[3] > squareThd.harmonicAmplitudes[5],
              "square harmonic amplitudes decrease with order");
        check(!CheckThd(squareThd).passed, "square THD exceeds default threshold");
        QualityThresholds lenient = kDefaultQualityThresholds;
        lenient.thdMaxPercent = 100.0;
        check(CheckThd(squareThd, lenient).passed,
              "THD threshold override changes gate result");

        std::vector<float> aliasSignal = MakeSine(1000.0, 0.5, 4096, sr);
        AliasResult pureAlias = MeasureAlias(aliasSignal.data(), 4096, sr, 1000.0, 10, 4096);
        check(pureAlias.valid, "pure alias measurement valid");
        check(pureAlias.aliasPeakDbRelative < -60.0,
              "pure sine has no alias above -60 dB");
        check(CheckAlias(pureAlias).passed, "pure alias check passes");

        AddSine(aliasSignal, 3210.0, 0.05, sr);
        AliasResult spuriousAlias =
            MeasureAlias(aliasSignal.data(), 4096, sr, 1000.0, 10, 4096);
        check(spuriousAlias.valid && spuriousAlias.aliasFound, "spurious alias found");
        check(std::fabs(spuriousAlias.aliasPeakDbRelative - (-20.0)) < 1.5,
              "spurious alias peak near -20 dB relative");
        check(std::fabs(spuriousAlias.worstAliasHz - 3210.0) < 15.0,
              "spurious alias frequency near 3210 Hz");
        check(!CheckAlias(spuriousAlias).passed, "spurious alias fails default gate");
        lenient.aliasMaxDbRelative = -10.0;
        check(CheckAlias(spuriousAlias, lenient).passed,
              "alias threshold override changes gate result");

        SnrResult pureSnr = MeasureSnr(sine.data(), frames, sr, 1000.0);
        check(pureSnr.valid && pureSnr.snrDb > 100.0, "pure sine SNR is very high");
        check(CheckSnr(pureSnr).passed, "pure sine SNR passes");

        std::vector<float> quietNoise = sine;
        AddDeterministicNoise(quietNoise, 1e-4);
        SnrResult quietSnr = MeasureSnr(quietNoise.data(), frames, sr, 1000.0);
        check(quietSnr.valid && quietSnr.snrDb > 60.0 && quietSnr.snrDb < 100.0,
              "quiet deterministic noise SNR in expected range");
        check(CheckSnr(quietSnr).passed, "quiet noise SNR passes default threshold");

        std::vector<float> loudNoise = sine;
        AddDeterministicNoise(loudNoise, 0.05);
        SnrResult loudSnr = MeasureSnr(loudNoise.data(), frames, sr, 1000.0);
        check(loudSnr.valid && loudSnr.snrDb < 40.0,
              "loud deterministic noise gives low SNR");
        check(!CheckSnr(loudSnr).passed, "loud noise SNR fails default threshold");
    }

    // Spectral comparisons.
    {
        const int frames = 4800;
        std::vector<float> a = MakeSine(1000.0, 0.5, frames, sr);
        std::vector<float> b = a;
        Spectrum sa = ComputeSpectrum(a, sr, 8192);
        Spectrum sb = ComputeSpectrum(b, sr, 8192);
        SpectralComparison identical = CompareSpectra(sa, sb);
        check(identical.valid && identical.formatMatch, "identical spectrum format match");
        check(identical.cosineSimilarity > 0.999999, "identical spectral cosine 1");
        check(identical.maxAbsDbDifference < 1e-4, "identical spectral dB error 0");
        check(CheckSpectralComparison(identical).passed, "identical spectral check passes");

        std::vector<float> half = a;
        for (float & s : half)
            s *= 0.5f;
        Spectrum sh = ComputeSpectrum(half, sr, 8192);
        SpectralComparison attenuated = CompareSpectra(sa, sh);
        check(attenuated.valid && attenuated.formatMatch, "attenuated spectrum valid");
        check(std::fabs(attenuated.maxAbsDbDifference - 6.0206) < 0.1,
              "attenuated spectrum max dB difference ~6.02 dB");
        check(CheckSpectralComparison(attenuated).passed,
              "attenuated spectrum cosine check passes");

        std::vector<float> other = MakeSine(2500.0, 0.5, frames, sr);
        Spectrum so = ComputeSpectrum(other, sr, 8192);
        SpectralComparison different = CompareSpectra(sa, so);
        check(different.valid && different.formatMatch, "different tone spectrum valid");
        check(!CheckSpectralComparison(different).passed,
              "different tone fails spectral cosine threshold");

        Spectrum small = ComputeSpectrum(a, sr, 4096);
        SpectralComparison mismatch = CompareSpectra(sa, small);
        check(mismatch.valid && !mismatch.formatMatch, "spectrum format mismatch detected");
        check(!CheckSpectralComparison(mismatch).passed,
              "format mismatch fails spectral check");
    }

    // Click / discontinuity detection.
    {
        const int frames = 4800;
        std::vector<float> clean = MakeSine(1000.0, 0.5, frames, sr);
        DiscontinuityResult smooth =
            AnalyzeDiscontinuities(clean.data(), frames, kDefaultQualityThresholds.discontinuityMaxStep);
        check(smooth.valid && smooth.clickCount == 0, "smooth sine has no clicks");
        check(smooth.maxStep < 0.1, "smooth sine max step is small");
        check(smooth.maxStepToRmsRatio < 5.0, "smooth sine step ratio is bounded");
        check(CheckDiscontinuities(smooth).passed, "smooth discontinuity check passes");

        std::vector<float> clicked = clean;
        clicked[2000] += 1.0f;
        DiscontinuityResult click =
            AnalyzeDiscontinuities(clicked.data(), frames, kDefaultQualityThresholds.discontinuityMaxStep);
        check(click.valid && click.clickCount >= 2, "injected click detected");
        check(click.firstClickFrame == 2000, "injected click first frame tracked");
        check(click.maxStep > 0.5, "injected click max step exceeds threshold");
        check(!CheckDiscontinuities(click).passed, "clicked signal fails discontinuity gate");
    }

    // Generic tolerance report helpers.
    {
        ToleranceCheck abs = CheckAbsoluteTolerance("clock", 100.25, 100.0, 0.5, "ms");
        check(abs.passed && FormatToleranceCheck(abs).find("ms") != std::string::npos,
              "absolute tolerance report passes with unit");
        ToleranceCheck rel = CheckRelativeTolerance("level", 1.02, 1.0, 0.05);
        check(rel.passed, "relative tolerance check passes");
        check(!CheckMaxThreshold("thd", 2.0, 1.0, "%").passed,
              "max threshold failure reported");
        check(CheckMinThreshold("snr", 65.0, 60.0, "dB").passed,
              "min threshold pass reported");
        check(kDefaultQualityThresholds.thdMaxPercent == 1.0 &&
                  kDefaultQualityThresholds.aliasMaxDbRelative == -60.0 &&
                  kDefaultQualityThresholds.snrMinDb == 60.0,
              "default thresholds are deterministic constants");
    }

    if (g_failures == 0)
    {
        std::printf("audio_quality_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "audio_quality_test: %d failure(s)\n", g_failures);
    return 1;
}
