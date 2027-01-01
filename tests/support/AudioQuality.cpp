// AudioQuality.cpp
#include "AudioQuality.h"

#include "kissfft/kissfft.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <iomanip>
#include <limits>
#include <sstream>

namespace lab
{
namespace testing
{
namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kLogFloor = 1e-12;

bool IsPowerOfTwo(int n)
{
    return n > 0 && (n & (n - 1)) == 0;
}

int NextPowerOfTwo(int n)
{
    if (n <= 1)
        return 1;
    int p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

double HannWeight(int index, int length)
{
    if (length <= 1)
        return 1.0;
    return 0.5 * (1.0 - std::cos(2.0 * kPi * double(index) / double(length - 1)));
}

double WindowWeight(int index, int length, WindowType window)
{
    return window == WindowType::Hann ? HannWeight(index, length) : 1.0;
}

double AmplitudeToDb(double amplitude)
{
    return 20.0 * std::log10(std::max(amplitude, kLogFloor));
}

// Windowed projection onto cosine/sine at an exact frequency. Returns the
// resolved (a, b) for x[n] ~= a*cos(w*n) + b*sin(w*n).
void ProjectTone(const float * samples,
                 int frames,
                 int sampleRate,
                 double frequencyHz,
                 WindowType window,
                 double * outCos,
                 double * outSin)
{
    double sumW = 0.0;
    double sumCos = 0.0;
    double sumSin = 0.0;
    const double omega = 2.0 * kPi * frequencyHz / double(sampleRate);
    for (int i = 0; i < frames; ++i)
    {
        const double w = WindowWeight(i, frames, window);
        const double angle = omega * double(i);
        const double x = double(samples[i]) * w;
        sumCos += x * std::cos(angle);
        sumSin += x * std::sin(angle);
        sumW += w;
    }
    const double scale = sumW > 0.0 ? 2.0 / sumW : 0.0;
    if (outCos)
        *outCos = sumCos * scale;
    if (outSin)
        *outSin = sumSin * scale;
}

double WindowedToneAmplitude(const float * samples,
                             int frames,
                             int sampleRate,
                             double frequencyHz)
{
    double a = 0.0, b = 0.0;
    ProjectTone(samples, frames, sampleRate, frequencyHz, WindowType::Hann, &a, &b);
    return std::sqrt(a * a + b * b);
}

ToleranceCheck FinalizeCheck(ToleranceCheck check, const std::string & detail = {})
{
    std::ostringstream out;
    out << (check.passed ? "PASS " : "FAIL ") << check.name
        << ": measured=" << std::setprecision(9) << check.measured
        << " expected=" << check.expected
        << " tolerance=" << check.tolerance;
    if (!check.unit.empty())
        out << " " << check.unit;
    if (!detail.empty())
        out << " (" << detail << ")";
    check.message = out.str();
    return check;
}

ToleranceCheck InvalidCheck(const std::string & name, const std::string & reason)
{
    ToleranceCheck check;
    check.name = name;
    check.passed = false;
    check.message = "FAIL " + name + ": " + reason;
    check.tolerance = 0.0;
    return check;
}

} // namespace

// ---------------------------------------------------------------------------
// Tolerance reporting
// ---------------------------------------------------------------------------

ToleranceCheck CheckAbsoluteTolerance(const std::string & name,
                                      double measured,
                                      double expected,
                                      double tolerance,
                                      const std::string & unit)
{
    ToleranceCheck check;
    check.name = name;
    check.measured = measured;
    check.expected = expected;
    check.tolerance = tolerance;
    check.unit = unit;
    check.passed = std::fabs(measured - expected) <= tolerance;
    return FinalizeCheck(check);
}

ToleranceCheck CheckRelativeTolerance(const std::string & name,
                                      double measured,
                                      double expected,
                                      double relativeTolerance,
                                      const std::string & unit)
{
    const double tolerance = std::fabs(expected) * relativeTolerance;
    return CheckAbsoluteTolerance(name, measured, expected, tolerance, unit);
}

ToleranceCheck CheckMaxThreshold(const std::string & name,
                                 double measured,
                                 double maxAllowed,
                                 const std::string & unit)
{
    ToleranceCheck check;
    check.name = name;
    check.measured = measured;
    check.expected = maxAllowed;
    check.tolerance = maxAllowed;
    check.unit = unit;
    check.passed = measured <= maxAllowed;
    return FinalizeCheck(check);
}

ToleranceCheck CheckMinThreshold(const std::string & name,
                                 double measured,
                                 double minAllowed,
                                 const std::string & unit)
{
    ToleranceCheck check;
    check.name = name;
    check.measured = measured;
    check.expected = minAllowed;
    check.tolerance = minAllowed;
    check.unit = unit;
    check.passed = measured >= minAllowed;
    return FinalizeCheck(check);
}

std::string FormatToleranceCheck(const ToleranceCheck & check)
{
    return check.message;
}

// ---------------------------------------------------------------------------
// Spectrum + tone measurement
// ---------------------------------------------------------------------------

Spectrum ComputeSpectrum(const float * samples,
                         int frames,
                         int sampleRate,
                         int fftSize,
                         WindowType window)
{
    Spectrum result;
    result.sampleRate = sampleRate;
    result.window = window;
    if (!samples || frames <= 0 || sampleRate <= 0)
        return result;

    if (fftSize <= 0)
        fftSize = NextPowerOfTwo(frames);
    else if (!IsPowerOfTwo(fftSize))
        fftSize = NextPowerOfTwo(fftSize);
    if (fftSize < 2)
        fftSize = 2;

    const int used = std::min(frames, fftSize);
    result.fftSize = fftSize;
    result.framesUsed = used;

    using Cpx = std::complex<float>;
    std::vector<Cpx> input(static_cast<size_t>(fftSize), Cpx(0.0f, 0.0f));
    std::vector<Cpx> output(static_cast<size_t>(fftSize), Cpx(0.0f, 0.0f));
    double sumW = 0.0;
    for (int i = 0; i < used; ++i)
    {
        const double w = WindowWeight(i, used, window);
        sumW += w;
        input[static_cast<size_t>(i)] = Cpx(float(double(samples[i]) * w), 0.0f);
    }
    if (sumW <= 0.0)
        return result;

    kissfft<float> fft(fftSize, false);
    fft.transform(input.data(), output.data());

    const int bins = fftSize / 2 + 1;
    result.magnitude.resize(static_cast<size_t>(bins), 0.0f);
    result.magnitudeDb.resize(static_cast<size_t>(bins), -240.0f);
    for (int k = 0; k < bins; ++k)
    {
        const double mag =
            std::abs(output[static_cast<size_t>(k)]) * 2.0 / sumW;
        const double scale = (k == 0 || (fftSize % 2 == 0 && k == bins - 1))
                                 ? 0.5
                                 : 1.0;
        const double corrected = mag * scale;
        result.magnitude[static_cast<size_t>(k)] = static_cast<float>(corrected);
        result.magnitudeDb[static_cast<size_t>(k)] =
            static_cast<float>(AmplitudeToDb(corrected));
    }
    return result;
}

Spectrum ComputeSpectrum(const std::vector<float> & samples,
                         int sampleRate,
                         int fftSize,
                         WindowType window)
{
    return ComputeSpectrum(samples.data(), static_cast<int>(samples.size()),
                           sampleRate, fftSize, window);
}

double SpectrumMagnitudeAtHz(const Spectrum & spectrum, double hz)
{
    if (!spectrum.valid() || hz < 0.0 || hz > spectrum.binHz() * (spectrum.binCount() - 1))
        return 0.0;
    const double bin = hz / spectrum.binHz();
    const int lo = static_cast<int>(std::floor(bin));
    if (lo < 0 || lo >= spectrum.binCount())
        return 0.0;
    if (lo == spectrum.binCount() - 1)
        return static_cast<double>(spectrum.magnitude[static_cast<size_t>(lo)]);
    const double frac = bin - double(lo);
    const double m0 = spectrum.magnitude[static_cast<size_t>(lo)];
    const double m1 = spectrum.magnitude[static_cast<size_t>(lo + 1)];
    return m0 + (m1 - m0) * frac;
}

double SpectrumMagnitudeDbAtHz(const Spectrum & spectrum, double hz)
{
    return AmplitudeToDb(SpectrumMagnitudeAtHz(spectrum, hz));
}

ToneMeasurement MeasureTone(const float * samples,
                            int frames,
                            int sampleRate,
                            int fftSize)
{
    ToneMeasurement result;
    if (!samples || frames <= 0 || sampleRate <= 0)
        return result;

    const Spectrum spectrum = ComputeSpectrum(samples, frames, sampleRate, fftSize, WindowType::Hann);
    if (!spectrum.valid() || spectrum.binCount() < 3)
        return result;

    int peakBin = 1;
    float peakMag = spectrum.magnitude[1];
    for (int k = 2; k < spectrum.binCount(); ++k)
    {
        if (spectrum.magnitude[static_cast<size_t>(k)] > peakMag)
        {
            peakMag = spectrum.magnitude[static_cast<size_t>(k)];
            peakBin = k;
        }
    }

    double delta = 0.0;
    if (peakBin > 0 && peakBin + 1 < spectrum.binCount())
    {
        const double l = std::log(std::max(double(spectrum.magnitude[static_cast<size_t>(peakBin - 1)]), kLogFloor));
        const double c = std::log(std::max(double(spectrum.magnitude[static_cast<size_t>(peakBin)]), kLogFloor));
        const double r = std::log(std::max(double(spectrum.magnitude[static_cast<size_t>(peakBin + 1)]), kLogFloor));
        const double denom = l - 2.0 * c + r;
        if (std::fabs(denom) > 1e-12)
            delta = 0.5 * (l - r) / denom;
        delta = std::max(-0.5, std::min(0.5, delta));
    }

    result.valid = true;
    result.peakBin = peakBin;
    result.frequencyHz = (double(peakBin) + delta) * spectrum.binHz();
    result.amplitude = WindowedToneAmplitude(samples, frames, sampleRate, result.frequencyHz);
    result.amplitudeDb = AmplitudeToDb(result.amplitude);
    return result;
}

ToneMeasurement MeasureTone(const std::vector<float> & samples, int sampleRate, int fftSize)
{
    return MeasureTone(samples.data(), static_cast<int>(samples.size()), sampleRate, fftSize);
}

// ---------------------------------------------------------------------------
// THD / alias / SNR
// ---------------------------------------------------------------------------

ThdResult MeasureThd(const float * samples,
                     int frames,
                     int sampleRate,
                     double fundamentalHz,
                     int harmonicCount)
{
    ThdResult result;
    result.fundamentalHz = fundamentalHz;
    if (!samples || frames <= 0 || sampleRate <= 0 || fundamentalHz <= 0.0 || harmonicCount < 1)
        return result;

    result.harmonicAmplitudes.resize(static_cast<size_t>(harmonicCount + 1), 0.0);
    const double nyquist = 0.5 * double(sampleRate);
    for (int h = 1; h <= harmonicCount; ++h)
    {
        const double hz = fundamentalHz * double(h);
        if (hz >= nyquist)
            break;
        result.harmonicAmplitudes[static_cast<size_t>(h)] =
            WindowedToneAmplitude(samples, frames, sampleRate, hz);
    }
    result.fundamentalAmplitude = result.harmonicAmplitudes[1];
    if (result.fundamentalAmplitude <= kLogFloor)
        return result;

    double harmonicPower = 0.0;
    for (int h = 2; h <= harmonicCount; ++h)
    {
        const double amp = result.harmonicAmplitudes[static_cast<size_t>(h)];
        harmonicPower += amp * amp;
    }
    result.valid = true;
    result.thdPercent =
        std::sqrt(harmonicPower) / result.fundamentalAmplitude * 100.0;
    result.thdDb = result.thdPercent > 0.0
                       ? 20.0 * std::log10(result.thdPercent / 100.0)
                       : -std::numeric_limits<double>::infinity();
    return result;
}

AliasResult MeasureAlias(const float * samples,
                         int frames,
                         int sampleRate,
                         double fundamentalHz,
                         int harmonicCount,
                         int fftSize)
{
    AliasResult result;
    result.fundamentalHz = fundamentalHz;
    if (!samples || frames <= 0 || sampleRate <= 0 || fundamentalHz <= 0.0)
        return result;

    const Spectrum spectrum = ComputeSpectrum(samples, frames, sampleRate, fftSize, WindowType::Hann);
    if (!spectrum.valid())
        return result;

    result.fundamentalAmplitude =
        WindowedToneAmplitude(samples, frames, sampleRate, fundamentalHz);
    result.valid = true;
    if (result.fundamentalAmplitude <= kLogFloor)
        return result;

    const double binHz = spectrum.binHz();
    const int excludeBins = 3;
    double worstAmp = 0.0;
    int worstBin = -1;
    for (int k = 1; k + 1 < spectrum.binCount(); ++k)
    {
        const double mag = spectrum.magnitude[static_cast<size_t>(k)];
        if (mag < spectrum.magnitude[static_cast<size_t>(k - 1)] ||
            mag < spectrum.magnitude[static_cast<size_t>(k + 1)])
            continue;

        const double hz = double(k) * binHz;
        bool excluded = false;
        for (int h = 1; h <= harmonicCount; ++h)
        {
            const double targetBin = (fundamentalHz * double(h)) / binHz;
            if (std::fabs(double(k) - targetBin) <= double(excludeBins))
            {
                excluded = true;
                break;
            }
        }
        if (excluded)
            continue;
        if (mag > worstAmp)
        {
            worstAmp = mag;
            worstBin = k;
        }
    }

    if (worstBin >= 0)
    {
        result.aliasFound = true;
        result.worstAliasHz = double(worstBin) * binHz;
        result.worstAliasAmplitude = worstAmp;
        result.aliasPeakDbRelative =
            20.0 * std::log10(std::max(worstAmp, kLogFloor) /
                              std::max(result.fundamentalAmplitude, kLogFloor));
    }
    else
    {
        result.aliasPeakDbRelative = -std::numeric_limits<double>::infinity();
    }
    return result;
}

SnrResult MeasureSnr(const float * samples,
                     int frames,
                     int sampleRate,
                     double signalHz)
{
    SnrResult result;
    result.signalHz = signalHz;
    if (!samples || frames <= 1 || sampleRate <= 0 || signalHz <= 0.0)
        return result;

    const double omega = 2.0 * kPi * signalHz / double(sampleRate);
    double scc = 0.0, sss = 0.0, scs = 0.0, sxc = 0.0, sxs = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        const double angle = omega * double(i);
        const double c = std::cos(angle);
        const double s = std::sin(angle);
        const double x = double(samples[i]);
        scc += c * c;
        sss += s * s;
        scs += c * s;
        sxc += x * c;
        sxs += x * s;
    }
    const double det = scc * sss - scs * scs;
    double a = 0.0, b = 0.0;
    if (std::fabs(det) > 1e-15)
    {
        a = (sxc * sss - sxs * scs) / det;
        b = (sxs * scc - sxc * scs) / det;
    }

