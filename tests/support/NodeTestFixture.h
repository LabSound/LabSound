// NodeTestFixture.h
//
// Reusable base fixture for LabSound node tests (smoke and oracle).
//
// The fixture owns a deterministic offline AudioContext (null audio device),
// builds the node under test through the NodeRegistry, wires a minimal default
// graph to the destination, renders through a headless AudioDestinationNode,
// and captures the rendered planar audio for assertions.
//
// A node-specific test only overrides the hooks that make it different:
//
//   struct GainFixture : lab::testing::NodeTestFixture {
//       const char* nodeTypeId() const override { return "Gain"; }
//       void createDefaultInputs(lab::AudioNode& node) override { ... }
//       void pinDefaults(lab::AudioNode& node) override { ... }
//       void scheduleScenario(lab::AudioNode& node) override { ... }
//   };
//
//   int main() {
//       GainFixture f;
//       if (!f.setUp()) return 1;
//       f.render(2048);
//       f.expect(f.captured().channelCount() == 1, "mono capture");
//       return f.failures() == 0 ? 0 : 1;
//   }
//
// The base fixture deliberately keeps its surface small; node-specific tests
// add scenarios and assertions around these primitives.

#pragma once

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioContext.h"
#include "LabSound/core/AudioDevice.h"
#include "LabSound/core/AudioNode.h"
#include "LabSound/core/AudioParam.h"
#include "LabSound/core/AudioSetting.h"

