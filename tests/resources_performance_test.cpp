// resources_performance_test.cpp
//
// Headless resource/performance budgets for LabSound:
//  - realtime factor / CPU cost of representative offline graphs (dry chain,
//    filter/delay/noise chain, compressor+convolver, HRTF panner);
//  - reported and empirical latency/tail budgets for representative nodes;
//  - memory footprint of clip decode and a representative effect graph;
//  - clip load time, graph construction time, and file-descriptor handle
//    stability across repeated loads.
//
// Budgets are intentionally generous for shared CI and are scaled for
// debug/sanitizer builds. Set LABSOUND_PERF_VERBOSE=1 for a metric table and
// LABSOUND_PERF_REPORT=/path/report.json to write a JSON metric/budget report.
// Platform variance notes and methodology are documented in tests/README.md.
#include "support/FixtureTemp.h"
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/ConvolverNode.h"
#include "LabSound/core/DelayNode.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/extended/NoiseNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/AudioFileReader.h"
#include "LabSound/extended/Logging.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <malloc/malloc.h>
#endif
#if defined(__APPLE__) || defined(__linux__)
#include <dirent.h>
#include <sys/resource.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <malloc.h>
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(leak_sanitizer) || __has_feature(memory_sanitizer)
#define LABSOUND_PERF_SANITIZER_BUILD 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || \
    defined(__SANITIZE_LEAK__)
#ifndef LABSOUND_PERF_SANITIZER_BUILD
#define LABSOUND_PERF_SANITIZER_BUILD 1
#endif
#endif

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr int kQuantum = AudioNode::ProcessingSizeInFrames;
constexpr float kRate = 48000.0f;
constexpr double kTwoPi = 6.283185307179586;

// Timing gates are relaxed for debug and sanitizer builds (which are much
// slower and noisier than the Release CI jobs that enforce the base budgets).
double TimingScale()
{
#if defined(LABSOUND_PERF_SANITIZER_BUILD)
    return 25.0;
#elif !defined(NDEBUG)
    return 4.0;
#else
    return 1.0;
#endif
}