    double residualPower = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        const double angle = omega * double(i);
        const double fit = a * std::cos(angle) + b * std::sin(angle);
        const double r = double(samples[i]) - fit;
        residualPower += r * r;
    }
    residualPower /= double(frames);

    result.valid = true;
    result.signalAmplitude = std::sqrt(a * a + b * b);
    result.signalPower = 0.5 * (a * a + b * b);
    result.residualPower = residualPower;
    if (residualPower <= 0.0)
        result.snrDb = std::numeric_limits<double>::infinity();
    else if (result.signalPower <= 0.0)
        result.snrDb = -std::numeric_limits<double>::infinity();
    else
        result.snrDb = 10.0 * std::log10(result.signalPower / residualPower);
    return result;
}

// ---------------------------------------------------------------------------
// Frequency response + spectral comparison
// ---------------------------------------------------------------------------

FrequencyResponseError CompareFrequencyResponse(
    const Spectrum & measured,
    const std::vector<ExpectedResponsePoint> & expected)
{
    FrequencyResponseError result;
    if (!measured.valid() || expected.empty())
        return result;

    result.valid = true;
    result.points.reserve(expected.size());
    double sumSqError = 0.0;
    for (const ExpectedResponsePoint & point : expected)
    {
        FrequencyResponsePoint p;
        p.frequencyHz = point.frequencyHz;
        p.expectedMagnitudeDb = point.expectedMagnitudeDb;
        p.measuredMagnitudeDb = SpectrumMagnitudeDbAtHz(measured, point.frequencyHz);
        p.errorDb = p.measuredMagnitudeDb - p.expectedMagnitudeDb;
        if (std::fabs(p.errorDb) > result.maxAbsErrorDb)
        {
            result.maxAbsErrorDb = std::fabs(p.errorDb);
            result.worstFrequencyHz = p.frequencyHz;
        }
        sumSqError += p.errorDb * p.errorDb;
        result.points.push_back(p);
    }
    result.rmsErrorDb = std::sqrt(sumSqError / double(expected.size()));
    return result;
}

