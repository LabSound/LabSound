// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "LabSound/extended/PWMNode.h"

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioNodeInput.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/extended/Registry.h"

#include <algorithm>

using namespace lab;

namespace lab
{

AudioNodeDescriptor * PWMNode::desc()
{
    static AudioNodeDescriptor d { nullptr, nullptr, 1 };
    return &d;
}

PWMNode::PWMNode(AudioContext & ac)
    : AudioNode(ac, *desc())
{
    addInput(std::unique_ptr<AudioNodeInput>(new AudioNodeInput(this)));  // carrier
    addInput(std::unique_ptr<AudioNodeInput>(new AudioNodeInput(this)));  // modulator
    initialize();
}

PWMNode::~PWMNode()
{
    uninitialize();
}

void PWMNode::process(ContextRenderLock & r, int bufferSize)
{
    AudioNodeOutput * out = output(0).get();
    AudioBus * outBus = out ? out->bus(r) : nullptr;
    if (!outBus)
        return;

    auto in0 = input(0);
    auto in1 = input(1);
    AudioBus * carrierBus = (in0 && in0->isConnected()) ? in0->bus(r) : nullptr;
    AudioBus * modBus = (in1 && in1->isConnected()) ? in1->bus(r) : nullptr;
    if (!carrierBus || carrierBus->numberOfChannels() <= 0)
    {
        outBus->zero();
        return;
    }

    const int channels = std::min(2, carrierBus->numberOfChannels());
    if (outBus->numberOfChannels() != channels)
    {
        out->setNumberOfChannels(r, channels);
        outBus = out->bus(r);
    }
    if (!outBus)
        return;

    if (!modBus || modBus->numberOfChannels() <= 0)
    {
        outBus->copyFrom(*carrierBus);
        return;
    }

    const int n = std::min(bufferSize,
                           std::min(outBus->length(),
                                    std::min(carrierBus->length(), modBus->length())));
    for (int c = 0; c < outBus->numberOfChannels(); ++c)
    {
        const int cc = std::min(c, carrierBus->numberOfChannels() - 1);
        const int mc = std::min(c, modBus->numberOfChannels() - 1);
        const float * carrier = carrierBus->channel(cc)->data();
        const float * mod = modBus->channel(mc)->data();
        float * dst = outBus->channel(c)->mutableData();
        for (int i = 0; i < n; ++i)
            dst[i] = (carrier[i] > mod[i]) ? 1.0f : -1.0f;
    }
    outBus->clearSilentFlag();
}

void PWMNode::reset(ContextRenderLock &)
{
}

}  // namespace lab
