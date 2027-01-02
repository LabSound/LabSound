// audio_io_codecs_test.cpp
//
// Media I/O rigor coverage:
//  - WAV PCM16 / PCM24 / IEEE float32 decoding (file + memory), channel
//    deinterleave, mix-to-mono, and deterministic repeatability;
//  - declared codec fixtures: FLAC, MP3, Ogg Opus, Ogg Vorbis (per-platform
//    codecs provided by libnyquist);
//  - file resampling up/down (22050->48000, 96000->48000) against tone
//    frequency/amplitude expectations and direct AudioBus conversion;
//  - long-clip decoding and exact SampledAudioNode loop boundaries/repeats;
//  - corrupt/truncated/missing files and malformed memory buffers returning
//    deterministic null/partial behavior without crashes or file/FD leaks.
#include "support/AudioQuality.h"
#include "support/FixtureTemp.h"
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioChannel.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/extended/AudioFileReader.h"
#include "LabSound/extended/Logging.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#if defined(__APPLE__) || defined(__linux__)
#include <dirent.h>
#endif

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kTwoPi = 6.283185307179586;

struct WavInput
{
    int sampleRate = 48000;
    int bits = 16;
    bool floating = false;
    std::vector<std::vector<float>> channels;
};

void AppendLE16(std::vector<uint8_t> & out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void AppendLE32(std::vector<uint8_t> & out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

void AppendTag(std::vector<uint8_t> & out, const char * tag)
{
    out.insert(out.end(), tag, tag + 4);
}

std::vector<uint8_t> BuildWavBytes(const WavInput & input)
{
    const int channels = static_cast<int>(input.channels.size());
    const int frames = channels > 0 ? static_cast<int>(input.channels[0].size()) : 0;
    const int bytesPerSample = input.bits / 8;
    const int blockAlign = channels * bytesPerSample;
    std::vector<uint8_t> data;
    data.reserve(static_cast<size_t>(frames) * static_cast<size_t>(blockAlign));

    auto clamp = [](double value) {
        return static_cast<double>(std::max(-1.0, std::min(1.0, value)));
    };
    for (int i = 0; i < frames; ++i)
    {
        for (int c = 0; c < channels; ++c)
        {
            const double sample = clamp(input.channels[static_cast<size_t>(c)][i]);
            if (input.bits == 16 && !input.floating)
            {
                const int16_t q = static_cast<int16_t>(std::lround(sample * 32767.0));
                data.push_back(static_cast<uint8_t>(q & 0xFF));
                data.push_back(static_cast<uint8_t>((q >> 8) & 0xFF));
            }
            else if (input.bits == 24 && !input.floating)
            {
                const int32_t q = static_cast<int32_t>(std::lround(sample * 8388607.0));
                const uint32_t uq = static_cast<uint32_t>(q);
                data.push_back(static_cast<uint8_t>(uq & 0xFF));
                data.push_back(static_cast<uint8_t>((uq >> 8) & 0xFF));
                data.push_back(static_cast<uint8_t>((uq >> 16) & 0xFF));
            }
            else if (input.bits == 32 && input.floating)
            {
                const float f = static_cast<float>(sample);
                uint32_t bits = 0;
                std::memcpy(&bits, &f, sizeof(bits));
                AppendLE32(data, bits);
            }
        }
    }

    std::vector<uint8_t> bytes;
    AppendTag(bytes, "RIFF");
    AppendLE32(bytes, static_cast<uint32_t>(36 + data.size()));
    AppendTag(bytes, "WAVE");
    AppendTag(bytes, "fmt ");
    AppendLE32(bytes, 16);
    AppendLE16(bytes, input.floating ? 3 : 1);
    AppendLE16(bytes, static_cast<uint16_t>(channels));
    AppendLE32(bytes, static_cast<uint32_t>(input.sampleRate));
    AppendLE32(bytes, static_cast<uint32_t>(input.sampleRate * blockAlign));
    AppendLE16(bytes, static_cast<uint16_t>(blockAlign));
    AppendLE16(bytes, static_cast<uint16_t>(input.bits));
    AppendTag(bytes, "data");
    AppendLE32(bytes, static_cast<uint32_t>(data.size()));
    bytes.insert(bytes.end(), data.begin(), data.end());
    return bytes;
}

WavInput MakeStereoPattern(int frames, int sampleRate)
{
    WavInput input;
    input.sampleRate = sampleRate;
    input.channels.assign(2, std::vector<float>(static_cast<size_t>(frames), 0.0f));
    for (int i = 0; i < frames; ++i)
    {
        const double t = double(i) / double(sampleRate);
        input.channels[0][static_cast<size_t>(i)] =
            static_cast<float>(0.45 * std::sin(kTwoPi * 440.0 * t) + 0.10);
        input.channels[1][static_cast<size_t>(i)] =
            static_cast<float>(-0.30 * std::cos(kTwoPi * 660.0 * t) - 0.05);
    }
    return input;
}

bool WriteBytes(const std::string & path, const std::vector<uint8_t> & bytes)
{
    std::ofstream file(path, std::ios::binary);
    if (!file.is_open())
        return false;
    if (!bytes.empty())
        file.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    return file.good();
}

std::vector<uint8_t> ReadBytes(const std::string & path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open())
        return {};
    const std::streamoff size = file.tellg();
    if (size <= 0)
        return {};
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), size))
        return {};
    return bytes;
}