SpectralComparison CompareSpectra(const Spectrum & reference, const Spectrum & test)
{
    SpectralComparison result;
    if (!reference.valid() || !test.valid())
        return result;

    result.valid = true;
    result.formatMatch = reference.fftSize == test.fftSize &&
                         reference.sampleRate == test.sampleRate &&
                         reference.window == test.window &&
                         reference.framesUsed == test.framesUsed;
    result.binsCompared = std::min(reference.binCount(), test.binCount());

    double dot = 0.0, normRef = 0.0, normTest = 0.0;
    double sumSqDbDiff = 0.0, maxDbDiff = 0.0;
    double sumSqRefMag = 0.0, sumSqDiffMag = 0.0;
    for (int k = 0; k < result.binsCompared; ++k)
    {
        const double a = reference.magnitude[static_cast<size_t>(k)];
        const double b = test.magnitude[static_cast<size_t>(k)];
        dot += a * b;
        normRef += a * a;
        normTest += b * b;
        const double refDb = reference.magnitudeDb[static_cast<size_t>(k)];
        const double testDb = test.magnitudeDb[static_cast<size_t>(k)];
        const double d = testDb - refDb;
        sumSqDbDiff += d * d;
        maxDbDiff = std::max(maxDbDiff, std::fabs(d));
        sumSqRefMag += a * a;
        sumSqDiffMag += (b - a) * (b - a);
    }
    if (normRef <= 0.0 && normTest <= 0.0)
        result.cosineSimilarity = 1.0;
    else if (normRef <= 0.0 || normTest <= 0.0)
        result.cosineSimilarity = 0.0;
    else
        result.cosineSimilarity = dot / std::sqrt(normRef * normTest);

    result.maxAbsDbDifference = maxDbDiff;
    result.rmsDbDifference = result.binsCompared > 0
                                 ? std::sqrt(sumSqDbDiff / double(result.binsCompared))
                                 : 0.0;
    if (sumSqDiffMag <= 0.0)
        result.spectralSnrDb = std::numeric_limits<double>::infinity();
    else if (sumSqRefMag <= 0.0)
        result.spectralSnrDb = -std::numeric_limits<double>::infinity();
    else
        result.spectralSnrDb = 10.0 * std::log10(sumSqRefMag / sumSqDiffMag);
    return result;
}

