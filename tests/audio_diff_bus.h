// audio_diff_bus.h
//
// AudioBus convenience wrapper over the generic planar-buffer audio diff.
#pragma once

#include "audio_diff.h"

#include "LabSound/core/AudioBus.h"

#include <vector>

namespace lab
{
namespace testing
{

inline AudioDiffMetrics DiffAudioBuses(const AudioBus & reference,
                                       const AudioBus & test,
                                       double sampleTolerance = 1e-6,
                                       int fftSize = 2048)
{
    const int rc = reference.numberOfChannels();
    const int tc = test.numberOfChannels();
    std::vector<const float *> rch(static_cast<size_t>(rc), nullptr);
    std::vector<const float *> tch(static_cast<size_t>(tc), nullptr);
    for (int c = 0; c < rc; ++c)
        rch[static_cast<size_t>(c)] = reference.channel(c)->data();
    for (int c = 0; c < tc; ++c)
        tch[static_cast<size_t>(c)] = test.channel(c)->data();

    AudioBufferDesc rd;
    rd.channels = rc > 0 ? rch.data() : nullptr;
    rd.channelCount = rc;
    rd.frames = reference.length();
    rd.sampleRate = static_cast<int>(reference.sampleRate() + 0.5f);

    AudioBufferDesc td;
    td.channels = tc > 0 ? tch.data() : nullptr;
    td.channelCount = tc;
    td.frames = test.length();
    td.sampleRate = static_cast<int>(test.sampleRate() + 0.5f);

    return DiffAudioBuffers(rd, td, sampleTolerance, fftSize);
}

} // namespace testing
} // namespace lab
