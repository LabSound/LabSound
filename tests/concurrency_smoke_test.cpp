// concurrency_smoke_test.cpp
//
// Deterministic smoke coverage for LabSound's supported concurrency contract:
//  - independent offline AudioContexts on separate threads (including
//    different per-context sample rates);
//  - serialized use of a single context (render calls protected by one
//    external mutex);
//  - serialized control/render interaction on a single context (parameter
//    changes and render calls protected by the same external mutex).
//
// Unsupported concurrent patterns (same-context unsynchronized control/render,
// concurrent HRTF loader load/switch, concurrent Accelerate FFT teardown) are
// documented in tests/README.md rather than executed here.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/Registry.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

class OscillatorConcurrencyFixture : public NodeTestFixture
{
public:
    explicit OscillatorConcurrencyFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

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

class GainConcurrencyFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Gain"; }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<OscillatorNode>(context());
        source->setType(SINE);
        source->frequency()->setValue(440.0f);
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

struct WorkerResult
{
    bool ok = true;
    std::string error;
    int sampleRate = 0;
    int frames = 0;
    double rms = 0.0;
    double peak = 0.0;
    std::vector<float> samples;

    void fail(const std::string & message)
    {
        if (ok)
            error = message;
        ok = false;
    }
};

struct StartGate
{
    std::atomic<int> ready { 0 };
    std::atomic<bool> start { false };

    void wait()
    {
        ready.fetch_add(1, std::memory_order_release);
        while (!start.load(std::memory_order_acquire))
            std::this_thread::yield();
    }

    void release(int participants)
    {
        while (ready.load(std::memory_order_acquire) < participants)
            std::this_thread::yield();
        start.store(true, std::memory_order_release);
    }
};

double RmsOf(const std::vector<float> & samples)
{
    if (samples.empty())
        return 0.0;
    double sum = 0.0;
    for (float s : samples)
        sum += double(s) * double(s);
    return std::sqrt(sum / double(samples.size()));
}

WorkerResult RunIndependentWorker(float sampleRate, int iterations, int frames)
{
    WorkerResult result;
    result.sampleRate = static_cast<int>(sampleRate);
    result.frames = frames;

    for (int iteration = 0; iteration < iterations; ++iteration)
    {
        NodeFixtureConfig config;
        config.sampleRate = sampleRate;
        config.outputChannels = 1;
        OscillatorConcurrencyFixture fixture(config);
        if (!fixture.setUp())
        {
            result.fail("setUp failed: " + fixture.error());
            return result;
        }
        if (fixture.context().sampleRate() != sampleRate)
            result.fail("context sample rate mismatch");
        fixture.render(frames);
        const CapturedAudio & captured = fixture.captured();
        const AudioMetrics metrics = fixture.capturedMetrics();
        if (captured.frames != frames)
            result.fail("captured frame count mismatch");
        if (captured.sampleRate != static_cast<int>(sampleRate))
            result.fail("captured sample rate mismatch");
        if (!metrics.allFinite)
            result.fail("non-finite captured samples");
        if (metrics.peak <= 1e-3)
            result.fail("expected audible output");
        if (iteration == 0)
        {
            result.samples = captured.channels[0];
            result.rms = metrics.rms;
            result.peak = metrics.peak;
        }
        else if (captured.channels[0] != result.samples)
        {
            result.fail("repeated independent render changed output");
        }
        fixture.tearDown();
        if (fixture.isSetUp())
        {
            result.fail("tearDown did not release context");
            return result;
        }
    }
    return result;
}

} // namespace

