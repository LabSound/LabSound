// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#ifndef OscillatorNode_h
#define OscillatorNode_h

#include "LabSound/core/AudioNodeDescriptor.h"
#include "LabSound/core/AudioParam.h"
#include "LabSound/core/AudioParamDescriptor.h"
#include "LabSound/core/AudioSettingDescriptor.h"
#include "LabSound/core/Macros.h"
#include "LabSound/core/PeriodicWave.h"
#include "LabSound/extended/PolyBLEPNode.h"

#include <memory>

namespace lab
{

class AudioContext;

// OscillatorNode is a compatibility subclass of PolyBLEPNode. It keeps the
// Oscillator_1_0 type/setting names and maps the standard waveforms onto the
// shared band-limited PolyBLEP synthesis implementation. CUSTOM renders the
// attached PeriodicWave using its band-limited wavetables.

class OscillatorNode : public PolyBLEPNode
{
protected:
    PolyBLEPType mappedWaveformType() const override;
    bool waveformRendersSilence() const override;

public:
    explicit OscillatorNode(AudioContext & ac)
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

    // W3C setPeriodicWave(): attaches a band-limited PeriodicWave and selects
    // the CUSTOM waveform type. A null wave is allowed and renders silence.
    void setPeriodicWave(std::shared_ptr<PeriodicWave> periodicWave);
    std::shared_ptr<PeriodicWave> periodicWave() const { return m_periodicWave; }

    virtual void process(ContextRenderLock & r, int bufferSize) override;

    void process_oscillator(ContextRenderLock & r, int bufferSize, int offset, int count);

private:
    void processPeriodicWave(ContextRenderLock & r, int bufferSize, int offset, int count);

    std::shared_ptr<PeriodicWave> m_periodicWave;
};

}  // namespace lab

#endif  // OscillatorNode_h
