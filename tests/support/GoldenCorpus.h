// GoldenCorpus.h
//
// Versioned golden-regression corpus helpers:
//  - manifest/metrics JSON loading and writing;
//  - compact deterministic waveform + spectral metrics;
//  - waveform (sample/RMS/spectral-cosine) and metric tolerance comparisons
//    against checked-in golden WAV/JSON fixtures.
#pragma once

#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace lab
{
class AudioBus;

namespace testing
{

struct GoldenTolerancePolicy
{
    double audioMaxAbsError = 2e-4;
    double audioRmsError = 1e-4;
    double spectralCosineMin = 0.9995;
    double amplitudeAbsTolerance = 5e-4;
    double amplitudeRelTolerance = 1e-3;
    double dominantHzAbsTolerance = 2.0;
    double centroidAbsTolerance = 1.0;
    double centroidRelTolerance = 0.005;
    double spectralFlatnessAbsTolerance = 2e-3;
    double bandEnergyAbsTolerance = 2e-3;
};

struct GoldenScenarioHeader
{
    std::string id;
    std::string description;
    std::string wav;
    int frames = 0;
    int channels = 0;
    int sampleRate = 0;
};

struct GoldenManifest
{
    int corpusVersion = 1;
    std::string labSoundCommit;
    int sampleRate = 48000;
    GoldenTolerancePolicy tolerance;
    std::vector<GoldenScenarioHeader> scenarios;
};

struct GoldenMetrics
{
    double peak = 0.0;
    double rms = 0.0;
    double meanAbs = 0.0;
    double dominantHz = 0.0;
    double dominantAmplitude = 0.0;
    double spectralCentroidHz = 0.0;
    double spectralFlatness = 0.0;
    std::array<double, 8> bandEnergy {};
};

struct GoldenAudioComparison
{
    bool formatMatch = false;
    double maxAbsError = 0.0;
    double rmsError = 0.0;
    double spectralCosine = 0.0;
    bool passed = false;
    std::string error;
};

struct GoldenMetricsComparison
{
    bool passed = true;
    std::vector<std::string> failures;
};

GoldenMetrics ComputeGoldenMetrics(const std::vector<std::vector<float>> & channels,
                                   int sampleRate);

bool LoadGoldenManifest(const std::string & path, GoldenManifest & out, std::string & error);
bool WriteGoldenManifest(const std::string & path, const GoldenManifest & manifest,
                         std::string & error);
bool LoadGoldenMetrics(const std::string & path,
                       std::map<std::string, GoldenMetrics> & out,
                       std::string & error);
bool WriteGoldenMetrics(const std::string & path,
                        const std::vector<std::pair<std::string, GoldenMetrics>> & metrics,
                        std::string & error);

GoldenAudioComparison CompareGoldenAudio(const std::vector<std::vector<float>> & currentChannels,
                                         const AudioBus & golden,
                                         int sampleRate,
                                         const GoldenTolerancePolicy & policy);
GoldenMetricsComparison CompareGoldenMetrics(const GoldenMetrics & golden,
                                             const GoldenMetrics & current,
                                             const GoldenTolerancePolicy & policy);

} // namespace testing
} // namespace lab
