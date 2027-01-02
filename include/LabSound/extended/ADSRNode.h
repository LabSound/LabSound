// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015, The LabSound Authors. All rights reserved.

#ifndef ADSR_NODE_H
#define ADSR_NODE_H

#include "LabSound/core/AudioNode.h"
#include "LabSound/core/AudioContext.h"
#include "LabSound/core/AudioSetting.h"

namespace lab
{

enum class ADSRState
{
    IDLE = 0,
    ATTACK,
    DECAY,
    SUSTAIN,
    RELEASE
};

class ADSRNode : public AudioNode
{
    class ADSRNodeImpl;
    ADSRNodeImpl * adsr_impl;

public:
    ADSRNode(AudioContext &);
    virtual ~ADSRNode();

    static const char* static_name() { return "ADSR"; }
    virtual const char* name() const override { return static_name(); }
    static AudioNodeDescriptor * desc();

    // Returns true while the envelope is idle (before the first gate, or after
    // the release segment has completed). While any envelope segment is active
    // this returns false.
    bool finished(ContextRenderLock &);
    ADSRState state() const;

    void set(float attack_time, float attack_level, float decay_time, float sustain_time, float sustain_level, float release_time);

    virtual void process(ContextRenderLock& r, int bufferSize) override;
    virtual void reset(ContextRenderLock&) override;
    virtual double tailTime(ContextRenderLock& r) const override { return 0.; }
    virtual double latencyTime(ContextRenderLock& r) const override { return 0.f; }

    // gate is a two state signal. Changing the gate signal from low to high starts the attack/decay segments.
    // If oneShot is false and the gate is signal-connected, sustainTime is ignored and sustain is held
    // until the gate goes to zero. If oneShot is true, or the gate is not signal-connected, sustainTime
    // elapses automatically and release follows.
    std::shared_ptr<AudioParam> gate() const; // gate signal
    std::shared_ptr<AudioSetting> oneShot() const;  // If false, gate controls attack and sustain, else sustainTime controls sustain

    std::shared_ptr<AudioSetting> attackTime() const;  // Duration in seconds
    std::shared_ptr<AudioSetting> attackLevel() const;  // Level
    std::shared_ptr<AudioSetting> decayTime() const;  // Duration in seconds
    std::shared_ptr<AudioSetting> sustainTime() const;  // Duration in seconds
    std::shared_ptr<AudioSetting> sustainLevel() const;  // Level
    std::shared_ptr<AudioSetting> releaseTime() const;  // Duration in seconds
};

}

#endif
