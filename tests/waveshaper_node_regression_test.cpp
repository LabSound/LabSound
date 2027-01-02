// waveshaper_node_regression_test.cpp
//
// Contract and FFT regression coverage for WaveShaperNode:
//  - construction/pin shape, curve-index lookup for finite endpoints/out-of-range
//    values, asynchronous curve copy semantics, no-curve silence, stereo
//    channel-count following, partial-quantum NONE processing, and non-finite
//    input sanitization;
//  - identity-curve sine through NONE/2X/4X oversampling: amplitude/frequency
//    accuracy, low THD, and no spurious FFT alias peaks (the per-block stale
//    UpSampler odd sample previously caused a buzzing periodic artifact);
//  - hard-clip distortion through NONE/2X/4X: bounded finite output, matching
//    fundamental/THD/RMS, and no oversampling spurious alias peaks;
//  - switching oversampling modes mid-stream and concurrent setCurve updates
//    during rendering remain finite and coherent.
#include "support/AudioQuality.h"
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ChannelMergerNode.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/OscillatorNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/core/WaveShaperNode.h"
#include "LabSound/extended/Logging.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr float kRate = 48000.0f;

std::vector<float> MakeRampCurve(int n = 1024)
{
    std::vector<float> curve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
        curve[static_cast<size_t>(i)] = static_cast<float>(i) / static_cast<float>(n - 1);
    return curve;
}

std::vector<float> MakeIdentityCurve(int n = 4097)
{
    std::vector<float> curve(static_cast<size_t>(n));
    const int half = n / 2;
    for (int i = 0; i < n; ++i)
        curve[static_cast<size_t>(i)] = static_cast<float>(i) / static_cast<float>(half) - 1.0f;
    return curve;
}

std::vector<float> MakeHardClipCurve(float limit, int n = 4097)
{
    std::vector<float> curve = MakeIdentityCurve(n);
    for (float & v : curve)
        v = std::max(-limit, std::min(limit, v));
    return curve;
}

std::vector<float> Window8000(const CapturedAudio & audio, int start, int frames)
{
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    const float * data = audio.channelData(0);
    if (!data)
        return out;
    for (int i = 0; i < frames; ++i)
    {
        const int index = start + i;
        if (index >= 0 && index < audio.frames)
            out[static_cast<size_t>(i)] = data[index];
    }
    return out;
}

bool AllFinite(const CapturedAudio & audio)
{
    return AnalyzeAudio(audio).allFinite;
}

class WaveShaperFixture : public NodeTestFixture
{
public:
    enum class SourceKind { Constant, Sine, Stereo };

    explicit WaveShaperFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "WaveShaper"; }

    void createDefaultInputs(AudioNode &) override
    {
        if (sourceKind == SourceKind::Constant)
        {
            source = std::make_shared<ConstantSourceNode>(context());
            source->offset()->setValue(inputValue);
            source->offset()->resetSmoothedValue();
            source->start(0.0f);
            connect(source, nodePtr(), 0, 0);
        }
        else if (sourceKind == SourceKind::Sine)
        {
            oscillator = std::make_shared<OscillatorNode>(context());
            oscillator->setType(SINE);
            oscillator->frequency()->setValue(frequency);
            oscillator->frequency()->resetSmoothedValue();
            oscillator->amplitude()->setValue(amplitude);
            oscillator->amplitude()->resetSmoothedValue();
            oscillator->start(0.0f);
            connect(oscillator, nodePtr(), 0, 0);
        }
        else
        {
            merger = std::make_shared<ChannelMergerNode>(context(), 2);
            merger->setOutputChannelCount(2);
            left = std::make_shared<ConstantSourceNode>(context());
            left->offset()->setValue(leftValue);
            left->offset()->resetSmoothedValue();
            left->start(0.0f);
            right = std::make_shared<ConstantSourceNode>(context());
            right->offset()->setValue(rightValue);
            right->offset()->resetSmoothedValue();
            right->start(0.0f);
            connect(left, merger, 0, 0);
            connect(right, merger, 1, 0);
            connect(merger, nodePtr(), 0, 0);
        }
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & shaper = static_cast<WaveShaperNode &>(node);
        if (setCurve)
        {
            std::vector<float> copy = curve;
            shaper.setCurve(copy);
        }
        shaper.setOversample(oversample);
    }

    void teardownGraph() override
    {
        source.reset();
        oscillator.reset();
        left.reset();
        right.reset();
        merger.reset();
    }

    SourceKind sourceKind = SourceKind::Constant;
    float inputValue = 0.5f;
    float leftValue = 0.5f;
    float rightValue = -0.5f;
    float frequency = 2000.0f;
    float amplitude = 0.8f;
    bool setCurve = true;
    std::vector<float> curve = MakeRampCurve();
    OverSampleType oversample = NONE;
    std::shared_ptr<ConstantSourceNode> source;
    std::shared_ptr<OscillatorNode> oscillator;
    std::shared_ptr<ConstantSourceNode> left;
    std::shared_ptr<ConstantSourceNode> right;
    std::shared_ptr<ChannelMergerNode> merger;
};

class NonFiniteWaveShaperFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "WaveShaper"; }

    void createDefaultInputs(AudioNode &) override
    {
        inputBus = std::make_shared<AudioBus>(1, 4);
        inputBus->setSampleRate(kRate);
        float * data = inputBus->channel(0)->mutableData();
        data[0] = std::numeric_limits<float>::quiet_NaN();
        data[1] = std::numeric_limits<float>::infinity();
        data[2] = -std::numeric_limits<float>::infinity();
        data[3] = 0.5f;
        source = std::make_shared<SampledAudioNode>(context());
        source->setBus(inputBus);
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        curve = MakeIdentityCurve();
        std::vector<float> copy = curve;
        static_cast<WaveShaperNode &>(node).setCurve(copy);
    }

    void teardownGraph() override
    {
        source.reset();
        inputBus.reset();
    }

    std::shared_ptr<AudioBus> inputBus;
    std::shared_ptr<SampledAudioNode> source;
    std::vector<float> curve;
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;
    auto expect = [&](bool condition, const std::string & message) {
        if (!condition)
        {
            ++totalFailures;
            std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        }
        return condition;
    };

    // Construction, pin shape, descriptor, and no-curve silence.
    {
        WaveShaperFixture fixture;
        fixture.setCurve = false;
        expect(fixture.setUp(), "waveshaper no-curve fixture sets up");
        auto * shaper = fixture.nodeAs<WaveShaperNode>();
        expect(shaper != nullptr, "constructed node is WaveShaperNode");
        expect(shaper && std::string(shaper->name()) == "WaveShaper",
               "node name is WaveShaper");
        expect(shaper && shaper->numberOfInputs() == 1,
               "WaveShaper has one input pin");
        expect(shaper && shaper->numberOfOutputs() == 1,
               "WaveShaper exposes one output pin");
        expect(shaper && shaper->output(0) != nullptr &&
                   shaper->output(0)->numberOfChannels() == 1,
               "WaveShaper output exists with initial mono channel");
        expect(WaveShaperNode::desc() && WaveShaperNode::desc()->initialChannelCount == 1,
               "WaveShaper descriptor initialChannelCount is 1");
        fixture.render(256);
        expect(fixture.captured().frames == 256, "no-curve exact frames");
        expect(AllFinite(fixture.captured()), "no-curve finite");
        expect(fixture.capturedSilent(1e-7), "no-curve output is silence");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Curve index mapping for finite endpoints, interior values, and
    // out-of-range saturation.
    {
        const int curveLength = 1024;
        const std::vector<float> ramp = MakeRampCurve(curveLength);
        struct MappingCase
        {
            float input;
            int index;
            const char * label;
        };
        const MappingCase cases[] = {
            { -2.0f, 0, "input -2 saturates to curve start" },
            { -1.0f, 0, "input -1 maps to curve start" },
            { -0.5f, 256, "input -0.5 maps to quarter curve" },
            { 0.0f, 512, "input 0 maps to center curve" },
            { 0.5f, 768, "input 0.5 maps to three-quarter curve" },
            { 1.0f, 1023, "input 1 maps to curve end" },
            { 2.0f, 1023, "input 2 saturates to curve end" },
        };
        for (const MappingCase & c : cases)
        {
            WaveShaperFixture fixture;
            fixture.inputValue = c.input;
            fixture.curve = ramp;
            const std::string label = c.label;
            expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(128);
            expect(fixture.captured().frames == 128, label + " frames");
            expect(AllFinite(fixture.captured()), label + " finite");
            fixture.expectCapturedPeakNear(ramp[static_cast<size_t>(c.index)], 2e-5, 0,
                                           label);
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // setCurve copies the curve snapshot and applies updates asynchronously.
    {
        WaveShaperFixture fixture;
        fixture.inputValue = 0.5f;
        fixture.curve = MakeRampCurve();
        expect(fixture.setUp(), "curve-copy fixture sets up");
        fixture.render(128);
        const float firstExpected = MakeRampCurve()[768];
        fixture.expectCapturedPeakNear(firstExpected, 2e-5, 0,
                                       "initial curve applies first rendered block");

        std::vector<float> nextCurve(1024, -0.25f);
        static_cast<WaveShaperNode &>(*fixture.node()).setCurve(nextCurve);
        // Mutating the caller's vector after setCurve must not affect the node.
        std::fill(nextCurve.begin(), nextCurve.end(), 0.75f);
        fixture.resetCapture();
        fixture.render(128);
        const float firstAfterUpdate = fixture.captured().sample(0, 0);
        expect(std::fabs(double(firstAfterUpdate) - (-0.25)) <= 2e-5 &&
                   std::fabs(double(fixture.capturedPeak(0)) - 0.25) <= 2e-5,
               "setCurve copies input and updates next block (got " +
                   std::to_string(firstAfterUpdate) + ")");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Stereo input follows channel count and processes each channel.
    {
        NodeFixtureConfig stereoConfig;
        stereoConfig.sampleRate = kRate;
        stereoConfig.outputChannels = 2;
        WaveShaperFixture fixture(stereoConfig);
        fixture.sourceKind = WaveShaperFixture::SourceKind::Stereo;
        fixture.leftValue = 0.5f;
        fixture.rightValue = -0.5f;
        fixture.curve = MakeRampCurve();
        expect(fixture.setUp(), "stereo waveshaper fixture sets up");
        fixture.render(256);
        expect(fixture.captured().frames == 256, "stereo waveshaper frames");
        expect(fixture.captured().channelCount() == 2,
               "stereo waveshaper captures two channels");
        expect(AllFinite(fixture.captured()), "stereo waveshaper finite");
        const float expectedLeft = MakeRampCurve()[768];
        const float expectedRight = MakeRampCurve()[256];
        fixture.expectCapturedPeakNear(expectedLeft, 2e-5, 0,
                                       "stereo waveshaper left curve mapping");
        fixture.expectCapturedPeakNear(expectedRight, 2e-5, 1,
                                       "stereo waveshaper right curve mapping");
        auto * shaper = fixture.nodeAs<WaveShaperNode>();
        expect(shaper && shaper->output(0)->numberOfChannels() == 2,
               "waveshaper output channel count follows stereo input");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // NONE mode works with partial render quanta.
    {
        NodeFixtureConfig partialConfig;
        partialConfig.sampleRate = kRate;
        partialConfig.outputChannels = 1;
        partialConfig.renderQuantumFrames = 17;
        WaveShaperFixture fixture(partialConfig);
        fixture.inputValue = 0.25f;
        fixture.curve = MakeRampCurve();
        expect(fixture.setUp(), "partial-quantum waveshaper fixture sets up");
        fixture.render(100);
        expect(fixture.captured().frames == 100, "partial-quantum exact frames");
        expect(AllFinite(fixture.captured()), "partial-quantum finite");
        const float expected = MakeRampCurve()[640]; // index floor(1024*1.25/2)=640
        fixture.expectCapturedPeakNear(expected, 2e-5, 0,
                                       "partial-quantum NONE curve mapping");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Non-finite input samples are sanitized to zero instead of invoking an
    // out-of-range float-to-int curve index.
    {
        NonFiniteWaveShaperFixture fixture;
        expect(fixture.setUp(), "non-finite waveshaper fixture sets up");
        fixture.render(128);
        expect(fixture.captured().frames == 128, "non-finite input frames");
        expect(AllFinite(fixture.captured()), "non-finite input finite output");
        const float * data = fixture.captured().channelData(0);
        expect(data && data[0] == 0.0f && data[1] == 0.0f && data[2] == 0.0f,
               "non-finite inputs map to zero output frames");
        const float expectedHalf = MakeIdentityCurve()[3072]; // input 0.5 on 4097 curve
        expect(data && std::fabs(double(data[3]) - double(expectedHalf)) < 2e-5,
               "finite sample after non-finite inputs maps normally");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Identity-curve FFT contract through all oversampling modes. This is the
    // direct regression for the stale UpSampler odd sample that produced a
    // periodic high-frequency buzzing/spurious spectrum when oversampling.
    {
        const int totalFrames = 12288;
        const int analysisStart = 4096;
        const int analysisFrames = 8192;
        struct ModeCase
        {
            OverSampleType mode;
            const char * name;
            double maxThdPercent;
            double maxAliasDb;
            double maxPeak;
        };
        const ModeCase modes[] = {
            { NONE, "identity NONE", 0.25, -60.0, 0.81 },
            { _2X, "identity 2X", 0.25, -60.0, 0.81 },
            { _4X, "identity 4X", 0.25, -60.0, 0.81 },
        };
        for (const ModeCase & m : modes)
        {
            WaveShaperFixture fixture;
            fixture.sourceKind = WaveShaperFixture::SourceKind::Sine;
            fixture.frequency = 2000.0f;
            fixture.amplitude = 0.8f;
            fixture.curve = MakeIdentityCurve();
            fixture.oversample = m.mode;
            const std::string label = m.name;
            expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(totalFrames);
            expect(fixture.captured().frames == totalFrames, label + " exact frames");
            expect(AllFinite(fixture.captured()), label + " finite");
            expect(fixture.capturedPeak(0) <= m.maxPeak,
                   label + " bounded peak (got " +
                       std::to_string(fixture.capturedPeak(0)) + ")");

            const std::vector<float> window =
                Window8000(fixture.captured(), analysisStart, analysisFrames);
            const ToneMeasurement tone = MeasureTone(window, static_cast<int>(kRate));
            const ThdResult thd =
                MeasureThd(window.data(), analysisFrames, static_cast<int>(kRate),
                           tone.frequencyHz);
            const AliasResult alias =
                MeasureAlias(window.data(), analysisFrames, static_cast<int>(kRate),
                             tone.frequencyHz, 30);
            expect(tone.valid && std::fabs(tone.frequencyHz - 2000.0) <= 1.0,
                   label + " fundamental frequency 2000 Hz (got " +
                       std::to_string(tone.frequencyHz) + ")");
            expect(std::fabs(tone.amplitude - 0.8) <= 0.02,
                   label + " fundamental amplitude ~0.8 (got " +
                       std::to_string(tone.amplitude) + ")");
            expect(thd.valid && thd.thdPercent <= m.maxThdPercent,
                   label + " THD <=" + std::to_string(m.maxThdPercent) +
                       "% (got " + std::to_string(thd.thdPercent) + "%)");
            expect(alias.valid && alias.aliasPeakDbRelative <= m.maxAliasDb,
                   label + " no FFT alias/buzz peak <= " +
                       std::to_string(m.maxAliasDb) + " dB (got " +
                       std::to_string(alias.aliasPeakDbRelative) + " dB at " +
                       std::to_string(alias.worstAliasHz) + " Hz)");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Hard-clip distortion through all oversampling modes: bounded finite
    // output, matching fundamental/THD/RMS, and no spurious oversampling alias
    // peaks (the old stale odd sample generated wideband spurs at -49/-55 dB).
    {
        const int totalFrames = 12288;
        const int analysisStart = 4096;
        const int analysisFrames = 8192;
        struct DistortionCase
        {
            OverSampleType mode;
            const char * name;
            double maxAliasDb;
            double maxPeak;
        };
        const DistortionCase modes[] = {
            { NONE, "distortion NONE", -65.0, 0.36 },
            { _2X, "distortion 2X", -65.0, 0.36 },
            { _4X, "distortion 4X", -65.0, 0.36 },
        };
        for (const DistortionCase & m : modes)
        {
            WaveShaperFixture fixture;
            fixture.sourceKind = WaveShaperFixture::SourceKind::Sine;
            fixture.frequency = 2000.0f;
            fixture.amplitude = 0.8f;
            fixture.curve = MakeHardClipCurve(0.35f);
            fixture.oversample = m.mode;
            const std::string label = m.name;
            expect(fixture.setUp(), label + " fixture sets up");
            fixture.render(totalFrames);
            expect(fixture.captured().frames == totalFrames, label + " exact frames");
            expect(AllFinite(fixture.captured()), label + " finite");
            expect(fixture.capturedPeak(0) <= m.maxPeak,
                   label + " bounded peak (got " +
                       std::to_string(fixture.capturedPeak(0)) + ")");

            const std::vector<float> window =
                Window8000(fixture.captured(), analysisStart, analysisFrames);
            const ToneMeasurement tone = MeasureTone(window, static_cast<int>(kRate));
            const ThdResult thd =
                MeasureThd(window.data(), analysisFrames, static_cast<int>(kRate),
                           tone.frequencyHz);
            const AliasResult alias =
                MeasureAlias(window.data(), analysisFrames, static_cast<int>(kRate),
                             tone.frequencyHz, 30);
            double sumSq = 0.0;
            for (float v : window)
                sumSq += double(v) * double(v);
            const double rms = std::sqrt(sumSq / double(analysisFrames));
            expect(tone.valid && std::fabs(tone.frequencyHz - 2000.0) <= 1.0,
                   label + " fundamental 2000 Hz (got " +
                       std::to_string(tone.frequencyHz) + ")");
            expect(thd.valid && thd.thdPercent > 20.0 && thd.thdPercent < 32.0,
                   label + " hard-clip THD in expected range (got " +
                       std::to_string(thd.thdPercent) + "%)");
            expect(std::fabs(rms - 0.315) <= 0.015,
                   label + " RMS matches hard-clip level (got " +
                       std::to_string(rms) + ")");
            expect(alias.valid && alias.aliasPeakDbRelative <= m.maxAliasDb,
                   label + " no FFT spurious alias peak <= " +
                       std::to_string(m.maxAliasDb) + " dB (got " +
                       std::to_string(alias.aliasPeakDbRelative) + " dB at " +
                       std::to_string(alias.worstAliasHz) + " Hz)");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Switching oversampling modes mid-stream remains finite and clean.
    {
        WaveShaperFixture fixture;
        fixture.sourceKind = WaveShaperFixture::SourceKind::Sine;
        fixture.frequency = 2000.0f;
        fixture.amplitude = 0.8f;
        fixture.curve = MakeIdentityCurve();
        fixture.oversample = NONE;
        expect(fixture.setUp(), "mode-switch fixture sets up");
        fixture.render(4096);
        auto * shaper = fixture.nodeAs<WaveShaperNode>();
        shaper->setOversample(_2X);
        fixture.render(4096);
        shaper->setOversample(_4X);
        fixture.render(8192);
        expect(fixture.captured().frames == 16384, "mode-switch exact frames");
        expect(AllFinite(fixture.captured()), "mode-switch finite");
        const std::vector<float> window =
            Window8000(fixture.captured(), 16384 - 8192, 8192);
        const ToneMeasurement tone = MeasureTone(window, static_cast<int>(kRate));
        const ThdResult thd =
            MeasureThd(window.data(), 8192, static_cast<int>(kRate), tone.frequencyHz);
        const AliasResult alias =
            MeasureAlias(window.data(), 8192, static_cast<int>(kRate),
                         tone.frequencyHz, 30);
        expect(tone.valid && std::fabs(tone.frequencyHz - 2000.0) <= 1.0,
               "mode-switch final 4X frequency stable");
        expect(thd.valid && thd.thdPercent <= 0.25,
               "mode-switch final 4X THD clean (got " +
                   std::to_string(thd.thdPercent) + "%)");
        expect(alias.valid && alias.aliasPeakDbRelative <= -60.0,
               "mode-switch final 4X no alias/buzz peak (got " +
                   std::to_string(alias.aliasPeakDbRelative) + " dB)");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Concurrent curve updates from the control thread during rendering stay
    // finite and do not race (exercised under TSan in the sanitizer suite).
    {
        NodeFixtureConfig config;
        config.sampleRate = kRate;
        config.outputChannels = 1;
        config.renderQuantumFrames = 128;
        WaveShaperFixture fixture(config);
        fixture.sourceKind = WaveShaperFixture::SourceKind::Constant;
        fixture.inputValue = 0.25f;
        fixture.curve = MakeRampCurve();
        expect(fixture.setUp(), "concurrent setCurve fixture sets up");
        auto shaper = fixture.nodePtr();
        auto dest = fixture.destination();
        std::atomic<bool> renderOk { true };
        std::thread renderThread([&]() {
            AudioBus bus(1, 128);
            bus.setSampleRate(kRate);
            SamplingInfo info {};
            info.sampling_rate = kRate;
            for (int q = 0; q < 256; ++q)
            {
                bus.zero();
                info.current_sample_frame = static_cast<uint64_t>(q + 1) * 128;
                info.current_time =
                    static_cast<double>(info.current_sample_frame) /
                    static_cast<double>(kRate);
                const auto now = std::chrono::high_resolution_clock::now();
                info.epoch[0] = now;
                info.epoch[1] = now;
                dest->render(nullptr, nullptr, &bus, 128, info);
                const float * data = bus.channel(0)->data();
                for (int i = 0; i < 128; ++i)
                {
                    if (!std::isfinite(data[i]))
                        renderOk.store(false, std::memory_order_relaxed);
                }
            }
        });
        for (int k = 0; k < 128; ++k)
        {
            std::vector<float> curve(1024, static_cast<float>((k % 7) - 3) * 0.1f);
            static_cast<WaveShaperNode &>(*shaper).setCurve(curve);
            std::this_thread::yield();
        }
        renderThread.join();
        expect(renderOk.load(), "concurrent setCurve rendering remains finite");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("waveshaper_node_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "waveshaper_node_regression_test: %d failure(s)\n", totalFailures);
    return 1;
}
