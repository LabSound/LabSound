// node_test_fixture_test.cpp
//
// Self-test for the shared NodeTestFixture base class: registry construction,
// node-specific hooks (inputs, pinned defaults, scenario), offline rendering,
// planar capture, assertion collection, teardown, and deterministic restart.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class OscillatorFixture : public NodeTestFixture
{
public:
    using NodeTestFixture::NodeTestFixture;

    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & osc = static_cast<OscillatorNode &>(node);
        osc.setType(SINE);
        osc.frequency()->setValue(440.0f);
        osc.frequency()->resetSmoothedValue();
        osc.amplitude()->setValue(0.5f);
        osc.amplitude()->resetSmoothedValue();
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<OscillatorNode &>(node).start(0.0f);
    }
};

class GainFixture : public NodeTestFixture
{
public:
    explicit GainFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Gain"; }

    void createDefaultInputs(AudioNode & node) override
    {
        source = std::make_shared<OscillatorNode>(context());
        source->setType(SINE);
        source->frequency()->setValue(1000.0f);
        source->frequency()->resetSmoothedValue();
        source->amplitude()->setValue(0.5f);
        source->amplitude()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & gain = static_cast<GainNode &>(node);
        gain.gain()->setValue(0.5f);
        gain.gain()->resetSmoothedValue();
    }

    void teardownGraph() override { source.reset(); }

    std::shared_ptr<OscillatorNode> source;
};

class MissingNodeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "ThisNodeDoesNotExist"; }
};

class SilentGainFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Gain"; }
};

double BufferRms(const CapturedAudio & audio, int channel = 0)
{
    const float * data = audio.channelData(channel);
    if (!data || audio.frames <= 0)
        return 0.0;
    double sum = 0.0;
    for (int i = 0; i < audio.frames; ++i)
        sum += double(data[i]) * double(data[i]);
    return std::sqrt(sum / double(audio.frames));
}

bool AllFinite(const CapturedAudio & audio)
{
    for (int c = 0; c < audio.channelCount(); ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = 0; i < audio.frames; ++i)
            if (!std::isfinite(data[i]))
                return false;
    }
    return true;
}

} // namespace

