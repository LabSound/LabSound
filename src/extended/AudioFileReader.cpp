// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "internal/Assertions.h"

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/Macros.h"
#include "LabSound/core/Mixing.h"

#include "LabSound/extended/AudioFileReader.h"

#include "libnyquist/Decoders.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>


#if defined(_MSC_VER)
// suppress warnings about fopen
#pragma warning(disable : 4996)
#endif

namespace
{
bool IsWavPath(const std::string & path)
{
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return false;
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == "wav" || ext == "wave";
}

uint32_t ReadLE32(const uint8_t * data)
{
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) |
           (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
}

uint16_t ReadLE16(const uint8_t * data)
{
    return uint16_t(data[0]) | (uint16_t(data[1]) << 8);
}

// Validate RIFF/WAVE structure and chunk bounds before handing the bytes to
// libnyquist's WAV decoder. This keeps malformed/truncated files from reaching
// unbounded chunk scans and gives deterministic null returns.
bool ValidateWavData(const uint8_t * data, size_t size, std::string & error)
{
    if (!data || size < 12)
    {
        error = "WAV too short for RIFF header";
        return false;
    }
    if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
    {
        error = "not a RIFF/WAVE file";
        return false;
    }
    const uint32_t declaredSize = ReadLE32(data + 4);
    if (uint64_t(declaredSize) + 8u != uint64_t(size))
    {
        error = "RIFF declared size does not match file size";
        return false;
    }

    bool haveFmt = false;
    bool haveData = false;
    uint16_t channels = 0;
    uint32_t sampleRate = 0;
    uint16_t blockAlign = 0;
    uint16_t bits = 0;
    uint16_t format = 0;

    size_t offset = 12;
    while (offset + 8 <= size)
    {
        const uint8_t * id = data + offset;
        const uint32_t chunkSize = ReadLE32(data + offset + 4);
        const size_t payload = offset + 8;
        if (uint64_t(payload) + uint64_t(chunkSize) > uint64_t(size))
        {
            error = "WAV chunk extends past end of file";
            return false;
        }
        if (std::memcmp(id, "fmt ", 4) == 0)
        {
            if (chunkSize < 16)
            {
                error = "WAV fmt chunk too small";
                return false;
            }
            format = ReadLE16(data + payload);
            channels = ReadLE16(data + payload + 2);
            sampleRate = ReadLE32(data + payload + 4);
            blockAlign = ReadLE16(data + payload + 12);
            bits = ReadLE16(data + payload + 14);
            if (channels == 0 || sampleRate == 0 || blockAlign == 0)
            {
                error = "WAV fmt has zero channels/sample rate/block alignment";
                return false;
            }
            if (bits != 8 && bits != 16 && bits != 24 && bits != 32 && bits != 64)
            {
                error = "unsupported WAV bit depth";
                return false;
            }
            if (format != 1 && format != 3 && format != 0x11 && format != 0xFFFE)
            {
                error = "unsupported WAV format code";
                return false;
            }
            if (format == 3 && bits != 32 && bits != 64)
            {
                error = "invalid IEEE float WAV bit depth";
                return false;
            }
            haveFmt = true;
        }
        else if (std::memcmp(id, "data", 4) == 0)
        {
            if (!haveFmt)
            {
                error = "WAV data chunk precedes fmt chunk";
                return false;
            }
            if (chunkSize % blockAlign != 0)
            {
                error = "WAV data size is not a multiple of block alignment";
                return false;
            }
            haveData = true;
        }
        offset = payload + chunkSize + (chunkSize & 1u);
        if (offset > size)
            offset = size;
    }
    if (!haveFmt || !haveData)
    {
        error = "WAV missing fmt or data chunk";
        return false;
    }
    return true;
}

bool ReadFileBytes(const std::string & path, std::vector<uint8_t> & bytes)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open())
        return false;
    const std::streamoff size = file.tellg();
    if (size < 0)
        return false;
    file.seekg(0, std::ios::beg);
    bytes.resize(static_cast<size_t>(size));
    if (size > 0 && !file.read(reinterpret_cast<char *>(bytes.data()), size))
        return false;
    return true;
}

} // namespace