// ---------------------------------------------------------------------------
// Click / discontinuity detection
// ---------------------------------------------------------------------------

DiscontinuityResult AnalyzeDiscontinuities(const float * samples,
                                           int frames,
                                           double stepThreshold)
{
    DiscontinuityResult result;
    result.stepThreshold = stepThreshold;
    result.frames = frames;
    if (!samples || frames <= 1)
        return result;

    result.valid = true;
    double sumSq = 0.0;
    for (int i = 1; i < frames; ++i)
    {
        const double step = std::fabs(double(samples[i]) - double(samples[i - 1]));
        sumSq += step * step;
        if (step > result.maxStep)
        {
            result.maxStep = step;
            result.maxStepFrame = i;
        }
        if (step > stepThreshold)
        {
            if (result.firstClickFrame < 0)
                result.firstClickFrame = i;
            ++result.clickCount;
        }
    }
    result.rmsStep = std::sqrt(sumSq / double(frames - 1));
    result.maxStepToRmsRatio =
        result.maxStep / std::max(result.rmsStep, kLogFloor);
    return result;
}

// ---------------------------------------------------------------------------
// Threshold-backed report helpers
// ---------------------------------------------------------------------------

ToleranceCheck CheckToneFrequency(const ToneMeasurement & tone,
                                  double expectedHz,
                                  const QualityThresholds & thresholds,
                                  const std::string & name)
{
    if (!tone.valid)
        return InvalidCheck(name, "no tone measurement");
    const double tolerance = std::max(
        thresholds.toneFrequencyAbsToleranceHz,
        std::fabs(expectedHz) * thresholds.toneFrequencyRelTolerance);
    return CheckAbsoluteTolerance(name, tone.frequencyHz, expectedHz, tolerance, "Hz");
}

