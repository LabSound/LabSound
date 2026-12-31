// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "LabSound/extended/AudioTexture.h"

#include "LabSound/core/AudioContext.h"
#include "LabSound/core/AudioDevice.h"
#include "LabSound/core/Macros.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/extended/AudioFileReader.h"
#include "LabSound/extended/TextureRecorderNode.h"

#include <algorithm>
#include <cmath>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"

namespace lab
{
namespace
{

inline float toneLift(float v, float gamma)
{
    if (v <= 0.f)
        return 0.f;
    if (gamma == 1.f)
        return v;
    const float g = std::pow(v, 1.f / gamma);
    return g * (1.f - v) + v * v;
}

inline unsigned char srgb8(float v)
{
    if (v < 0.f)
        v = 0.f;
    if (v > 1.f)
        v = 1.f;
    const float s = (v <= 0.0031308f) ? (12.92f * v)
                                      : (1.055f * std::pow(v, 1.f / 2.4f) - 0.055f);
    int i = static_cast<int>(s * 255.f + 0.5f);
    if (i < 0)
        i = 0;
    if (i > 255)
        i = 255;
    return static_cast<unsigned char>(i);
}

AudioTextureConfig NormalizedConfig(const AudioTextureConfig & in)
{
    AudioTextureConfig config = in;
    if (config.width <= 0)
        config.width = 1;
    if (config.height <= 0)
        config.height = 1;
    config.overlap = std::max(1.0f, config.overlap);
    config.gamma = std::max(0.1f, config.gamma);
    return config;
}

}  // namespace

AudioTextureData RenderAudioTexture(const float * low,
                                    const float * band,
                                    const float * high,
                                    int sampleCount,
                                    int sampleRate,
                                    const AudioTextureConfig & configIn)
{
    AudioTextureData out;
    const AudioTextureConfig config = NormalizedConfig(configIn);
    out.config = config;
    out.sampleRate = sampleRate > 0 ? sampleRate : 0;
    out.sampleCount = std::max(0, sampleCount);
    out.durationSeconds = (out.sampleRate > 0)
                              ? static_cast<double>(out.sampleCount) /
                                    static_cast<double>(out.sampleRate)
                              : 0.0;
    const int width = config.width;
    const int height = config.height;
    if (!low || !band || !high || sampleCount <= 0 || sampleRate <= 0)
        return out;
    out.columns.resize(static_cast<size_t>(width));
    out.pixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 3, 0);

    const double hop = static_cast<double>(sampleCount) / static_cast<double>(width);
    const float overlap = config.overlap;
    const int center = height / 2;

    auto paint = [&](int x, int y0, int y1,
                     unsigned char cr, unsigned char cg, unsigned char cb) {
        y0 = std::max(0, y0);
        y1 = std::min(height, y1);
        for (int y = y0; y < y1; ++y)
        {
            unsigned char * px = &out.pixels[(static_cast<size_t>(y) * width + x) * 3];
            px[0] = cr;
            px[1] = cg;
            px[2] = cb;
        }
    };

    for (int x = 0; x < width; ++x)
    {
        size_t pBegin = static_cast<size_t>(x * hop);
        size_t pEnd = static_cast<size_t>((x + 1) * hop);
        if (pEnd <= pBegin)
            pEnd = pBegin + 1;
        pEnd = std::min(pEnd, static_cast<size_t>(sampleCount));
        if (pBegin < static_cast<size_t>(sampleCount))
        {
            const double colCenter = (x + 0.5) * hop;
            const double halfWin = 0.5 * hop * overlap;
            long rBegin = static_cast<long>(colCenter - halfWin);
            long rEnd = static_cast<long>(colCenter + halfWin);
            if (rBegin < 0)
                rBegin = 0;
            if (rEnd > static_cast<long>(sampleCount))
                rEnd = static_cast<long>(sampleCount);
            if (rEnd <= rBegin)
                rEnd = rBegin + 1;

            double sumLow = 0.0, sumBand = 0.0, sumHigh = 0.0;
            for (long i = rBegin; i < rEnd; ++i)
            {
                const size_t idx = static_cast<size_t>(i);
                sumLow += static_cast<double>(low[idx]) * low[idx];
                sumBand += static_cast<double>(band[idx]) * band[idx];
                sumHigh += static_cast<double>(high[idx]) * high[idx];
            }
            const double rCount = static_cast<double>(rEnd - rBegin);
            const float rmsLow = std::min(1.f, static_cast<float>(std::sqrt(sumLow / rCount)));
            const float rmsBand = std::min(1.f, static_cast<float>(std::sqrt(sumBand / rCount)));
            const float rmsHigh = std::min(1.f, static_cast<float>(std::sqrt(sumHigh / rCount)));

            float peakLow = 0.f, peakBand = 0.f, peakHigh = 0.f;
            for (size_t i = pBegin; i < pEnd; ++i)
            {
                peakLow = std::max(peakLow, std::fabs(low[i]));
                peakBand = std::max(peakBand, std::fabs(band[i]));
                peakHigh = std::max(peakHigh, std::fabs(high[i]));
            }
            peakLow = std::min(1.f, peakLow);
            peakBand = std::min(1.f, peakBand);
            peakHigh = std::min(1.f, peakHigh);

            const float rmsMag = std::max(rmsLow, std::max(rmsBand, rmsHigh));
            float peakMag = std::max(peakLow, std::max(peakBand, peakHigh));
            peakMag = std::max(peakMag, rmsMag);

            const int barRms = static_cast<int>(std::lround(rmsMag * height));
            const int barPeak = static_cast<int>(std::lround(peakMag * height));

            const unsigned char br = srgb8(toneLift(rmsLow, config.gamma));
            const unsigned char bg = srgb8(toneLift(rmsBand, config.gamma));
            const unsigned char bb = srgb8(toneLift(rmsHigh, config.gamma));
            const unsigned char tr = srgb8(toneLift(peakLow, config.gamma));
            const unsigned char tg = srgb8(toneLift(peakBand, config.gamma));
            const unsigned char tb = srgb8(toneLift(peakHigh, config.gamma));

            AudioTextureColumn & col = out.columns[static_cast<size_t>(x)];
            col.rmsLow = rmsLow;
            col.rmsBand = rmsBand;
            col.rmsHigh = rmsHigh;
            col.peakLow = peakLow;
            col.peakBand = peakBand;
            col.peakHigh = peakHigh;
            col.rmsMagnitude = rmsMag;
            col.peakMagnitude = peakMag;
            col.body[0] = br;
            col.body[1] = bg;
            col.body[2] = bb;
            col.tip[0] = tr;
            col.tip[1] = tg;
            col.tip[2] = tb;

            if (config.mirror)
            {
                const int halfRms = barRms / 2;
                const int halfPeak = barPeak / 2;
                paint(x, center - halfPeak, center + halfPeak, tr, tg, tb);
                paint(x, center - halfRms, center + halfRms, br, bg, bb);
            }
            else
            {
                paint(x, height - barPeak, height, tr, tg, tb);
                paint(x, height - barRms, height, br, bg, bb);
            }
        }
    }
    return out;
}