bool BusesMatch(const AudioBus * a, const AudioBus * b, double tolerance = 1e-7)
{
    if (!a || !b || a->numberOfChannels() != b->numberOfChannels() ||
        a->length() != b->length() ||
        std::fabs(a->sampleRate() - b->sampleRate()) > 1e-3f)
        return false;
    for (int c = 0; c < a->numberOfChannels(); ++c)
    {
        const float * da = a->channel(c)->data();
        const float * db = b->channel(c)->data();
        for (int i = 0; i < a->length(); ++i)
            if (std::fabs(double(da[i]) - double(db[i])) > tolerance)
                return false;
    }
    return true;
}

bool BusFinite(const AudioBus * bus)
{
    if (!bus)
        return false;
    for (int c = 0; c < bus->numberOfChannels(); ++c)
    {
        const float * data = bus->channel(c)->data();
        for (int i = 0; i < bus->length(); ++i)
            if (!std::isfinite(data[i]))
                return false;
    }
    return true;
}

int CountOpenFileDescriptors()
{
#if defined(__APPLE__) || defined(__linux__)
    DIR * dir = opendir("/proc/self/fd");
    if (!dir)
        dir = opendir("/dev/fd");
    if (!dir)
        return -1;
    int count = 0;
    while (dirent * entry = readdir(dir))
    {
        if (std::string(entry->d_name) != "." && std::string(entry->d_name) != "..")
            ++count;
    }
    closedir(dir);
    return count;
#else
    return -1;
#endif
}

class FileLoopFixture : public NodeTestFixture
{
public:
    explicit FileLoopFixture(const std::string & path, int loops = 0)
        : NodeTestFixture(Config())
        , assetPath(path)
        , loopCount(loops)
    {
    }

    static NodeFixtureConfig Config()
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        config.renderQuantumFrames = 128;
        return config;
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        sourceBus = loadAudioAsset(assetPath, false);
        if (sourceBus)
            static_cast<SampledAudioNode &>(node).setBus(sourceBus);
        static_cast<SampledAudioNode &>(node).playbackRate()->setValue(1.0f);
        static_cast<SampledAudioNode &>(node).playbackRate()->resetSmoothedValue();
        static_cast<SampledAudioNode &>(node).detune()->setValue(0.0f);
        static_cast<SampledAudioNode &>(node).detune()->resetSmoothedValue();
        static_cast<SampledAudioNode &>(node).dopplerRate()->setValue(1.0f);
        static_cast<SampledAudioNode &>(node).dopplerRate()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (sourceBus)
            static_cast<SampledAudioNode &>(node).start(0.0f, loopCount);
    }

    void teardownGraph() override { sourceBus.reset(); }

    std::string assetPath;
    int loopCount = 0;
    std::shared_ptr<AudioBus> sourceBus;
};