double NowSeconds()
{
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

size_t CurrentRssBytes()
{
#if defined(__APPLE__)
    mach_task_basic_info_data_t info {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return 0;
    return static_cast<size_t>(info.resident_size);
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    unsigned long size = 0, resident = 0;
    if (!(statm >> size >> resident))
        return 0;
    const long pageSize = sysconf(_SC_PAGESIZE);
    return pageSize > 0 ? static_cast<size_t>(resident) *
                              static_cast<size_t>(pageSize)
                        : 0;
#else
    return 0;
#endif
}

size_t AllocatedBytes()
{
#if defined(__APPLE__)
    malloc_statistics_t stats {};
    malloc_zone_statistics(malloc_default_zone(), &stats);
    if (stats.size_in_use > 0)
        return static_cast<size_t>(stats.size_in_use);
    return CurrentRssBytes();
#elif defined(__linux__) && defined(__GLIBC__)
    struct mallinfo info = mallinfo();
    if (info.uordblks > 0)
        return static_cast<size_t>(info.uordblks);
    return CurrentRssBytes();
#else
    return CurrentRssBytes();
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

// ---------------------------------------------------------------------------
// Metric/budget report
// ---------------------------------------------------------------------------
struct Metric
{
    std::string name;
    double value = 0.0;
    double budget = 0.0;
    std::string unit;
    std::string direction; // "max" or "min"
    bool passed = true;
};

class PerfReport
{
public:
    bool CheckMax(const std::string & name, double value, double maxBudget,
                  const std::string & unit)
    {
        Metric m { name, value, maxBudget, unit, "max", value <= maxBudget };
        _metrics.push_back(m);
        if (!m.passed)
            std::fprintf(stderr, "FAIL: %s=%g %s budget=%g (max)\n",
                         name.c_str(), value, unit.c_str(), maxBudget);
        return m.passed;
    }

    bool CheckMin(const std::string & name, double value, double minBudget,
                  const std::string & unit)
    {
        Metric m { name, value, minBudget, unit, "min", value >= minBudget };
        _metrics.push_back(m);
        if (!m.passed)
            std::fprintf(stderr, "FAIL: %s=%g %s budget=%g (min)\n",
                         name.c_str(), value, unit.c_str(), minBudget);
        return m.passed;
    }

    void ReportOnly(const std::string & name, double value,
                    const std::string & unit)
    {
        _metrics.push_back({ name, value, 0.0, unit, "report", true });
    }

    bool CheckTrue(const std::string & name, bool condition,
                   const std::string & detail = {})
    {
        if (!condition)
            std::fprintf(stderr, "FAIL: %s%s%s\n", name.c_str(),
                         detail.empty() ? "" : ": ", detail.c_str());
        ++_logicalChecks;
        if (!condition)
            ++_logicalFailures;
        return condition;
    }

    int failures() const
    {
        int n = _logicalFailures;
        for (const Metric & m : _metrics)
            if (!m.passed)
                ++n;
        return n;
    }

    void Emit()
    {
        const char * verbose = std::getenv("LABSOUND_PERF_VERBOSE");
        if (verbose && *verbose && std::strcmp(verbose, "0") != 0)
        {
            for (const Metric & m : _metrics)
            {
                std::printf("PERF %-42s %12.4f %-8s budget=%-12.4f %-4s %s\n",
                            m.name.c_str(), m.value, m.unit.c_str(), m.budget,
                            m.direction.c_str(), m.passed ? "PASS" : "FAIL");
            }
        }

        const char * reportPath = std::getenv("LABSOUND_PERF_REPORT");
        if (!reportPath || !*reportPath)
            return;
        std::ofstream out(reportPath, std::ios::trunc);
        if (!out)
        {
            std::fprintf(stderr, "WARN: could not write perf report to %s\n",
                         reportPath);
            return;
        }
        out << "{\n";
        out << "  \"timing_scale\": " << TimingScale() << ",\n";
        out << "  \"metrics\": [\n";
        for (size_t i = 0; i < _metrics.size(); ++i)
        {
            const Metric & m = _metrics[i];
            out << "    {\"name\": \"" << m.name << "\", \"value\": " << m.value
                << ", \"unit\": \"" << m.unit << "\", \"budget\": " << m.budget
                << ", \"direction\": \"" << m.direction << "\", \"passed\": "
                << (m.passed ? "true" : "false") << "}";
            if (i + 1 < _metrics.size())
                out << ",";
            out << "\n";
        }
        out << "  ]\n";
        out << "}\n";
    }

private:
    std::vector<Metric> _metrics;
    int _logicalChecks = 0;
    int _logicalFailures = 0;
};

// ---------------------------------------------------------------------------
// Offline graph driver (no fixture capture overhead in measured loops)
// ---------------------------------------------------------------------------
class OfflineGraph
{
public:
    OfflineGraph(int channels, float rate = kRate)
        : _channels(channels)
        , _rate(rate)
    {
        AudioStreamConfig inputConfig {};
        AudioStreamConfig outputConfig {};
        outputConfig.device_index = 0;
        outputConfig.desired_channels = static_cast<uint32_t>(channels);
        outputConfig.desired_samplerate = rate;
        _ctx = std::make_shared<AudioContext>(true, false);
        _device = std::make_shared<AudioDevice_Null>(inputConfig, outputConfig);
        _dest = std::make_shared<AudioDestinationNode>(*_ctx, _device);
        _ctx->setDestinationNode(_dest);
        _ctx->startOfflineRendering();
        _bus = std::make_shared<AudioBus>(channels, kQuantum);
        _bus->setSampleRate(rate);
    }

    ~OfflineGraph()
    {
        nodes.clear();
        if (_ctx)
            _ctx->close();
        _bus.reset();
        _dest.reset();
        _device.reset();
        _ctx.reset();
    }

    AudioContext & ctx() { return *_ctx; }
    AudioDestinationNode & dest() { return *_dest; }
    std::shared_ptr<AudioDestinationNode> destination() const { return _dest; }
    AudioBus & bus() { return *_bus; }
    int channels() const { return _channels; }
    float rate() const { return _rate; }

    void Keep(std::shared_ptr<AudioNode> node)
    {
        nodes.push_back(std::move(node));
    }

    void RenderFrames(int frames, std::vector<float> * capturedChannel0 = nullptr)
    {
        int remaining = frames;
        _bus->zero();
        while (remaining > 0)
        {
            const int step = std::min(remaining, kQuantum);
            if (step != kQuantum)
                _bus->zero();
            SamplingInfo info {};
            info.sampling_rate = _rate;
            info.current_sample_frame = _frame + static_cast<uint64_t>(step);
            info.current_time =
                static_cast<double>(info.current_sample_frame) / static_cast<double>(_rate);
            const auto now = std::chrono::high_resolution_clock::now();
            info.epoch[0] = now;
            info.epoch[1] = now;
            _dest->render(nullptr, nullptr, _bus.get(), step, info);
            if (capturedChannel0)
            {
                const float * data = _bus->channel(0)->data();
                capturedChannel0->insert(capturedChannel0->end(), data, data + step);
            }
            _frame += static_cast<uint64_t>(step);
            remaining -= step;
        }
    }

    uint64_t frame() const { return _frame; }

    std::vector<std::shared_ptr<AudioNode>> nodes;

private:
    int _channels = 1;
    float _rate = kRate;
    std::shared_ptr<AudioContext> _ctx;
    std::shared_ptr<AudioDevice_Null> _device;
    std::shared_ptr<AudioDestinationNode> _dest;
    std::shared_ptr<AudioBus> _bus;
    uint64_t _frame = 0;
};

void Connect(OfflineGraph & g, std::shared_ptr<AudioNode> destination,
             std::shared_ptr<AudioNode> source)
{
    g.ctx().connect(destination, source);
}

std::shared_ptr<AudioBus> MakeDecayImpulse(int frames, float rate = kRate)
{
    auto bus = std::make_shared<AudioBus>(1, frames);
    bus->setSampleRate(rate);
    float * data = bus->channel(0)->mutableData();
    for (int i = 0; i < frames; ++i)
        data[i] = static_cast<float>(0.5 * std::exp(-3.0 * i / double(frames)));
    return bus;
}

enum class Workload
{
    Dry,
    FilterDelayNoise,
    CompressorConvolver,
    HrtfPanner,
};

std::string WorkloadName(Workload w)
{
    switch (w)
    {
        case Workload::Dry: return "dry";
        case Workload::FilterDelayNoise: return "filter_delay_noise";
        case Workload::CompressorConvolver: return "compressor_convolver";
        case Workload::HrtfPanner: return "hrtf_panner";
    }
    return "unknown";
}

bool BuildWorkload(OfflineGraph & g, Workload workload, PerfReport & report)
{
    auto & ctx = g.ctx();
    if (workload == Workload::Dry)
    {
        auto osc = std::make_shared<OscillatorNode>(ctx);
        osc->setType(SINE);
        osc->frequency()->setValue(440.0f);
        osc->frequency()->resetSmoothedValue();
        osc->amplitude()->setValue(0.5f);
        osc->amplitude()->resetSmoothedValue();
        osc->start(0.0f);
        auto gain = std::make_shared<GainNode>(ctx);
        gain->gain()->setValue(0.5f);
        gain->gain()->resetSmoothedValue();
        auto panner = std::make_shared<StereoPannerNode>(ctx);
        panner->pan()->setValue(0.2f);
        panner->pan()->resetSmoothedValue();
        Connect(g, gain, osc);
        Connect(g, panner, gain);
        Connect(g, g.destination(), panner);
        g.Keep(osc);
        g.Keep(gain);
        g.Keep(panner);
        return true;
    }
    if (workload == Workload::FilterDelayNoise)
    {
        auto noise = std::make_shared<NoiseNode>(ctx);
        noise->setType(NoiseNode::WHITE);
        noise->start(0.0f);
        auto biquad = std::make_shared<BiquadFilterNode>(ctx);
        biquad->setType(BANDPASS);
        biquad->frequency()->setValue(1200.0f);
        biquad->frequency()->resetSmoothedValue();
        biquad->q()->setValue(1.5f);
        biquad->q()->resetSmoothedValue();
        auto delay = std::make_shared<DelayNode>(ctx, 0.05);
        delay->delayTime()->setFloat(0.003f);
        auto gain = std::make_shared<GainNode>(ctx);
        gain->gain()->setValue(0.25f);
        gain->gain()->resetSmoothedValue();
        auto panner = std::make_shared<StereoPannerNode>(ctx);
        panner->pan()->setValue(-0.3f);
        panner->pan()->resetSmoothedValue();
        Connect(g, biquad, noise);
        Connect(g, delay, biquad);
        Connect(g, gain, delay);
        Connect(g, panner, gain);
        Connect(g, g.destination(), panner);
        g.Keep(noise);
        g.Keep(biquad);
        g.Keep(delay);
        g.Keep(gain);
        g.Keep(panner);
        return true;
    }
    if (workload == Workload::CompressorConvolver)
    {
        auto osc = std::make_shared<OscillatorNode>(ctx);
        osc->setType(SINE);
        osc->frequency()->setValue(330.0f);
        osc->frequency()->resetSmoothedValue();
        osc->amplitude()->setValue(0.4f);
        osc->amplitude()->resetSmoothedValue();
        osc->start(0.0f);
        auto comp = std::make_shared<DynamicsCompressorNode>(ctx);
        auto conv = std::make_shared<ConvolverNode>(ctx);
        conv->setNormalize(false);
        conv->setImpulse(MakeDecayImpulse(512));
        Connect(g, comp, osc);
        Connect(g, conv, comp);
        Connect(g, g.destination(), conv);
        g.Keep(osc);
        g.Keep(comp);
        g.Keep(conv);
        return true;
    }
    if (workload == Workload::HrtfPanner)
    {
        if (!ctx.loadHrtfDatabase(LABSOUND_TEST_HRTF_DIR))
        {
            report.CheckTrue("hrtf workload loadHrtfDatabase", false,
                             "could not load checked-in HRTF assets");
            return false;
        }
        auto source = std::make_shared<ConstantSourceNode>(ctx);
        source->offset()->setValue(1.0f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        auto panner = std::make_shared<PannerNode>(ctx);
        panner->setPanningModel(HRTF);
        panner->setDistanceModel(PannerNode::INVERSE_DISTANCE);
        panner->setRefDistance(1.0f);
        panner->setMaxDistance(10000.0f);
        panner->setRolloffFactor(1.0f);
        panner->setPosition(1.0f, 0.0f, 0.0f);
        Connect(g, panner, source);
        Connect(g, g.destination(), panner);
        g.Keep(source);
        g.Keep(panner);
        return true;
    }
    return false;
}

struct WorkloadResult
{
    double realtimeFactor = 0.0;
    double cpuPercent = 0.0;
    double bestSeconds = 0.0;
    double audioSeconds = 0.0;
    double peak = 0.0;
    bool finite = true;
};

bool MeasureWorkload(Workload workload, PerfReport & report,
                     WorkloadResult & result)
{
    const std::string name = WorkloadName(workload);
    // HRTF convolution is heavier; use fewer measured frames to keep the
    // whole audit fast while still averaging over thousands of quanta.
    const int trialQuanta = workload == Workload::HrtfPanner ? 750 : 1500;
    const int warmupQuanta = 256;
    const int trials = 3;

    OfflineGraph graph(2);
    const double setupStart = NowSeconds();
    if (!BuildWorkload(graph, workload, report))
        return false;
    const double setupSeconds = NowSeconds() - setupStart;
    report.ReportOnly("setup." + name + ".build_ms", setupSeconds * 1000.0, "ms");

    graph.RenderFrames(warmupQuanta * kQuantum);
    double bestSeconds = 1e9;
    for (int trial = 0; trial < trials; ++trial)
    {
        const double start = NowSeconds();
        graph.RenderFrames(trialQuanta * kQuantum);
        const double elapsed = NowSeconds() - start;
        bestSeconds = std::min(bestSeconds, elapsed);
    }

    // Last rendered quantum sanity check (output finite, bounded, audible for
    // the continuous-source workloads).
    const float * data = graph.bus().channel(0)->data();
    double peak = 0.0;
    bool finite = true;
    for (int i = 0; i < kQuantum; ++i)
    {
        for (int c = 0; c < graph.channels(); ++c)
        {
            const float v = graph.bus().channel(c)->data()[i];
            if (!std::isfinite(v))
                finite = false;
            peak = std::max(peak, double(std::fabs(v)));
        }
    }
    report.CheckTrue("render." + name + ".output_finite", finite);
    report.CheckTrue("render." + name + ".output_audible", peak > 1e-4,
                     "peak=" + std::to_string(peak));

    const double audioSeconds =
        double(trialQuanta * kQuantum) / double(kRate);
    result.audioSeconds = audioSeconds;
    result.bestSeconds = bestSeconds;
    result.realtimeFactor = audioSeconds / std::max(bestSeconds, 1e-9);
    result.cpuPercent = 100.0 * bestSeconds / audioSeconds;
    result.peak = peak;
    result.finite = finite;
    return true;
}

// ---------------------------------------------------------------------------
// Minimal WAV writer for generated load-time/memory fixtures
// ---------------------------------------------------------------------------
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

void WritePcm16Wav(const std::string & path, int frames, int channels,
                   int sampleRate)
{
    const int dataBytes = frames * channels * 2;
    std::vector<uint8_t> bytes;
    bytes.reserve(static_cast<size_t>(44 + dataBytes));
    AppendTag(bytes, "RIFF");
    AppendLE32(bytes, static_cast<uint32_t>(36 + dataBytes));
    AppendTag(bytes, "WAVE");
    AppendTag(bytes, "fmt ");
    AppendLE32(bytes, 16);
    AppendLE16(bytes, 1); // PCM
    AppendLE16(bytes, static_cast<uint16_t>(channels));
    AppendLE32(bytes, static_cast<uint32_t>(sampleRate));
    AppendLE32(bytes, static_cast<uint32_t>(sampleRate * channels * 2));
    AppendLE16(bytes, static_cast<uint16_t>(channels * 2));
    AppendLE16(bytes, 16);
    AppendTag(bytes, "data");
    AppendLE32(bytes, static_cast<uint32_t>(dataBytes));
    for (int i = 0; i < frames; ++i)
    {
        for (int c = 0; c < channels; ++c)
        {
            const double phase = kTwoPi * 440.0 * i / double(sampleRate);
            const double sample =
                0.5 * std::sin(phase + (c == 0 ? 0.0 : 0.5));
            const int16_t q = static_cast<int16_t>(std::lround(sample * 32767.0));
            bytes.push_back(static_cast<uint8_t>(q & 0xFF));
            bytes.push_back(static_cast<uint8_t>((q >> 8) & 0xFF));
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    PerfReport report;
    const double scale = TimingScale();

    // ---------------------------------------------------------------------
    // CPU cost / realtime factor of representative graphs.
    // ---------------------------------------------------------------------
    struct WorkloadBudget
    {
        Workload workload;
        double minRealtimeFactor; // Release budget, relaxed by TimingScale()
    };
    const WorkloadBudget workloads[] = {
        { Workload::Dry, 20.0 },
        { Workload::FilterDelayNoise, 10.0 },
        { Workload::CompressorConvolver, 4.0 },
        { Workload::HrtfPanner, 2.0 },
    };
    for (const WorkloadBudget & wb : workloads)
    {
        WorkloadResult result;
        if (!MeasureWorkload(wb.workload, report, result))
            continue;
        const std::string name = WorkloadName(wb.workload);
        report.ReportOnly("render." + name + ".best_ms", result.bestSeconds * 1000.0,
                          "ms");
        report.ReportOnly("render." + name + ".cpu_percent", result.cpuPercent, "%");
        report.CheckMin("render." + name + ".realtime_factor",
                        result.realtimeFactor, wb.minRealtimeFactor / scale, "x");
    }

    // ---------------------------------------------------------------------
    // Latency / tail budgets (reported node queries + empirical impulse onset).
    // ---------------------------------------------------------------------
    {
        OfflineGraph graph(2);
        AudioContext & ctx = graph.ctx();

        auto checkNode = [&](const std::string & name, AudioNode & node,
                             double maxLatencyMs, double maxTailMs) {
            ContextRenderLock lock(&ctx, "perf latency/tail query");
            const double latencyMs = node.latencyTime(lock) * 1000.0;
            const double tailMs = node.tailTime(lock) * 1000.0;
            report.CheckTrue("latency." + name + ".finite",
                             std::isfinite(latencyMs) && latencyMs >= 0.0);
            report.CheckTrue("latency." + name + ".finite_tail",
                             std::isfinite(tailMs) && tailMs >= 0.0);
            report.CheckMax("latency." + name + ".latency_ms", latencyMs,
                            maxLatencyMs, "ms");
            report.CheckMax("tail." + name + ".tail_ms", tailMs, maxTailMs, "ms");
        };

        // Build one parallel graph and render a few quanta first: some nodes
        // (Delay's DSP kernels, DynamicsCompressor's pre-delay, HRTF's panner)
        // are created/configured on first process, so querying before a render
        // would report stale/lazy zeros rather than the active baseline.
        auto source = std::make_shared<ConstantSourceNode>(ctx);
        source->offset()->setValue(0.25f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        auto gain = std::make_shared<GainNode>(ctx);
        auto biquad = std::make_shared<BiquadFilterNode>(ctx);
        auto delay = std::make_shared<DelayNode>(ctx, 0.1);
        auto compressor = std::make_shared<DynamicsCompressorNode>(ctx);
        auto stereoPanner = std::make_shared<StereoPannerNode>(ctx);
        auto equalPanner = std::make_shared<PannerNode>(ctx);
        equalPanner->setPanningModel(EQUALPOWER);
        auto convolver = std::make_shared<ConvolverNode>(ctx);
        convolver->setNormalize(false);
        convolver->setImpulse(MakeDecayImpulse(64));
        for (const auto & node : { std::static_pointer_cast<AudioNode>(gain),
                                   std::static_pointer_cast<AudioNode>(biquad),
                                   std::static_pointer_cast<AudioNode>(delay),
                                   std::static_pointer_cast<AudioNode>(compressor),
                                   std::static_pointer_cast<AudioNode>(stereoPanner),
                                   std::static_pointer_cast<AudioNode>(equalPanner),
                                   std::static_pointer_cast<AudioNode>(convolver) })
        {
            Connect(graph, node, source);
            Connect(graph, graph.destination(), node);
            graph.Keep(node);
        }
        graph.Keep(source);
        graph.RenderFrames(4 * kQuantum);

        checkNode("gain", *gain, 0.001, 0.001);
        checkNode("biquad", *biquad, 0.001, 250.0);
        checkNode("delay", *delay, 0.001, 100.0);
        checkNode("dynamicscompressor", *compressor, 6.0, 1.0);
        checkNode("stereopanner", *stereoPanner, 0.001, 0.001);
        checkNode("panner_equalpower", *equalPanner, 0.001, 0.001);
        checkNode("convolver_reported", *convolver, 0.001, 0.001);

        // Processed-node lower bounds prevent vacuous checks from lazy zeros.
        {
            ContextRenderLock lock(&ctx, "perf latency/tail lower bounds");
            report.CheckMin("tail.biquad.tail_ms", static_cast<AudioNode &>(*biquad).tailTime(lock) * 1000.0,
                            200.0, "ms");
            report.CheckMin("tail.delay.tail_ms", static_cast<AudioNode &>(*delay).tailTime(lock) * 1000.0,
                            90.0, "ms");
            report.CheckMin("latency.dynamicscompressor.latency_ms",
                            static_cast<AudioNode &>(*compressor).latencyTime(lock) * 1000.0, 5.5, "ms");
        }

        // HRTF panner query needs a loaded HRTF database and one processed
        // quantum so its lazy HRTFPanner instance exists.
        {
            OfflineGraph hrtfGraph(2);
            report.CheckTrue("latency.hrtf.load",
                             hrtfGraph.ctx().loadHrtfDatabase(LABSOUND_TEST_HRTF_DIR));
            auto hrtfSource = std::make_shared<ConstantSourceNode>(hrtfGraph.ctx());
            hrtfSource->offset()->setValue(0.25f);
            hrtfSource->offset()->resetSmoothedValue();
            hrtfSource->start(0.0f);
            auto panner = std::make_shared<PannerNode>(hrtfGraph.ctx());
            panner->setPanningModel(HRTF);
            panner->setPosition(1.0f, 0.0f, 0.0f);
            Connect(hrtfGraph, panner, hrtfSource);
            Connect(hrtfGraph, hrtfGraph.destination(), panner);
            hrtfGraph.Keep(hrtfSource);
            hrtfGraph.Keep(panner);
            hrtfGraph.RenderFrames(4 * kQuantum);
            ContextRenderLock lock(&hrtfGraph.ctx(), "perf hrtf latency/tail");
            const double latencyMs = panner->latencyTime(lock) * 1000.0;
            const double tailMs = panner->tailTime(lock) * 1000.0;
            report.CheckTrue("latency.hrtf_panner.finite",
                             std::isfinite(latencyMs) && std::isfinite(tailMs) &&
                                 latencyMs >= 0.0 && tailMs >= 0.0);
            report.CheckMin("latency.hrtf_panner.latency_ms", latencyMs, 5.0, "ms");
            report.CheckMax("latency.hrtf_panner.latency_ms", latencyMs, 6.0, "ms");
            report.CheckMin("tail.hrtf_panner.tail_ms", tailMs, 7.0, "ms");
            report.CheckMax("tail.hrtf_panner.tail_ms", tailMs, 10.0, "ms");
        }
    }

    // Empirical impulse latency/tail budgets: 5 ms Delay and Convolver's
    // fixed 8192-frame partition latency.
    {
        // DelayNode(0.005s) -> expected first nonzero at 240 frames (5ms @ 48k).
        {
            OfflineGraph graph(1);
            auto impulseBus = std::make_shared<AudioBus>(1, 1);
            impulseBus->setSampleRate(kRate);
            impulseBus->channel(0)->mutableData()[0] = 1.0f;
            auto source = std::make_shared<SampledAudioNode>(graph.ctx());
            source->setBus(impulseBus);
            source->start(0.0f);
            auto delay = std::make_shared<DelayNode>(graph.ctx(), 0.1);
            delay->delayTime()->setFloat(0.005f);
            Connect(graph, delay, source);
            Connect(graph, graph.destination(), delay);
            graph.Keep(source);
            graph.Keep(delay);
            std::vector<float> captured;
            captured.reserve(768);
            graph.RenderFrames(768, &captured);
            int firstNonZero = -1;
            int lastNonZero = -1;
            for (int i = 0; i < static_cast<int>(captured.size()); ++i)
            {
                if (std::fabs(captured[static_cast<size_t>(i)]) > 1e-6f)
                {
                    if (firstNonZero < 0)
                        firstNonZero = i;
                    lastNonZero = i;
                }
            }
            report.CheckTrue("latency.delay_impulse.detected",
                             firstNonZero >= 0 && lastNonZero >= firstNonZero);
            report.CheckMin("latency.delay_impulse.first_frame", firstNonZero,
                            200.0, "frame");
            report.CheckMax("latency.delay_impulse.first_frame", firstNonZero,
                            241.0, "frame");
            report.CheckMax("latency.delay_impulse.tail_frames",
                            std::max(0, lastNonZero - firstNonZero), 1.0,
                            "frame");
        }

        // Convolver: impulse response, fixed 8192-frame partition latency,
        // exact finite tail after latency + impulse length.
        {
            OfflineGraph graph(1);
            auto impulseBus = std::make_shared<AudioBus>(1, 1);
            impulseBus->setSampleRate(kRate);
            impulseBus->channel(0)->mutableData()[0] = 1.0f;
            auto source = std::make_shared<SampledAudioNode>(graph.ctx());
            source->setBus(impulseBus);
            source->start(0.0f);
            auto convolver = std::make_shared<ConvolverNode>(graph.ctx());
            auto impulse = std::make_shared<AudioBus>(1, 8);
            impulse->setSampleRate(kRate);
            float * h = impulse->channel(0)->mutableData();
            for (int i = 0; i < 8; ++i)
                h[i] = 0.125f;
            convolver->setNormalize(false);
            convolver->setImpulse(impulse);
            Connect(graph, convolver, source);
            Connect(graph, graph.destination(), convolver);
            graph.Keep(source);
            graph.Keep(convolver);
            const int renderFrames = 8320; // 65 * 128
            std::vector<float> captured;
            captured.reserve(renderFrames);
            graph.RenderFrames(renderFrames, &captured);
            int firstNonZero = -1;
            int lastNonZero = -1;
            for (int i = 0; i < static_cast<int>(captured.size()); ++i)
            {
                if (std::fabs(captured[static_cast<size_t>(i)]) > 1e-5f)
                {
                    if (firstNonZero < 0)
                        firstNonZero = i;
                    lastNonZero = i;
                }
            }
            report.CheckTrue("latency.convolver_impulse.detected",
                             firstNonZero >= 0 && lastNonZero >= firstNonZero);
            report.CheckTrue("latency.convolver_impulse.pre_latency_silent",
                             firstNonZero >= 8192);
            report.CheckMax("latency.convolver_impulse.first_frame", firstNonZero,
                            8192.0, "frame");
            report.CheckMax("latency.convolver_impulse.tail_end_frame",
                            lastNonZero, 8192.0 + 8.0 + 2.0, "frame");
        }
    }

    // ---------------------------------------------------------------------
    // Handle/load time and memory footprint of clip + graph workloads.
    // ---------------------------------------------------------------------
    {
        TempDir temp("resource_perf_assets");
        const std::string wavPath = temp.file("perf_10s_stereo.wav");
        const int wavFrames = 480000; // 10 s @ 48 kHz stereo PCM16
        const int wavChannels = 2;
        WritePcm16Wav(wavPath, wavFrames, wavChannels, static_cast<int>(kRate));

        // Warm up decoder/codec initialization before timing/FD baseline.
        {
            auto warm = MakeBusFromFile(wavPath, false);
            report.CheckTrue("load.wav.warmup", warm != nullptr);
        }

        const int fdBaseline = CountOpenFileDescriptors();
        const int loadIterations = 5;
        double totalWavLoad = 0.0;
        double maxWavLoad = 0.0;
        bool wavLoadsOk = true;
        for (int i = 0; i < loadIterations; ++i)
        {
            const double start = NowSeconds();
            auto bus = MakeBusFromFile(wavPath, false);
            const double elapsed = NowSeconds() - start;
            totalWavLoad += elapsed;
            maxWavLoad = std::max(maxWavLoad, elapsed);
            if (!bus || bus->length() != wavFrames ||
                bus->numberOfChannels() != wavChannels ||
                std::lround(bus->sampleRate()) != static_cast<long>(kRate) ||
                !std::isfinite(bus->maxAbsValue()))
                wavLoadsOk = false;
        }
        report.CheckTrue("load.wav.decode_shape", wavLoadsOk);
        const double wavAvgMs = totalWavLoad * 1000.0 / loadIterations;
        report.ReportOnly("load.wav.max_ms", maxWavLoad * 1000.0, "ms");
        report.CheckMax("load.wav.avg_ms", wavAvgMs, 100.0 * scale, "ms");

        // Compressed fixture load time (small checked-in FLAC).
        const std::string flacPath =
            std::string(LABSOUND_TEST_CODEC_DIR) + "/ref_440.flac";
        double totalFlacLoad = 0.0;
        bool flacLoadsOk = true;
        for (int i = 0; i < loadIterations; ++i)
        {
            const double start = NowSeconds();
            auto bus = MakeBusFromFile(flacPath, false);
            totalFlacLoad += NowSeconds() - start;
            if (!bus || bus->length() <= 0 || bus->numberOfChannels() <= 0 ||
                !std::isfinite(bus->maxAbsValue()) || bus->maxAbsValue() <= 1e-4f)
                flacLoadsOk = false;
        }
        report.CheckTrue("load.flac.decode_shape", flacLoadsOk);
        report.CheckMax("load.flac.avg_ms",
                        totalFlacLoad * 1000.0 / loadIterations, 50.0 * scale,
                        "ms");

        const int fdAfterLoads = CountOpenFileDescriptors();
        const int fdDelta = (fdBaseline >= 0 && fdAfterLoads >= 0)
                                ? (fdAfterLoads - fdBaseline)
                                : 0;
        if (fdBaseline >= 0 && fdAfterLoads >= 0)
            report.CheckMax("handles.load_fd_delta", double(fdDelta), 2.0,
                            "fds");
        else
            report.ReportOnly("handles.load_fd_delta", double(fdDelta), "fds");

        // Clip decode memory footprint: hold the decoded 10 s stereo clip and
        // compare current RSS to the pre-load baseline.
        const double clipDataMB =
            double(wavFrames) * double(wavChannels) * sizeof(float) / (1024.0 * 1024.0);
        report.ReportOnly("memory.clip.decoded_data_mb", clipDataMB, "MiB");
        const size_t allocBeforeClip = AllocatedBytes();
        std::shared_ptr<AudioBus> heldClip = MakeBusFromFile(wavPath, false);
        const size_t allocAfterClip = AllocatedBytes();
        report.CheckTrue("memory.clip.loaded",
                         heldClip != nullptr && heldClip->length() == wavFrames &&
                             heldClip->numberOfChannels() == wavChannels);
        const double clipMemoryMB =
            (allocBeforeClip > 0 && allocAfterClip >= allocBeforeClip)
                ? double(allocAfterClip - allocBeforeClip) / (1024.0 * 1024.0)
                : 0.0;
        report.ReportOnly("memory.clip.alloc_delta_mb", clipMemoryMB, "MiB");
#if !defined(LABSOUND_PERF_SANITIZER_BUILD)
        if (allocBeforeClip > 0 && allocAfterClip >= allocBeforeClip)
        {
            report.CheckMin("memory.clip.alloc_delta_mb", clipMemoryMB,
                            clipDataMB * 0.8, "MiB");
            report.CheckMax("memory.clip.alloc_delta_mb", clipMemoryMB,
                            clipDataMB + 12.0, "MiB");
        }
#else
        (void) clipMemoryMB;
#endif
        heldClip.reset();

        // Graph construction time (offline context + representative effects
        // graph) and graph memory footprint.
        const int buildIterations = 8;
        double totalBuild = 0.0;
        for (int i = 0; i < buildIterations; ++i)
        {
            const double start = NowSeconds();
            OfflineGraph graph(2);
            auto osc = std::make_shared<OscillatorNode>(graph.ctx());
            osc->setType(SINE);
            osc->start(0.0f);
            auto comp = std::make_shared<DynamicsCompressorNode>(graph.ctx());
            auto delay = std::make_shared<DelayNode>(graph.ctx(), 0.5);
            delay->delayTime()->setFloat(0.01f);
            auto gain = std::make_shared<GainNode>(graph.ctx());
            auto panner = std::make_shared<StereoPannerNode>(graph.ctx());
            Connect(graph, comp, osc);
            Connect(graph, delay, comp);
            Connect(graph, gain, delay);
            Connect(graph, panner, gain);
            Connect(graph, graph.destination(), panner);
            graph.Keep(osc);
            graph.Keep(comp);
            graph.Keep(delay);
            graph.Keep(gain);
            graph.Keep(panner);
            graph.RenderFrames(16 * kQuantum);
            totalBuild += NowSeconds() - start;
        }
        report.CheckMax("load.graph_build.avg_ms",
                        totalBuild * 1000.0 / buildIterations, 50.0 * scale,
                        "ms");

        const size_t allocBeforeGraph = AllocatedBytes();
        size_t allocAfterGraph = 0;
        {
            OfflineGraph graph(2);
            auto osc = std::make_shared<OscillatorNode>(graph.ctx());
            osc->setType(SINE);
            osc->start(0.0f);
            auto comp = std::make_shared<DynamicsCompressorNode>(graph.ctx());
            auto conv = std::make_shared<ConvolverNode>(graph.ctx());
            conv->setNormalize(false);
            conv->setImpulse(MakeDecayImpulse(2048));
            auto delay = std::make_shared<DelayNode>(graph.ctx(), 1.0);
            delay->delayTime()->setFloat(0.25f);
            auto gain = std::make_shared<GainNode>(graph.ctx());
            auto panner = std::make_shared<StereoPannerNode>(graph.ctx());
            Connect(graph, comp, osc);
            Connect(graph, conv, comp);
            Connect(graph, delay, conv);
            Connect(graph, gain, delay);
            Connect(graph, panner, gain);
            Connect(graph, graph.destination(), panner);
            graph.Keep(osc);
            graph.Keep(comp);
            graph.Keep(conv);
            graph.Keep(delay);
            graph.Keep(gain);
            graph.Keep(panner);
            graph.RenderFrames(128 * kQuantum);
            allocAfterGraph = AllocatedBytes();
        }
        const double graphMemoryMB =
            (allocBeforeGraph > 0 && allocAfterGraph >= allocBeforeGraph)
                ? double(allocAfterGraph - allocBeforeGraph) / (1024.0 * 1024.0)
                : 0.0;
        report.ReportOnly("memory.graph.alloc_delta_mb", graphMemoryMB, "MiB");
#if !defined(LABSOUND_PERF_SANITIZER_BUILD)
        if (allocBeforeGraph > 0 && allocAfterGraph >= allocBeforeGraph)
            report.CheckMax("memory.graph.alloc_delta_mb", graphMemoryMB, 32.0, "MiB");
#else
        (void) graphMemoryMB;
#endif
    }

    report.Emit();

    if (report.failures() == 0)
    {
        std::printf("resources_performance_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "resources_performance_test: %d failure(s)\n",
                 report.failures());
    return 1;
}
