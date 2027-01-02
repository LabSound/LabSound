// NodeTestFixture.cpp
//
// Implementation of the shared offline node test fixture.

#include "support/NodeTestFixture.h"

#include "LabSound/core/AudioChannel.h"
#include "LabSound/extended/AudioFileReader.h"
#include "LabSound/extended/Registry.h"

#include "libnyquist/Encoders.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <utility>

namespace lab
{
namespace testing
{

namespace
{
std::string Prefixed(const std::string & label, const std::string & message)
{
    return label.empty() ? message : label + ": " + message;
}
} // namespace

AudioMetrics AnalyzeAudio(const CapturedAudio & audio, int channel)
{
    AudioMetrics metrics;
    metrics.frames = audio.frames;
    metrics.channels = audio.channelCount();
    metrics.sampleRate = audio.sampleRate;
    if (audio.empty())
        return metrics;

    int firstChannel = 0;
    int lastChannel = audio.channelCount();
    if (channel >= 0)
    {
        if (channel >= audio.channelCount())
            return metrics;
        firstChannel = channel;
        lastChannel = channel + 1;
    }

    double peak = 0.0;
    double sumSquares = 0.0;
    int64_t finiteSamples = 0;
    for (int c = firstChannel; c < lastChannel; ++c)
    {
        const std::vector<float> & data = audio.channels[static_cast<size_t>(c)];
        for (int i = 0; i < audio.frames; ++i)
        {
            const float value = data[static_cast<size_t>(i)];
            if (std::isnan(value))
            {
                metrics.hasNaN = true;
                metrics.allFinite = false;
                continue;
            }
            if (std::isinf(value))
            {
                metrics.hasInf = true;
                metrics.allFinite = false;
                continue;
            }
            const double magnitude = std::fabs(static_cast<double>(value));
            if (magnitude > peak)
                peak = magnitude;
            sumSquares += static_cast<double>(value) * static_cast<double>(value);
            ++finiteSamples;
        }
    }
    metrics.peak = peak;
    metrics.rms = finiteSamples > 0
                      ? std::sqrt(sumSquares / static_cast<double>(finiteSamples))
                      : 0.0;
    return metrics;
}

NodeTestFixture::NodeTestFixture(const NodeFixtureConfig & config)
    : _config(config)
{
    if (_config.sampleRate <= 0.0f)
        _config.sampleRate = 48000.0f;
    if (_config.outputChannels <= 0)
        _config.outputChannels = 1;
    if (_config.renderQuantumFrames <= 0 ||
        _config.renderQuantumFrames > AudioNode::ProcessingSizeInFrames)
        _config.renderQuantumFrames = AudioNode::ProcessingSizeInFrames;
    resetCapture();
}

NodeTestFixture::~NodeTestFixture()
{
    // Do not call the virtual teardown hook here: subclass members have
    // already been destroyed by the time this base destructor runs. Shared
    // ownership releases the graph safely.
    _node.reset();
    if (_context)
        _context->close();
    _renderBus.reset();
    _destination.reset();
    _context.reset();
}

bool NodeTestFixture::setUp()
{
    if (_context)
        return _node != nullptr;

    _error.clear();
    resetCapture();
    _sampleFrame = 0;

    AudioStreamConfig inputConfig {};
    AudioStreamConfig outputConfig {};
    outputConfig.device_index = 0;
    outputConfig.desired_channels = static_cast<uint32_t>(_config.outputChannels);
    outputConfig.desired_samplerate = _config.sampleRate;

    auto ctx = std::make_shared<AudioContext>(true, false);
    auto dest = std::make_shared<AudioDestinationNode>(
        *ctx, std::make_unique<AudioDevice_Null>(inputConfig, outputConfig));
    ctx->setDestinationNode(dest);
    ctx->startOfflineRendering();

    _context = std::move(ctx);
    _destination = std::move(dest);
    _renderBus = std::make_shared<AudioBus>(
        _config.outputChannels, AudioNode::ProcessingSizeInFrames);
    _renderBus->setSampleRate(_config.sampleRate);

    try
    {
        buildGraph();
    }
    catch (const std::exception & e)
    {
        _error = std::string("buildGraph() threw: ") + e.what();
        _node.reset();
    }
    catch (...)
    {
        _error = "buildGraph() threw an unknown exception";
        _node.reset();
    }

    if (!_node && _error.empty())
        _error = "node under test was not created";
    return _node != nullptr;
}

void NodeTestFixture::tearDown()
{
    teardownGraph();

    _node.reset();
    if (_context)
        _context->close();
    _renderBus.reset();
    _destination.reset();
    _context.reset();

    resetCapture();
}

bool NodeTestFixture::restart()
{
    tearDown();
    return setUp();
}

bool NodeTestFixture::connect(std::shared_ptr<AudioNode> source,
                              std::shared_ptr<AudioNode> destination,
                              int destIndex,
                              int srcIndex)
{
    if (!_context)
    {
        setError("connect() called before setUp()");
        return false;
    }
    if (!source || !destination)
    {
        setError("connect() received a null node");
        return false;
    }
    try
    {
        _context->connect(destination, source, destIndex, srcIndex);
        return true;
    }
    catch (const std::exception & e)
    {
        setError(std::string("connect() failed: ") + e.what());
        return false;
    }
    catch (...)
    {
        setError("connect() failed with an unknown exception");
        return false;
    }
}

bool NodeTestFixture::connectToDestination(std::shared_ptr<AudioNode> source,
                                           int destIndex,
                                           int srcIndex)
{
    if (!_destination)
    {
        setError("connectToDestination() called before setUp()");
        return false;
    }
    return connect(std::move(source), _destination, destIndex, srcIndex);
}

bool NodeTestFixture::disconnect(std::shared_ptr<AudioNode> destination,
                                 std::shared_ptr<AudioNode> source,
                                 int destIndex,
                                 int srcIndex)
{
    if (!_context)
    {
        setError("disconnect() called before setUp()");
        return false;
    }
    if (!destination && !source)
    {
        setError("disconnect() requires a destination or source node");
        return false;
    }
    try
    {
        _context->disconnect(destination, source, destIndex, srcIndex);
        return true;
    }
    catch (const std::exception & e)
    {
        setError(std::string("disconnect() failed: ") + e.what());
        return false;
    }
    catch (...)
    {
        setError("disconnect() failed with an unknown exception");
        return false;
    }
}

std::shared_ptr<AudioParam> NodeTestFixture::findParam(const char * name, AudioNode * target) const
{
    if (!target)
        target = _node.get();
    if (!target || !name)
        return nullptr;
    return target->param(name);
}

std::shared_ptr<AudioSetting> NodeTestFixture::findSetting(const char * name, AudioNode * target) const
{
    if (!target)
        target = _node.get();
    if (!target || !name)
        return nullptr;
    return target->setting(name);
}

bool NodeTestFixture::setParam(const char * name, float value, bool snap, AudioNode * target)
{
    auto p = findParam(name, target);
    if (!p)
    {
        _error = std::string("parameter not found: ") + (name ? name : "(null)");
        return false;
    }
    if (!std::isfinite(value))
    {
        _error = std::string("non-finite parameter value for: ") + (name ? name : "(null)");
        return false;
    }
    p->setValue(value);
    if (snap)
        p->resetSmoothedValue();
    return true;
}

bool NodeTestFixture::setSettingBool(const char * name, bool value, AudioNode * target)
{
    auto s = findSetting(name, target);
    if (!s)
    {
        _error = std::string("setting not found: ") + (name ? name : "(null)");
        return false;
    }
    s->setBool(value);
    return true;
}

bool NodeTestFixture::setSettingFloat(const char * name, float value, AudioNode * target)
{
    auto s = findSetting(name, target);
    if (!s)
    {
        _error = std::string("setting not found: ") + (name ? name : "(null)");
        return false;
    }
    s->setFloat(value);
    return true;
}

bool NodeTestFixture::setSettingUint(const char * name, uint32_t value, AudioNode * target)
{
    auto s = findSetting(name, target);
    if (!s)
    {
        _error = std::string("setting not found: ") + (name ? name : "(null)");
        return false;
    }
    if (s->type() == SettingType::Enum && s->enums())
    {
        int count = 0;
        while (s->enums()[count] != nullptr)
            ++count;
        if (value >= static_cast<uint32_t>(count))
        {
            _error = std::string("enum index out of range for setting: ") + (name ? name : "(null)");
            return false;
        }
    }
    s->setUint32(value);
    return true;
}

bool NodeTestFixture::setSettingEnum(const char * name, int value, AudioNode * target)
{
    auto s = findSetting(name, target);
    if (!s)
    {
        _error = std::string("setting not found: ") + (name ? name : "(null)");
        return false;
    }
    if (s->type() != SettingType::Enum)
    {
        _error = std::string("setting is not an enum: ") + (name ? name : "(null)");
        return false;
    }
    if (value < 0)
    {
        _error = std::string("invalid enum value for setting: ") + (name ? name : "(null)");
        return false;
    }
    if (s->enums())
    {
        int count = 0;
        while (s->enums()[count] != nullptr)
            ++count;
        if (value >= count)
        {
            _error = std::string("enum index out of range for setting: ") + (name ? name : "(null)");
            return false;
        }
    }
    s->setEnumeration(value);
    return true;
}

bool NodeTestFixture::setSettingEnum(const char * name, const char * value, AudioNode * target)
{
    auto s = findSetting(name, target);
    if (!s)
    {
        _error = std::string("setting not found: ") + (name ? name : "(null)");
        return false;
    }
    const int enumValue = s->enumFromName(value);
    if (enumValue < 0)
    {
        _error = std::string("unknown enum value '") + (value ? value : "(null)") +
                 "' for setting '" + (name ? name : "(null)") + "'";
        return false;
    }
    s->setEnumeration(enumValue);
    return true;
}

void NodeTestFixture::render(int frames)
{
    if (!_context || !_destination || !_renderBus)
    {
        setError("render() called before setUp()");
        return;
    }
    if (frames <= 0)
        return;

    const int outputChannels = _config.outputChannels;
    if (_captured.sampleRate == 0)
        _captured.sampleRate = static_cast<int>(std::lround(_config.sampleRate));
    if (static_cast<int>(_captured.channels.size()) != outputChannels)
    {
        _captured.channels.assign(static_cast<size_t>(outputChannels), std::vector<float>());
        _captured.frames = 0;
    }
    for (auto & channel : _captured.channels)
        channel.reserve(channel.size() + static_cast<size_t>(frames));

    const int quantum = _config.renderQuantumFrames;
    int remaining = frames;
    while (remaining > 0)
    {
        const int step = std::min(remaining, quantum);
        _renderBus->zero();

        // Drive AudioDestinationNode::render directly (rather than
        // offlineRender, which hardcodes a 128-frame quantum) so tests can
        // select a smaller processing quantum. The destination's sampling
        // info is advanced to the end of this step after rendering; during
        // the pull, nodes see the sampling info for the start of the step
        // (matching offlineRender's convention).
        SamplingInfo info = _destination->getSamplingInfo();
        info.sampling_rate = _config.sampleRate;
        info.current_sample_frame = _sampleFrame + static_cast<uint64_t>(step);
        info.current_time = static_cast<double>(info.current_sample_frame) /
                            static_cast<double>(_config.sampleRate);
        const auto now = std::chrono::high_resolution_clock::now();
        info.epoch[0] = now;
        info.epoch[1] = now;

        _destination->render(nullptr, nullptr, _renderBus.get(), step, info);
        _sampleFrame += static_cast<uint64_t>(step);

        for (int c = 0; c < outputChannels; ++c)
        {
            const AudioChannel * busChannel = _renderBus->channel(c);
            const float * src = busChannel ? busChannel->data() : nullptr;
            auto & dst = _captured.channels[static_cast<size_t>(c)];
            if (src)
                dst.insert(dst.end(), src, src + step);
            else
                dst.insert(dst.end(), static_cast<size_t>(step), 0.0f);
        }
        remaining -= step;
    }

    if (!_captured.channels.empty())
        _captured.frames = static_cast<int>(_captured.channels[0].size());
}

void NodeTestFixture::resetCapture()
{
    _captured.channels.clear();
    _captured.frames = 0;
    _captured.sampleRate = static_cast<int>(std::lround(_config.sampleRate));
}

bool NodeTestFixture::expect(bool condition, const std::string & message)
{
    if (condition)
        return true;
    _failures.push_back(message);
    std::fprintf(stderr, "FAIL: %s\n", message.c_str());
    return false;
}

AudioMetrics NodeTestFixture::capturedMetrics(int channel) const
{
    return AnalyzeAudio(_captured, channel);
}

double NodeTestFixture::capturedRms(int channel) const
{
    return capturedMetrics(channel).rms;
}

double NodeTestFixture::capturedPeak(int channel) const
{
    return capturedMetrics(channel).peak;
}

bool NodeTestFixture::capturedFinite() const
{
    return capturedMetrics().allFinite;
}

bool NodeTestFixture::capturedSilent(double peakThreshold) const
{
    const AudioMetrics m = capturedMetrics();
    return m.allFinite && m.peak <= peakThreshold;
}

bool NodeTestFixture::capturedAudible(double peakThreshold) const
{
    const AudioMetrics m = capturedMetrics();
    return m.allFinite && m.peak > peakThreshold;
}

std::unique_ptr<AudioBus> NodeTestFixture::captureAsBus() const
{
    if (_captured.empty() || _captured.channelCount() <= 0)
        return nullptr;
    std::unique_ptr<AudioBus> bus(
        new AudioBus(_captured.channelCount(), _captured.frames));
    bus->setSampleRate(static_cast<float>(_captured.sampleRate));
    for (int c = 0; c < _captured.channelCount(); ++c)
    {
        const std::vector<float> & src = _captured.channels[static_cast<size_t>(c)];
        float * dst = bus->channel(c)->mutableData();
        std::copy(src.begin(), src.end(), dst);
    }
    return bus;
}

AudioDiffMetrics NodeTestFixture::diffAgainst(const AudioBufferDesc & reference,
                                              double sampleTolerance,
                                              int fftSize) const
{
    std::vector<const float *> channelPointers;
    channelPointers.reserve(_captured.channels.size());
    for (const auto & channel : _captured.channels)
        channelPointers.push_back(channel.empty() ? nullptr : channel.data());

    AudioBufferDesc test;
    test.channels = channelPointers.empty() ? nullptr : channelPointers.data();
    test.channelCount = _captured.channelCount();
    test.frames = _captured.frames;
    test.sampleRate = _captured.sampleRate;
    return DiffAudioBuffers(reference, test, sampleTolerance, fftSize);
}

AudioDiffMetrics NodeTestFixture::diffAgainst(const AudioBus & reference,
                                              double sampleTolerance,
                                              int fftSize) const
{
    std::vector<const float *> referencePointers;
    referencePointers.reserve(static_cast<size_t>(reference.numberOfChannels()));
    for (int c = 0; c < reference.numberOfChannels(); ++c)
        referencePointers.push_back(reference.channel(c)->data());

    AudioBufferDesc ref;
    ref.channels = referencePointers.empty() ? nullptr : referencePointers.data();
    ref.channelCount = reference.numberOfChannels();
    ref.frames = reference.length();
    ref.sampleRate = static_cast<int>(std::lround(static_cast<double>(reference.sampleRate())));
    return diffAgainst(ref, sampleTolerance, fftSize);
}

ReferenceComparison NodeTestFixture::compareCapturedToReference(const AudioBus & reference,
                                                                 double tolerance,
                                                                 int capturedOffset) const
{
    ReferenceComparison result;
    result.tolerance = tolerance;
    if (reference.numberOfChannels() <= 0 || reference.length() <= 0)
    {
        result.error = "reference bus is empty";
        return result;
    }
    if (_captured.frames <= 0 || _captured.channelCount() <= 0)
    {
        result.error = "captured audio is empty";
        return result;
    }
    if (_captured.channelCount() != reference.numberOfChannels())
    {
        result.error = "channel mismatch: captured=" +
                       std::to_string(_captured.channelCount()) +
                       " reference=" + std::to_string(reference.numberOfChannels());
        return result;
    }
    if (capturedOffset < 0 || capturedOffset + reference.length() > _captured.frames)
    {
        result.error = "captured frame range [" + std::to_string(capturedOffset) + ", " +
                       std::to_string(capturedOffset + reference.length()) +
                       ") exceeds captured frames=" + std::to_string(_captured.frames);
        return result;
    }

    result.formatMatch = true;
    result.comparedFrames = reference.length();
    result.comparedChannels = reference.numberOfChannels();
    double sumSquares = 0.0;
    for (int c = 0; c < reference.numberOfChannels(); ++c)
    {
        const float * captured = _captured.channelData(c);
        const float * expected = reference.channel(c)->data();
        if (!captured || !expected)
        {
            result.formatMatch = false;
            result.error = "null channel data during reference comparison";
            return result;
        }
        for (int i = 0; i < reference.length(); ++i)
        {
            const double diff = double(captured[capturedOffset + i]) - double(expected[i]);
            const double magnitude = std::fabs(diff);
            result.maxAbsError = std::max(result.maxAbsError, magnitude);
            sumSquares += magnitude * magnitude;
        }
    }
    const double count = double(result.comparedFrames) * double(result.comparedChannels);
    result.rmsError = count > 0.0 ? std::sqrt(sumSquares / count) : 0.0;
    result.passed = std::isfinite(result.maxAbsError) &&
                    result.maxAbsError <= tolerance;
    if (!result.passed)
    {
        result.error = "maxAbsError=" + std::to_string(result.maxAbsError) +
                       " rmsError=" + std::to_string(result.rmsError) +
                       " tolerance=" + std::to_string(tolerance);
    }
    return result;
}

ReferenceComparison NodeTestFixture::compareCapturedToReference(const ReferenceExport & reference,
                                                                 double tolerance,
                                                                 int capturedOffset) const
{
    std::string error;
    std::unique_ptr<AudioBus> bus = CreateReferenceAudioBus(reference, error);
    if (!bus)
    {
        ReferenceComparison result;
        result.tolerance = tolerance;
        result.error = error.empty() ? "could not create reference bus" : error;
        return result;
    }
    return compareCapturedToReference(*bus, tolerance, capturedOffset);
}

bool NodeTestFixture::expectCapturedMatchesReference(const AudioBus & reference,
                                                     double tolerance,
                                                     const std::string & label,
                                                     int capturedOffset)
{
    const ReferenceComparison comparison =
        compareCapturedToReference(reference, tolerance, capturedOffset);
    const std::string prefix = label.empty() ? std::string("reference match") : label;
    return expect(comparison.passed,
                  prefix + (comparison.passed ? "" : ": " + comparison.error));
}

bool NodeTestFixture::expectCapturedMatchesReference(const ReferenceExport & reference,
                                                     double tolerance,
                                                     const std::string & label,
                                                     int capturedOffset)
{
    const ReferenceComparison comparison =
        compareCapturedToReference(reference, tolerance, capturedOffset);
    const std::string prefix = label.empty() ? std::string("reference match") : label;
    return expect(comparison.passed,
                  prefix + (comparison.passed ? "" : ": " + comparison.error));
}

bool NodeTestFixture::expectCapturedMatchesSamples(const std::vector<float> & expected,
                                                   double tolerance,
                                                   const std::string & label,
                                                   int channel,
                                                   int capturedOffset)
{
    const std::string prefix = label.empty() ? std::string("sample reference match") : label;
    if (channel < 0 || channel >= _captured.channelCount())
    {
        return expect(false, prefix + ": invalid captured channel " +
                                 std::to_string(channel));
    }
    const float * data = _captured.channelData(channel);
    if (capturedOffset < 0 || !data ||
        capturedOffset + static_cast<int>(expected.size()) > _captured.frames)
    {
        return expect(false, prefix + ": captured frame range exceeds captured audio");
    }
    double maxAbsError = 0.0;
    double sumSquares = 0.0;
    for (size_t i = 0; i < expected.size(); ++i)
    {
        const double diff = double(data[capturedOffset + static_cast<int>(i)]) -
                            double(expected[i]);
        const double magnitude = std::fabs(diff);
        maxAbsError = std::max(maxAbsError, magnitude);
        sumSquares += magnitude * magnitude;
    }
    const double rmsError =
        expected.empty() ? 0.0 : std::sqrt(sumSquares / double(expected.size()));
    const bool passed = std::isfinite(maxAbsError) && maxAbsError <= tolerance;
    return expect(passed,
                  prefix + (passed ? "" : ": maxAbsError=" +
                                           std::to_string(maxAbsError) +
                                           " rmsError=" + std::to_string(rmsError) +
                                           " tolerance=" + std::to_string(tolerance)));
}

bool NodeTestFixture::writeCapturedWav(const std::string & path, bool mixToMono) const
{
    if (path.empty() || _captured.empty() || _captured.channelCount() <= 0)
        return false;

    const int inChannels = _captured.channelCount();
    const int frames = _captured.frames;
    const bool mono = mixToMono && inChannels > 1;
    const int outChannels = mono ? 1 : inChannels;

    nqr::AudioData fileData;
    fileData.channelCount = outChannels;
    fileData.sampleRate = _captured.sampleRate;
    fileData.sourceFormat = nqr::PCM_FLT;
    fileData.samples.resize(static_cast<size_t>(frames) * static_cast<size_t>(outChannels));

    if (mono)
    {
        for (int i = 0; i < frames; ++i)
        {
            double sum = 0.0;
            for (int c = 0; c < inChannels; ++c)
                sum += static_cast<double>(_captured.channels[static_cast<size_t>(c)][static_cast<size_t>(i)]);
            fileData.samples[static_cast<size_t>(i)] = static_cast<float>(sum / static_cast<double>(inChannels));
        }
    }
    else
    {
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < outChannels; ++c)
                fileData.samples[static_cast<size_t>(i) * static_cast<size_t>(outChannels) + static_cast<size_t>(c)] =
                    _captured.channels[static_cast<size_t>(c)][static_cast<size_t>(i)];
    }