double RangePeak(const CapturedAudio & audio, int begin, int end)
{
    const int start = std::max(0, begin);
    const int stop = std::min(audio.frames, end);
    double peak = 0.0;
    for (int c = 0; c < audio.channelCount(); ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = start; i < stop && data; ++i)
            peak = std::max(peak, double(std::fabs(data[i])));
    }
    return peak;
}

struct CodecCase
{
    const char * filename;
    int channels;
    int sampleRate;
    int frames;
    bool checkTone;
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    // ---------------------------------------------------------------------
    // WAV PCM16 / PCM24 / float32: exact structure, deinterleave, mix-down.
    // ---------------------------------------------------------------------
    {
        TempDir temp("audio_io_wav_formats");
        const WavInput pattern = MakeStereoPattern(64, 48000);
        struct FormatCase
        {
            int bits;
            bool floating;
            const char * name;
            double tolerance;
        };
        const FormatCase formats[] = {
            {16, false, "pcm16", 1.0 / 32767.0 + 1e-6},
            {24, false, "pcm24", 1.0 / 8388608.0 + 1e-7},
            {32, true, "float32", 1e-6},
        };
        for (const FormatCase & f : formats)
        {
            WavInput input = pattern;
            input.bits = f.bits;
            input.floating = f.floating;
            const std::vector<uint8_t> bytes = BuildWavBytes(input);
            const std::string path = temp.file(std::string(f.name) + ".wav");
            totalFailures += WriteBytes(path, bytes) ? 0 : 1;
            std::shared_ptr<AudioBus> stereo = MakeBusFromFile(path, false);
            const std::string label = std::string("WAV ") + f.name;
            if (!stereo)
            {
                std::fprintf(stderr, "FAIL: %s decode returned null\n", label.c_str());
                ++totalFailures;
                continue;
            }
            totalFailures += (stereo->numberOfChannels() == 2 &&
                              stereo->length() == 64 &&
                              std::fabs(stereo->sampleRate() - 48000.0f) < 1e-3f &&
                              BusFinite(stereo.get()))
                                 ? 0
                                 : 1;
            double maxErr = 0.0;
            for (int c = 0; c < 2; ++c)
            {
                const float * decoded = stereo->channel(c)->data();
                for (int i = 0; i < 64; ++i)
                {
                    const double expected = input.channels[static_cast<size_t>(c)][static_cast<size_t>(i)];
                    maxErr = std::max(maxErr, std::fabs(double(decoded[i]) - expected));
                }
            }
            if (maxErr > f.tolerance)
            {
                std::fprintf(stderr, "FAIL: %s sample error %g > %g\n", label.c_str(),
                             maxErr, f.tolerance);
                ++totalFailures;
            }
            std::shared_ptr<AudioBus> mono = MakeBusFromFile(path, true);
            if (!mono || mono->numberOfChannels() != 1 || mono->length() != 64)
            {
                std::fprintf(stderr, "FAIL: %s mixToMono shape wrong\n", label.c_str());
                ++totalFailures;
            }
            else
            {
                const float * dmono = mono->channel(0)->data();
                const float * dl = stereo->channel(0)->data();
                const float * dr = stereo->channel(1)->data();
                for (int i = 0; i < 64; ++i)
                {
                    const double expected = 0.5 * (double(dl[i]) + double(dr[i]));
                    if (std::fabs(double(dmono[i]) - expected) > 1e-5)
                    {
                        std::fprintf(stderr, "FAIL: %s mixToMono mismatch at %d\n",
                                     label.c_str(), i);
                        ++totalFailures;
                        break;
                    }
                }
            }
            std::shared_ptr<AudioBus> mem = MakeBusFromMemory(bytes, false);
            if (!BusesMatch(stereo.get(), mem.get()))
            {
                std::fprintf(stderr, "FAIL: %s memory decode differs from file\n", label.c_str());
                ++totalFailures;
            }
            std::shared_ptr<AudioBus> memExt = MakeBusFromMemory(bytes, "wav", true);
            if (!mono || !BusesMatch(mono.get(), memExt.get()))
            {
                std::fprintf(stderr, "FAIL: %s memory extension decode differs\n", label.c_str());
                ++totalFailures;
            }
        }
    }

