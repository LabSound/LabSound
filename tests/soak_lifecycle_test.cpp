// soak_lifecycle_test.cpp
//
// Long-run lifecycle/soak coverage:
//  - repeated context/graph create -> render -> parameter change -> reset ->
//    stop -> silence -> destroy cycles with deterministic output;
//  - repeated audio clip load/reload/unload cycles (fresh contexts + setBus
//    reloads on one node), including file-handle checks;
//  - repeated HRTF load/render/destroy cycles across sample rates;
//  - sustained multi-block rendering with live parameter changes;
//  - RSS and open-file-descriptor growth guards after warm-up.
//
// Counts can be raised for longer nightly soaks via environment variables:
//   LABSOUND_SOAK_CYCLES, LABSOUND_SOAK_CLIP_CYCLES,
//   LABSOUND_SOAK_HRTF_CYCLES, LABSOUND_SOAK_RENDER_BLOCKS.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/NoiseNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#if defined(__APPLE__) || defined(__linux__)
#include <dirent.h>
#include <sys/resource.h>
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(leak_sanitizer) || __has_feature(memory_sanitizer)
#define LABSOUND_SOAK_SANITIZER_BUILD 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || \
    defined(__SANITIZE_LEAK__)
#ifndef LABSOUND_SOAK_SANITIZER_BUILD
#define LABSOUND_SOAK_SANITIZER_BUILD 1
#endif
#endif

using namespace lab;
using namespace lab::testing;

