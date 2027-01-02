// realtime_callback_audit_test.cpp
//
// Deterministic, headless audit of the realtime callback/transport path:
//  - AudioDevice_Null start/stop/suspend/resume, destination reset, offline
//    transport accounting, and offline event dispatch;
//  - AudioDevice_Mockaudio start/stop/isRunning, interleaved clipped output,
//    buffer-full/WAV write, and suspend/resume behavior;
//  - a test callback device implementing bounded 128-frame quantum splitting,
//    transport frame/time accounting, peak/clipping/under-run stats, and
//    arbitrary callback sizes with output guard canaries;
//  - realtime control-vs-render concurrency (queued connects/disconnects,
//    update-thread event dispatch, automatic pull add/remove, suspend/resume)
//    exercised with a dedicated callback thread;
//  - steady-state C++ allocation audit on the callback path via global
//    operator new/delete instrumentation (test-local, release-build path).
//
// Hardware audio devices are intentionally not opened here; required manual
// per-platform device smoke evidence is documented in
// tests/manual/REALTIME_DEVICE_SMOKE.md and tests/README.md.

#include "support/FixtureTemp.h"
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/backends/AudioDevice_MockAudio.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/DelayNode.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/StereoPannerNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/Logging.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

using namespace lab;
using namespace lab::testing;

// ---------------------------------------------------------------------------
// Test-local global allocation instrumentation.
// Only allocations on a thread while t_auditAllocations is true are counted.
// C allocations (AudioArray's calloc/free) are intentionally documented as
// outside this C++ operator new/delete audit.
// ---------------------------------------------------------------------------
namespace
{
std::atomic<uint64_t> g_auditedAllocations { 0 };
thread_local bool t_auditAllocations = false;

void * CountedAllocate(size_t bytes)
{
    if (t_auditAllocations)
        g_auditedAllocations.fetch_add(1, std::memory_order_relaxed);
    void * p = std::malloc(bytes ? bytes : 1);
    if (!p)
        throw std::bad_alloc();
    return p;
}

void * CountedAlignedAllocate(size_t bytes, size_t alignment)
{
    if (t_auditAllocations)
        g_auditedAllocations.fetch_add(1, std::memory_order_relaxed);
    if (alignment < sizeof(void *))
        alignment = sizeof(void *);
    const size_t total = (bytes ? bytes : 1) + alignment + sizeof(void *);
    void * raw = std::malloc(total);
    if (!raw)
        throw std::bad_alloc();
    const uintptr_t base = reinterpret_cast<uintptr_t>(raw) + sizeof(void *);
    const uintptr_t aligned = (base + alignment - 1) & ~(alignment - 1);
    reinterpret_cast<void **>(aligned)[-1] = raw;
    return reinterpret_cast<void *>(aligned);
}

void CountedAlignedFree(void * ptr) noexcept
{
    if (!ptr)
        return;
    void * raw = reinterpret_cast<void **>(ptr)[-1];
    std::free(raw);
}

struct AllocationAuditScope
{
    AllocationAuditScope() { t_auditAllocations = true; }
    ~AllocationAuditScope() { t_auditAllocations = false; }
};
} // namespace

void * operator new(std::size_t size) { return CountedAllocate(size); }
void * operator new[](std::size_t size) { return CountedAllocate(size); }
void * operator new(std::size_t size, const std::nothrow_t &) noexcept
{
    try
    {
        return CountedAllocate(size);
    }
    catch (...)
    {
        return nullptr;
    }
}
void * operator new[](std::size_t size, const std::nothrow_t &) noexcept
{
    try
    {
        return CountedAllocate(size);
    }
    catch (...)
    {
        return nullptr;
    }
}
void * operator new(std::size_t size, std::align_val_t alignment)
{
    return CountedAlignedAllocate(size, static_cast<size_t>(alignment));
}
void * operator new[](std::size_t size, std::align_val_t alignment)
{
    return CountedAlignedAllocate(size, static_cast<size_t>(alignment));
}
void operator delete(void * ptr) noexcept { std::free(ptr); }
void operator delete[](void * ptr) noexcept { std::free(ptr); }
void operator delete(void * ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void * ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void * ptr, std::align_val_t) noexcept { CountedAlignedFree(ptr); }
void operator delete[](void * ptr, std::align_val_t) noexcept { CountedAlignedFree(ptr); }
void operator delete(void * ptr, std::size_t, std::align_val_t) noexcept { CountedAlignedFree(ptr); }
void operator delete[](void * ptr, std::size_t, std::align_val_t) noexcept { CountedAlignedFree(ptr); }
void operator delete(void *, const std::nothrow_t &) noexcept {}
void operator delete[](void *, const std::nothrow_t &) noexcept {}
void operator delete(void *, std::align_val_t, const std::nothrow_t &) noexcept {}
void operator delete[](void *, std::align_val_t, const std::nothrow_t &) noexcept {}

namespace
{

constexpr int kQuantum = AudioNode::ProcessingSizeInFrames;

class Checks
{
public:
    bool expect(bool condition, const std::string & message)
    {
        if (condition)
            return true;
        ++_failures;
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        return false;
    }

