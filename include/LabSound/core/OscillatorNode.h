// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#ifndef OscillatorNode_h
#define OscillatorNode_h

#include "LabSound/core/AudioNodeDescriptor.h"
#include "LabSound/core/AudioParam.h"
#include "LabSound/core/AudioParamDescriptor.h"
#include "LabSound/core/AudioSettingDescriptor.h"
#include "LabSound/core/Macros.h"
#include "LabSound/extended/PolyBLEPNode.h"

namespace lab
{

class AudioContext;

// OscillatorNode is a thin compatibility subclass of PolyBLEPNode. It keeps
// the Oscillator_1_0 type/setting names and maps them onto the shared
// band-limited PolyBLEP synthesis implementation.

class OscillatorNode : public PolyBLEPNode
{
protected:
    PolyBLEPType mappedWaveformType() const override
    {
        switch (type())
        {
            case SINE:
            case FAST_SINE:
                return PolyBLEPType::SINE;
            case SQUARE:
                return PolyBLEPType::SQUARE;
            case SAWTOOTH:
                return PolyBLEPType::RAMP;
            case FALLING_SAWTOOTH:
                return PolyBLEPType::FALLING_SAWTOOTH;
            case TRIANGLE:
                return PolyBLEPType::TRIANGLE;
            case OSCILLATOR_NONE:
            case CUSTOM:
            default:
                return PolyBLEPType::SINE;
        }
    }

    bool waveformRendersSilence() const override
    {
        const OscillatorType t = type();
        return t == OSCILLATOR_NONE || t == CUSTOM;
    }

public:
    OscillatorNode(AudioContext& ac)
        : PolyBLEPNode(ac, *desc())
    {
        setType(SINE);
    }

    virtual ~OscillatorNode() = default;

    static const char* static_name() { return "Oscillator"; }
    virtual const char* name() const override { return static_name(); }

    static AudioNodeDescriptor * desc()
    {
        static char const * const s_types[] = {
            "None", "Sine", "FastSine", "Square", "Sawtooth",
            "Falling Sawtooth", "Triangle", "Custom", nullptr};
        static AudioParamDescriptor s_params[] = {
            {"frequency", "FREQ", 440.0, 0.0, 100000.0},
            {"detune",    "DTUN",   0.0, -4800.0, 4800.0},
            {"amplitude", "AMPL",   1.0, 0.0, 100000.0},
            {"bias",      "BIAS",   0.0, -1000000.0, 100000.0},
            nullptr};
        static AudioSettingDescriptor s_settings[] = {
            {"type", "TYPE", SettingType::Enum, s_types}, nullptr};
        static AudioNodeDescriptor d {s_params, s_settings, 1};
        return &d;
    }

    OscillatorType type() const
    {
        return static_cast<OscillatorType>(waveformSettingIndex());
    }

    void setType(OscillatorType type)
    {
        setWaveformSettingIndex(static_cast<uint32_t>(type));
    }

    void process_oscillator(ContextRenderLock & r, int bufferSize, int offset, int count)
    {
        processPolyBLEP(r, bufferSize, offset, count);
    }
};

}  // namespace lab

#endif  // OscillatorNode_h