ToleranceCheck CheckToneAmplitude(const ToneMeasurement & tone,
                                  double expectedAmplitude,
                                  const QualityThresholds & thresholds,
                                  const std::string & name)
{
    if (!tone.valid)
        return InvalidCheck(name, "no tone measurement");
    const double dbToleranceLinear =
        std::fabs(expectedAmplitude) *
        (std::pow(10.0, thresholds.toneAmplitudeDbTolerance / 20.0) - 1.0);
    const double relativeLinearTolerance =
        std::fabs(expectedAmplitude) * thresholds.toneAmplitudeRelTolerance;
    const double tolerance = std::max(dbToleranceLinear, relativeLinearTolerance);
    return CheckAbsoluteTolerance(name, tone.amplitude, expectedAmplitude, tolerance,
                                  "linear amplitude");
}

ToleranceCheck CheckFrequencyResponse(const FrequencyResponseError & response,
                                      const QualityThresholds & thresholds,
                                      const std::string & name)
{
    if (!response.valid)
        return InvalidCheck(name, "invalid frequency-response comparison");
    return CheckMaxThreshold(name, response.maxAbsErrorDb,
                             thresholds.frequencyResponseMaxErrorDb, "dB");
}

ToleranceCheck CheckThd(const ThdResult & thd,
                        const QualityThresholds & thresholds,
                        const std::string & name)
{
    if (!thd.valid)
        return InvalidCheck(name, "invalid THD measurement");
    return CheckMaxThreshold(name, thd.thdPercent, thresholds.thdMaxPercent, "%");
}