    // ---------------------------------------------------------------------
    // Declared codec fixtures: FLAC, MP3, Ogg Opus, Ogg Vorbis.
    // ---------------------------------------------------------------------
    {
        const std::string codecDir = LABSOUND_TEST_CODEC_DIR;
        const CodecCase cases[] = {
            {"ref_440.flac", 1, 44100, 11025, true},
            {"ref_440.mp3", 1, 44100, 11025, true},
            {"ref_440.opus", 1, 48000, 12000, true},
            {"voice_excerpt.ogg", 2, 44100, 6976, false},
        };
        for (const CodecCase & c : cases)
        {
            const std::string path = codecDir + "/" + c.filename;
            // MakeBusFromFile prints nothing with logging quiet; decode file + memory.
            std::shared_ptr<AudioBus> bus = MakeBusFromFile(path, false);
            const std::string label = std::string("codec ") + c.filename;
            if (!bus)
            {
                std::fprintf(stderr, "FAIL: %s decode returned null\n", label.c_str());
                ++totalFailures;
                continue;
            }
            if (bus->numberOfChannels() != c.channels ||
                std::lround(bus->sampleRate()) != c.sampleRate ||
                bus->length() != c.frames || !BusFinite(bus.get()))
            {
                std::fprintf(stderr, "FAIL: %s topology/format mismatch ch=%d sr=%.0f frames=%d\n",
                             label.c_str(), bus->numberOfChannels(), bus->sampleRate(),
                             bus->length());
                ++totalFailures;
            }
            if (bus->maxAbsValue() <= 1e-3f)
            {
                std::fprintf(stderr, "FAIL: %s decoded silence\n", label.c_str());
                ++totalFailures;
            }
            if (c.checkTone)
            {
                const std::vector<float> mono(bus->channel(0)->data(),
                                               bus->channel(0)->data() + bus->length());
                const ToneMeasurement tone =
                    MeasureTone(mono, c.sampleRate, 16384);
                if (!tone.valid || std::fabs(tone.frequencyHz - 440.0) > 8.0 ||
                    tone.amplitude < 0.06 || tone.amplitude > 0.2)
                {
                    std::fprintf(stderr, "FAIL: %s tone mismatch hz=%g amp=%g\n",
                                 label.c_str(), tone.frequencyHz, tone.amplitude);
                    ++totalFailures;
                }
            }
            std::shared_ptr<AudioBus> mono = MakeBusFromFile(path, true);
            if (!mono || mono->numberOfChannels() != 1 || mono->length() != c.frames ||
                !BusFinite(mono.get()))
            {
                std::fprintf(stderr, "FAIL: %s mixToMono decode shape mismatch\n", label.c_str());
                ++totalFailures;
            }
            const std::vector<uint8_t> bytes = ReadBytes(path);
            std::shared_ptr<AudioBus> mem = MakeBusFromMemory(bytes, false);
            if (!BusesMatch(bus.get(), mem.get(), 1e-7))
            {
                std::fprintf(stderr, "FAIL: %s memory decode differs from file\n", label.c_str());
                ++totalFailures;
            }
            std::shared_ptr<AudioBus> again = MakeBusFromFile(path, false);
            if (!BusesMatch(bus.get(), again.get(), 1e-7))
            {
                std::fprintf(stderr, "FAIL: %s repeat decode not deterministic\n", label.c_str());
                ++totalFailures;
            }
        }
    }