int main()
{
    // Registry construction + hooks + exact planar capture frame count.
    {
        NodeFixtureConfig config;
        config.sampleRate = 44100.0f;
        config.outputChannels = 1;
        OscillatorFixture fixture(config);
        fixture.expect(fixture.setUp(), "oscillator fixture sets up: " + fixture.error());
        fixture.expect(fixture.node() != nullptr, "node under test exists");
        fixture.expect(fixture.nodeAs<OscillatorNode>() != nullptr, "node has OscillatorNode type");

        fixture.render(1000);
        const CapturedAudio & captured = fixture.captured();
        fixture.expect(captured.frames == 1000, "capture holds exactly requested frames");
        fixture.expect(captured.channelCount() == 1, "mono capture has one channel");
        fixture.expect(captured.sampleRate == 44100, "capture reports configured sample rate");
        fixture.expect(AllFinite(captured), "rendered oscillator samples are finite");

        const double expectedRms = 0.5 / std::sqrt(2.0);
        const double rms = BufferRms(captured);
        fixture.expect(std::fabs(rms - expectedRms) < 0.02,
                       "oscillator RMS matches pinned amplitude");
        fixture.expect(rms > 0.1, "oscillator output is audible");

        // Deterministic restart: fresh context/node/render yields identical audio.
        std::vector<float> first(captured.channels[0].begin(), captured.channels[0].end());
        fixture.expect(fixture.restart(), "fixture restarts: " + fixture.error());
        fixture.expect(fixture.isSetUp(), "fixture is set up after restart");
        fixture.render(1000);
        const CapturedAudio & second = fixture.captured();
        fixture.expect(second.frames == 1000, "restart capture length matches");
        bool identical = second.frames == first.size();
        for (int i = 0; identical && i < second.frames; ++i)
            identical = second.channels[0][size_t(i)] == first[size_t(i)];
        fixture.expect(identical, "restarted render is sample-identical");

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "tearDown releases context");
        fixture.expect(fixture.captured().empty(), "tearDown clears captured audio");
        fixture.expect(fixture.failures() == 0, "oscillator fixture has no failures");
        if (fixture.failures() != 0)
            return 1;
    }

    // Input wiring + parameter setting + pinned gain defaults.
    {
        GainFixture fixture;
        fixture.expect(fixture.setUp(), "gain fixture sets up: " + fixture.error());
        fixture.expect(fixture.nodeAs<GainNode>() != nullptr, "node has GainNode type");
        fixture.expect(fixture.findParam("gain") != nullptr, "gain parameter is discoverable");
        fixture.expect(fixture.setParam("gain", 0.25f), "setParam updates gain");
        fixture.expect(!fixture.setParam("does-not-exist", 1.0f), "missing parameter is reported");

        fixture.render(2048);
        const CapturedAudio & captured = fixture.captured();
        fixture.expect(captured.frames == 2048, "gain capture length is exact");
        fixture.expect(AllFinite(captured), "gain output is finite");
        const double expectedRms = 0.25 * 0.5 / std::sqrt(2.0);
        const double rms = BufferRms(captured);
        fixture.expect(std::fabs(rms - expectedRms) < 0.01,
                       "gain output RMS matches source amplitude and gain");
        fixture.expect(fixture.failures() == 0, "gain fixture has no failures");
        if (fixture.failures() != 0)
            return 1;
    }

    // Configurable render quantum sizes and exact partial-quantum captures.
    {
        auto renderWithQuantum = [](int quantum) {
            NodeFixtureConfig config;
            config.sampleRate = 48000.0f;
            config.outputChannels = 1;
            config.renderQuantumFrames = quantum;
            auto fixture = std::make_shared<OscillatorFixture>(config);
            if (!fixture->setUp())
                return fixture;
            fixture->render(1000);
            return fixture;
        };

        auto reference = renderWithQuantum(128);
        auto q64 = renderWithQuantum(64);
        auto q32 = renderWithQuantum(32);
        auto qBad = renderWithQuantum(4096);  // out of range falls back to 128

        reference->expect(reference->captured().frames == 1000,
                          "reference quantum captures exact frames");
        q64->expectCapturedFrames(1000, "quantum 64 exact frames");
        q32->expectCapturedFrames(1000, "quantum 32 exact frames");
        qBad->expectCapturedFrames(1000, "invalid quantum falls back to 128");

        std::unique_ptr<AudioBus> refBus = reference->captureAsBus();
        reference->expect(refBus != nullptr, "captureAsBus returns a bus");
        if (refBus)
        {
            const AudioDiffMetrics m64 = q64->diffAgainst(*refBus, 1e-6, 1024);
            const AudioDiffMetrics m32 = q32->diffAgainst(*refBus, 1e-6, 1024);
            q64->expect(m64.formatMatch && m64.maxAbsError <= 1e-6,
                        "quantum 64 render matches quantum 128 within tolerance");
            q32->expect(m32.formatMatch && m32.maxAbsError <= 1e-6,
                        "quantum 32 render matches quantum 128 within tolerance");
        }

        q32->expect(q32->context().currentSampleFrame() == 1000,
                    "context sample frame advances by rendered frames");
        q32->expectCapturedRmsNear(0.5 / std::sqrt(2.0), 0.02, 0, "quantum 32 RMS");
        q32->expectCapturedFinite("quantum 32 finite");
        q32->expectCapturedAudible(1e-3, "quantum 32 audible");
        q32->expect(q32->failures() == 0, "quantum fixture has no failures");
        if (reference->failures() != 0 || q64->failures() != 0 ||
            q32->failures() != 0 || qBad->failures() != 0)
            return 1;
    }

    // Basic metrics and assertions: audible, silent, peak/frame checks.
    {
        OscillatorFixture audible;
        audible.expect(audible.setUp(), "metrics fixture sets up");
        audible.render(2048);
        const AudioMetrics m = audible.capturedMetrics();
        audible.expect(m.frames == 2048 && m.channels == 1 && m.sampleRate == 48000,
                       "metrics report frames/channels/sample rate");
        audible.expect(m.allFinite && !m.hasNaN && !m.hasInf,
                       "metrics report finite audio");
        audible.expect(!audible.capturedSilent(1e-3), "audible audio is not silent");
        audible.expect(audible.capturedAudible(1e-3), "audible audio passes audibility");
        audible.expectCapturedPeakNear(0.5, 0.02, 0, "oscillator peak");
        audible.expect(audible.failures() == 0, "audible metrics checks pass");
        if (audible.failures() != 0)
            return 1;

        SilentGainFixture silent;
        silent.expect(silent.setUp(), "silent fixture sets up");
        silent.render(512);
        silent.expectCapturedFrames(512, "silent capture length");
        silent.expectCapturedFinite("silent capture finite");
        silent.expectCapturedSilent(1e-7, "unconnected gain is silent");
        silent.expect(!silent.capturedAudible(1e-4), "silent audio is not audible");
        silent.expect(silent.failures() == 0, "silent metrics checks pass");
        if (silent.failures() != 0)
            return 1;
    }

    // Audio-diff integration, WAV write/load round-trip, and asset loading.
    {
        OscillatorFixture fixture;
        fixture.expect(fixture.setUp(), "wav fixture sets up: " + fixture.error());
        fixture.render(1024);

        std::unique_ptr<AudioBus> bus = fixture.captureAsBus();
        fixture.expect(bus && bus->numberOfChannels() == 1 && bus->length() == 1024,
                       "captureAsBus copies captured topology");
        if (bus)
        {
            const AudioDiffMetrics self = fixture.diffAgainst(*bus, 1e-6, 1024);
            fixture.expect(self.formatMatch && self.sampleAccurate &&
                               self.maxAbsError == 0.0,
                           "diffAgainst identical bus is sample accurate");
        }

        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() / "labsound_node_test_fixture_test";
        std::filesystem::create_directories(dir);
        const std::filesystem::path wavPath = dir / "capture.wav";
        fixture.expect(fixture.writeCapturedWav(wavPath.string()),
                       "writeCapturedWav succeeds");
        std::shared_ptr<AudioBus> loaded =
            fixture.loadAudioAsset(wavPath.string(), false);
        fixture.expect(loaded != nullptr, "loadAudioAsset reads written WAV");
        if (loaded)
        {
            const AudioDiffMetrics roundTrip =
                fixture.diffAgainst(*loaded, 1e-6, 1024);
            fixture.expect(roundTrip.formatMatch && roundTrip.sampleAccurate,
                           "WAV round-trip is sample accurate");
        }
        fixture.expect(fixture.loadAudioAsset(wavPath.string() + ".missing", false) == nullptr,
                       "missing asset returns null cleanly");

        std::filesystem::remove(wavPath);
        std::filesystem::remove(dir);
        fixture.expect(fixture.failures() == 0, "wav fixture has no failures");
        if (fixture.failures() != 0)
            return 1;
    }

    // Missing registry id fails cleanly with a diagnostic instead of crashing.
    {
        MissingNodeFixture fixture;
        fixture.expect(!fixture.setUp(), "unknown node id fails setup");
        fixture.expect(fixture.node() == nullptr, "unknown node leaves no node under test");
        fixture.expect(!fixture.error().empty(), "unknown node provides an error message");
        fixture.expect(fixture.failures() == 0, "missing node checks have no failures");
        if (fixture.failures() != 0)
            return 1;
    }

    std::printf("node_test_fixture_test: OK\n");
    return 0;
}