namespace detail
{
std::shared_ptr<lab::AudioBus> LoadInternal(std::unique_ptr<nqr::AudioData> audioData, bool mixToMono)
{
    if (!audioData)
        return nullptr;
    int numSamples = static_cast<int>(audioData->samples.size());
    if (!numSamples || audioData->channelCount <= 0 || audioData->sampleRate <= 0)
        return nullptr;

    int length = int(numSamples / audioData->channelCount);
    if (length <= 0)
        return nullptr;
    const int busChannelCount = mixToMono ? 1 : (audioData->channelCount);

    std::vector<float> planarSamples(numSamples);

    // Create AudioBus where we'll put the PCM audio data
    std::shared_ptr<lab::AudioBus> audioBus(new lab::AudioBus(busChannelCount, length));
    audioBus->setSampleRate((float) audioData->sampleRate);

    // Deinterleave stereo into LabSound/WebAudio planar channel layout
    nqr::DeinterleaveChannels(audioData->samples.data(), planarSamples.data(), length, audioData->channelCount, length);

    // Mix to mono if stereo -- easier to do in place instead of using libnyquist helper functions
    // because we've already deinterleaved
    if (audioData->channelCount == lab::Channels::Stereo && mixToMono)
    {
        float * destinationMono = audioBus->channel(0)->mutableData();
        float * leftSamples = planarSamples.data();
        float * rightSamples = planarSamples.data() + length;

        for (int i = 0; i < length; i++)
        {
            destinationMono[i] = 0.5f * (leftSamples[i] + rightSamples[i]);
        }
    }
    else
    {
        for (int i = 0; i < busChannelCount; ++i)
        {
            std::memcpy(audioBus->channel(i)->mutableData(), planarSamples.data() + (i * length), length * sizeof(float));
        }
    }

    return audioBus;
}
}

namespace lab
{

nqr::NyquistIO nyquist_io;
std::mutex g_fileIOMutex;

std::shared_ptr<AudioBus> MakeBusFromFile(const char * filePath, bool mixToMono)
{
    if (!filePath || !*filePath)
        return {};
    const std::string path(filePath);
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes))
        return {};

    std::string extension;
    const size_t dot = path.find_last_of('.');
    if (dot != std::string::npos)
    {
        extension = path.substr(dot + 1);
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    }
    if (extension.empty() || bytes.size() < 12)
        return {};

    std::lock_guard<std::mutex> lock(g_fileIOMutex);
    auto audioData = std::make_unique<nqr::AudioData>();
    try
    {
        if (extension == "wav" || extension == "wave")
        {
            std::string validationError;
            if (!ValidateWavData(bytes.data(), bytes.size(), validationError))
                return {};
            nyquist_io.Load(audioData.get(), "wav", bytes);
        }
        else
        {
            // Use libnyquist's in-memory decoders after reading the file with
            // RAII I/O so failed decodes can never leak a FILE* handle.
            nyquist_io.Load(audioData.get(), extension, bytes);
        }
    }
    catch (...)
    {
        return {};
    }
    return detail::LoadInternal(std::move(audioData), mixToMono);
}

std::shared_ptr<AudioBus> MakeBusFromFile(const std::string & path, bool mixToMono)
{
    return MakeBusFromFile(path.c_str(), mixToMono);
}

std::shared_ptr<AudioBus> MakeBusFromFile(const char * filePath, bool mixToMono, float targetSampleRate)
{
    auto bus = MakeBusFromFile(filePath, false);
    if (bus)
    {
        return AudioBus::createBySampleRateConverting(bus.get(), mixToMono, targetSampleRate);
    }
    return bus;
}

std::shared_ptr<AudioBus> MakeBusFromFile(const std::string & path, bool mixToMono, float targetSampleRate)
{
    return MakeBusFromFile(path.c_str(), mixToMono, targetSampleRate);
}


std::shared_ptr<AudioBus> MakeBusFromMemory(const std::vector<uint8_t> & buffer, bool mixToMono)
{
    if (buffer.size() < 12)
        return {};
    std::lock_guard<std::mutex> lock(g_fileIOMutex);
    auto audioData = std::make_unique<nqr::AudioData>();
    try
    {
        if (std::memcmp(buffer.data(), "RIFF", 4) == 0)
        {
            std::string validationError;
            if (!ValidateWavData(buffer.data(), buffer.size(), validationError))
                return {};
        }
        nyquist_io.Load(audioData.get(), buffer);
    }
    catch (...)
    {
        return {};
    }
    return detail::LoadInternal(std::move(audioData), mixToMono);
}

std::shared_ptr<AudioBus> MakeBusFromMemory(const std::vector<uint8_t> & buffer, const std::string & extension, bool mixToMono)
{
    std::lock_guard<std::mutex> lock(g_fileIOMutex);
    auto audioData = std::make_unique<nqr::AudioData>();
    try
    {
        if (extension == "wav" || extension == "wave")
        {
            std::string validationError;
            if (!ValidateWavData(buffer.data(), buffer.size(), validationError))
                return {};
        }
        nyquist_io.Load(audioData.get(), extension, buffer);
    }
    catch (...)
    {
        return {};
    }
    return detail::LoadInternal(std::move(audioData), mixToMono);
}

}  // end namespace lab