ToleranceCheck CheckAlias(const AliasResult & alias,
                          const QualityThresholds & thresholds,
                          const std::string & name)
{
    if (!alias.valid)
        return InvalidCheck(name, "invalid alias measurement");
    return CheckMaxThreshold(name, alias.aliasPeakDbRelative,
                             thresholds.aliasMaxDbRelative,
                             "dB re fundamental");
}

ToleranceCheck CheckSnr(const SnrResult & snr,
                        const QualityThresholds & thresholds,
                        const std::string & name)
{
    if (!snr.valid)
        return InvalidCheck(name, "invalid SNR measurement");
    return CheckMinThreshold(name, snr.snrDb, thresholds.snrMinDb, "dB");
}

ToleranceCheck CheckSpectralComparison(const SpectralComparison & comparison,
                                       const QualityThresholds & thresholds,
                                       const std::string & name)
{
    if (!comparison.valid)
        return InvalidCheck(name, "invalid spectral comparison");
    if (!comparison.formatMatch)
        return InvalidCheck(name, "spectral format mismatch");
    return CheckMinThreshold(name, comparison.cosineSimilarity,
                             thresholds.spectralCosineMin);
}

ToleranceCheck CheckDiscontinuities(const DiscontinuityResult & discontinuities,
                                    const QualityThresholds & thresholds,
                                    const std::string & name)
{
    if (!discontinuities.valid)
        return InvalidCheck(name, "invalid discontinuity result");
    ToleranceCheck check;
    check.name = name;
    check.measured = double(discontinuities.clickCount);
    check.expected = double(thresholds.discontinuityMaxClicks);
    check.tolerance = thresholds.discontinuityMaxStep;
    check.unit = "clicks";
    check.passed = discontinuities.clickCount <= thresholds.discontinuityMaxClicks &&
                   discontinuities.maxStep <= thresholds.discontinuityMaxStep;
    std::ostringstream detail;
    detail << "maxStep=" << std::setprecision(9) << discontinuities.maxStep
           << " stepThreshold=" << thresholds.discontinuityMaxStep
           << " firstClickFrame=" << discontinuities.firstClickFrame;
    return FinalizeCheck(check, detail.str());
}

} // namespace testing
} // namespace lab