namespace
{

int EnvInt(const char * name, int defaultValue, int minimum)
{
    const char * value = std::getenv(name);
    if (!value || !*value)
        return defaultValue;
    char * end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (!end || *end != '\0')
        return defaultValue;
    return std::max(minimum, static_cast<int>(parsed));
}

size_t MaxRssBytes()
{
#if defined(__APPLE__) || defined(__linux__)
    struct rusage usage { };
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0;
#if defined(__APPLE__)
    return static_cast<size_t>(usage.ru_maxrss);
#else
    return static_cast<size_t>(usage.ru_maxrss) * 1024u;
#endif
#else
    return 0;
#endif
}

int CountOpenFileDescriptors()
{
#if defined(__APPLE__) || defined(__linux__)
    const char * path = "/proc/self/fd";
    DIR * dir = opendir(path);
    if (!dir)
    {
        path = "/dev/fd";
        dir = opendir(path);
    }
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

class SoakGraphFixture : public NodeTestFixture
{
public:
    explicit SoakGraphFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    std::shared_ptr<AudioNode> constructNode(AudioContext &) override { return destination(); }

    void buildGraph() override
    {
        setNodeUnderTest(destination());

        auto osc = std::make_shared<OscillatorNode>(context());
        osc->setType(SINE);
        osc->frequency()->setValue(330.0f);
        osc->frequency()->resetSmoothedValue();
        osc->amplitude()->setValue(0.45f);
        osc->amplitude()->resetSmoothedValue();
        osc->start(0.0f);

        auto filter = std::make_shared<BiquadFilterNode>(context());
        filter->setType(LOWPASS);
        filter->frequency()->setValue(1200.0f);
        filter->frequency()->resetSmoothedValue();
        filter->q()->setValue(1.5f);
        filter->q()->resetSmoothedValue();

        auto g = std::make_shared<GainNode>(context());
        g->gain()->setValue(0.5f);
        g->gain()->resetSmoothedValue();

        auto panner = std::make_shared<StereoPannerNode>(context());
        panner->pan()->setValue(0.2f);
        panner->pan()->resetSmoothedValue();

        auto noise = std::make_shared<NoiseNode>(context());
        noise->setType(NoiseNode::WHITE);
        noise->start(0.0f);

        auto delay = std::make_shared<DelayNode>(context());
        delay->delayTime()->setFloat(0.003f);

        auto noiseGain = std::make_shared<GainNode>(context());
        noiseGain->gain()->setValue(0.15f);
        noiseGain->gain()->resetSmoothedValue();

        connect(osc, filter, 0, 0);
        connect(filter, g, 0, 0);
        connect(g, panner, 0, 0);
        connect(panner, nodePtr(), 0, 0);

        connect(noise, delay, 0, 0);
        connect(delay, noiseGain, 0, 0);
        connect(noiseGain, nodePtr(), 0, 0);

        oscillator = osc;
        biquad = filter;
        gain = g;
        stereoPanner = panner;
        noiseNode = noise;
        delayNode = delay;
        noiseGainNode = noiseGain;
    }

    void teardownGraph() override
    {
        oscillator.reset();
        biquad.reset();
        gain.reset();
        stereoPanner.reset();
        noiseNode.reset();
        delayNode.reset();
        noiseGainNode.reset();
    }

    void modulate(int block)
    {
        const float phase = static_cast<float>(block % 16) * 0.25f;
        if (gain)
        {
            gain->gain()->setValue(0.35f + 0.25f * std::sin(phase));
            gain->gain()->resetSmoothedValue();
        }
        if (stereoPanner)
        {
            stereoPanner->pan()->setValue(0.7f * std::cos(phase));
            stereoPanner->pan()->resetSmoothedValue();
        }
        if (biquad)
        {
            biquad->frequency()->setValue(700.0f + 300.0f * (block % 5));
            biquad->frequency()->resetSmoothedValue();
        }
        if (oscillator)
        {
            oscillator->frequency()->setValue(220.0f + 20.0f * (block % 7));
            oscillator->frequency()->resetSmoothedValue();
        }
    }

    void resetProcessors()
    {
        ContextRenderLock lock(&context(), "soak reset processors");
        if (biquad)
            static_cast<AudioNode *>(biquad.get())->reset(lock);
        if (gain)
            static_cast<AudioNode *>(gain.get())->reset(lock);
        if (stereoPanner)
            static_cast<AudioNode *>(stereoPanner.get())->reset(lock);
        if (delayNode)
            static_cast<AudioNode *>(delayNode.get())->reset(lock);
    }

    void stopSources()
    {
        if (oscillator)
            oscillator->stop(0.0f);
        if (noiseNode)
            noiseNode->stop(0.0f);
    }

    std::shared_ptr<OscillatorNode> oscillator;
    std::shared_ptr<BiquadFilterNode> biquad;
    std::shared_ptr<GainNode> gain;
    std::shared_ptr<StereoPannerNode> stereoPanner;
    std::shared_ptr<NoiseNode> noiseNode;
    std::shared_ptr<DelayNode> delayNode;
    std::shared_ptr<GainNode> noiseGainNode;
};

class ClipReloadFixture : public NodeTestFixture
{
public:
    explicit ClipReloadFixture(const std::string & path)
        : NodeTestFixture(Config())
        , clipPath(path)
    {
    }

    const char * nodeTypeId() const override { return "SampledAudio"; }

    void pinDefaults(AudioNode & node) override
    {
        clip = loadAudioAsset(clipPath, false);
        if (clip)
            static_cast<SampledAudioNode &>(node).setBus(clip);
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (clip)
            static_cast<SampledAudioNode &>(node).start(0.0f);
    }

    void teardownGraph() override { clip.reset(); }

    static NodeFixtureConfig Config()
    {
        NodeFixtureConfig config;
        config.sampleRate = 48000.0f;
        config.outputChannels = 1;
        config.renderQuantumFrames = 128;
        return config;
    }

    std::string clipPath;
    std::shared_ptr<AudioBus> clip;
};

class HrtfSoakFixture : public NodeTestFixture
{
public:
    HrtfSoakFixture(float sampleRate, const std::string & path)
        : NodeTestFixture(Config(sampleRate))
        , hrtfPath(path)
    {
    }

    static NodeFixtureConfig Config(float sampleRate)
    {
        NodeFixtureConfig config;
        config.sampleRate = sampleRate;
        config.outputChannels = 2;
        config.renderQuantumFrames = 128;
        return config;
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void buildGraph() override
    {
        loadResult = context().loadHrtfDatabase(hrtfPath);
        NodeTestFixture::buildGraph();
    }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(1.0f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<PannerNode &>(node);
        panner.setPanningModel(HRTF);
        panner.setPosition(0.0f, 0.0f, -1.0f);
    }

    void teardownGraph() override { source.reset(); }

    std::string hrtfPath;
    bool loadResult = false;
    std::shared_ptr<ConstantSourceNode> source;
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;

    const int contextCycles = EnvInt("LABSOUND_SOAK_CYCLES", 16, 2);
    const int clipCycles = EnvInt("LABSOUND_SOAK_CLIP_CYCLES", 8, 2);
    const int hrtfCycles = EnvInt("LABSOUND_SOAK_HRTF_CYCLES", 3, 1);
    const int renderBlocks = EnvInt("LABSOUND_SOAK_RENDER_BLOCKS", 64, 1);
    const int warmupCycles = std::min(2, contextCycles - 1);
    const std::string clipA = std::string(LABSOUND_TEST_SAMPLE_DIR) + "/sin440-22050.wav";
    const std::string clipB = std::string(LABSOUND_TEST_SAMPLE_DIR) + "/kick.wav";
    const std::string hrtfDir = LABSOUND_TEST_HRTF_DIR;
    const std::string missingHrtf = hrtfDir + "/definitely_missing";

    // ---------------------------------------------------------------------
    // Repeated context/graph create -> render -> mutate -> reset -> stop ->
    // silence -> destroy cycles, deterministic against the first cycle.
    // ---------------------------------------------------------------------
    {
        std::unique_ptr<AudioBus> reference;
        size_t rssBaseline = 0;
        int fdBaseline = -1;
        for (int cycle = 0; cycle < warmupCycles + contextCycles; ++cycle)
        {
            SoakGraphFixture fixture;
            const std::string label = "soak graph cycle " + std::to_string(cycle);
            if (!fixture.setUp())
            {
                std::fprintf(stderr, "FAIL: %s setUp: %s\n", label.c_str(),
                             fixture.error().c_str());
                ++totalFailures;
                continue;
            }
            fixture.render(1024);
            fixture.expectCapturedFrames(1024, label + " initial frames");
            fixture.expectCapturedFinite(label + " initial finite");
            fixture.expectCapturedAudible(1e-3, label + " initial audible");
            if (!reference)
                reference = fixture.captureAsBus();
            else if (reference)
            {
                const AudioDiffMetrics diff = fixture.diffAgainst(*reference, 1e-6, 1024);
                fixture.expect(diff.formatMatch && diff.sampleAccurate,
                               label + " deterministic graph output");
            }

            fixture.modulate(cycle);
            fixture.resetCapture();
            fixture.render(512);
            fixture.expectCapturedFrames(512, label + " modulated frames");
            fixture.expectCapturedFinite(label + " modulated finite");
            fixture.expect(fixture.capturedPeak(0) <= 10.0, label + " modulated bounded");

            fixture.resetProcessors();
            fixture.resetCapture();
            fixture.render(256);
            fixture.expectCapturedFinite(label + " post-reset finite");

            fixture.stopSources();
            fixture.resetCapture();
            fixture.render(2048);
            fixture.expectCapturedFinite(label + " stopped finite");
            fixture.expect(fixture.capturedPeak(0) <= 10.0, label + " stopped tail bounded");
            double tailPeak = 0.0;
            for (int c = 0; c < fixture.captured().channelCount(); ++c)
            {
                const float * data = fixture.captured().channelData(c);
                for (int i = fixture.captured().frames - 256;
                     i < fixture.captured().frames && data; ++i)
                    tailPeak = std::max(tailPeak, double(std::fabs(data[i])));
            }
            fixture.expect(tailPeak < 1e-7, label + " stopped tail drains to silence");

            fixture.tearDown();
            fixture.expect(!fixture.isSetUp(), label + " teardown");
            if (fixture.failures() != 0)
            {
                std::fprintf(stderr, "FAIL: %s had %d failure(s)\n", label.c_str(),
                             fixture.failures());
                totalFailures += fixture.failures();
            }
            if (cycle == warmupCycles - 1)
            {
                rssBaseline = MaxRssBytes();
                fdBaseline = CountOpenFileDescriptors();
            }
        }
        const size_t rssAfter = MaxRssBytes();
        const int fdAfter = CountOpenFileDescriptors();
#ifndef LABSOUND_SOAK_SANITIZER_BUILD
        if (rssBaseline > 0 && rssAfter > rssBaseline)
        {
            const size_t growth = rssAfter - rssBaseline;
            const size_t budget = 64u * 1024u * 1024u;
            if (growth > budget)
            {
                std::fprintf(stderr,
                             "FAIL: graph soak RSS grew by %zu bytes over %d cycles\n",
                             growth, contextCycles);
                ++totalFailures;
            }
        }
#endif
        if (fdBaseline >= 0 && fdAfter > fdBaseline + 4)
        {
            std::fprintf(stderr,
                         "FAIL: graph soak open FDs grew from %d to %d over %d cycles\n",
                         fdBaseline, fdAfter, contextCycles);
            ++totalFailures;
        }
    }

    // ---------------------------------------------------------------------
    // Repeated audio-clip load/reload/unload cycles: fresh fixture each time
    // alternating clips, then same-node setBus reloads.
    // ---------------------------------------------------------------------
    {
        size_t rssBaseline = 0;
        int fdBaseline = -1;
        for (int cycle = 0; cycle < 2 + clipCycles; ++cycle)
        {
            const std::string & path = (cycle % 2 == 0) ? clipA : clipB;
            ClipReloadFixture fixture(path);
            const std::string label = "soak clip cycle " + std::to_string(cycle);
            if (!fixture.setUp())
            {
                std::fprintf(stderr, "FAIL: %s setUp: %s\n", label.c_str(),
                             fixture.error().c_str());
                ++totalFailures;
                continue;
            }
            fixture.expect(fixture.clip != nullptr, label + " clip loaded");
            fixture.render(2048);
            fixture.expectCapturedFrames(2048, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.tearDown();
            if (fixture.failures() != 0)
            {
                std::fprintf(stderr, "FAIL: %s had %d failure(s)\n", label.c_str(),
                             fixture.failures());
                totalFailures += fixture.failures();
            }
            if (cycle == 1)
            {
                rssBaseline = MaxRssBytes();
                fdBaseline = CountOpenFileDescriptors();
            }
        }
        const size_t rssAfter = MaxRssBytes();
        const int fdAfter = CountOpenFileDescriptors();
#ifndef LABSOUND_SOAK_SANITIZER_BUILD
        if (rssBaseline > 0 && rssAfter > rssBaseline)
        {
            const size_t growth = rssAfter - rssBaseline;
            const size_t budget = 64u * 1024u * 1024u;
            if (growth > budget)
            {
                std::fprintf(stderr,
                             "FAIL: clip soak RSS grew by %zu bytes over %d cycles\n",
                             growth, clipCycles);
                ++totalFailures;
            }
        }
#endif
        if (fdBaseline >= 0 && fdAfter > fdBaseline + 4)
        {
            std::fprintf(stderr,
                         "FAIL: clip soak open FDs grew from %d to %d over %d cycles\n",
                         fdBaseline, fdAfter, clipCycles);
            ++totalFailures;
        }

        // Same-node clip reloads without context teardown.
        ClipReloadFixture same(clipA);
        if (!same.setUp())
        {
            std::fprintf(stderr, "FAIL: same-node clip soak setUp: %s\n",
                         same.error().c_str());
            ++totalFailures;
        }
        else
        {
            auto * sampled = same.nodeAs<SampledAudioNode>();
            for (int reload = 0; reload < 3; ++reload)
            {
                if (reload > 0)
                {
                    auto bus = same.loadAudioAsset((reload % 2 == 0) ? clipA : clipB, false);
                    same.expect(bus != nullptr, "same-node clip reload bus loads");
                    if (bus)
                    {
                        sampled->setBus(bus);
                        same.clip = bus;
                        sampled->start(0.0f);
                    }
                }
                same.resetCapture();
                same.render(1024);
                const std::string label = "same-node clip reload " + std::to_string(reload);
                same.expectCapturedFrames(1024, label + " frames");
                same.expectCapturedFinite(label + " finite");
                same.expectCapturedAudible(1e-4, label + " audible");
            }
            same.tearDown();
            if (same.failures() != 0)
            {
                std::fprintf(stderr, "FAIL: same-node clip soak had %d failure(s)\n",
                             same.failures());
                totalFailures += same.failures();
            }
        }
    }

    // ---------------------------------------------------------------------
    // Repeated HRTF load/render/destroy cycles across sample rates plus a
    // same-context failed -> valid reload cycle.
    // ---------------------------------------------------------------------
    {
        size_t rssBaseline = 0;
        int fdBaseline = -1;
        const float rates[] = {44100.0f, 48000.0f, 44100.0f};
        for (int cycle = 0; cycle < hrtfCycles; ++cycle)
        {
            const float sampleRate = rates[cycle % 3];
            HrtfSoakFixture fixture(sampleRate, hrtfDir);
            const std::string label = "soak HRTF cycle " + std::to_string(cycle);
            if (!fixture.setUp())
            {
                std::fprintf(stderr, "FAIL: %s setUp: %s\n", label.c_str(),
                             fixture.error().c_str());
                ++totalFailures;
                continue;
            }
            fixture.expect(fixture.loadResult, label + " load succeeds");
            fixture.expect(fixture.context().hrtfDatabaseLoader() != nullptr,
                           label + " loader owned");
            fixture.render(512);
            fixture.expectCapturedFrames(512, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.tearDown();
            if (fixture.failures() != 0)
            {
                std::fprintf(stderr, "FAIL: %s had %d failure(s)\n", label.c_str(),
                             fixture.failures());
                totalFailures += fixture.failures();
            }
            if (cycle == 0)
            {
                rssBaseline = MaxRssBytes();
                fdBaseline = CountOpenFileDescriptors();
            }
        }
        if (hrtfCycles >= 1)
        {
            HrtfSoakFixture reload(48000.0f, missingHrtf);
            if (!reload.setUp())
                ++totalFailures;
            else
            {
                reload.expect(!reload.loadResult, "same-context HRTF initial missing load fails");
                // Re-run build? loadHrtfDatabase on same context then render HRTF.
                reload.expect(reload.context().loadHrtfDatabase(hrtfDir),
                              "same-context HRTF valid reload succeeds");
                reload.resetCapture();
                reload.render(512);
                reload.expectCapturedFinite("HRTF reload finite");
                reload.tearDown();
                totalFailures += reload.failures();
            }
        }
        const size_t rssAfter = MaxRssBytes();
        const int fdAfter = CountOpenFileDescriptors();
#ifndef LABSOUND_SOAK_SANITIZER_BUILD
        if (rssBaseline > 0 && rssAfter > rssBaseline)
        {
            const size_t growth = rssAfter - rssBaseline;
            const size_t budget = 128u * 1024u * 1024u;
            if (growth > budget)
            {
                std::fprintf(stderr,
                             "FAIL: HRTF soak RSS grew by %zu bytes over %d cycles\n",
                             growth, hrtfCycles);
                ++totalFailures;
            }
        }
#endif
        if (fdBaseline >= 0 && fdAfter > fdBaseline + 4)
        {
            std::fprintf(stderr,
                         "FAIL: HRTF soak open FDs grew from %d to %d over %d cycles\n",
                         fdBaseline, fdAfter, hrtfCycles);
            ++totalFailures;
        }
    }

    // ---------------------------------------------------------------------
    // Sustained render soak: repeated blocks with live parameter changes.
    // ---------------------------------------------------------------------
    {
        SoakGraphFixture fixture;
        if (!fixture.setUp())
        {
            std::fprintf(stderr, "FAIL: render soak setUp: %s\n", fixture.error().c_str());
            ++totalFailures;
        }
        else
        {
            for (int block = 0; block < renderBlocks; ++block)
            {
                fixture.modulate(block);
                fixture.resetCapture();
                fixture.render(2048);
                const std::string label = "render soak block " + std::to_string(block);
                fixture.expectCapturedFrames(2048, label + " frames");
                fixture.expectCapturedFinite(label + " finite");
                fixture.expect(fixture.capturedPeak(0) <= 10.0, label + " bounded");
                if (fixture.failures() != 0)
                {
                    std::fprintf(stderr, "FAIL: %s had %d failure(s)\n", label.c_str(),
                                 fixture.failures());
                    totalFailures += fixture.failures();
                    break;
                }
            }
            fixture.tearDown();
        }
    }

    if (totalFailures == 0)
    {
        std::printf("soak_lifecycle_test: OK (graph=%d clip=%d hrtf=%d render_blocks=%d)\n",
                    contextCycles, clipCycles, hrtfCycles, renderBlocks);
        return 0;
    }
    std::fprintf(stderr, "soak_lifecycle_test: %d failure(s)\n", totalFailures);
    return 1;
}