#include "audio_diff.h"
#include "ReferenceOracle.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lab
{
namespace testing
{

// Configuration for the offline test context.
struct NodeFixtureConfig
{
    // Sample rate reported by the offline context and destination device.
    float sampleRate = 48000.0f;
    // Number of output channels of the null device / captured audio.
    int outputChannels = 1;
    // Frames rendered per processing quantum. Supported range is 1..128
    // (LabSound's internal buses are sized for 128-frame quanta); values
    // outside that range fall back to 128.
    int renderQuantumFrames = AudioNode::ProcessingSizeInFrames;
};

// Captured planar audio from one or more render() calls.
struct CapturedAudio
{
    // channels[channel][frame]
    std::vector<std::vector<float>> channels;
    int sampleRate = 0;
    int frames = 0;

    bool empty() const { return frames == 0 || channels.empty(); }
    int channelCount() const { return static_cast<int>(channels.size()); }

    const float * channelData(int channel) const
    {
        if (channel < 0 || channel >= channelCount())
            return nullptr;
        return channels[static_cast<size_t>(channel)].data();
    }

    float sample(int channel, int frame) const
    {
        if (channel < 0 || channel >= channelCount() || frame < 0 || frame >= frames)
            return 0.0f;
        return channels[static_cast<size_t>(channel)][static_cast<size_t>(frame)];
    }
};

// Basic time-domain metrics for a captured buffer. RMS and peak are computed
// over finite samples only; hasNaN/hasInf report non-finite content.
struct AudioMetrics
{
    int frames = 0;
    int channels = 0;
    int sampleRate = 0;
    double rms = 0.0;
    double peak = 0.0;
    bool allFinite = true;
    bool hasNaN = false;
    bool hasInf = false;
};

// Result of comparing captured audio against an independent reference buffer
// (audio-level tolerance, planarity, and optional latency/offset skip).
struct ReferenceComparison
{
    bool formatMatch = false;
    int comparedFrames = 0;
    int comparedChannels = 0;
    double maxAbsError = 0.0;
    double rmsError = 0.0;
    double tolerance = 0.0;
    bool passed = false;
    std::string error;
};

// channel < 0 analyzes all channels; otherwise only the selected channel.
AudioMetrics AnalyzeAudio(const CapturedAudio & audio, int channel = -1);

class NodeTestFixture
{
public:
    explicit NodeTestFixture(const NodeFixtureConfig & config = NodeFixtureConfig {});
    virtual ~NodeTestFixture();

    NodeTestFixture(const NodeTestFixture &) = delete;
    NodeTestFixture & operator=(const NodeTestFixture &) = delete;

    //------------------------------------------------------------------------
    // Lifecycle
    //------------------------------------------------------------------------

    // Creates the offline context/destination and builds the graph. Returns
    // true when a node under test was constructed. On failure, error() holds
    // a diagnostic and node() is null.
    bool setUp();

    // Tears down the graph and context, releasing captured audio.
    void tearDown();

    // Full teardown followed by a fresh context/graph (deterministic restart).
    bool restart();

    bool isSetUp() const { return _context != nullptr; }

    //------------------------------------------------------------------------
    // Context, graph, and node access
    //------------------------------------------------------------------------

    const NodeFixtureConfig & config() const { return _config; }
    AudioContext & context() { return *_context; }
    const AudioContext & context() const { return *_context; }
    std::shared_ptr<AudioContext> contextPtr() const { return _context; }
    std::shared_ptr<AudioDestinationNode> destination() const { return _destination; }

    // The node under test, or null when construction failed.
    AudioNode * node() const { return _node.get(); }
    std::shared_ptr<AudioNode> nodePtr() const { return _node; }

    template <typename T>
    T * nodeAs() const
    {
        return dynamic_cast<T *>(_node.get());
    }

    const std::string & error() const { return _error; }

    //------------------------------------------------------------------------
    // Graph wiring helpers
    //------------------------------------------------------------------------

    // Connects source output srcIndex to destination input destIndex.
    // Wiring errors (null nodes, invalid indices, context failures) are
    // reported through error() and return false instead of throwing.
    bool connect(std::shared_ptr<AudioNode> source,
                 std::shared_ptr<AudioNode> destination,
                 int destIndex = 0,
                 int srcIndex = 0);

    // Connects source to the fixture's offline destination node.
    bool connectToDestination(std::shared_ptr<AudioNode> source,
                              int destIndex = 0,
                              int srcIndex = 0);

    bool disconnect(std::shared_ptr<AudioNode> destination,
                    std::shared_ptr<AudioNode> source,
                    int destIndex = 0,
                    int srcIndex = 0);

    //------------------------------------------------------------------------
    // Parameter and setting helpers (default target: node under test)
    //------------------------------------------------------------------------

    std::shared_ptr<AudioParam> findParam(const char * name, AudioNode * target = nullptr) const;
    std::shared_ptr<AudioSetting> findSetting(const char * name, AudioNode * target = nullptr) const;

    // Sets a parameter and (by default) snaps its smoothed value so the first
    // rendered sample uses the pinned value. Returns false if not found.
    bool setParam(const char * name, float value, bool snap = true, AudioNode * target = nullptr);

    bool setSettingBool(const char * name, bool value, AudioNode * target = nullptr);
    bool setSettingFloat(const char * name, float value, AudioNode * target = nullptr);
    bool setSettingUint(const char * name, uint32_t value, AudioNode * target = nullptr);
    bool setSettingEnum(const char * name, int value, AudioNode * target = nullptr);
    bool setSettingEnum(const char * name, const char * value, AudioNode * target = nullptr);

    //------------------------------------------------------------------------
    // Execution and capture
    //------------------------------------------------------------------------

    // Renders through the offline destination and appends planar audio to
    // captured(). The requested frame count is captured exactly; rendering is
    // split into config().renderQuantumFrames pieces (with a final partial
    // quantum when needed). Context time advances only by frames actually
    // rendered.
    void render(int frames);

    void resetCapture();
    const CapturedAudio & captured() const { return _captured; }

    // Metrics and assertions over the captured buffer (channel < 0 = all).
    AudioMetrics capturedMetrics(int channel = -1) const;
    double capturedRms(int channel = -1) const;
    double capturedPeak(int channel = -1) const;
    bool capturedFinite() const;
    // Silence uses an exact/near-zero peak threshold; audibility requires
    // finite audio and a peak above the threshold.
    bool capturedSilent(double peakThreshold = 1e-7) const;
    bool capturedAudible(double peakThreshold = 1e-4) const;

    // Copies captured audio into a LabSound AudioBus, or null when empty.
    std::unique_ptr<AudioBus> captureAsBus() const;

    // Integration with the existing audio diff helpers (captured is the test
    // buffer and reference is supplied by the caller).
    AudioDiffMetrics diffAgainst(const AudioBufferDesc & reference,
                                 double sampleTolerance = 1e-6,
                                 int fftSize = 2048) const;
    AudioDiffMetrics diffAgainst(const AudioBus & reference,
                                 double sampleTolerance = 1e-6,
                                 int fftSize = 2048) const;

    // Reusable spec/cross-implementation reference comparison helpers.
    // compareCapturedToReference requires matching channel count and enough
    // captured frames after optional capturedOffset (e.g. Convolver's known
    // partition latency); it returns max/RMS absolute error metrics.
    ReferenceComparison compareCapturedToReference(const AudioBus & reference,
                                                   double tolerance,
                                                   int capturedOffset = 0) const;
    ReferenceComparison compareCapturedToReference(const ReferenceExport & reference,
                                                   double tolerance,
                                                   int capturedOffset = 0) const;
    bool expectCapturedMatchesReference(const AudioBus & reference,
                                        double tolerance,
                                        const std::string & label,
                                        int capturedOffset = 0);
    bool expectCapturedMatchesReference(const ReferenceExport & reference,
                                        double tolerance,
                                        const std::string & label,
                                        int capturedOffset = 0);
    bool expectCapturedMatchesSamples(const std::vector<float> & expected,
                                      double tolerance,
                                      const std::string & label,
                                      int channel = 0,
                                      int capturedOffset = 0);

    // Writes captured planar audio as a 32-bit float WAV. Optional mixToMono
    // averages channels. Fixture asset loading is opt-in (no sample assets are
    // required by the fixture itself).
    bool writeCapturedWav(const std::string & path, bool mixToMono = false) const;
    std::shared_ptr<AudioBus> loadAudioAsset(const std::string & path,
                                             bool mixToMono = false,
                                             float targetSampleRate = 0.0f) const;

    //------------------------------------------------------------------------
    // Lightweight assertions for smoke/oracle tests
    //------------------------------------------------------------------------

    bool expect(bool condition, const std::string & message);
    int failures() const { return static_cast<int>(_failures.size()); }
    bool passed() const { return _failures.empty(); }
    const std::vector<std::string> & failureMessages() const { return _failures; }

    // Convenience assertions over captured audio; labels are optional prefixes.
    bool expectCapturedFrames(int expectedFrames, const std::string & label = {});
    bool expectCapturedFinite(const std::string & label = {});
    bool expectCapturedSilent(double peakThreshold = 1e-7, const std::string & label = {});
    bool expectCapturedAudible(double peakThreshold = 1e-4, const std::string & label = {});
    bool expectCapturedRmsNear(double expected, double tolerance, int channel = -1,
                               const std::string & label = {});
    bool expectCapturedPeakNear(double expected, double tolerance, int channel = -1,
                                const std::string & label = {});

protected:
    //------------------------------------------------------------------------
    // Node-specific hooks (override only what the node needs)
    //------------------------------------------------------------------------

    // Registry/factory identifier for the node under test (e.g. "Oscillator").
    virtual const char * nodeTypeId() const { return nullptr; }

    // Construct the node under test. The default uses NodeRegistry::Instance().
    // Override for nodes not constructible through the registry.
    virtual std::shared_ptr<AudioNode> constructNode(AudioContext & ctx);

    // Create and connect the minimal required input sources for the node.
    // For example, attach a constant/carrier source to a processor's input.
    virtual void createDefaultInputs(AudioNode & node) { (void)node; }

    // Pin deterministic parameter/setting defaults on the node under test.
    virtual void pinDefaults(AudioNode & node) { (void)node; }

    // Wire the node's output(s) to the destination. The default connects
    // output 0 to destination input 0 when the node has an output. Override
    // for nodes with no output or multi-node output wiring.
    virtual void buildDefaultWiring(AudioNode & node);

    // Schedule scenario signals (for example start()/stop() times). Called
    // after construction, input wiring, pinning, and output wiring.
    virtual void scheduleScenario(AudioNode & node) { (void)node; }

    // Builds the graph by invoking the hooks in the order above. Override for
    // multi-node scenarios; call the hooks/setters as needed.
    virtual void buildGraph();

    // Called at the start of tearDown(), before the context is released.
    // Override to release extra nodes/sources retained by the subclass.
    virtual void teardownGraph() {}

    // Sets the node under test (used by subclass buildGraph overrides).
    void setNodeUnderTest(std::shared_ptr<AudioNode> node) { _node = std::move(node); }

    // Records an error message (protected helper for subclasses).
    void setError(const std::string & message) { _error = message; }

private:
    NodeFixtureConfig _config;
    std::shared_ptr<AudioContext> _context;
    std::shared_ptr<AudioDestinationNode> _destination;
    std::shared_ptr<AudioNode> _node;
    std::shared_ptr<AudioBus> _renderBus;
    uint64_t _sampleFrame = 0;

    CapturedAudio _captured;
    std::vector<std::string> _failures;
    std::string _error;
};

} // namespace testing
} // namespace lab