    nqr::EncoderParams params = {outChannels, nqr::PCM_FLT, nqr::DITHER_NONE};
    return nqr::EncoderError::NoError ==
           nqr::encode_wav_to_disk(params, &fileData, path);
}

std::shared_ptr<AudioBus> NodeTestFixture::loadAudioAsset(const std::string & path,
                                                          bool mixToMono,
                                                          float targetSampleRate) const
{
    if (path.empty())
        return nullptr;
    try
    {
        if (targetSampleRate > 0.0f)
            return MakeBusFromFile(path, mixToMono, targetSampleRate);
        return MakeBusFromFile(path, mixToMono);
    }
    catch (...)
    {
        return nullptr;
    }
}

bool NodeTestFixture::expectCapturedFrames(int expectedFrames, const std::string & label)
{
    return expect(_captured.frames == expectedFrames,
                  Prefixed(label, "captured " + std::to_string(_captured.frames) +
                                      " frames, expected " + std::to_string(expectedFrames)));
}

bool NodeTestFixture::expectCapturedFinite(const std::string & label)
{
    const AudioMetrics m = capturedMetrics();
    return expect(m.allFinite,
                  Prefixed(label, std::string("expected all-finite audio, got ") +
                                      (m.hasNaN ? "NaN " : "") + (m.hasInf ? "Inf" : "") +
                                      (m.hasNaN || m.hasInf ? "" : "non-finite samples")));
}

bool NodeTestFixture::expectCapturedSilent(double peakThreshold, const std::string & label)
{
    const AudioMetrics m = capturedMetrics();
    return expect(m.allFinite && m.peak <= peakThreshold,
                  Prefixed(label, "expected silence (peak <= " + std::to_string(peakThreshold) +
                                      "), got peak " + std::to_string(m.peak)));
}

bool NodeTestFixture::expectCapturedAudible(double peakThreshold, const std::string & label)
{
    const AudioMetrics m = capturedMetrics();
    return expect(m.allFinite && m.peak > peakThreshold,
                  Prefixed(label, "expected audible signal (peak > " + std::to_string(peakThreshold) +
                                      "), got peak " + std::to_string(m.peak)));
}

bool NodeTestFixture::expectCapturedRmsNear(double expected, double tolerance, int channel,
                                            const std::string & label)
{
    const AudioMetrics m = capturedMetrics(channel);
    return expect(std::fabs(m.rms - expected) <= tolerance,
                  Prefixed(label, "expected RMS " + std::to_string(expected) + " +/- " +
                                      std::to_string(tolerance) + ", got " + std::to_string(m.rms)));
}

bool NodeTestFixture::expectCapturedPeakNear(double expected, double tolerance, int channel,
                                             const std::string & label)
{
    const AudioMetrics m = capturedMetrics(channel);
    return expect(std::fabs(m.peak - expected) <= tolerance,
                  Prefixed(label, "expected peak " + std::to_string(expected) + " +/- " +
                                      std::to_string(tolerance) + ", got " + std::to_string(m.peak)));
}

std::shared_ptr<AudioNode> NodeTestFixture::constructNode(AudioContext & ctx)
{
    const char * id = nodeTypeId();
    if (!id || !*id)
    {
        _error = "nodeTypeId() must return a non-empty registry identifier";
        return nullptr;
    }
    AudioNode * raw = NodeRegistry::Instance().Create(id, ctx);
    if (!raw)
    {
        _error = std::string("NodeRegistry could not create node '") + id + "'";
        return nullptr;
    }
    return std::shared_ptr<AudioNode>(raw);
}

void NodeTestFixture::buildDefaultWiring(AudioNode & node)
{
    if (&node == _destination.get())
        return;
    if (node.numberOfOutputs() > 0 && _node)
        connectToDestination(_node, 0, 0);
}

void NodeTestFixture::buildGraph()
{
    _node = constructNode(*_context);
    if (!_node)
        return;

    createDefaultInputs(*_node);
    pinDefaults(*_node);
    buildDefaultWiring(*_node);
    scheduleScenario(*_node);
}

} // namespace testing
} // namespace lab
