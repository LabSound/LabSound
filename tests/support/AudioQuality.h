// AudioQuality.h
//
// Reusable audio-quality measurement helpers for LabSound tests:
//  - FFT spectrum + FFT-based tone frequency/amplitude accuracy;
//  - frequency-response error against expected dB points;
//  - THD, alias/spurious-peak, and SNR/residual checks;
//  - spectral comparisons (cosine + dB errors);
//  - click/discontinuity detection;
//  - deterministic threshold configuration and tolerance reports.
//
// All helpers are pure functions over caller-owned planar sample buffers
// (single-channel pointers); no hardware, files, time, or randomness are used.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace lab
{
namespace testing
{

// ---------------------------------------------------------------------------
// Deterministic threshold configuration
// ---------------------------------------------------------------------------
//
// These defaults are fixed constants (no environment/random/time dependence).
// Tests may pass an overridden QualityThresholds when a node or measurement
// legally exceeds a generic default; document any override next to the test.
struct QualityThresholds
{
    // Tone frequency accuracy passes when error <= max(absHz, rel * expectedHz).
    double toneFrequencyAbsToleranceHz = 1.0;
    double toneFrequencyRelTolerance = 0.005;

    // Tone amplitude accuracy uses relative linear tolerance and dB tolerance.
    double toneAmplitudeRelTolerance = 0.02;
    double toneAmplitudeDbTolerance = 0.2;

    // Frequency response: maximum absolute dB error across requested points.
    double frequencyResponseMaxErrorDb = 1.0;

    // Distortion/alias/SNR gates.
    double thdMaxPercent = 1.0;
    double aliasMaxDbRelative = -60.0;  // peak spurious relative to fundamental
    double snrMinDb = 60.0;

    // Spectral comparison gate.
    double spectralCosineMin = 0.99;

    // Click/discontinuity gate: max first-difference step and spike count.
    double discontinuityMaxStep = 0.5;
    int discontinuityMaxClicks = 0;
};

inline const QualityThresholds kDefaultQualityThresholds {};

// ---------------------------------------------------------------------------
// Tolerance reporting
// ---------------------------------------------------------------------------

struct ToleranceCheck
{
    std::string name;
    bool passed = false;
    double measured = 0.0;
    double expected = 0.0;
    double tolerance = 0.0;
    std::string unit;
    std::string message;  // human-readable report (see FormatToleranceCheck)
};

ToleranceCheck CheckAbsoluteTolerance(const std::string & name,
                                      double measured,
                                      double expected,
                                      double tolerance,
                                      const std::string & unit = {});
ToleranceCheck CheckRelativeTolerance(const std::string & name,
                                      double measured,
                                      double expected,
                                      double relativeTolerance,
                                      const std::string & unit = {});
ToleranceCheck CheckMaxThreshold(const std::string & name,
                                 double measured,
                                 double maxAllowed,
                                 const std::string & unit = {});
ToleranceCheck CheckMinThreshold(const std::string & name,
                                 double measured,
                                 double minAllowed,
                                 const std::string & unit = {});
std::string FormatToleranceCheck(const ToleranceCheck & check);

// ---------------------------------------------------------------------------
// Spectrum and FFT tone accuracy
// ---------------------------------------------------------------------------

enum class WindowType
{
    Rectangular,
    Hann,
};

struct Spectrum
{
    int fftSize = 0;
    int sampleRate = 0;
    int framesUsed = 0;
    WindowType window = WindowType::Hann;
    // Amplitude-corrected one-sided magnitude for bins 0..fftSize/2.
    // A full-scale sine centered on a bin reads ~1.0 (0 dBFS).
    std::vector<float> magnitude;
    std::vector<float> magnitudeDb;

    bool valid() const { return fftSize > 0 && sampleRate > 0 && !magnitude.empty(); }
    int binCount() const { return static_cast<int>(magnitude.size()); }
    double binHz() const
    {
        return (fftSize > 0) ? double(sampleRate) / double(fftSize) : 0.0;
    }
};

// Computes the one-sided amplitude-corrected spectrum of `samples`. If
// fftSize <= 0 the next power of two >= frames is used. If frames > fftSize
// only the first fftSize samples are analyzed; shorter input is zero-padded.
Spectrum ComputeSpectrum(const float * samples,
                         int frames,
                         int sampleRate,
                         int fftSize = 0,
                         WindowType window = WindowType::Hann);
Spectrum ComputeSpectrum(const std::vector<float> & samples,
                         int sampleRate,
                         int fftSize = 0,
                         WindowType window = WindowType::Hann);

// Interpolated magnitude (magnitude domain linear interpolation) at `hz`.
// Returns 0 outside [0, Nyquist]; dB accessors floor at -240 dB.
double SpectrumMagnitudeAtHz(const Spectrum & spectrum, double hz);
double SpectrumMagnitudeDbAtHz(const Spectrum & spectrum, double hz);

struct ToneMeasurement
{
    bool valid = false;
    double frequencyHz = 0.0;
    double amplitude = 0.0;     // linear peak amplitude (sine amplitude)
    double amplitudeDb = -240.0;
    int peakBin = -1;
};

// Finds the dominant tone via FFT peak + parabolic log-magnitude bin
// interpolation, then estimates amplitude by Hann-windowed projection at the
// interpolated frequency.
ToneMeasurement MeasureTone(const float * samples,
                            int frames,
                            int sampleRate,
                            int fftSize = 0);
ToneMeasurement MeasureTone(const std::vector<float> & samples,
                            int sampleRate,
                            int fftSize = 0);

// ---------------------------------------------------------------------------
// THD, alias, SNR
// ---------------------------------------------------------------------------

struct ThdResult
{
    bool valid = false;
    double fundamentalHz = 0.0;
    double fundamentalAmplitude = 0.0;
    double thdPercent = 0.0;
    double thdDb = -240.0;  // 20*log10(thdPercent/100)
    std::vector<double> harmonicAmplitudes;  // index 0 = fundamental (h=1)
};

// Harmonic amplitudes estimated by Hann-windowed projection at k*fundamental
// for k = 1..harmonicCount; harmonics above Nyquist are skipped. THD is
// sqrt(sum_{k>=2} A_k^2) / A_1 (reported as percent and dB).
ThdResult MeasureThd(const float * samples,
                     int frames,
                     int sampleRate,
                     double fundamentalHz,
                     int harmonicCount = 10);

struct AliasResult
{
    bool valid = false;
    double fundamentalHz = 0.0;
    double fundamentalAmplitude = 0.0;
    bool aliasFound = false;
    double worstAliasHz = 0.0;
    double worstAliasAmplitude = 0.0;
    // 20*log10(worstAliasAmplitude / fundamentalAmplitude); -inf if none.
    double aliasPeakDbRelative = -240.0;
};

// Finds the worst non-harmonic spectral peak relative to the fundamental.
// Bins near DC, near the fundamental, and near harmonics 2..harmonicCount are
// excluded (Hann main lobe margin).
AliasResult MeasureAlias(const float * samples,
                         int frames,
                         int sampleRate,
                         double fundamentalHz,
                         int harmonicCount = 10,
                         int fftSize = 0);

struct SnrResult
{
    bool valid = false;
    double signalHz = 0.0;
    double signalAmplitude = 0.0;
    double signalPower = 0.0;
    double residualPower = 0.0;
    double snrDb = -240.0;  // +inf when residual is exactly zero
};

// Fits and subtracts an un-windowed sinusoid at signalHz, then compares its
// power (A^2/2) against the residual power (noise plus unmodeled distortion).
SnrResult MeasureSnr(const float * samples,
                     int frames,
                     int sampleRate,
                     double signalHz);

// ---------------------------------------------------------------------------
// Frequency-response error and spectral comparison
// ---------------------------------------------------------------------------

struct ExpectedResponsePoint
{
    double frequencyHz = 0.0;
    double expectedMagnitudeDb = 0.0;
};

struct FrequencyResponsePoint
{
    double frequencyHz = 0.0;
    double expectedMagnitudeDb = 0.0;
    double measuredMagnitudeDb = -240.0;
    double errorDb = 0.0;
};

struct FrequencyResponseError
{
    bool valid = false;
    double maxAbsErrorDb = 0.0;
    double rmsErrorDb = 0.0;
    double worstFrequencyHz = 0.0;
    std::vector<FrequencyResponsePoint> points;
};

// Evaluates `expected` against the measured spectrum at each frequency using
// SpectrumMagnitudeDbAtHz (spectrum bin resolution limits interpolation
// accuracy for non-bin-centered frequencies).
FrequencyResponseError CompareFrequencyResponse(
    const Spectrum & measured,
    const std::vector<ExpectedResponsePoint> & expected);

struct SpectralComparison
{
    bool valid = false;
    bool formatMatch = false;
    double cosineSimilarity = 0.0;     // magnitudes over common bins, 0..1
    double maxAbsDbDifference = 0.0;
    double rmsDbDifference = 0.0;
    int binsCompared = 0;
    double spectralSnrDb = -240.0;  // 10*log10(ref power / diff power)
};

// Compares two amplitude spectra bin-by-bin (magnitudes 0..min(binCount)-1).
SpectralComparison CompareSpectra(const Spectrum & reference,
                                  const Spectrum & test);

// ---------------------------------------------------------------------------
// Click / discontinuity detection
// ---------------------------------------------------------------------------

struct DiscontinuityResult
{
    bool valid = false;
    int frames = 0;
    double stepThreshold = 0.0;
    double maxStep = 0.0;
    double rmsStep = 0.0;
    double maxStepToRmsRatio = 0.0;
    int maxStepFrame = -1;
    int clickCount = 0;
    int firstClickFrame = -1;
};

// Scans the first difference |x[i]-x[i-1]|. A click is a step exceeding
// stepThreshold (frames are reported at the second sample index `i`).
DiscontinuityResult AnalyzeDiscontinuities(const float * samples,
                                           int frames,
                                           double stepThreshold);

// ---------------------------------------------------------------------------
// Threshold-backed report helpers
// ---------------------------------------------------------------------------

ToleranceCheck CheckToneFrequency(const ToneMeasurement & tone,
                                  double expectedHz,
                                  const QualityThresholds & thresholds = kDefaultQualityThresholds,
                                  const std::string & name = "tone frequency");
ToleranceCheck CheckToneAmplitude(const ToneMeasurement & tone,
                                  double expectedAmplitude,
                                  const QualityThresholds & thresholds = kDefaultQualityThresholds,
                                  const std::string & name = "tone amplitude");
ToleranceCheck CheckFrequencyResponse(
    const FrequencyResponseError & response,
    const QualityThresholds & thresholds = kDefaultQualityThresholds,
    const std::string & name = "frequency response");
ToleranceCheck CheckThd(const ThdResult & thd,
                        const QualityThresholds & thresholds = kDefaultQualityThresholds,
                        const std::string & name = "THD");
ToleranceCheck CheckAlias(const AliasResult & alias,
                          const QualityThresholds & thresholds = kDefaultQualityThresholds,
                          const std::string & name = "alias peak");
ToleranceCheck CheckSnr(const SnrResult & snr,
                        const QualityThresholds & thresholds = kDefaultQualityThresholds,
                        const std::string & name = "SNR");
ToleranceCheck CheckSpectralComparison(
    const SpectralComparison & comparison,
    const QualityThresholds & thresholds = kDefaultQualityThresholds,
    const std::string & name = "spectral cosine");
ToleranceCheck CheckDiscontinuities(
    const DiscontinuityResult & discontinuities,
    const QualityThresholds & thresholds = kDefaultQualityThresholds,
    const std::string & name = "discontinuity");

} // namespace testing
} // namespace lab
