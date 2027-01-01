// diagnostics_errors_smoke_test.cpp
//
// Fixture-based failure-path smoke tests:
//  - invalid/unconstructible node ids and construction exceptions;
//  - wiring failures reported cleanly;
//  - missing and malformed sample, impulse, and HRTF assets;
//  - invalid enum names/indices and invalid (NaN/Inf/unknown) parameters;
//  - unsupported channel configuration handled without crash;
//  - cleanup/state isolation after failures (later tests still succeed).
#include "support/NodeTestFixture.h"
#include "support/FixtureTemp.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/ConvolverNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/Registry.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class OscillatorProbeFixture : public NodeTestFixture
{
public:
    std::string typeId = "Oscillator";
    const char * nodeTypeId() const override { return typeId.c_str(); }

    void pinDefaults(AudioNode & node) override
    {
        if (auto * osc = dynamic_cast<OscillatorNode *>(&node))
        {
            osc->setType(SINE);
            osc->frequency()->setValue(440.0f);
            osc->frequency()->resetSmoothedValue();
            osc->amplitude()->setValue(0.5f);
            osc->amplitude()->resetSmoothedValue();
        }
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (auto * osc = dynamic_cast<OscillatorNode *>(&node))
            osc->start(0.0f);
    }
};

class NullIdFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return nullptr; }
};

class ThrowingBuildFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Oscillator"; }
    void buildGraph() override { throw std::runtime_error("synthetic construction failure"); }
};

class SampledProbeFixture : public NodeTestFixture
{
public:
    std::string assetPath;
    std::shared_ptr<AudioBus> loadedBus;
    bool loadWasAttempted = false;

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        loadWasAttempted = true;
        loadedBus = loadAudioAsset(assetPath, true);
        if (loadedBus)
            static_cast<SampledAudioNode &>(node).setBus(loadedBus);
    }

    void scheduleScenario(AudioNode & node) override
    {
        static_cast<SampledAudioNode &>(node).start(0.0f);
    }

    void teardownGraph() override { loadedBus.reset(); }
};

class ConvolverProbeFixture : public NodeTestFixture
{
public:
    std::string impulsePath;
    std::shared_ptr<AudioBus> impulse;
    std::shared_ptr<ConstantSourceNode> source;

    const char * nodeTypeId() const override { return "Convolver"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(0.5f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & convolver = static_cast<ConvolverNode &>(node);
        impulse = loadAudioAsset(impulsePath, true);
        if (impulse)
            convolver.setImpulse(impulse);
        else
            convolver.setImpulse(nullptr);  // missing asset: safe no-op
    }

    void teardownGraph() override
    {
        source.reset();
        impulse.reset();
    }
};

class UnsupportedChannelFixture : public NodeTestFixture
{
public:
    explicit UnsupportedChannelFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "StereoPanner"; }

    void createDefaultInputs(AudioNode &) override
    {
        merger = std::make_shared<ChannelMergerNode>(context(), 3);
        merger->setOutputChannelCount(3);
        for (int i = 0; i < 3; ++i)
        {
            auto c = std::make_shared<ConstantSourceNode>(context());
            c->offset()->setValue(0.1f * float(i + 1));
            c->offset()->resetSmoothedValue();
            c->start(0.0f);
            connect(c, merger, i, 0);
            sources.push_back(c);
        }
        connect(merger, nodePtr(), 0, 0);
    }

    void teardownGraph() override
    {
        merger.reset();
        sources.clear();
    }

    std::shared_ptr<ChannelMergerNode> merger;
    std::vector<std::shared_ptr<ConstantSourceNode>> sources;
};

