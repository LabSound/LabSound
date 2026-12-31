// audio_texture_test.cpp
//
// Tests the factored LabSound AudioTexture utility: time-aligned columns,
// deterministic pixel/column output, PNG emission, and file/bus analysis parity.
#include "LabSound/extended/AudioTexture.h"
#include "LabSound/extended/AudioFileReader.h"
#include "LabSound/core/Macros.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace lab;

namespace {
int g_failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++g_failures; }
}
constexpr double kPi = 3.14159265358979323846;
}

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--write-png") {
        AudioTextureConfig cfg;
        cfg.width = 96; cfg.height = 24; cfg.mirror = false;
        cfg.overlap = 2.0f; cfg.gamma = 1.5f;
        const std::string sample =
            std::string(LABSOUND_TEST_SAMPLE_DIR) + "/sin440-22050.wav";
        const AudioTextureResult r = RenderAudioTextureFile(sample, cfg);
        if (!r.ok || !WriteAudioTexturePng(r.data, argv[2]))
            return 1;
        return 0;
    }
    const int frames = 4800;
    const int rate = 48000;
    std::vector<float> low(frames), band(frames), high(frames);
    for (int i = 0; i < frames; ++i) {
        const double t = double(i) / double(rate);
        low[i] = float(0.6 * std::sin(2.0 * kPi * 120.0 * t));
        band[i] = float(0.3 * std::sin(2.0 * kPi * 900.0 * t));
        high[i] = float(0.1 * std::sin(2.0 * kPi * 5000.0 * t));
    }
    AudioTextureConfig cfg;
    cfg.width = 64; cfg.height = 32; cfg.mirror = false; cfg.overlap = 1.0f; cfg.gamma = 1.0f;
    AudioTextureData a = RenderAudioTexture(low.data(), band.data(), high.data(), frames, rate, cfg);
    AudioTextureData b = RenderAudioTexture(low.data(), band.data(), high.data(), frames, rate, cfg);
    check(a.valid(), "pure texture valid");
    check(a.sampleRate == rate && a.sampleCount == frames, "texture rate/count");
    check(std::fabs(a.durationSeconds - 0.1) < 1e-9, "texture duration");
    check(a.columns.size() == size_t(cfg.width) && a.pixels.size() == size_t(cfg.width * cfg.height * 3),
          "texture dimensions");
    check(std::fabs(a.columnStartSeconds(0)) < 1e-12 &&
          std::fabs(a.columnEndSeconds(0) - 0.1 / 64.0) < 1e-9,
          "column time alignment");
    check(a.columns[32].rmsLow > a.columns[32].rmsBand &&
          a.columns[32].rmsBand > a.columns[32].rmsHigh,
          "band ordering");
    check(a.columns[32].peakMagnitude >= a.columns[32].rmsMagnitude,
          "peak covers rms");
    check(a.pixels == b.pixels && a.columns.size() == b.columns.size(),
          "pure texture deterministic");
    bool anyPixel = false;
    for (unsigned char v : a.pixels) if (v != 0) { anyPixel = true; break; }
    check(anyPixel, "texture paints pixels");

    AudioTextureConfig mirrorCfg = cfg; mirrorCfg.mirror = true;
    AudioTextureData mirrored = RenderAudioTexture(low.data(), band.data(), high.data(), frames, rate, mirrorCfg);
    check(mirrored.valid() && mirrored.pixels != a.pixels, "mirror changes layout");

    const auto dir = std::filesystem::temp_directory_path() / "labsound_audio_texture_test";
    std::filesystem::create_directories(dir);
    const auto pngPath = dir / "synthetic.png";
    check(WriteAudioTexturePng(a, pngPath.string()), "write pure texture PNG");
    check(std::filesystem::exists(pngPath) && std::filesystem::file_size(pngPath) > 64,
          "PNG nonempty");

    // File/bus analysis parity (loads a bundled sample and compares utility output).
    const std::string sample = std::string(LABSOUND_TEST_SAMPLE_DIR) + "/sin440-22050.wav";
    AudioTextureConfig fileCfg;
    fileCfg.width = 96; fileCfg.height = 24;
    AudioTextureResult fr1 = RenderAudioTextureFile(sample, fileCfg);
    AudioTextureResult fr2 = RenderAudioTextureFile(sample, fileCfg);
    check(fr1.ok, "file analysis succeeds");
    check(fr1.ok && fr2.ok && fr1.data.valid(), "file analysis valid");
    if (fr1.ok && fr2.ok) {
        check(fr1.data.sampleRate == 48000, "file analysis sample rate");
        check(fr1.data.durationSeconds > 0.2, "file analysis duration");
        check(fr1.data.columns.size() == 96, "file analysis columns");
        check(fr1.data.pixels == fr2.data.pixels, "file analysis deterministic");
        // Bus path with the same loaded bus gives identical utility data.
        std::shared_ptr<AudioBus> bus = MakeBusFromFile(sample, true, LABSOUND_DEFAULT_SAMPLERATE);
        check(static_cast<bool>(bus), "load sample bus");
        if (bus) {
            AudioTextureResult br = RenderAudioTextureBus(bus, fileCfg);
            check(br.ok && br.data.valid(), "bus analysis succeeds");
            if (br.ok)
                check(br.data.pixels == fr1.data.pixels, "file/bus analysis parity");
        }
        // Leading silence must not collapse stereo->mono analysis.
        std::shared_ptr<AudioBus> leadSilence(new AudioBus(2, 4800));
        leadSilence->setSampleRate(48000.0f);
        for (int c = 0; c < 2; ++c) {
            float* dst = leadSilence->channel(c)->mutableData();
            for (int i = 0; i < 4800; ++i)
                dst[i] = float((i < 2400 ? 0.0 : 0.5) *
                               std::sin(2.0 * kPi * 440.0 * double(i) / 48000.0));
        }
        AudioTextureResult lr = RenderAudioTextureBus(leadSilence, fileCfg);
        check(lr.ok && lr.data.valid(), "leading-silence bus analysis succeeds");
        if (lr.ok) {
            int nz = 0;
            for (const auto& col : lr.data.columns)
                if (col.rmsMagnitude > 0.0f) ++nz;
            check(nz > 24, "leading-silence stereo bus still audible in texture");
        }
    }

    std::filesystem::remove(pngPath);
    std::filesystem::remove(dir);
    if (g_failures == 0) { std::printf("audio_texture_test: OK\n"); return 0; }
    std::fprintf(stderr, "audio_texture_test: %d failure(s)\n", g_failures);
    return 1;
}