    int failures() const { return _failures; }

private:
    int _failures = 0;
};

bool Near(double actual, double expected, double tolerance)
{
    return std::isfinite(actual) && std::fabs(actual - expected) <= tolerance;
}

// ---------------------------------------------------------------------------
// Test callback device: models a backend realtime callback with 128-frame
// quantum splitting/remainder buffering, transport sampling info, clipping,
// and deterministic stats. All callback-path storage is preallocated.
// ---------------------------------------------------------------------------
class AuditDevice : public AudioDevice
{
public:
    struct CallbackStats
    {
        uint64_t callbacks = 0;
        uint64_t requestedFrames = 0;
        uint64_t renderedFrames = 0;
        uint64_t renderedQuanta = 0;
        uint64_t stoppedCallbacks = 0;
        uint64_t underrunCallbacks = 0;
        uint64_t zeroFilledFrames = 0;
        uint64_t clippedSamples = 0;
        uint64_t nonFiniteSamples = 0;
        double peak = 0.0;
    };

    explicit AuditDevice(const AudioStreamConfig & outputConfig)
        : AudioDevice(AudioStreamConfig {}, outputConfig)
        , _rate(outputConfig.desired_samplerate > 0.0f ? outputConfig.desired_samplerate : 48000.0f)
        , _channels(static_cast<int>(outputConfig.desired_channels > 0 ? outputConfig.desired_channels : 1))
        , _renderBus(_channels, kQuantum, true)
    {
        _renderBus.setSampleRate(_rate);
        _samplingInfo.sampling_rate = _rate;
        const auto now = std::chrono::high_resolution_clock::now();
        _samplingInfo.epoch[0] = now;
        _samplingInfo.epoch[1] = now;
    }

    void start() override
    {
        _running.store(true, std::memory_order_release);
        _startCalls.fetch_add(1, std::memory_order_relaxed);
    }

    void stop() override
    {
        _running.store(false, std::memory_order_release);
        _stopCalls.fetch_add(1, std::memory_order_relaxed);
    }

    bool isRunning() const override
    {
        return _running.load(std::memory_order_acquire);
    }

    void backendReinitialize() override
    {
        _reinitCalls.fetch_add(1, std::memory_order_relaxed);
        stop();
    }

    int render(int numberOfFrames, void * outputBuffer, void * inputBuffer) override
    {
        (void) inputBuffer;
        float * out = static_cast<float *>(outputBuffer);
        if (!out || numberOfFrames <= 0)
            return 0;

        std::memset(out, 0, sizeof(float) * static_cast<size_t>(numberOfFrames) *
                                 static_cast<size_t>(_channels));
        _stats.callbacks += 1;
        _stats.requestedFrames += static_cast<uint64_t>(numberOfFrames);
        _callbackCount.fetch_add(1, std::memory_order_release);

        if (!_running.load(std::memory_order_acquire))
        {
            _stats.stoppedCallbacks += 1;
            return 0;
        }

        if (!_destinationNode)
        {
            _stats.underrunCallbacks += 1;
            _stats.zeroFilledFrames += static_cast<uint64_t>(numberOfFrames);
            return 0;
        }

        int remaining = numberOfFrames;
        int outFrame = 0;
        while (remaining > 0)
        {
            if (_remainder > 0)
            {
                const int samples = std::min(_remainder, remaining);
                const int sourceOffset = kQuantum - _remainder;
                for (int i = 0; i < samples; ++i)
                {
                    for (int c = 0; c < _channels; ++c)
                    {
                        const float * channel = _renderBus.channel(c)->data();
                        float value = channel ? channel[sourceOffset + i] : 0.0f;
                        if (!std::isfinite(value))
                        {
                            _stats.nonFiniteSamples += 1;
                            value = 0.0f;
                        }
                        const double magnitude = std::fabs(static_cast<double>(value));
                        if (magnitude > _stats.peak)
                            _stats.peak = magnitude;
                        if (magnitude > 1.0)
                            _stats.clippedSamples += 1;
                        if (value > 1.0f)
                            value = 1.0f;
                        else if (value < -1.0f)
                            value = -1.0f;
                        out[static_cast<size_t>(outFrame) * _channels + c] = value;
                    }
                    ++outFrame;
                }
                _remainder -= samples;
                remaining -= samples;
                _stats.renderedFrames += static_cast<uint64_t>(samples);
            }
            else
            {
                // Exact end-of-quantum transport accounting.
                _samplingInfo.sampling_rate = _rate;
                _samplingInfo.current_sample_frame += static_cast<uint64_t>(kQuantum);
                _samplingInfo.current_time =
                    _samplingInfo.current_sample_frame / static_cast<double>(_rate);
                const int index = static_cast<int>(_samplingInfo.current_sample_frame & 1);
                _samplingInfo.epoch[index] = std::chrono::high_resolution_clock::now();

                _renderBus.zero();
                _destinationNode->render(sourceProvider(), nullptr, &_renderBus, kQuantum,
                                         _samplingInfo);
                _remainder = kQuantum;
                _stats.renderedQuanta += 1;
            }
        }

        const double lastLeft = out[static_cast<size_t>(outFrame - 1) * _channels];
        _lastLeftSample.store(lastLeft, std::memory_order_relaxed);
        return numberOfFrames;
    }

    CallbackStats stats() const { return _stats; }
    void resetStats()
    {
        _stats = CallbackStats {};
        _lastLeftSample.store(0.0, std::memory_order_relaxed);
    }
    SamplingInfo transport() const { return _samplingInfo; }
    int pendingRemainder() const { return _remainder; }
    int channels() const { return _channels; }
    float rate() const { return _rate; }

