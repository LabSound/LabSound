// audio_diff_test.cpp
//
// Sample-accuracy and SNR/spectral audio comparison tests using LabSound's
// bundled kissfft header-only FFT and libnyquist WAV round-trip.
#include "audio_diff.h"
#include "audio_diff_bus.h"

#include "LabSound/extended/AudioFileReader.h"

#include "libnyquist/Encoders.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace {

int g_failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

constexpr double kPi = 3.14159265358979323846;

std::unique_ptr<AudioBus> MakeSine(double frequency, double amplitude, int frames,
                                   int sampleRate = 48000, int channels = 2)
{
    std::unique_ptr<AudioBus> b(new AudioBus(channels, frames));
    b->setSampleRate(float(sampleRate));
    for (int c = 0; c < channels; ++c) {
        float* dst = b->channel(c)->mutableData();
        for (int i = 0; i < frames; ++i) {
            dst[i] = float(amplitude * std::sin(
                2.0 * kPi * frequency * double(i) / double(sampleRate)));
        }
    }
    return b;
}

std::unique_ptr<AudioBus> CloneBus(const AudioBus& src)
{
    std::unique_ptr<AudioBus> out(
        new AudioBus(src.numberOfChannels(), src.length()));
    out->setSampleRate(src.sampleRate());
    for (int c = 0; c < src.numberOfChannels(); ++c) {
        float* dst = out->channel(c)->mutableData();
        const float* s = src.channel(c)->data();
        for (int i = 0; i < src.length(); ++i)
            dst[i] = s[i];
    }
    return out;
}

bool WriteFloatWav(const AudioBus& bus, const std::string& path)
{
    nqr::AudioData data;
    const int channels = bus.numberOfChannels();
    const int frames = bus.length();
    data.channelCount = channels;
    data.sampleRate = int(bus.sampleRate());
    data.sourceFormat = nqr::PCM_FLT;
    data.samples.resize(size_t(frames) * size_t(channels));
    for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < channels; ++c)
            data.samples[size_t(i) * size_t(channels) + size_t(c)] =
                bus.channel(c)->data()[i];
    }
    nqr::EncoderParams params = {channels, nqr::PCM_FLT, nqr::DITHER_NONE};
    return nqr::EncoderError::NoError ==
           nqr::encode_wav_to_disk(params, &data, path);
}

void TestSampleAccuracy()
{
    auto a = MakeSine(440.0, 0.5, 4096);
    auto b = CloneBus(*a);
    AudioDiffMetrics m = DiffAudioBuses(*a, *b, 1e-6, 2048);
    check(m.formatMatch, "identical format match");
    check(m.sampleAccurate, "identical buffers sample accurate");
    check(m.maxAbsError == 0.0, "identical max error zero");
    check(m.firstMismatchFrame == -1, "identical no mismatch frame");
    check(m.snrDb > 1000.0, "identical SNR infinite/high");
    check(m.spectralSnrDb > 1000.0, "identical spectral SNR infinite/high");
    check(m.spectralCosine > 0.999999, "identical spectral cosine 1");

    // Below tolerance is sample accurate; above tolerance reports first mismatch.
    auto tiny = CloneBus(*a);
    tiny->channel(0)->mutableData()[100] += 5e-7f;
    m = DiffAudioBuses(*a, *tiny, 1e-6, 2048);
    check(m.sampleAccurate, "tiny diff within tolerance sample accurate");
    check(m.maxAbsError > 0.0 && m.maxAbsError <= 1e-6, "tiny max error bound");
    m = DiffAudioBuses(*a, *tiny, 1e-7, 2048);
    check(!m.sampleAccurate, "tiny diff outside strict tolerance rejected");
    check(m.firstMismatchFrame == 100, "first mismatch frame tracked");

    // Format mismatch is never sample accurate.
    auto truncated = MakeSine(440.0, 0.5, 2048);
    m = DiffAudioBuses(*a, *truncated, 1e-6, 2048);
    check(!m.formatMatch && !m.sampleAccurate, "format mismatch rejected");
    check(m.firstMismatchFrame == 0, "format mismatch first frame 0");

    // Invalid descriptors fail safely.
    AudioBufferDesc empty;
    AudioDiffMetrics invalid = DiffAudioBuffers(empty, empty);
    check(!invalid.formatMatch && !invalid.sampleAccurate,
          "invalid descriptor rejected");
    check(std::isinf(invalid.maxAbsError), "invalid descriptor infinite error");
}

