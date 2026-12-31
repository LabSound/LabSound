// audio_diff.h
//
// Reusable audio comparison helpers for LabSound tests:
//  - time-domain sample-accuracy comparison (max abs error / first mismatch)
//  - SNR comparison (time-domain and Hann-windowed FFT spectral bins)
//  - spectral cosine similarity
//
// The implementation uses LabSound's bundled header-only kissfft template.
#pragma once

#include <cstdint>

namespace lab
{
namespace testing
{

// Planar float buffer description. The pointer array only needs to remain
// valid for the duration of a DiffAudioBuffers call.
struct AudioBufferDesc
{
    const float * const * channels = nullptr;
    int channelCount = 0;
    int frames = 0;
    int sampleRate = 0;
};

struct AudioDiffMetrics
{
    bool formatMatch = false;
    int referenceFrames = 0;
    int testFrames = 0;
    int channels = 0;
    int sampleRate = 0;
    bool sampleAccurate = false;
    double maxAbsError = 0.0;
    double meanAbsError = 0.0;
    double rmsError = 0.0;
    double referenceRms = 0.0;
    double snrDb = 0.0;
    double spectralSnrDb = 0.0;
    double spectralCosine = 0.0;
    int64_t firstMismatchFrame = -1;
    int fftSize = 2048;
    int spectralBlocks = 0;
};

// Compares test against reference. sampleTolerance is the per-sample absolute
// error threshold for sampleAccurate; snrDb/spectralSnrDb are 10*log10 of the
// reference-to-error power ratio (infinite when error is exactly zero).
AudioDiffMetrics DiffAudioBuffers(const AudioBufferDesc & reference,
                                  const AudioBufferDesc & test,
                                  double sampleTolerance = 1e-6,
                                  int fftSize = 2048);

} // namespace testing
} // namespace lab
