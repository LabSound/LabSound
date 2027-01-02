// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "LabSound/core/OscillatorNode.h"

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioContext.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/core/PeriodicWave.h"

#include "LabSound/extended/AudioContextLock.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lab
{

PolyBLEPType OscillatorNode::mappedWaveformType() const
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

bool OscillatorNode::waveformRendersSilence() const
{
    const OscillatorType t = type();
    return t == OSCILLATOR_NONE || (t == CUSTOM && !m_periodicWave);
}

void OscillatorNode::setPeriodicWave(std::shared_ptr<PeriodicWave> periodicWave)
{
    m_periodicWave = std::move(periodicWave);
    setType(CUSTOM);
}

void OscillatorNode::process(ContextRenderLock & r, int bufferSize)
{
    process_oscillator(r, bufferSize, _self->_scheduler._renderOffset, _self->_scheduler._renderLength);
}

void OscillatorNode::process_oscillator(ContextRenderLock & r, int bufferSize, int offset, int count)
{
    if (type() == CUSTOM)
        processPeriodicWave(r, bufferSize, offset, count);
    else
        processPolyBLEP(r, bufferSize, offset, count);
}

void OscillatorNode::processPeriodicWave(ContextRenderLock & r, int bufferSize, int offset, int count)
{
    AudioBus * outputBus = output(0)->bus(r);
    if (!outputBus || !r.context() || !isInitialized() || !outputBus->numberOfChannels())
    {
        if (outputBus)
            outputBus->zero();
        return;
    }

    const std::shared_ptr<PeriodicWave> wave = m_periodicWave;
    if (count <= 0 || !wave)
    {
        outputBus->zero();
        return;
    }

    const float sampleRate = r.context()->sampleRate();
    if (!(sampleRate > 0.0f))
    {
        outputBus->zero();
        return;
    }

    preparePolyBLEPValues(r, bufferSize, offset, count);

    const int quantumFrameOffset = offset;
    const int endFrame = offset + count;
    const float * phaseIncrements = m_phaseIncrements.data();
    const float * detuneValues = m_detuneValues.data();
    const float * amplitudes = m_amplitudeValues.data();
    const float * biases = m_biasValues.data();
    const unsigned tableSize = wave->periodicWaveSize();
    if (!tableSize)
    {
        outputBus->zero();
        return;
    }

    const double sampleRateD = static_cast<double>(sampleRate);
    float * destination = outputBus->channel(0)->mutableData();
    double phase = currentPhase();

    const float * lowerTable = nullptr;
    const float * higherTable = nullptr;
    float tableInterpolationFactor = 0.0f;
    float cachedTableFrequency = 0.0f;
    bool haveTable = false;

    for (int i = quantumFrameOffset; i < endFrame; ++i)
    {
        const double hz = static_cast<double>(phaseIncrements[i]);
        const double detune = static_cast<double>(detuneValues[i]);
        double detunedHz = 0.0;
        double increment = 0.0;
        if (std::isfinite(hz) && hz > 0.0)
        {
            const double detuned = std::isfinite(detune)
                                       ? hz * std::pow(2.0, detune / 1200.0)
                                       : 0.0;
            if (std::isfinite(detuned) && detuned > 0.0)
            {
                detunedHz = detuned;
                increment = std::min(detuned / sampleRateD, 0.5);
            }
        }

        const float tableFrequency = detunedHz > 0.0
                                         ? static_cast<float>(std::min(detunedHz, 0.5 * sampleRateD))
                                         : 0.0f;
        if (!haveTable || tableFrequency != cachedTableFrequency)
        {
            wave->waveDataForFundamentalFrequency(tableFrequency, lowerTable, higherTable,
                                                  tableInterpolationFactor);
            cachedTableFrequency = tableFrequency;
            haveTable = true;
        }

        if (phase < 0.0 || phase >= 1.0)
            phase -= std::floor(phase);
        const double tablePosition = phase * static_cast<double>(tableSize);
        unsigned index0 = static_cast<unsigned>(tablePosition);
        if (index0 >= tableSize)
            index0 = tableSize - 1;
        const unsigned index1 = (index0 + 1) & (tableSize - 1);
        const double fraction = tablePosition - static_cast<double>(index0);

        const double lower0 = static_cast<double>(lowerTable[index0]);
        const double lower1 = static_cast<double>(lowerTable[index1]);
        const double higher0 = static_cast<double>(higherTable[index0]);
        const double higher1 = static_cast<double>(higherTable[index1]);
        const double lowerValue = lower0 + (lower1 - lower0) * fraction;
        const double higherValue = higher0 + (higher1 - higher0) * fraction;
        const double sampleValue =
            lowerValue + (higherValue - lowerValue) * static_cast<double>(tableInterpolationFactor);

        destination[i] = static_cast<float>(
            static_cast<double>(biases[i]) + static_cast<double>(amplitudes[i]) * sampleValue);

        phase += increment;
        if (phase >= 1.0)
            phase -= std::floor(phase);
    }

    setCurrentPhase(phase);
    outputBus->clearSilentFlag();
}

}  // namespace lab