    uint64_t callbackCount() const
    {
        return _callbackCount.load(std::memory_order_acquire);
    }
    double lastLeftSample() const
    {
        return _lastLeftSample.load(std::memory_order_relaxed);
    }
    uint64_t startCalls() const { return _startCalls.load(std::memory_order_relaxed); }
    uint64_t stopCalls() const { return _stopCalls.load(std::memory_order_relaxed); }
    uint64_t reinitCalls() const { return _reinitCalls.load(std::memory_order_relaxed); }

private:
    float _rate = 48000.0f;
    int _channels = 1;
    AudioBus _renderBus;
    SamplingInfo _samplingInfo {};
    int _remainder = 0;
    CallbackStats _stats;
    std::atomic<bool> _running { false };
    std::atomic<uint64_t> _startCalls { 0 };
    std::atomic<uint64_t> _stopCalls { 0 };
    std::atomic<uint64_t> _reinitCalls { 0 };
    std::atomic<uint64_t> _callbackCount { 0 };
    std::atomic<double> _lastLeftSample { 0.0 };
};

AudioStreamConfig OutputConfig(uint32_t channels, float rate)
{
    AudioStreamConfig config {};
    config.device_index = 0;
    config.desired_channels = channels;
    config.desired_samplerate = rate;
    return config;
}

struct RealtimeSession
{
    std::shared_ptr<AudioContext> context;
    std::shared_ptr<AuditDevice> device;
    std::shared_ptr<AudioDestinationNode> destination;

    void close()
    {
        if (context)
            context->close();
        if (device)
            device->setDestinationNode(nullptr);
        destination.reset();
        device.reset();
        context.reset();
    }
};

RealtimeSession MakeRealtimeSession(uint32_t channels, float rate, bool autoDispatch)
{
    RealtimeSession session;
    session.context = std::make_shared<AudioContext>(false, autoDispatch);
    session.device = std::make_shared<AuditDevice>(OutputConfig(channels, rate));
    session.destination =
        std::make_shared<AudioDestinationNode>(*session.context, session.device);
    session.device->setDestinationNode(session.destination);
    session.context->setDestinationNode(session.destination);
    return session;
}

struct OfflineNullSession
{
    std::shared_ptr<AudioContext> context;
    std::shared_ptr<AudioDevice_Null> device;
    std::shared_ptr<AudioDestinationNode> destination;

