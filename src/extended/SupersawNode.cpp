
// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015, The LabSound Authors. All rights reserved.

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioNodeInput.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/core/AudioSetting.h"
#include "LabSound/core/GainNode.h"
#include "LabSound/core/OscillatorNode.h"

#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/SupersawNode.h"
#include "LabSound/extended/Registry.h"
#include "LabSound/extended/VectorMath.h"

#include <algorithm>
#include <cfloat>
#include <cstring>

using namespace lab;

namespace lab
{

//////////////////////////////////////////
// Private Supersaw Node Implementation //
//////////////////////////////////////////

static AudioParamDescriptor s_ssParams[] = {
    {"detune",    "DTUN",   1.0, 0,    120},
    {"frequency", "FREQ", 440.0, 0, 100000}, nullptr};
static AudioSettingDescriptor s_ssSettings[] = {{"sawCount", "SAWC", SettingType::Integer}, nullptr};

AudioNodeDescriptor * SupersawNode::desc()
{
    static AudioNodeDescriptor d {s_ssParams, s_ssSettings, 1};
    return &d;
}

class SupersawNode::SupersawNodeInternal
{
public:
    SupersawNodeInternal(AudioContext & ac)
        : cachedDetune(FLT_MAX)
        , cachedFrequency(FLT_MAX)
    {
        gainNode = std::make_shared<GainNode>(ac);
    }

    ~SupersawNodeInternal() = default;

    void update(ContextRenderLock & r)
    {
        /// @fixme these values should be per sample, not per quantum
        /// -or- they should be settings if they don't vary per sample
        if (cachedFrequency != frequency->value())
        {
            cachedFrequency = frequency->value();
            for (auto i : saws)
            {
                i->frequency()->setValue(cachedFrequency);
                i->frequency()->resetSmoothedValue();
            }
        }

        /// @fixme these values should be per sample, not per quantum
        /// -or- they should be settings if they don't vary per sample
        if (cachedDetune != detune->value())
        {
            cachedDetune = detune->value();
            float n = cachedDetune / ((float) saws.size() - 1.0f);
            for (size_t i = 0; i < saws.size(); ++i)
            {
                saws[i]->detune()->setValue(-cachedDetune + float(i) * 2 * n);
                saws[i]->detune()->resetSmoothedValue();
            }
        }
    }

    void update(ContextRenderLock & r, bool okayToReallocate)
    {
        size_t currentN = saws.size();
        int n = int(sawCount->valueUint32() + 0.5f);

        auto context = r.context();

        if (okayToReallocate && (n != currentN))
        {
            sampleRate = r.context()->sampleRate();

            // This implementation is similar to the technique illustrated here
            // https://noisehack.com/how-to-build-supersaw-synth-web-audio-api/
            //
            for (auto i : sawStorage)
            {
                context->disconnect(i, nullptr);
            }

            sawStorage.clear();
            saws.clear();

            for (int i = 0; i < n; ++i)
                sawStorage.emplace_back(std::make_shared<OscillatorNode>(*context));

            for (int i = 0; i < n; ++i)
                saws.push_back(sawStorage[i].get());

            for (auto i : sawStorage)
            {
                i->setType(OscillatorType::SAWTOOTH);
                context->connect(gainNode, i, 0, 0);
                i->start(0);
            }

            gainNode->gain()->setValue(1.f / float(n));

            cachedFrequency = FLT_MAX;
            cachedDetune = FLT_MAX;
        }

        update(r);
    }

    std::shared_ptr<GainNode> gainNode;
    std::shared_ptr<AudioParam> detune;
    std::shared_ptr<AudioParam> frequency;
    std::shared_ptr<AudioSetting> sawCount;

private:
    float sampleRate;
    float cachedDetune;
    float cachedFrequency;

    std::vector<std::shared_ptr<OscillatorNode>> sawStorage;
    std::vector<OscillatorNode *> saws;
};

//////////////////////////
// Public Supersaw Node //
//////////////////////////

SupersawNode::SupersawNode(AudioContext & ac)
: AudioScheduledSourceNode(ac, *desc())
{
    internalNode.reset(new SupersawNodeInternal(ac));
    internalNode->sawCount = setting("sawCount");
    internalNode->sawCount->setUint32(1);
    internalNode->detune = param("detune");
    internalNode->frequency = param("frequency");
    initialize();
}

SupersawNode::~SupersawNode()
{
    uninitialize();
}

void SupersawNode::process(ContextRenderLock & r, int bufferSize)
{
    AudioBus * outputBus = output(0)->bus(r);

    if (!isInitialized() || !outputBus->numberOfChannels())
    {
        outputBus->zero();
        return;
    }

    // Honor the scheduler's active envelope so stop() silences the node.
    const int activeOffset = _self->_scheduler._renderOffset;
    const int activeLength = _self->_scheduler._renderLength;
    if (activeLength <= 0)
    {
        outputBus->zero();
        return;
    }

    internalNode->update(r, true);

    AudioBus * dst = nullptr;
    internalNode->gainNode->input(0)->bus(r)->zero();
    /*AudioBus * renderedBus =*/ internalNode->gainNode->input(0)->pull(r, dst, bufferSize);
    internalNode->gainNode->process(r, bufferSize);
    AudioBus * inputBus = internalNode->gainNode->output(0)->bus(r);
    outputBus->copyFrom(*inputBus);

    const int quantumFrames = static_cast<int>(AudioNode::ProcessingSizeInFrames);
    const int activeEnd = std::min(activeOffset + activeLength, quantumFrames);
    for (int c = 0; c < outputBus->numberOfChannels(); ++c)
    {
        float * dstData = outputBus->channel(c)->mutableData();
        if (activeOffset > 0)
            memset(dstData, 0, sizeof(float) * std::min(activeOffset, quantumFrames));
        if (activeEnd < quantumFrames)
            memset(dstData + std::max(0, activeEnd), 0,
                   sizeof(float) * (quantumFrames - std::max(0, activeEnd)));
    }
    outputBus->clearSilentFlag();
}

void SupersawNode::update(ContextRenderLock & r)
{
    internalNode->update(r, true);
}

std::shared_ptr<AudioParam> SupersawNode::detune() const
{
    return internalNode->detune;
}
std::shared_ptr<AudioParam> SupersawNode::frequency() const
{
    return internalNode->frequency;
}
std::shared_ptr<AudioSetting> SupersawNode::sawCount() const
{
    return internalNode->sawCount;
}

bool SupersawNode::propagatesSilence(ContextRenderLock & r) const
{
    return !isPlayingOrScheduled() || hasFinished();
}

}  // End namespace lab