    // ---------------------------------------------------------------------
    // File resampling: up (22050->48000), down (96000->48000), and
    // stereo mix-to-mono at target rate; compare with direct AudioBus
    // sample-rate conversion and independent tone expectations.
    // ---------------------------------------------------------------------
    {
        TempDir temp("audio_io_resample");
        auto makeSine = [](int sr, int frames, double hz, double amp, int channels) {
            WavInput input;
            input.sampleRate = sr;
            input.bits = 16;
            input.channels.assign(static_cast<size_t>(channels),
                                  std::vector<float>(static_cast<size_t>(frames), 0.0f));
            for (int c = 0; c < channels; ++c)
            {
                const double hzC = c == 0 ? hz : hz * 2.0;
                for (int i = 0; i < frames; ++i)
                    input.channels[static_cast<size_t>(c)][static_cast<size_t>(i)] =
                        static_cast<float>(amp * std::sin(kTwoPi * hzC * i / sr));
            }
            return input;
        };

        const WavInput upInput = makeSine(22050, 11025, 440.0, 0.5, 1);
        const std::string upPath = temp.file("sine_22050.wav");
        WriteBytes(upPath, BuildWavBytes(upInput));
        std::shared_ptr<AudioBus> raw = MakeBusFromFile(upPath, false);
        std::shared_ptr<AudioBus> up = MakeBusFromFile(upPath, false, 48000.0f);
        if (!raw || !up || std::lround(raw->sampleRate()) != 22050 ||
            raw->length() != 11025 || std::lround(up->sampleRate()) != 48000 ||
            up->length() != 24000 || !BusFinite(up.get()))
        {
            std::fprintf(stderr, "FAIL: 22050->48000 resample shape/rate mismatch\n");
            ++totalFailures;
        }
        if (raw && up)
        {
            std::unique_ptr<AudioBus> direct =
                AudioBus::createBySampleRateConverting(raw.get(), false, 48000.0f);
            if (!BusesMatch(up.get(), direct.get(), 1e-7))
            {
                std::fprintf(stderr, "FAIL: file resample differs from direct AudioBus conversion\n");
                ++totalFailures;
            }
            std::shared_ptr<AudioBus> upAgain = MakeBusFromFile(upPath, false, 48000.0f);
            if (!BusesMatch(up.get(), upAgain.get(), 1e-7))
            {
                std::fprintf(stderr, "FAIL: resampled decode not deterministic\n");
                ++totalFailures;
            }
            const std::vector<float> output(up->channel(0)->data(),
                                            up->channel(0)->data() + up->length());
            const ToneMeasurement tone = MeasureTone(output, 48000, 32768);
            if (!tone.valid || std::fabs(tone.frequencyHz - 440.0) > 2.0 ||
                std::fabs(tone.amplitude - 0.5) > 0.04)
            {
                std::fprintf(stderr, "FAIL: upsample tone hz=%g amp=%g\n",
                             tone.frequencyHz, tone.amplitude);
                ++totalFailures;
            }
        }

        const WavInput downInput = makeSine(96000, 24000, 440.0, 0.4, 1);
        const std::string downPath = temp.file("sine_96000.wav");
        WriteBytes(downPath, BuildWavBytes(downInput));
        std::shared_ptr<AudioBus> down = MakeBusFromFile(downPath, false, 48000.0f);
        if (!down || std::lround(down->sampleRate()) != 48000 ||
            down->length() != 12000 || !BusFinite(down.get()))
        {
            std::fprintf(stderr, "FAIL: 96000->48000 resample shape/rate mismatch\n");
            ++totalFailures;
        }
        else
        {
            const std::vector<float> output(down->channel(0)->data(),
                                            down->channel(0)->data() + down->length());
            const ToneMeasurement tone = MeasureTone(output, 48000, 16384);
            if (!tone.valid || std::fabs(tone.frequencyHz - 440.0) > 2.0 ||
                std::fabs(tone.amplitude - 0.4) > 0.04)
            {
                std::fprintf(stderr, "FAIL: downsample tone hz=%g amp=%g\n",
                             tone.frequencyHz, tone.amplitude);
                ++totalFailures;
            }
        }

        const WavInput stereoInput = makeSine(22050, 11025, 440.0, 0.5, 2);
        const std::string stereoPath = temp.file("stereo_22050.wav");
        WriteBytes(stereoPath, BuildWavBytes(stereoInput));
        std::shared_ptr<AudioBus> stereoMono = MakeBusFromFile(stereoPath, true, 48000.0f);
        if (!stereoMono || stereoMono->numberOfChannels() != 1 ||
            std::lround(stereoMono->sampleRate()) != 48000 ||
            stereoMono->length() != 24000 || !BusFinite(stereoMono.get()))
        {
            std::fprintf(stderr, "FAIL: stereo mixToMono+resample shape mismatch\n");
            ++totalFailures;
        }
    }