void TestSnrAndSpectrum()
{
    auto ref = MakeSine(1000.0, 0.5, 4800);
    auto noisy = CloneBus(*ref);
    uint32_t seed = 123456789u;
    const double noiseAmp = 5e-5;
    for (int c = 0; c < noisy->numberOfChannels(); ++c) {
        float* dst = noisy->channel(c)->mutableData();
        for (int i = 0; i < noisy->length(); ++i) {
            seed = seed * 1664525u + 1013904223u;
            const double u =
                (double((seed >> 8) & 0xFFFFFF) / double(0x1000000)) - 0.5;
            dst[i] += float(u * 2.0 * noiseAmp);
        }
    }
    AudioDiffMetrics m = DiffAudioBuses(*ref, *noisy, 1e-6, 2048);
    check(!m.sampleAccurate, "noisy buffer not sample accurate");
    check(m.firstMismatchFrame >= 0, "noisy first mismatch found");
    check(m.snrDb > 60.0, "noisy buffer time SNR > 60 dB");
    check(m.spectralSnrDb > 55.0, "noisy buffer spectral SNR > 55 dB");
    check(m.spectralCosine > 0.999, "noisy buffer spectral cosine near 1");
    check(m.spectralBlocks > 1, "spectral analysis uses multiple windows");

    // Different tone frequency: sample mismatch + low spectral cosine.
    auto other = MakeSine(5000.0, 0.5, 4800);
    m = DiffAudioBuses(*ref, *other, 1e-6, 2048);
    check(!m.sampleAccurate, "different tone not sample accurate");
    check(m.maxAbsError > 0.5, "different tone large sample error");
    check(m.spectralCosine < 0.5, "different tone low spectral cosine");
    check(m.snrDb < 10.0, "different tone low SNR");

    // Silence reference: identical silence stays zero error/high SNR.
    auto silence = std::unique_ptr<AudioBus>(new AudioBus(2, 2048));
    silence->setSampleRate(48000.0f);
    AudioDiffMetrics sm = DiffAudioBuses(*silence, *silence, 1e-6, 1024);
    check(sm.sampleAccurate, "identical silence sample accurate");
    check(sm.spectralCosine > 0.999999, "identical silence spectral cosine 1");
}

void TestWavRoundTrip()
{
    auto src = MakeSine(440.0, 0.4, 2400, 48000, 2);
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "labsound_audio_diff_test";
    std::filesystem::create_directories(dir);
    const std::filesystem::path wavPath = dir / "roundtrip_f32.wav";
    check(WriteFloatWav(*src, wavPath.string()),
          "write float32 WAV succeeds");
    std::shared_ptr<AudioBus> loaded = MakeBusFromFile(wavPath.string(), false);
    check(static_cast<bool>(loaded), "load float32 WAV succeeds");
    if (loaded) {
        AudioDiffMetrics m = DiffAudioBuses(*src, *loaded, 1e-6, 2048);
        check(m.formatMatch, "WAV round-trip format match");
        check(m.sampleAccurate && m.maxAbsError <= 1e-6,
              "float32 WAV round-trip sample accurate");
    }
    std::filesystem::remove(wavPath);
    std::filesystem::remove(dir);
}

} // namespace

int main()
{
    TestSampleAccuracy();
    TestSnrAndSpectrum();
    TestWavRoundTrip();
    if (g_failures == 0) {
        std::printf("audio_diff_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "audio_diff_test: %d failure(s)\n", g_failures);
    return 1;
}
