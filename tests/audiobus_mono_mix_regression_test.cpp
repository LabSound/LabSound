// audiobus_mono_mix_regression_test.cpp
//
// Regression coverage for AudioBus::createByMixingToMono:
//  - stereo inputs with leading silence and unequal channel levels mix matching
//    sample indices into mono (0.5*(L[i]+R[i])), preserving the full frame
//    count including leading silence (no channel-index collapse);
//  - multi-channel (>2) mixdown averages all channels at each index;
//  - mono input returns an independent same-length copy with sample rate;
//  - same-rate createBySampleRateConverting(..., mixToMono=true) routes
//    through the same mixing path.
#include "LabSound/LabSound.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioChannel.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;

namespace
{

bool Expect(bool condition, const std::string & message, int & failures)
{
    if (condition)
        return true;
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", message.c_str());
    return false;
}

bool Near(float actual, float expected, float tolerance = 1e-6f)
{
    return std::fabs(actual - expected) <= tolerance;
}

} // namespace

int main()
{
    int failures = 0;

    // Stereo: 4 frames of leading silence, then distinct L/R values. The old
    // buggy mix loop indexed both source channels by the destination frame
    // index (collapsing channels and misaligning frames); this pins same-index
    // channel mixing and full-length preservation.
    {
        constexpr int frames = 12;
        AudioBus stereo(2, frames);
        stereo.setSampleRate(48000.0f);
        float * left = stereo.channel(0)->mutableData();
        float * right = stereo.channel(1)->mutableData();
        for (int i = 0; i < frames; ++i)
        {
            left[i] = 0.0f;
            right[i] = 0.0f;
        }
        // Leading silence frames 0..3 then unequal signals on frames 4..11.
        const float expectedLeft[frames] = {0, 0, 0, 0, 0.20f, 0.40f, -0.10f, -0.30f,
                                            0.50f, 0.60f, -0.70f, 0.80f};
        const float expectedRight[frames] = {0, 0, 0, 0, -0.40f, 0.20f, 0.30f, -0.10f,
                                             0.10f, -0.60f, 0.50f, 0.00f};
        for (int i = 0; i < frames; ++i)
        {
            left[i] = expectedLeft[i];
            right[i] = expectedRight[i];
        }

        std::unique_ptr<AudioBus> mono = AudioBus::createByMixingToMono(&stereo);
        Expect(mono != nullptr, "stereo mix returns a bus", failures);
        if (mono)
        {
            Expect(mono->numberOfChannels() == 1, "stereo mix produces mono", failures);
            Expect(mono->length() == frames,
                   "stereo mix preserves full frame count including leading silence", failures);
            Expect(Near(mono->sampleRate(), 48000.0f),
                   "stereo mix preserves source sample rate", failures);
            const float * data = mono->channel(0)->data();
            for (int i = 0; i < frames; ++i)
            {
                const float expected = 0.5f * (expectedLeft[i] + expectedRight[i]);
                Expect(Near(data[i], expected),
                       "stereo index " + std::to_string(i) +
                           " value=" + std::to_string(data[i]) +
                           " expected=" + std::to_string(expected),
                       failures);
            }
            // Explicit leading-silence check.
            Expect(data[0] == 0.0f && data[1] == 0.0f && data[2] == 0.0f && data[3] == 0.0f,
                   "leading silence frames stay silent", failures);
            Expect(Near(data[4], -0.10f) && Near(data[7], -0.20f) && Near(data[11], 0.40f),
                   "unequal channel values mix at matching indices", failures);
            // Source bus remains untouched.
            Expect(Near(left[4], 0.20f) && Near(right[4], -0.40f) &&
                       Near(left[11], 0.80f) && Near(right[11], 0.00f),
                   "mixing does not mutate source stereo channels", failures);
        }
    }

    // Four-channel bus with leading silence: average all channels per frame.
    {
        constexpr int frames = 8;
        AudioBus quad(4, frames);
        quad.setSampleRate(44100.0f);
        for (int c = 0; c < 4; ++c)
        {
            float * ch = quad.channel(c)->mutableData();
            for (int i = 0; i < frames; ++i)
                ch[i] = (i < 2) ? 0.0f : static_cast<float>((i + 1) * (c + 1)) * 0.05f;
        }
        std::unique_ptr<AudioBus> mono = AudioBus::createByMixingToMono(&quad);
        Expect(mono && mono->numberOfChannels() == 1 && mono->length() == frames,
               "quad mix produces exact-length mono", failures);
        if (mono)
        {
            Expect(Near(mono->sampleRate(), 44100.0f),
                   "quad mix preserves sample rate", failures);
            const float * data = mono->channel(0)->data();
            for (int i = 0; i < frames; ++i)
            {
                double expected = 0.0;
                for (int c = 0; c < 4; ++c)
                    expected += quad.channel(c)->data()[i];
                expected /= 4.0;
                Expect(Near(data[i], static_cast<float>(expected)),
                       "quad mix frame " + std::to_string(i) + " averages all channels",
                       failures);
            }
        }
    }

    // Mono input: exact independent copy, full length, sample rate preserved.
    {
        AudioBus monoSource(1, 6);
        monoSource.setSampleRate(32000.0f);
        float * src = monoSource.channel(0)->mutableData();
        const float values[6] = {-0.5f, 0.0f, 0.25f, 0.75f, -1.0f, 0.125f};
        for (int i = 0; i < 6; ++i)
            src[i] = values[i];
        std::unique_ptr<AudioBus> copy = AudioBus::createByMixingToMono(&monoSource);
        Expect(copy && copy->numberOfChannels() == 1 && copy->length() == 6,
               "mono mix preserves shape", failures);
        if (copy)
        {
            const float * data = copy->channel(0)->data();
            Expect(copy->channel(0)->data() != monoSource.channel(0)->data(),
                   "mono mix returns independent storage", failures);
            Expect(Near(copy->sampleRate(), 32000.0f), "mono mix preserves sample rate",
                   failures);
            for (int i = 0; i < 6; ++i)
                Expect(Near(data[i], values[i]), "mono copy sample " + std::to_string(i),
                       failures);
        }
        // Mutating the returned bus must not alter the source.
        copy->channel(0)->mutableData()[2] = 9.0f;
        Expect(Near(monoSource.channel(0)->data()[2], 0.25f),
               "mutating mixed copy does not change source bus", failures);
    }

    // Integration: same-rate sample-rate conversion with mixToMono routes
    // through createByMixingToMono.
    {
        constexpr int frames = 5;
        AudioBus stereo(2, frames);
        stereo.setSampleRate(48000.0f);
        float * l = stereo.channel(0)->mutableData();
        float * r = stereo.channel(1)->mutableData();
        for (int i = 0; i < frames; ++i)
        {
            l[i] = static_cast<float>(i) * 0.1f;
            r[i] = 0.5f;
        }
        std::unique_ptr<AudioBus> mixed =
            AudioBus::createBySampleRateConverting(&stereo, true, 48000.0f);
        Expect(mixed && mixed->numberOfChannels() == 1 && mixed->length() == frames &&
                   Near(mixed->sampleRate(), 48000.0f),
               "same-rate mixToMono conversion returns exact mono shape/rate", failures);
        if (mixed)
        {
            const float * data = mixed->channel(0)->data();
            for (int i = 0; i < frames; ++i)
                Expect(Near(data[i], 0.5f * (l[i] + r[i])),
                       "same-rate mixToMono value " + std::to_string(i), failures);
        }
    }

    if (failures == 0)
    {
        std::printf("audiobus_mono_mix_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "audiobus_mono_mix_regression_test: %d failure(s)\n", failures);
    return 1;
}