int main()
{
    // LabSound's logger is process-global and intentionally not synchronized by
    // default; quiet it before spawning threads so this test isolates context
    // concurrency rather than logger races. Warm the registry once as well.
    lab::log_set_quiet(1);
    (void)NodeRegistry::Instance().Names();

    int totalFailures = 0;

    // 1) Independent contexts on separate threads render deterministic output.
    {
        constexpr int kThreads = 4;
        constexpr int kIterations = 3;
        constexpr int kFrames = 1024;
        std::vector<WorkerResult> results(kThreads);
        StartGate gate;
        std::vector<std::thread> threads;
        for (int i = 0; i < kThreads; ++i)
        {
            threads.emplace_back([&, i]() {
                gate.wait();
                results[static_cast<size_t>(i)] =
                    RunIndependentWorker(48000.0f, kIterations, kFrames);
            });
        }
        gate.release(kThreads);
        for (auto & t : threads)
            t.join();

        for (int i = 0; i < kThreads; ++i)
        {
            const WorkerResult & r = results[static_cast<size_t>(i)];
            if (!r.ok)
            {
                std::fprintf(stderr, "FAIL: independent thread %d: %s\n", i, r.error.c_str());
                ++totalFailures;
                continue;
            }
            if (r.frames != kFrames || std::fabs(r.rms - 0.5 / std::sqrt(2.0)) > 0.02)
            {
                std::fprintf(stderr, "FAIL: independent thread %d metrics mismatch\n", i);
                ++totalFailures;
            }
            if (i > 0 && r.samples != results[0].samples)
            {
                std::fprintf(stderr, "FAIL: independent thread %d output differs from thread 0\n", i);
                ++totalFailures;
            }
        }
    }

    // 2) Independent contexts with different sample rates do not interfere.
    {
        const float rates[] = {44100.0f, 48000.0f};
        std::vector<WorkerResult> results(2);
        StartGate gate;
        std::vector<std::thread> threads;
        for (int i = 0; i < 2; ++i)
        {
            threads.emplace_back([&, i]() {
                gate.wait();
                results[static_cast<size_t>(i)] =
                    RunIndependentWorker(rates[i], 1, 2048);
            });
        }
        gate.release(2);
        for (auto & t : threads)
            t.join();

        for (int i = 0; i < 2; ++i)
        {
            const WorkerResult & r = results[static_cast<size_t>(i)];
            if (!r.ok)
            {
                std::fprintf(stderr, "FAIL: sample-rate thread %d: %s\n", i, r.error.c_str());
                ++totalFailures;
            }
            else if (r.sampleRate != static_cast<int>(rates[i]) ||
                     std::fabs(r.rms - 0.5 / std::sqrt(2.0)) > 0.02)
            {
                std::fprintf(stderr, "FAIL: sample-rate thread %d mismatch\n", i);
                ++totalFailures;
            }
        }
    }

    // 3) Serialized use of one context: external mutex protects render calls.
    {
        OscillatorConcurrencyFixture fixture;
        if (!fixture.setUp())
        {
            std::fprintf(stderr, "FAIL: serialized fixture setUp: %s\n", fixture.error().c_str());
            ++totalFailures;
        }
        else
        {
            constexpr int kThreads = 4;
            constexpr int kBlocksPerThread = 8;
            constexpr int kQuantum = AudioNode::ProcessingSizeInFrames;
            std::mutex renderMutex;
            std::vector<WorkerResult> results(kThreads);
            StartGate gate;
            std::vector<std::thread> threads;
            for (int i = 0; i < kThreads; ++i)
            {
                threads.emplace_back([&, i]() {
                    AudioBus scratch(1, kQuantum);
                    scratch.setSampleRate(48000.0f);
                    gate.wait();
                    WorkerResult & r = results[static_cast<size_t>(i)];
                    std::vector<float> samples;
                    samples.reserve(kBlocksPerThread * kQuantum);
                    for (int b = 0; b < kBlocksPerThread; ++b)
                    {
                        std::lock_guard<std::mutex> lock(renderMutex);
                        scratch.zero();
                        fixture.destination()->offlineRender(&scratch, kQuantum);
                        const float * data = scratch.channel(0)->data();
                        samples.insert(samples.end(), data, data + kQuantum);
                    }
                    for (float s : samples)
                    {
                        if (!std::isfinite(s))
                        {
                            r.fail("non-finite serialized sample");
                            break;
                        }
                    }
                    r.samples = std::move(samples);
                    r.frames = static_cast<int>(r.samples.size());
                    r.rms = RmsOf(r.samples);
                    for (float s : r.samples)
                        r.peak = std::max(r.peak, double(std::fabs(s)));
                });
            }
            gate.release(kThreads);
            for (auto & t : threads)
                t.join();

            const int totalBlocks = kThreads * kBlocksPerThread;
            if (fixture.context().currentSampleFrame() !=
                static_cast<uint64_t>(totalBlocks) * kQuantum)
            {
                std::fprintf(stderr, "FAIL: serialized context frame count mismatch\n");
                ++totalFailures;
            }
            for (int i = 0; i < kThreads; ++i)
            {
                const WorkerResult & r = results[static_cast<size_t>(i)];
                if (!r.ok || r.frames != kBlocksPerThread * kQuantum)
                {
                    std::fprintf(stderr, "FAIL: serialized thread %d: %s\n", i,
                                 r.error.empty() ? "frame mismatch" : r.error.c_str());
                    ++totalFailures;
                }
                else if (r.rms < 0.25 || r.rms > 0.45 || r.peak > 0.55)
                {
                    std::fprintf(stderr, "FAIL: serialized thread %d audio bounds\n", i);
                    ++totalFailures;
                }
            }
            fixture.tearDown();
        }
    }

    // 4) Serialized control vs render interactions on one context: control
    // changes and render calls share the same external mutex.
    {
        GainConcurrencyFixture fixture;
        if (!fixture.setUp())
        {
            std::fprintf(stderr, "FAIL: control/render fixture setUp: %s\n", fixture.error().c_str());
            ++totalFailures;
        }
        else
        {
            constexpr int kRenderThreads = 2;
            constexpr int kBlocksPerThread = 8;
            constexpr int kQuantum = AudioNode::ProcessingSizeInFrames;
            std::mutex sessionMutex;
            std::vector<WorkerResult> results(kRenderThreads);
            WorkerResult controlResult;
            StartGate gate;
            std::vector<std::thread> threads;

            for (int i = 0; i < kRenderThreads; ++i)
            {
                threads.emplace_back([&, i]() {
                    AudioBus scratch(1, kQuantum);
                    scratch.setSampleRate(48000.0f);
                    gate.wait();
                    WorkerResult & r = results[static_cast<size_t>(i)];
                    std::vector<float> samples;
                    samples.reserve(kBlocksPerThread * kQuantum);
                    for (int b = 0; b < kBlocksPerThread; ++b)
                    {
                        std::lock_guard<std::mutex> lock(sessionMutex);
                        scratch.zero();
                        fixture.destination()->offlineRender(&scratch, kQuantum);
                        const float * data = scratch.channel(0)->data();
                        samples.insert(samples.end(), data, data + kQuantum);
                    }
                    for (float s : samples)
                    {
                        if (!std::isfinite(s))
                        {
                            r.fail("non-finite control/render sample");
                            break;
                        }
                    }
                    r.samples = std::move(samples);
                    r.frames = static_cast<int>(r.samples.size());
                    r.rms = RmsOf(r.samples);
                    for (float s : r.samples)
                        r.peak = std::max(r.peak, double(std::fabs(s)));
                });
            }

            threads.emplace_back([&]() {
                gate.wait();
                for (int k = 0; k < 16; ++k)
                {
                    std::lock_guard<std::mutex> lock(sessionMutex);
                    const float gain = (k % 2 == 0) ? 0.25f : 0.75f;
                    if (!fixture.setParam("gain", gain, false))
                        controlResult.fail("control parameter update failed");
                }
            });

            const int participants = kRenderThreads + 1;
            gate.release(participants);
            for (auto & t : threads)
                t.join();

            if (!controlResult.ok)
            {
                std::fprintf(stderr, "FAIL: control thread: %s\n", controlResult.error.c_str());
                ++totalFailures;
            }
            const int totalBlocks = kRenderThreads * kBlocksPerThread;
            if (fixture.context().currentSampleFrame() !=
                static_cast<uint64_t>(totalBlocks) * kQuantum)
            {
                std::fprintf(stderr, "FAIL: control/render frame count mismatch\n");
                ++totalFailures;
            }
            for (int i = 0; i < kRenderThreads; ++i)
            {
                const WorkerResult & r = results[static_cast<size_t>(i)];
                if (!r.ok || r.frames != kBlocksPerThread * kQuantum)
                {
                    std::fprintf(stderr, "FAIL: control/render thread %d: %s\n", i,
                                 r.error.empty() ? "frame mismatch" : r.error.c_str());
                    ++totalFailures;
                }
                else if (r.rms <= 1e-3 || r.peak > 0.5)
                {
                    std::fprintf(stderr, "FAIL: control/render thread %d bounds (rms=%f peak=%f)\n",
                                 i, r.rms, r.peak);
                    ++totalFailures;
                }
            }
            fixture.tearDown();
        }
    }

    if (totalFailures == 0)
    {
        std::printf("concurrency_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "concurrency_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
