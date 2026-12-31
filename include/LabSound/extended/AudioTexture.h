// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#ifndef AUDIO_TEXTURE_H
#define AUDIO_TEXTURE_H

#include "LabSound/core/AudioBus.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lab
{

// Configuration for analysis/render output. A texture column represents one
// equal time slice of the analyzed audio: column x spans
// [x/width, (x+1)/width] * durationSeconds.
struct AudioTextureConfig
{
    int width = 1024;
    int height = 256;
    bool mirror = false;
    float overlap = 2.0f;  // RMS smoothing window as a multiple of a column slice (>= 1)
    float gamma = 1.5f;    // shadow-lift tone curve (>= 0.1; 1.0 = identity)
};

// Per-column analysis result (normalized 0..1 values plus rendered 8-bit sRGB
// body/tip colors). Columns are time-aligned to the source sample range.
struct AudioTextureColumn
{
    float rmsLow = 0.0f;
    float rmsBand = 0.0f;
    float rmsHigh = 0.0f;
    float peakLow = 0.0f;
    float peakBand = 0.0f;
    float peakHigh = 0.0f;
    float rmsMagnitude = 0.0f;
    float peakMagnitude = 0.0f;
    unsigned char body[3] = {0, 0, 0};
    unsigned char tip[3] = {0, 0, 0};
};

struct AudioTextureData
{
    AudioTextureConfig config;
    int sampleRate = 0;
    int sampleCount = 0;
    double durationSeconds = 0.0;
    std::vector<AudioTextureColumn> columns;
    std::vector<unsigned char> pixels;  // RGB, width * height * 3, row-major

    bool valid() const
    {
        return config.width > 0 && config.height > 0 &&
               sampleCount > 0 && sampleRate > 0 &&
               columns.size() == static_cast<size_t>(config.width) &&
               pixels.size() == static_cast<size_t>(config.width) *
                                   static_cast<size_t>(config.height) * 3;
    }

    double columnStartSeconds(int x) const
    {
        if (config.width <= 0 || x < 0 || x >= config.width)
            return 0.0;
        return durationSeconds * static_cast<double>(x) /
               static_cast<double>(config.width);
    }

    double columnEndSeconds(int x) const
    {
        if (config.width <= 0 || x < 0 || x >= config.width)
            return 0.0;
        return durationSeconds * static_cast<double>(x + 1) /
               static_cast<double>(config.width);
    }
};

struct AudioTextureResult
{
    bool ok = false;
    std::string error;
    AudioTextureData data;
};

// Pure renderer: consumes three planar band streams (low=R, band=G, high=B)
// and produces time-aligned columns and an RGB texture. Shared by
// TextureRecorderNode and the offline file/bus analysis utilities.
AudioTextureData RenderAudioTexture(const float * low,
                                    const float * band,
                                    const float * high,
                                    int sampleCount,
                                    int sampleRate,
                                    const AudioTextureConfig & config);

// Writes an 8-bit sRGB PNG for an AudioTextureData. Returns true on success.
bool WriteAudioTexturePng(const AudioTextureData & data,
                          const std::string & filename);

// Offline graph-backed analysis: splits the input into low/band/high bands
// through LabSound's AudioTextureFixture and returns the same time-aligned
// texture data that the audiotexture CLI writes to PNG.
AudioTextureResult RenderAudioTextureFile(const std::string & inputPath,
                                          const AudioTextureConfig & config);

// Offline analysis of an already decoded AudioBus (mixed to mono and resampled
// to the offline context rate when needed).
AudioTextureResult RenderAudioTextureBus(std::shared_ptr<AudioBus> source,
                                         const AudioTextureConfig & config);

}  // namespace lab

#endif  // AUDIO_TEXTURE_H
