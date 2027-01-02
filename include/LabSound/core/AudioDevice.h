// License: BSD 3 Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#pragma once

#ifndef lab_audiodevice_h
#define lab_audiodevice_h

#include "LabSound/core/AudioNode.h"
#include "LabSound/core/AudioNodeInput.h"
#include "LabSound/core/AudioSourceProvider.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/Logging.h"

#include <atomic>
#include <chrono>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace lab
{
class AudioBus;
class AudioContext;
class AudioNodeInput;
class AudioHardwareInput;
class AudioSourceProvider;
struct AudioStreamConfig;
struct AudioDeviceInfo;

//-------------------
//   AudioDevice
//-------------------

struct AudioDeviceIndex
{
    uint32_t index;
    bool valid;
};


// Input and Output
struct AudioStreamConfig
{
    int32_t device_index{-1};
    uint32_t desired_channels{0};
    float desired_samplerate{0};
};

//-------------------------------------------
//   Audio Device Configuration Settings
//-------------------------------------------

struct AudioDeviceInfo
{
    int32_t index{-1};
    std::string identifier;
    uint32_t num_output_channels{0};
    uint32_t num_input_channels{0};
    std::vector<float> supported_samplerates;
    float nominal_samplerate{0};
    bool is_default_output{false};
    bool is_default_input{false};
};


// low bit of current_sample_frame indexes time point 0 or 1
// (so that time and epoch are written atomically, after the alternative epoch has been filled in)
struct SamplingInfo
{
    uint64_t current_sample_frame{0};
    double current_time{0.0};
    float sampling_rate{0.0};
    std::chrono::high_resolution_clock::time_point epoch[2];
};

// This is a free function to consolidate and implement the required functionality to take buffers
// from the hardware (both input and output) and begin pulling the graph until fully rendered per quanta.
// This was formerly a function found on the removed `AudioDestinationNode` class (removed
// to de-complicate some annoying inheritance chains).
//
// `pull_graph(...)` will need to be called by a single AudioNode per-context. For instance,
// the `AudioHardwareDeviceNode` or the `NullDeviceNode`.
void pull_graph(AudioContext * ctx,
                AudioNodeInput * required_inlet,
                AudioBus * src, AudioBus * dst,
                int frames,
                const SamplingInfo & info,
                AudioSourceProvider * optional_hardware_input = nullptr);

class AudioDevice
{
protected:
    AudioStreamConfig _outConfig = {};
    AudioStreamConfig _inConfig = {};
    AudioSourceProvider* _sourceProvider = nullptr;
    std::shared_ptr<AudioDestinationNode> _destinationNode;

public:
    AudioDevice(const AudioStreamConfig & inputConfig,
                const AudioStreamConfig & outputConfig)
    : _inConfig(inputConfig), _outConfig(outputConfig)
    {
        LAB_LOG_INFO("AudioHardwareDeviceNode() \n"
                 "\t* Sample Rate:     %f \n"
                 "\t* Input Channels:  %i \n"
                 "\t* Output Channels: %i   ",
            outputConfig.desired_samplerate, inputConfig.desired_channels, outputConfig.desired_channels);

        if (inputConfig.device_index != -1)
        {
            _sourceProvider = new AudioSourceProvider(inputConfig.desired_channels);
        }
    }

    virtual ~AudioDevice() {
        delete _sourceProvider;
    }

    void setDestinationNode(std::shared_ptr<AudioDestinationNode> callback) { 
        _destinationNode = callback; 
    }

    const AudioStreamConfig & getOutputConfig() const {
        return _outConfig; }
    const AudioStreamConfig & getInputConfig() const {
        return _inConfig; }

    AudioSourceProvider* sourceProvider() const { return _sourceProvider; }
    
    virtual void start() = 0;
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;
    virtual void backendReinitialize() = 0;

    // some audio devices can render directly to a buffer on demand.
    // the number of frames to render is passed in, and the output buffer is filled.
    // the return value is the number of frames rendered.
    virtual int render(int numberOfFrames, void * outputBuffer, void * inputBuffer) { return 0; }
};

class AudioDevice_Null : public AudioDevice {
    std::atomic<bool> _isRunning {false};
public:
    AudioDevice_Null(const AudioStreamConfig & inputConfig,
                     const AudioStreamConfig & outputConfig)
    : AudioDevice(inputConfig, outputConfig) {}
    
    virtual ~AudioDevice_Null() = default;
    virtual void start() { _isRunning.store(true, std::memory_order_release); }
    virtual void stop() { _isRunning.store(false, std::memory_order_release); }
    virtual bool isRunning() const { return _isRunning.load(std::memory_order_acquire); }
    virtual void backendReinitialize() { stop(); }
};

class AudioDestinationNode : public AudioNode {
protected:
    AudioContext * _context;
    // _last_info is render-thread-local state used by offlineRender(). Cross-thread
    // readers use the lock-free published snapshot below via getSamplingInfo().
    SamplingInfo _last_info = {};
    std::atomic<uint64_t> _publishedSampleFrame {0};
    std::atomic<double> _publishedTime {0.0};
    std::atomic<float> _publishedSampleRate {0.0f};
    std::atomic<int64_t> _publishedEpochNs[2];

    void publishSamplingInfo(const SamplingInfo & info);

    // AudioNode interface
    virtual double tailTime(ContextRenderLock & r) const override { return 0; }
    virtual double latencyTime(ContextRenderLock & r) const override { return 0; }

    // Platform specific implementation
    std::shared_ptr<AudioDevice> _platformAudioDevice;
    
public:
    static const char* static_name() { return "AudioDestination"; }
    virtual const char* name() const override { return static_name(); }
    static AudioNodeDescriptor * desc();

    explicit AudioDestinationNode(
        AudioContext& ac,
        std::shared_ptr<AudioDevice> device);
    
    virtual ~AudioDestinationNode()
    {
        uninitialize();
    }
    
    AudioDevice* device() const { return _platformAudioDevice.get(); }

    void render(AudioSourceProvider* provider,
                AudioBus * src, AudioBus * dst,
                int frames,
                const SamplingInfo & info);
    
    
    void offlineRender(AudioBus * dst, int framesToProcess);

    // Returns a lock-free snapshot safe to read from control/update threads while
    // the audio callback updates the destination.
    SamplingInfo getSamplingInfo() const;
    
    
    // AudioNode interface
    // process should never be called
    virtual void process(ContextRenderLock &, int bufferSize) override {}

    virtual void initialize() override;
    virtual void uninitialize() override;
    virtual void reset(ContextRenderLock &) override;

};

}  // lab

#endif  // lab_audiodevice_h