    // ---------------------------------------------------------------------
    // Long clip decode + loop-boundary accuracy over repeated file loops.
    // ---------------------------------------------------------------------
    {
        TempDir temp("audio_io_loops");
        const int longFrames = 144000;  // 3 s at 48 kHz
        WavInput longInput;
        longInput.sampleRate = 48000;
        longInput.bits = 16;
        longInput.channels.assign(1, std::vector<float>(longFrames, 0.0f));
        for (int i = 0; i < longFrames; ++i)
            longInput.channels[0][static_cast<size_t>(i)] =
                static_cast<float>(0.6 * std::sin(kTwoPi * 100.0 * i / 48000.0));
        const std::string longPath = temp.file("long_clip_3s.wav");
        WriteBytes(longPath, BuildWavBytes(longInput));
        std::shared_ptr<AudioBus> longBus = MakeBusFromFile(longPath, false);
        if (!longBus || longBus->numberOfChannels() != 1 ||
            longBus->length() != longFrames || std::lround(longBus->sampleRate()) != 48000 ||
            !BusFinite(longBus.get()) || longBus->maxAbsValue() < 0.5f)
        {
            std::fprintf(stderr, "FAIL: long clip decode mismatch\n");
            ++totalFailures;
        }

        const int loopFrames = 4096;
        const int loopCount = 15;
        WavInput loopInput;
        loopInput.sampleRate = 48000;
        loopInput.bits = 16;
        loopInput.channels.assign(1, std::vector<float>(loopFrames, 0.0f));
        for (int i = 0; i < loopFrames; ++i)
            loopInput.channels[0][static_cast<size_t>(i)] =
                static_cast<float>(-0.8 + 1.6 * double(i) / double(loopFrames - 1));
        const std::string loopPath = temp.file("loop_ramp.wav");
        WriteBytes(loopPath, BuildWavBytes(loopInput));

        FileLoopFixture fixture(loopPath, loopCount);
        if (!fixture.setUp())
        {
            std::fprintf(stderr, "FAIL: loop fixture setUp: %s\n", fixture.error().c_str());
            ++totalFailures;
        }
        else if (!fixture.sourceBus)
        {
            std::fprintf(stderr, "FAIL: loop fixture source WAV failed to load\n");
            ++totalFailures;
            fixture.tearDown();
        }
        else
        {
            const int expectedFrames = loopFrames * (loopCount + 1);
            fixture.render(expectedFrames + 512);
            const float * src = fixture.sourceBus->channel(0)->data();
            const float * got = fixture.captured().channelData(0);
            double maxErr = 0.0;
            for (int i = 0; i < expectedFrames; ++i)
                maxErr = std::max(maxErr, std::fabs(double(got[i]) -
                                                    double(src[i % loopFrames])));
            if (maxErr > 1e-4)
            {
                std::fprintf(stderr, "FAIL: looped file playback error %g\n", maxErr);
                ++totalFailures;
            }
            for (int loop = 1; loop <= loopCount; ++loop)
            {
                const int boundary = loop * loopFrames;
                if (std::fabs(double(got[boundary - 1]) - double(src[loopFrames - 1])) > 1e-4 ||
                    std::fabs(double(got[boundary]) - double(src[0])) > 1e-4)
                {
                    std::fprintf(stderr, "FAIL: loop boundary mismatch at frame %d\n", boundary);
                    ++totalFailures;
                    break;
                }
            }
            if (RangePeak(fixture.captured(), expectedFrames, expectedFrames + 512) > 1e-6)
            {
                std::fprintf(stderr, "FAIL: loop tail not silent after expected repeats\n");
                ++totalFailures;
            }
            fixture.tearDown();
        }
    }