void WriteGarbageFile(const std::string & path, const std::string & bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

int main()
{
    int totalFailures = 0;

    // 1) Invalid node ids, null ids, registry factory failures, and build
    // exceptions fail cleanly and do not poison a subsequent fixture.
    {
        OscillatorProbeFixture invalid;
        invalid.typeId = "DefinitelyNotANode";
        invalid.expect(!invalid.setUp(), "unknown node id fails setUp");
        invalid.expect(invalid.node() == nullptr, "unknown node id leaves null node");
        invalid.expect(!invalid.error().empty(), "unknown node id reports error");
        invalid.tearDown();
        invalid.expect(!invalid.isSetUp(), "failed fixture tears down cleanly");

        invalid.typeId = "AudioDestination";
        invalid.expect(!invalid.setUp(), "registry-null factory id fails setUp");
        invalid.expect(invalid.node() == nullptr, "registry-null factory leaves null node");
        invalid.expect(!invalid.error().empty(), "registry-null factory reports error");
        invalid.tearDown();

        invalid.typeId = "Oscillator";
        invalid.expect(invalid.setUp(), "same fixture recovers with valid id");
        invalid.render(512);
        invalid.expectCapturedFinite("recovered fixture finite");
        invalid.expectCapturedAudible(1e-3, "recovered fixture audible");
        invalid.tearDown();

        NullIdFixture nullId;
        nullId.expect(!nullId.setUp(), "null nodeTypeId fails setUp");
        nullId.expect(!nullId.error().empty(), "null nodeTypeId reports error");
        nullId.tearDown();

        ThrowingBuildFixture throwing;
        throwing.expect(!throwing.setUp(), "throwing buildGraph fails setUp");
        throwing.expect(!throwing.error().empty(), "throwing buildGraph reports error");
        throwing.expect(throwing.error().find("threw") != std::string::npos,
                        "throwing buildGraph error mentions exception");
        throwing.tearDown();

        // Wiring failures on a valid fixture are reported cleanly and do not
        // break the graph.
        OscillatorProbeFixture wiring;
        wiring.expect(wiring.setUp(), "wiring fixture sets up");
        wiring.expect(!wiring.connect(nullptr, wiring.nodePtr(), 0, 0),
                      "null source connect rejected");
        wiring.expect(!wiring.error().empty(), "null source connect reports error");
        wiring.expect(!wiring.connectToDestination(nullptr, 0, 0),
                      "null destination connect rejected");
        wiring.expect(!wiring.connect(wiring.nodePtr(), nullptr, 0, 0),
                      "null destination argument rejected");
        wiring.expect(!wiring.connect(wiring.nodePtr(), wiring.destination(), 99, 0),
                      "out-of-range destination index rejected");
        wiring.expect(!wiring.disconnect(nullptr, nullptr),
                      "null disconnect arguments rejected");
        wiring.render(512);
        wiring.expectCapturedFinite("wiring failure graph still finite");
        wiring.expectCapturedAudible(1e-3, "wiring failure graph still audible");
        wiring.tearDown();

        totalFailures += invalid.failures() + nullId.failures() +
                         throwing.failures() + wiring.failures();
    }

    // 2) Missing and malformed sample/impulse/HRTF assets.
    {
        TempDir temp("diagnostics_errors_smoke");
        const bool haveTemp = temp.valid();

        OscillatorProbeFixture probe;
        probe.expect(haveTemp, "temp directory available");
        probe.expect(probe.setUp(), "asset probe fixture sets up");
        probe.expect(probe.loadAudioAsset(temp.file("does_not_exist.wav"), true) == nullptr,
                     "missing sample asset returns null");
        WriteGarbageFile(temp.file("malformed.wav"), "not a valid RIFF WAVE file");
        probe.expect(probe.loadAudioAsset(temp.file("malformed.wav"), true) == nullptr,
                     "malformed sample asset returns null");
        probe.render(512);
        probe.expectCapturedFinite("failed asset loads do not disturb node graph");
        probe.tearDown();

        // Malformed HRTF directory fails cleanly; graph remains usable and
        // recovers in a fresh fixture.
        if (haveTemp)
        {
            const std::string badHrtfDir = temp.file("malformed_hrtf");
            std::error_code ec;
            std::filesystem::create_directories(badHrtfDir, ec);
            WriteGarbageFile(badHrtfDir + "/IRC_Composite_C_R0195_T000_P075.wav",
                             "corrupt hrtf impulse");
            probe.expect(probe.setUp(), "HRTF failure fixture sets up");
            probe.expect(!probe.context().loadHrtfDatabase(badHrtfDir),
                         "malformed HRTF directory fails cleanly");
            probe.render(256);
            probe.expectCapturedFinite("graph survives malformed HRTF failure");
            probe.expectCapturedAudible(1e-3, "graph still renders after HRTF failure");
            probe.tearDown();
            probe.expect(!probe.isSetUp(), "malformed HRTF fixture tears down");

            probe.expect(probe.setUp(), "post-HRTF recovery fixture sets up");
            probe.render(256);
            probe.expectCapturedFinite("post-HRTF recovery finite");
            probe.expectCapturedAudible(1e-3, "post-HRTF recovery audible");
            probe.tearDown();
        }

        // Missing/malformed sample asset on SampledAudio -> silence, clean
        // teardown, and successful recovery with a valid asset.
        if (haveTemp)
        {
            SampledProbeFixture sampled;
            sampled.assetPath = temp.file("does_not_exist.wav");
            sampled.expect(sampled.setUp(), "missing-sample fixture sets up");
            sampled.expect(sampled.loadWasAttempted, "sample load attempted");
            sampled.expect(sampled.loadedBus == nullptr, "missing sample did not load");
            sampled.render(512);
            sampled.expectCapturedFinite("missing-sample silent graph finite");
            sampled.expectCapturedSilent(1e-7, "missing-sample node renders silence");
            sampled.tearDown();
            sampled.expect(!sampled.isSetUp(), "missing-sample fixture tears down");

            sampled.assetPath = temp.file("malformed.wav");
            sampled.expect(sampled.setUp(), "malformed-sample fixture sets up");
            sampled.expect(sampled.loadedBus == nullptr, "malformed sample did not load");
            sampled.render(512);
            sampled.expectCapturedSilent(1e-7, "malformed-sample node renders silence");
            sampled.tearDown();

            sampled.assetPath = std::string(LABSOUND_TEST_SAMPLE_DIR) + "/snare.wav";
            sampled.expect(sampled.setUp(), "valid-sample recovery fixture sets up");
            sampled.expect(sampled.loadedBus != nullptr, "valid sample loads after failures");
            sampled.render(1024);
            sampled.expectCapturedFinite("valid-sample recovery finite");
            sampled.expectCapturedAudible(1e-3, "valid-sample recovery audible");
            sampled.tearDown();
            totalFailures += sampled.failures();
        }

        // Missing/malformed impulse asset on Convolver -> silent and clean;
        // valid impulse recovers and produces convolved output.
        if (haveTemp)
        {
            ConvolverProbeFixture conv;
            conv.impulsePath = temp.file("missing_ir.wav");
            conv.expect(conv.setUp(), "missing-impulse convolver sets up");
            conv.expect(conv.impulse == nullptr, "missing impulse not loaded");
            conv.render(512);
            conv.expectCapturedFinite("missing-impulse convolver finite");
            conv.expectCapturedSilent(1e-7, "missing-impulse convolver silent");
            conv.tearDown();

            conv.impulsePath = temp.file("malformed.wav");
            conv.expect(conv.setUp(), "malformed-impulse convolver sets up");
            conv.expect(conv.impulse == nullptr, "malformed impulse not loaded");
            conv.render(512);
            conv.expectCapturedFinite("malformed-impulse convolver finite");
            conv.expectCapturedSilent(1e-7, "malformed-impulse convolver silent");
            conv.tearDown();

            conv.impulsePath = std::string(LABSOUND_TEST_SAMPLE_DIR) + "/snare.wav";
            conv.expect(conv.setUp(), "valid-impulse convolver sets up");
            conv.expect(conv.impulse != nullptr, "valid impulse loads after failures");
            conv.render(18432);
            conv.expectCapturedFinite("valid-impulse convolver finite");
            conv.expectCapturedAudible(1e-4, "valid-impulse convolver audible");
            conv.tearDown();
            totalFailures += conv.failures();
        }
        totalFailures += probe.failures();
    }

    // 3) Invalid enum/parameter values are rejected/observable without
    // corrupting node state.
    {
        OscillatorProbeFixture fixture;
        fixture.expect(fixture.setUp(), "validation fixture sets up");
        auto * osc = fixture.nodeAs<OscillatorNode>();
        fixture.expect(osc != nullptr, "validation node is oscillator");
        if (osc)
        {
            fixture.expect(!fixture.setParam("noSuchParam", 1.0f),
                           "unknown parameter rejected");
            fixture.expect(!fixture.error().empty(), "unknown parameter reports error");
            fixture.expect(!fixture.setParam("frequency", std::numeric_limits<float>::quiet_NaN()),
                           "NaN parameter rejected");
            fixture.expect(!fixture.error().empty(), "NaN parameter reports error");
            fixture.expect(!fixture.setParam("frequency", std::numeric_limits<float>::infinity()),
                           "infinite parameter rejected");
            fixture.expect(!fixture.setSettingBool("noSuchSetting", true),
                           "unknown setting rejected");
            fixture.expect(!fixture.setSettingEnum("type", "NoSuchWaveform"),
                           "unknown enum name rejected");
            fixture.expect(!fixture.error().empty(), "unknown enum name reports error");
            fixture.expect(!fixture.setSettingEnum("type", -1),
                           "negative enum index rejected");
            fixture.expect(!fixture.setSettingEnum("type", 999),
                           "out-of-range enum index rejected");
            fixture.expect(!fixture.setSettingUint("type", 999u),
                           "out-of-range enum uint rejected");
            fixture.expect(!fixture.setSettingEnum("frequency", 0),
                           "non-enum setting rejected by enum helper");
            fixture.expect(osc->type() == SINE, "invalid enums do not change waveform");
            fixture.expect(std::fabs(fixture.findParam("frequency")->value() - 440.0f) < 1e-6,
                           "invalid parameters do not change frequency");
        }

        // Extreme-but-finite values are accepted by the fixture and clamped /
        // rendered safely by the oscillator.
        fixture.expect(fixture.setParam("frequency", 1.0e9f), "extreme finite value accepted");
        fixture.render(512);
        fixture.expectCapturedFinite("extreme-value render finite");
        fixture.expectCapturedFrames(512, "extreme-value render frames");

        // Valid enum after invalid attempts still works.
        fixture.expect(fixture.setParam("frequency", 440.0f), "frequency restored");
        fixture.expect(fixture.setSettingEnum("type", "Square"), "valid enum accepted");
        fixture.expect(osc && osc->type() == SQUARE, "valid enum applied");
        fixture.render(512);
        fixture.expectCapturedFinite("post-validation render finite");
        fixture.expectCapturedAudible(1e-3, "post-validation render audible");

        // render() before setUp() reports an error instead of crashing.
        OscillatorProbeFixture unset;
        unset.render(128);
        unset.expect(unset.captured().empty(), "render before setUp produces no capture");
        unset.expect(!unset.error().empty(), "render before setUp reports error");
        unset.tearDown();
        totalFailures += unset.failures();
        totalFailures += fixture.failures();
    }

    // 4) Unsupported channel configuration: 3-channel merger into StereoPanner
    // (mono/stereo only) does not crash and leaves finite captured audio.
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 2;
        UnsupportedChannelFixture fixture(config);
        fixture.expect(fixture.setUp(), "unsupported-channel fixture sets up");
        fixture.render(512);
        fixture.expectCapturedFrames(512, "unsupported-channel frames");
        fixture.expectCapturedFinite("unsupported-channel output finite");
        fixture.expect(fixture.captured().channelCount() == 2,
                       "unsupported-channel output has configured stereo channels");
        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "unsupported-channel fixture tears down");
        totalFailures += fixture.failures();
    }

    // 5) Failure isolation: a fresh normal fixture still works after all
    // failure paths above.
    {
        OscillatorProbeFixture finalFixture;
        finalFixture.expect(finalFixture.setUp(), "final recovery fixture sets up");
        finalFixture.render(1024);
        finalFixture.expectCapturedFinite("final recovery finite");
        finalFixture.expectCapturedAudible(1e-3, "final recovery audible");
        finalFixture.tearDown();
        finalFixture.expect(finalFixture.failures() == 0, "final recovery checks pass");
        totalFailures += finalFixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("diagnostics_errors_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "diagnostics_errors_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