bool WriteAudioTexturePng(const AudioTextureData & data,
                          const std::string & filename)
{
    if (!data.valid())
        return false;
    return stbi_write_png(filename.c_str(), data.config.width, data.config.height, 3,
                          data.pixels.data(), data.config.width * 3) != 0;
}

namespace
{

AudioTextureResult RenderSourceToTexture(const std::shared_ptr<AudioBus> & clip,
                                         const AudioTextureConfig & config)
{
    AudioTextureResult result;
    if (!clip || clip->length() <= 0 || clip->numberOfChannels() <= 0)
    {
        result.error = "could not load audio source";
        return result;
    }

    std::shared_ptr<AudioBus> source = clip;
    if (source->numberOfChannels() > 1)
    {
        std::unique_ptr<AudioBus> mono = AudioBus::createByMixingToMono(source.get());
        if (!mono)
        {
            result.error = "could not mix source to mono";
            return result;
        }
        source = std::shared_ptr<AudioBus>(std::move(mono));
    }
    if (source->sampleRate() > 0.f &&
        std::fabs(source->sampleRate() - LABSOUND_DEFAULT_SAMPLERATE) > 1.0f)
    {
        std::unique_ptr<AudioBus> converted = AudioBus::createBySampleRateConverting(
            source.get(), true, LABSOUND_DEFAULT_SAMPLERATE);
        if (!converted)
        {
            result.error = "could not resample source";
            return result;
        }
        source = std::shared_ptr<AudioBus>(std::move(converted));
    }

    auto context = std::make_shared<AudioContext>(true /*isOffline*/, false);
    AudioStreamConfig offlineConfig;
    offlineConfig.device_index = 0;
    offlineConfig.desired_samplerate = LABSOUND_DEFAULT_SAMPLERATE;
    offlineConfig.desired_channels = 1;
    AudioStreamConfig inputConfig = {};
    auto renderNode = std::make_shared<AudioDestinationNode>(
        *context, std::make_unique<AudioDevice_Null>(inputConfig, offlineConfig));
    context->setDestinationNode(renderNode);

    const AudioTextureConfig cfg = NormalizedConfig(config);
    auto fixture = std::make_shared<AudioTextureFixture>(*context, cfg.width, cfg.height, cfg.mirror);
    fixture->textureRecorder()->setOverlap(cfg.overlap);
    fixture->textureRecorder()->setColorGamma(cfg.gamma);

    std::shared_ptr<SampledAudioNode> clipNode;
    {
        ContextRenderLock r(context.get(), "AudioTextureUtility");
        clipNode = std::make_shared<SampledAudioNode>(*context);
        clipNode->setBus(source);
        fixture->connectInput(*context, clipNode);
        clipNode->schedule(0.0);
    }

    fixture->startRecording();
    auto scratch = std::make_shared<AudioBus>(1, AudioNode::ProcessingSizeInFrames);
    renderNode->offlineRender(scratch.get(), source->length());
    fixture->stopRecording();

    result.data = fixture->textureRecorder()->createTextureData();
    if (!result.data.valid())
    {
        result.error = "texture analysis produced no data";
        return result;
    }
    result.ok = true;
    return result;
}

}  // namespace

AudioTextureResult RenderAudioTextureFile(const std::string & inputPath,
                                          const AudioTextureConfig & config)
{
    AudioTextureResult result;
    std::shared_ptr<AudioBus> clip = MakeBusFromFile(inputPath, true, LABSOUND_DEFAULT_SAMPLERATE);
    if (!clip)
    {
        result.error = "could not load audio file '" + inputPath + "'";
        return result;
    }
    return RenderSourceToTexture(clip, config);
}

AudioTextureResult RenderAudioTextureBus(std::shared_ptr<AudioBus> source,
                                         const AudioTextureConfig & config)
{
    return RenderSourceToTexture(source, config);
}

}  // namespace lab