    void close()
    {
        if (context)
            context->close();
        destination.reset();
        device.reset();
        context.reset();
    }
};

OfflineNullSession MakeOfflineNullSession(uint32_t channels, float rate, bool autoDispatch)
{
    OfflineNullSession session;
    session.context = std::make_shared<AudioContext>(true, autoDispatch);
    session.device = std::make_shared<AudioDevice_Null>(AudioStreamConfig {},
                                                         OutputConfig(channels, rate));
    session.destination =
        std::make_shared<AudioDestinationNode>(*session.context, session.device);
    session.context->setDestinationNode(session.destination);
    session.context->startOfflineRendering();
    return session;
}

void TestNullAndOfflineTransport(Checks & check)
{
    constexpr float rate = 48000.0f;
    OfflineNullSession session = MakeOfflineNullSession(2, rate, true);
    check.expect(session.device->isRunning(), "NullDevice is running after startOfflineRendering");

    // NullDevice base render is a no-op returning zero frames rendered.
    std::vector<float> sentinel(256, 7.0f);
    const int nullRendered = session.device->render(128, sentinel.data(), nullptr);
    check.expect(nullRendered == 0, "AudioDevice_Null::render reports 0 frames");
    check.expect(sentinel[0] == 7.0f && sentinel[255] == 7.0f,
                 "AudioDevice_Null::render does not write output");

    // Offline event dispatch runs on update() every rendered quantum.
    std::atomic<int> eventsRun { 0 };
    std::function<void()> event = [&eventsRun]() { eventsRun.fetch_add(1); };
    session.context->enqueueEvent(event);
    std::function<void()> event2 = [&eventsRun]() { eventsRun.fetch_add(1); };
    session.context->enqueueEvent(event2);

    // Offline graph: constant source -> destination, rendered via offlineRender.
    AudioStreamConfig inConfig {};
    auto source = std::make_shared<ConstantSourceNode>(*session.context);
    source->offset()->setValue(0.25f);
    source->offset()->resetSmoothedValue();
    source->start(0.0f);
    session.context->connect(session.destination, source);

    auto bus = std::make_unique<AudioBus>(2, kQuantum);
    bus->setSampleRate(rate);
    for (int i = 0; i < 3; ++i)
    {
        bus->zero();
        session.destination->offlineRender(bus.get(), kQuantum);
        check.expect(bus->channel(0)->data()[0] == 0.25f &&
                         bus->channel(1)->data()[0] == 0.25f,
                     "offline render produces graph output through NullDevice destination");
    }
    check.expect(eventsRun.load() == 2,
                 "offline update() dispatches queued events on each render call");

    const SamplingInfo info = session.destination->getSamplingInfo();
    check.expect(info.current_sample_frame == 3u * kQuantum,
                 "offline sampling frame equals rendered quanta * 128");
    check.expect(Near(info.current_time, 3.0 * kQuantum / rate, 1e-9),
                 "offline sampling time equals frame / rate");
    check.expect(std::fabs(info.sampling_rate - rate) < 1e-6f,
                 "offline sampling rate matches configuration");
    check.expect(session.context->currentSampleFrame() == 3u * kQuantum,
                 "context currentSampleFrame matches sampling snapshot");
    check.expect(Near(session.context->currentTime(), 3.0 * kQuantum / rate, 1e-9),
                 "context currentTime matches sampling snapshot");
    check.expect(std::fabs(session.context->sampleRate() - rate) < 1e-6f,
                 "context sampleRate matches configuration");
    const double predicted = session.context->predictedCurrentTime();
    check.expect(std::isfinite(predicted) &&
                     predicted >= session.context->currentTime() - 1e-6,
                 "predictedCurrentTime is finite and at/after currentTime");

    // NullDevice transport suspend/resume/reset/reinitialize semantics.
    session.context->suspend();
    check.expect(!session.device->isRunning(), "suspend stops NullDevice");
    session.context->suspend();
    check.expect(!session.device->isRunning(), "repeated suspend keeps NullDevice stopped");
    session.context->resume();
    check.expect(session.device->isRunning(), "resume starts NullDevice");
    session.context->resume();
    check.expect(session.device->isRunning(), "repeated resume keeps NullDevice running");

    {
        ContextRenderLock lock(session.context.get(), "test destination reset");
        session.destination->reset(lock);
    }
    check.expect(session.device->isRunning(),
                 "destination reset stops then restarts NullDevice");

    session.device->backendReinitialize();
    check.expect(!session.device->isRunning(), "backendReinitialize stops NullDevice");
    session.device->start();
    check.expect(session.device->isRunning(), "NullDevice can restart after reinitialize");

    // Documented offline limitation: suspend stops the device but the offline
    // driver does not consult device transport; explicit offlineRender still
    // advances transport time. Verify the documented behavior.
    session.context->suspend();
    const uint64_t frameBefore = session.context->currentSampleFrame();
    bus->zero();
    session.destination->offlineRender(bus.get(), kQuantum);
    check.expect(session.context->currentSampleFrame() == frameBefore + kQuantum,
                 "offline render advances transport even while NullDevice suspended (documented)");

    // close() stops the device and detaches; current-time queries remain safe.
    session.context->close();
    check.expect(!session.device->isRunning(), "close stops NullDevice");
    check.expect(session.context->currentTime() == 0.0 &&
                     session.context->currentSampleFrame() == 0 &&
                     session.context->sampleRate() == 0.0f &&
                     session.context->predictedCurrentTime() == 0.0,
                 "timing queries return zero after close with no destination");

    source.reset();
    session.close();

    // Calling suspend/resume/startOfflineRendering with no destination is safe.
    {
        AudioContext offlineNoDest(true, false);
        offlineNoDest.suspend();
        offlineNoDest.resume();
        offlineNoDest.startOfflineRendering();
        offlineNoDest.close();
        AudioContext realtimeNoDest(false, false);
        realtimeNoDest.suspend();
        realtimeNoDest.resume();
    }
}

void TestMockAudioBackend(Checks & check)
{
    constexpr float rate = 48000.0f;
    TempDir temp("realtime_mock_audio");
    const std::string wavPath = temp.file("mock_capture.wav");

    AudioStreamConfig inputConfig {};
    AudioStreamConfig outputConfig = OutputConfig(2, rate);
    // Small capture buffer: 3 full 128-frame quanta before buffer-full.
    auto device = std::make_shared<AudioDevice_Mockaudio>(outputConfig, inputConfig, 384, wavPath);
    auto context = std::make_shared<AudioContext>(false, false);
    auto destination = std::make_shared<AudioDestinationNode>(*context, device);
    device->setDestinationNode(destination);
    context->setDestinationNode(destination);
    check.expect(device->isRunning(), "MockAudio reports running after context start");

    auto source = std::make_shared<ConstantSourceNode>(*context);
    source->offset()->setValue(0.5f);
    source->offset()->resetSmoothedValue();
    source->start(0.0f);
    auto gain = std::make_shared<GainNode>(*context);
    gain->gain()->setValue(5.0f);
    gain->gain()->resetSmoothedValue();
    context->connect(gain, source);
    context->connect(destination, gain);

    std::vector<float> out(128 * 2, 0.0f);
    const int rendered = device->render(128, out.data(), nullptr);
    check.expect(rendered == 128, "MockAudio renders requested frames");
    check.expect(Near(out[0], 1.0, 1e-6) && Near(out[1], 1.0, 1e-6) &&
                     Near(out[254], 1.0, 1e-6) && Near(out[255], 1.0, 1e-6),
                 "MockAudio clips interleaved stereo output to [-1,1]");
    check.expect(device->isRunning(), "MockAudio keeps running while capture buffer has room");

    // suspend -> stop -> render is rejected; resume -> start -> render works.
    context->suspend();
    check.expect(!device->isRunning(), "MockAudio suspend stops device");
    std::vector<float> stoppedOut(128 * 2, 9.0f);
    check.expect(device->render(128, stoppedOut.data(), nullptr) == 0,
                 "MockAudio render while stopped returns 0");
    check.expect(stoppedOut[0] == 9.0f, "MockAudio render while stopped leaves output untouched");
    context->resume();
    check.expect(device->isRunning(), "MockAudio resume restarts device");
    out.assign(128 * 2, 0.0f);
    check.expect(device->render(128, out.data(), nullptr) == 128,
                 "MockAudio renders after resume");

    // Run until the capture buffer is full (writes a WAV from the callback).
    for (int i = 0; i < 8 && !device->isBufferFull(); ++i)
    {
        out.assign(128 * 2, 0.0f);
        device->render(128, out.data(), nullptr);
    }
    check.expect(device->isBufferFull(), "MockAudio reports buffer full after capacity");
    check.expect(!device->isRunning(), "MockAudio isRunning is false when capture buffer full");
    out.assign(128 * 2, 3.0f);
    check.expect(device->render(128, out.data(), nullptr) == 0,
                 "MockAudio render after buffer full returns 0");
    check.expect(out[0] == 3.0f, "MockAudio render after buffer full leaves output untouched");
    check.expect(device->isBufferFull(), "MockAudio stays buffer-full after rejected render");

    // Buffer-full writeToWavFile runs inside render (documented callback-path
    // file I/O); verify the capture file was written.
    std::FILE * fp = std::fopen(wavPath.c_str(), "rb");
    check.expect(fp != nullptr, "MockAudio wrote capture WAV file on buffer full");
    if (fp)
    {
        std::fseek(fp, 0, SEEK_END);
        const long size = std::ftell(fp);
        std::fclose(fp);
        check.expect(size > 44, "MockAudio capture WAV is non-empty");
    }

    context->close();
    device->setDestinationNode(nullptr);
    source.reset();
    gain.reset();
    destination.reset();
    device.reset();
    context.reset();
}

void TestCallbackBoundedProcessingAndStats(Checks & check)
{
    constexpr float rate = 48000.0f;
    RealtimeSession session = MakeRealtimeSession(2, rate, false);
    check.expect(session.device->isRunning(), "realtime device is running after setDestinationNode");
    check.expect(session.device->startCalls() >= 1, "realtime device start() invoked by context");

    auto source = std::make_shared<ConstantSourceNode>(*session.context);
    source->offset()->setValue(0.25f);
    source->offset()->resetSmoothedValue();
    source->start(0.0f);
    session.context->connect(session.destination, source);

    // First callback resolves the queued connect and produces graph audio.
    std::vector<float> first(256, 0.0f);
    check.expect(session.device->render(128, first.data(), nullptr) == 128,
                 "realtime callback renders 128 frames");
    check.expect(Near(first[0], 0.25, 1e-4) && Near(first[255], 0.25, 1e-4),
                 "realtime callback resolves pending connect and renders graph output");
    session.device->resetStats();

    // Arbitrary callback sizes with guard canaries around the interleaved output.
    const int sizes[] = { 1, 17, 64, 127, 128, 129, 255, 1000 };
    const uint64_t frameBeforeSequence = session.context->currentSampleFrame();
    uint64_t totalFrames = 0;
    std::vector<float> guarded(1000 * 2 + 16, 123.25f);
    float * out = guarded.data() + 8;
    for (int frames : sizes)
    {
        const uint64_t quantaBefore = session.device->stats().renderedQuanta;
        std::fill(guarded.begin(), guarded.end(), 123.25f);
        const int rendered = session.device->render(frames, out, nullptr);
        check.expect(rendered == frames,
                     "callback renders requested frame count " + std::to_string(frames));
        const uint64_t quantaDelta = session.device->stats().renderedQuanta - quantaBefore;
        const uint64_t maxQuanta = static_cast<uint64_t>((frames + 127) / 128 + 1);
        check.expect(quantaDelta <= maxQuanta,
                     "callback processing bounded by ~ceil(frames/128) quanta for " +
                         std::to_string(frames));
        bool canariesOk = true;
        for (int i = 0; i < 8; ++i)
        {
            if (guarded[static_cast<size_t>(i)] != 123.25f ||
                guarded[static_cast<size_t>(8 + frames * 2 + i)] != 123.25f)
                canariesOk = false;
        }
        check.expect(canariesOk, "callback writes exactly within requested output range");
        bool valuesOk = true;
        for (int i = 0; i < frames * 2; ++i)
        {
            if (!std::isfinite(out[i]) || !Near(out[i], 0.25, 1e-4))
                valuesOk = false;
        }
        check.expect(valuesOk, "callback output finite/bounded/continuous across splits");
        totalFrames += static_cast<uint64_t>(frames);
    }

    const AuditDevice::CallbackStats stats = session.device->stats();
    check.expect(stats.callbacks == sizeof(sizes) / sizeof(sizes[0]),
                 "callback count matches render invocations");
    check.expect(stats.requestedFrames == totalFrames && stats.renderedFrames == totalFrames,
                 "callback requested/rendered frame counters match");
    check.expect(stats.underrunCallbacks == 0 && stats.stoppedCallbacks == 0,
                 "healthy callbacks report no underrun/stopped counts");
    check.expect(stats.nonFiniteSamples == 0 && stats.clippedSamples == 0,
                 "constant 0.25 signal has no non-finite/clipped samples");
    check.expect(Near(stats.peak, 0.25, 1e-5), "callback peak statistic matches signal");
    check.expect(session.device->pendingRemainder() ==
                     static_cast<int>((128 - (totalFrames % 128)) % 128),
                 "remainder buffer tracks rendered fractional quantum");

    const uint64_t expectedFrame =
        frameBeforeSequence + ((totalFrames + 127) / 128) * kQuantum;
    const SamplingInfo transport = session.device->transport();
    check.expect(transport.current_sample_frame == expectedFrame,
                 "realtime transport frame advances by exact rendered quanta");
    check.expect(Near(transport.current_time, transport.current_sample_frame / rate, 1e-9),
                 "realtime transport time tracks frame/rate");
    check.expect(session.context->currentSampleFrame() == transport.current_sample_frame,
                 "destination sampling snapshot matches callback transport");
    check.expect(Near(session.context->currentTime(), transport.current_time, 1e-9),
                 "context currentTime matches callback transport");
    check.expect(std::fabs(session.context->sampleRate() - rate) < 1e-6f,
                 "context sampleRate matches callback rate");

    // Suspend/resume transport contract: no frame advance while stopped.
    const uint64_t frameBeforeSuspend = session.context->currentSampleFrame();
    session.context->suspend();
    check.expect(!session.device->isRunning(), "realtime suspend stops callback device");
    const uint64_t stoppedBefore = session.device->stats().stoppedCallbacks;
    std::vector<float> late(256, 0.0f);
    check.expect(session.device->render(128, late.data(), nullptr) == 0,
                 "callback rejected while suspended");
    check.expect(session.device->stats().stoppedCallbacks == stoppedBefore + 1,
                 "suspended callback increments stopped-callback statistic");
    check.expect(session.context->currentSampleFrame() == frameBeforeSuspend,
                 "transport frame does not advance while suspended");
    check.expect(late[0] == 0.0f && late[255] == 0.0f,
                 "rejected callback zero-fills output");
    session.context->resume();
    check.expect(session.device->isRunning(), "realtime resume restarts callback device");
    std::vector<float> resumed(256, 0.0f);
    check.expect(session.device->render(128, resumed.data(), nullptr) == 128,
                 "callback renders after resume");
    check.expect(session.context->currentSampleFrame() ==
                     frameBeforeSuspend + kQuantum,
                 "transport resumes from exact prior frame count");

    // close() stops the device and null timing queries remain safe.
    session.context->close();
    check.expect(!session.device->isRunning(), "close stops realtime device");
    check.expect(session.context->currentTime() == 0.0 &&
                     session.context->currentSampleFrame() == 0 &&
                     session.context->sampleRate() == 0.0f,
                 "realtime timing queries return zero after close");
    source.reset();
    session.close();

    // Standalone callback device: underrun and peak/clipping statistics.
    {
        auto standalone = std::make_shared<AuditDevice>(OutputConfig(2, rate));
        standalone->start();
        std::vector<float> underrunOut(64 * 2, 5.0f);
        check.expect(standalone->render(64, underrunOut.data(), nullptr) == 0,
                     "callback without destination reports underrun");
        const AuditDevice::CallbackStats s = standalone->stats();
        check.expect(s.underrunCallbacks == 1 && s.zeroFilledFrames == 64 &&
                         s.renderedFrames == 0,
                     "underrun statistic counts zero-filled frames");
        bool zeroed = true;
        for (float v : underrunOut)
            if (v != 0.0f)
                zeroed = false;
        check.expect(zeroed, "underrun callback zero-fills output buffer");
        standalone->stop();
        std::vector<float> stoppedOut(64 * 2, 5.0f);
        check.expect(standalone->render(64, stoppedOut.data(), nullptr) == 0,
                     "stopped standalone callback rejected");
        check.expect(standalone->stats().stoppedCallbacks == 1 &&
                         standalone->stats().underrunCallbacks == 1,
                     "stopped callback separated from underrun statistic");
        standalone->backendReinitialize();
        check.expect(standalone->reinitCalls() == 1 && !standalone->isRunning(),
                     "backendReinitialize counted and leaves device stopped");
    }

    // Clipping/peak statistics on a hot graph (constant 0.8 * gain 3.0 = 2.4).
    {
        RealtimeSession hot = MakeRealtimeSession(2, rate, false);
        auto source = std::make_shared<ConstantSourceNode>(*hot.context);
        source->offset()->setValue(0.8f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        auto gain = std::make_shared<GainNode>(*hot.context);
        gain->gain()->setValue(3.0f);
        gain->gain()->resetSmoothedValue();
        hot.context->connect(gain, source);
        hot.context->connect(hot.destination, gain);
        std::vector<float> warm(128 * 2, 0.0f);
        hot.device->render(128, warm.data(), nullptr);
        hot.device->resetStats();
        std::vector<float> hotOut(256 * 2, 0.0f);
        check.expect(hot.device->render(256, hotOut.data(), nullptr) == 256,
                     "hot graph callback renders 256 frames");
        const AuditDevice::CallbackStats s = hot.device->stats();
        check.expect(Near(s.peak, 2.4, 1e-3),
                     "callback peak statistic reports pre-clip peak 2.4");
        check.expect(s.clippedSamples == 256u * 2u,
                     "clipped sample statistic counts every clipped channel sample");
        check.expect(s.nonFiniteSamples == 0,
                     "hot graph callback has no non-finite samples");
        bool allClippedToUnit = true;
        for (float v : hotOut)
            if (v != 1.0f)
                allClippedToUnit = false;
        check.expect(allClippedToUnit, "clipped callback output is hard-limited to +1.0");
        source.reset();
        gain.reset();
        hot.close();
    }
}

void TestConcurrentControlRenderContract(Checks & check)
{
    constexpr float rate = 48000.0f;
    RealtimeSession session = MakeRealtimeSession(2, rate, true);
    check.expect(session.device->isRunning(), "concurrent session device running");

    auto s1 = std::make_shared<ConstantSourceNode>(*session.context);
    s1->offset()->setValue(0.25f);
    s1->offset()->resetSmoothedValue();
    s1->start(0.0f);
    auto s2 = std::make_shared<ConstantSourceNode>(*session.context);
    s2->offset()->setValue(0.5f);
    s2->offset()->resetSmoothedValue();
    s2->start(0.0f);
    auto autoNode = std::make_shared<OscillatorNode>(*session.context);
    autoNode->setType(SINE);
    autoNode->frequency()->setValue(440.0f);
    autoNode->frequency()->resetSmoothedValue();
    autoNode->amplitude()->setValue(0.1f);
    autoNode->amplitude()->resetSmoothedValue();
    autoNode->start(0.0f);

    std::atomic<uint64_t> target { 0 };
    std::atomic<uint64_t> completed { 0 };
    std::atomic<bool> stopThread { false };

    std::thread callbackThread([&]() {
        float out[128 * 2];
        while (!stopThread.load(std::memory_order_acquire))
        {
            const uint64_t done = completed.load(std::memory_order_relaxed);
            if (done < target.load(std::memory_order_acquire))
            {
                session.device->render(128, out, nullptr);
                completed.store(done + 1, std::memory_order_release);
            }
            else
            {
                std::this_thread::yield();
            }
        }
    });
    const std::thread::id callbackThreadId = callbackThread.get_id();
    const std::thread::id controlThreadId = std::this_thread::get_id();

    auto WaitUntil = [](auto predicate, int timeoutMs = 5000) {
        const auto start = std::chrono::steady_clock::now();
        while (!predicate())
        {
            if (std::chrono::steady_clock::now() - start >
                std::chrono::milliseconds(timeoutMs))
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    };
    auto WaitFor = [&](const std::atomic<uint64_t> & counter, uint64_t wanted) {
        return WaitUntil([&]() {
            return counter.load(std::memory_order_acquire) >= wanted;
        });
    };
    auto AdvanceCallbacks = [&](uint64_t n) {
        target.fetch_add(n, std::memory_order_release);
        return WaitFor(completed, target.load(std::memory_order_acquire));
    };

    check.expect(AdvanceCallbacks(4), "callback thread executes initial silence callbacks");
    check.expect(Near(session.device->lastLeftSample(), 0.0, 1e-6),
                 "empty realtime graph renders silence");

    // Queue s1 connection from control while callback thread runs.
    session.context->connect(session.destination, s1);
    check.expect(AdvanceCallbacks(8), "callbacks execute after queued connect");
    check.expect(Near(session.device->lastLeftSample(), 0.25, 1e-4),
                 "queued connect applied on callback thread");

    // Events must dispatch on the context update thread, never on the audio
    // callback thread or the control thread.
    std::atomic<int> eventsRun { 0 };
    std::atomic<bool> eventOnCallbackThread { false };
    std::atomic<bool> eventOnControlThread { false };
    for (int i = 0; i < 64; ++i)
    {
        std::function<void()> ev = [&]() {
            eventsRun.fetch_add(1, std::memory_order_relaxed);
            if (std::this_thread::get_id() == callbackThreadId)
                eventOnCallbackThread.store(true);
            if (std::this_thread::get_id() == controlThreadId)
                eventOnControlThread.store(true);
        };
        session.context->enqueueEvent(ev);
    }

    // Concurrently queue s2 connect, events are being dispatched by the update
    // thread, and callbacks are rendering.
    session.context->connect(session.destination, s2);
    check.expect(AdvanceCallbacks(100), "callbacks execute during concurrent event dispatch");
    const bool eventsWait = WaitUntil([&]() { return eventsRun.load() == 64; });
    check.expect(eventsWait && eventsRun.load() == 64,
                 "all 64 queued events dispatched");
    check.expect(!eventOnCallbackThread.load(),
                 "events do not execute on the render callback thread");
    check.expect(!eventOnControlThread.load(),
                 "events do not execute on the control thread");
    check.expect(Near(session.device->lastLeftSample(), 0.75, 1e-4),
                 "sources sum after concurrent queued connect (0.25 + 0.5)");

    // Automatic pull node add/remove races with callback pre/post render list updates.
    for (int i = 0; i < 12; ++i)
    {
        session.context->addAutomaticPullNode(autoNode);
        session.context->removeAutomaticPullNode(autoNode);
    }
    session.context->addAutomaticPullNode(autoNode);
    check.expect(AdvanceCallbacks(24), "callbacks execute with automatic pull node added");
    check.expect(Near(session.device->lastLeftSample(), 0.75, 1e-4),
                 "unconnected automatic pull node does not alter destination mix");
    session.context->removeAutomaticPullNode(autoNode);
    check.expect(AdvanceCallbacks(8), "callbacks execute after automatic pull removal");

    // Queued disconnect applies with the realtime fade/requeue path.
    session.context->disconnect(session.destination, s1);
    check.expect(AdvanceCallbacks(100), "callbacks execute during queued disconnect");
    check.expect(Near(session.device->lastLeftSample(), 0.5, 1e-4),
                 "disconnecting s1 leaves only s2 (0.5)");
    session.context->disconnect(session.destination, s2);
    check.expect(AdvanceCallbacks(100), "callbacks execute after second disconnect");
    check.expect(Near(session.device->lastLeftSample(), 0.0, 1e-4),
                 "disconnecting all sources returns graph to silence");

    stopThread.store(true, std::memory_order_release);
    callbackThread.join();

    const AuditDevice::CallbackStats stats = session.device->stats();
    check.expect(stats.callbacks == completed.load(),
                 "callback thread executed exactly the requested callback count");
    check.expect(stats.underrunCallbacks == 0 && stats.stoppedCallbacks == 0,
                 "concurrent healthy callback path has no underruns/stops");
    check.expect(stats.nonFiniteSamples == 0, "concurrent path output remains finite");

    session.context->close();
    session.device->setDestinationNode(nullptr);
    s1.reset();
    s2.reset();
    autoNode.reset();
    session.destination.reset();
    session.device.reset();
    session.context.reset();
}

void TestCallbackAllocationAudit(Checks & check)
{
    constexpr float rate = 48000.0f;

    // Self-test the test-local allocation counter.
    {
        g_auditedAllocations.store(0, std::memory_order_relaxed);
        std::string sink;
        {
            AllocationAuditScope scope;
            sink.assign(128, 'x');
        }
        check.expect(g_auditedAllocations.load() > 0,
                     "allocation audit instrumentation counts C++ heap allocation");
        check.expect(sink.size() == 128, "allocation audit self-test string retained");
    }

    RealtimeSession session = MakeRealtimeSession(2, rate, false);

    // Representative steady-state graph: oscillator -> biquad -> gain ->
    // stereo panner -> destination.
    auto osc = std::make_shared<OscillatorNode>(*session.context);
    osc->setType(SINE);
    osc->frequency()->setValue(440.0f);
    osc->frequency()->resetSmoothedValue();
    osc->amplitude()->setValue(0.4f);
    osc->amplitude()->resetSmoothedValue();
    osc->start(0.0f);

    auto filter = std::make_shared<BiquadFilterNode>(*session.context);
    filter->setType(LOWPASS);
    filter->frequency()->setValue(1200.0f);
    filter->frequency()->resetSmoothedValue();
    filter->q()->setValue(1.5f);
    filter->q()->resetSmoothedValue();

    auto gain = std::make_shared<GainNode>(*session.context);
    gain->gain()->setValue(0.5f);
    gain->gain()->resetSmoothedValue();

    auto panner = std::make_shared<StereoPannerNode>(*session.context);
    panner->pan()->setValue(0.2f);
    panner->pan()->resetSmoothedValue();

    session.context->connect(filter, osc);
    session.context->connect(gain, filter);
    session.context->connect(panner, gain);
    session.context->connect(session.destination, panner);

    std::vector<float> out(128 * 2, 0.0f);

    // Warm-up: resolves queue allocations, lazy processor setup, and first-use
    // smoothing/timeline state.
    for (int i = 0; i < 32; ++i)
    {
        out.assign(128 * 2, 0.0f);
        session.device->render(128, out.data(), nullptr);
    }
    check.expect(session.device->stats().nonFiniteSamples == 0 &&
                     session.device->stats().peak > 1e-3,
                 "audited steady-state graph is audible and finite during warm-up");

    g_auditedAllocations.store(0, std::memory_order_relaxed);
    {
        AllocationAuditScope scope;
        for (int i = 0; i < 16; ++i)
        {
            session.device->render(128, out.data(), nullptr);
        }
    }
    const uint64_t allocations = g_auditedAllocations.load(std::memory_order_relaxed);
    check.expect(allocations == 0,
                 "steady-state callback path performs zero C++ heap allocations (got " +
                     std::to_string(allocations) + ")");

    // Documented runtime graph-edit caveat: queued connection/disconnection
    // processing is not allocation-free. Verify the path still works and record
    // that it can allocate on the callback thread.
    auto extra = std::make_shared<ConstantSourceNode>(*session.context);
    extra->offset()->setValue(0.1f);
    extra->offset()->resetSmoothedValue();
    extra->start(0.0f);
    session.context->connect(session.destination, extra);
    out.assign(128 * 2, 0.0f);
    session.device->render(128, out.data(), nullptr);
    check.expect(session.device->stats().nonFiniteSamples == 0,
                 "runtime graph edit renders finite output");

    // Disconnect fade exercises the requeued pending connection path.
    session.context->disconnect(session.destination, extra);
    for (int i = 0; i < 96; ++i)
    {
        out.assign(128 * 2, 0.0f);
        session.device->render(128, out.data(), nullptr);
    }
    check.expect(session.device->stats().nonFiniteSamples == 0,
                 "runtime disconnect fade renders finite output");

    osc.reset();
    filter.reset();
    gain.reset();
    panner.reset();
    extra.reset();
    session.close();
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    Checks check;

    TestNullAndOfflineTransport(check);
    TestMockAudioBackend(check);
    TestCallbackBoundedProcessingAndStats(check);
    TestConcurrentControlRenderContract(check);
    TestCallbackAllocationAudit(check);

    if (check.failures() == 0)
    {
        std::printf("realtime_callback_audit_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "realtime_callback_audit_test: %d failure(s)\n", check.failures());
    return 1;
}