    // ---------------------------------------------------------------------
    // Corrupt/truncated/missing files and memory buffers: deterministic
    // rejection without crashes or FD growth; non-WAV partial codec outcomes
    // must stay finite and repeatable.
    // ---------------------------------------------------------------------
    {
        TempDir temp("audio_io_corrupt");
        const int fdBefore = CountOpenFileDescriptors();
        WavInput validInput = MakeStereoPattern(128, 48000);
        const std::vector<uint8_t> validBytes = BuildWavBytes(validInput);

        auto expectNullFile = [&](const std::string & label, const std::string & path) {
            for (int repeat = 0; repeat < 2; ++repeat)
            {
                auto bus = MakeBusFromFile(path, false);
                if (bus)
                {
                    std::fprintf(stderr, "FAIL: %s expected null file decode\n", label.c_str());
                    ++totalFailures;
                    break;
                }
            }
        };
        auto expectNullMemory = [&](const std::string & label,
                                    const std::vector<uint8_t> & bytes) {
            for (int repeat = 0; repeat < 2; ++repeat)
            {
                if (MakeBusFromMemory(bytes, false) ||
                    MakeBusFromMemory(bytes, "wav", false))
                {
                    std::fprintf(stderr, "FAIL: %s expected null memory decode\n", label.c_str());
                    ++totalFailures;
                    break;
                }
            }
        };

        expectNullFile("missing file", temp.file("nope.wav"));
        expectNullFile("directory-like path", temp.file("folder") + "/x.wav");

        std::vector<uint8_t> garbage(128);
        for (size_t i = 0; i < garbage.size(); ++i)
            garbage[i] = static_cast<uint8_t>((i * 37 + 11) & 0xFF);
        const std::string garbagePath = temp.file("garbage.wav");
        WriteBytes(garbagePath, garbage);
        expectNullFile("garbage .wav file", garbagePath);
        expectNullMemory("garbage memory", garbage);
        expectNullMemory("empty memory", {});
        expectNullMemory("short memory", {1, 2, 3, 4});
        expectNullMemory("RIFF-only memory", {'R', 'I', 'F', 'F'});

        const std::vector<size_t> truncationSizes = {
            0, 4, 11, 12, 20, 44, validBytes.size() / 2, validBytes.size() - 1};
        for (size_t trunc : truncationSizes)
        {
            std::vector<uint8_t> bytes(validBytes.begin(),
                                       validBytes.begin() + std::min(trunc, validBytes.size()));
            const std::string path = temp.file("trunc_" + std::to_string(trunc) + ".wav");
            WriteBytes(path, bytes);
            expectNullFile("truncated WAV size " + std::to_string(trunc), path);
            expectNullMemory("truncated WAV memory size " + std::to_string(trunc), bytes);
        }

        // Corrupt header variants: bad riff size, zero channels/sample rate,
        // unsupported bit depth, missing data chunk.
        auto corruptAndExpectNull = [&](const std::string & label,
                                        const std::vector<uint8_t> & bytes) {
            const std::string path = temp.file(label + ".wav");
            // Filenames cannot contain spaces on all platforms; sanitize compact.
            const std::string safePath = temp.file(
                "corrupt_" + std::to_string(std::hash<std::string> {}(label)) + ".wav");
            WriteBytes(safePath, bytes);
            expectNullFile(label, safePath);
            expectNullMemory(label + " memory", bytes);
            (void) path;
        };
        {
            auto badRiffSize = validBytes;
            badRiffSize[4] += 16;
            corruptAndExpectNull("bad riff size", badRiffSize);
            auto zeroChannels = validBytes;
            zeroChannels[22] = 0;
            zeroChannels[23] = 0;
            corruptAndExpectNull("zero channels", zeroChannels);
            auto zeroRate = validBytes;
            zeroRate[24] = zeroRate[25] = zeroRate[26] = zeroRate[27] = 0;
            corruptAndExpectNull("zero sample rate", zeroRate);
            auto badBits = validBytes;
            badBits[34] = 7;
            badBits[35] = 0;
            corruptAndExpectNull("bad bit depth", badBits);
            auto noData = validBytes;
            for (size_t i = 36; i < 40 && i < noData.size(); ++i)
                noData[i] = 'x';
            corruptAndExpectNull("missing data chunk", noData);
        }

        // Corrupt and truncated codec files: garbage must fail; truncated
        // codecs may fail or partially decode depending on codec, but the
        // outcome must be deterministic and any decoded data finite.
        const std::string codecDir = LABSOUND_TEST_CODEC_DIR;
        const char * codecFiles[] = {"ref_440.flac", "ref_440.mp3", "ref_440.opus",
                                     "voice_excerpt.ogg"};
        for (const char * name : codecFiles)
        {
            const std::vector<uint8_t> bytes = ReadBytes(codecDir + "/" + name);
            const std::string garbageFile = temp.file(std::string("garbage_") + name);
            WriteBytes(garbageFile, garbage);
            expectNullFile(std::string("garbage codec ") + name, garbageFile);

            std::vector<uint8_t> truncated(bytes.begin(),
                                           bytes.begin() + bytes.size() / 2);
            const std::string truncFile = temp.file(std::string("trunc_") + name);
            WriteBytes(truncFile, truncated);
            auto first = MakeBusFromFile(truncFile, false);
            auto second = MakeBusFromFile(truncFile, false);
            if ((first == nullptr) != (second == nullptr))
            {
                std::fprintf(stderr, "FAIL: truncated %s outcome not deterministic\n", name);
                ++totalFailures;
            }
            else if (first && (!second || !BusesMatch(first.get(), second.get(), 1e-7) ||
                               !BusFinite(first.get())))
            {
                std::fprintf(stderr, "FAIL: truncated %s partial decode unstable\n", name);
                ++totalFailures;
            }
            auto mem1 = MakeBusFromMemory(truncated, false);
            auto mem2 = MakeBusFromMemory(truncated, false);
            if ((mem1 == nullptr) != (mem2 == nullptr) ||
                (mem1 && (!mem2 || !BusesMatch(mem1.get(), mem2.get(), 1e-7) ||
                          !BusFinite(mem1.get()))))
            {
                std::fprintf(stderr, "FAIL: truncated %s memory decode unstable\n", name);
                ++totalFailures;
            }
        }

        // Repeated failure/recovery cycles must not leak file descriptors, and
        // a valid decode still succeeds after failures.
        for (int i = 0; i < 8; ++i)
        {
            MakeBusFromFile(garbagePath, false);
            MakeBusFromMemory(garbage, false);
            MakeBusFromFile(temp.file("missing_" + std::to_string(i) + ".wav"), false);
        }
        auto recovered = MakeBusFromFile(garbagePath, false);
        (void)recovered;
        WavInput recoverInput = MakeStereoPattern(32, 44100);
        const std::string recoverPath = temp.file("recover.wav");
        WriteBytes(recoverPath, BuildWavBytes(recoverInput));
        auto recoveredBus = MakeBusFromFile(recoverPath, false);
        if (!recoveredBus || recoveredBus->length() != 32 ||
            recoveredBus->numberOfChannels() != 2)
        {
            std::fprintf(stderr, "FAIL: valid decode did not recover after failures\n");
            ++totalFailures;
        }
        const int fdAfter = CountOpenFileDescriptors();
        if (fdBefore >= 0 && fdAfter > fdBefore + 4)
        {
            std::fprintf(stderr, "FAIL: corrupt decode FD growth %d -> %d\n", fdBefore, fdAfter);
            ++totalFailures;
        }
    }

    if (totalFailures == 0)
    {
        std::printf("audio_io_codecs_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "audio_io_codecs_test: %d failure(s)\n", totalFailures);
    return 1;
}
