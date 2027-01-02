// License: BSD 2 Clause
// Copyright (C) 2011, Google Inc. All rights reserved.
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioNodeInput.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/core/AudioSetting.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/extended/Registry.h"

#include "internal/Biquad.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace lab
{

static char const * const s_filter_types[FilterType::_FilterTypeCount + 1] = {
    "None",
    "Low Pass", "High Pass", "Band Pass", "Low Shelf", "High Shelf", "Peaking", "Notch", "All Pass",
    "Low Shelf Q", "High Shelf Q",
    nullptr};

static AudioParamDescriptor s_bqParams[] = {
    {"frequency", "FREQ", 350.0, 10.0, 22500.0},
    {"Q", "Q   ", 1.0, 0.0001, 1000.0},
    {"gain", "GAIN", 0.0, -40.0, 40.0},
    {"detune", "DTUN", 0.0, -4800.0, 4800.0},
    nullptr};

static AudioSettingDescriptor s_bqSettings[] = {
    {"type", "TYPE", SettingType::Enum, s_filter_types},
    nullptr};

AudioNodeDescriptor* BiquadFilterNode::desc() {
    static AudioNodeDescriptor d {s_bqParams, s_bqSettings, 1};
    return &d;
}

class BiquadFilterNode::BiquadFilterNodeInternal : public AudioProcessor
{
    friend class BiquadFilterNode;

public:

    BiquadFilterNodeInternal(BiquadFilterNode* self)
        : AudioProcessor()
    {
        m_frequency = self->param("frequency");
        m_q = self->param("Q");
        m_gain = self->param("gain");
        m_detune = self->param("detune");
        m_type = self->setting("type");
        m_type->setEnumeration(static_cast<uint32_t>(FilterType::LOWPASS));
        m_type->setValueChanged([this]() {
            uint32_t type = m_type->valueUint32();
            if (type >= static_cast<uint32_t>(FilterType::_FilterTypeCount)) throw std::out_of_range("Filter type exceeds index of known types");
            m_hasJustReset = true;  // reset filter coeffs
        });
    }

    virtual ~BiquadFilterNodeInternal() 
    {
    }

    virtual void initialize() override {}
    virtual void uninitialize() override {}

    virtual void process(ContextRenderLock & r,  const lab::AudioBus * sourceBus, lab::AudioBus * destinationBus, int framesToProcess) override
    {
        int numberOfChannels = std::min(sourceBus->numberOfChannels(), destinationBus->numberOfChannels());

        // FilterType::NONE is an explicit pass-through/bypass mode.
        if (m_type->valueUint32() == static_cast<uint32_t>(FilterType::FILTER_NONE))
        {
            for (int ch = 0; ch < numberOfChannels; ++ch)
            {
                memcpy(destinationBus->channel(ch)->mutableData(),
                       sourceBus->channel(ch)->data(),
                       sizeof(float) * static_cast<size_t>(framesToProcess));
            }
            return;
        }

        for (int i = m_filters.size(); i < numberOfChannels; ++i)
        {
            m_filters.emplace_back(std::make_unique<Biquad>());
        }

        checkForDirtyCoefficients(r);
        updateCoefficientsIfNecessary(r, true, false);

        for (int ch = 0; ch < numberOfChannels; ++ch)
        {
            m_filters[ch]->process(sourceBus->channel(ch)->data(), destinationBus->channel(ch)->mutableData(), framesToProcess);
        }
    }

    virtual void reset() override {}
    virtual double tailTime(ContextRenderLock & r) const override { return 0.25f; } // fixed 250ms
    virtual double latencyTime(ContextRenderLock & r) const override { return 0; }

    // To prevent audio glitches when parameters are changed,
    // dezippering is used to slowly change the parameters.
    // |useSmoothing| implies that we want to update using the
    // smoothed values. Otherwise the final target values are
    // used. If |forceUpdate| is true, we update the coefficients even
    // if they are not dirty. (Used when computing the frequency
    // response.)
    void checkForDirtyCoefficients(ContextRenderLock & r)
    {
        // Deal with smoothing / de-zippering. Start out assuming filter parameters are not changing.
        // The BiquadDSPKernel objects rely on this value to see if they need to re-compute their internal filter coefficients.
        m_filterCoefficientsDirty = false;
        m_hasSampleAccurateValues = false;

        if (m_frequency->hasSampleAccurateValues() || m_q->hasSampleAccurateValues() || m_gain->hasSampleAccurateValues() || m_detune->hasSampleAccurateValues())
        {
            m_filterCoefficientsDirty = true;
            m_hasSampleAccurateValues = true;
        }
        else
        {
            // Snap to exact values first time after reset, then smooth for subsequent changes.
            if (m_hasJustReset)
            {
                m_frequency->resetSmoothedValue();
                m_q->resetSmoothedValue();
                m_gain->resetSmoothedValue();
                m_detune->resetSmoothedValue();
                m_filterCoefficientsDirty = true;
                m_hasJustReset = false;
            }
            else
            {
                // Smooth all of the filter parameters. If they haven't yet converged to their target value then mark coefficients as dirty.
                bool isStable1 = m_frequency->smooth(r);
                bool isStable2 = m_q->smooth(r);
                bool isStable3 = m_gain->smooth(r);
                bool isStable4 = m_detune->smooth(r);
                if (!(isStable1 && isStable2 && isStable3 && isStable4)) m_filterCoefficientsDirty = true;
            }
        }
    }

    static void configureFilter(Biquad & filter, uint32_t type, double normalizedFrequency,
                                double q_val, double gain)
    {
        switch (type)
        {
            case FilterType::LOWPASS:      filter.setLowpassParams(normalizedFrequency, q_val); break;
            case FilterType::HIGHPASS:     filter.setHighpassParams(normalizedFrequency, q_val); break;
            case FilterType::BANDPASS:     filter.setBandpassParams(normalizedFrequency, q_val); break;
            case FilterType::LOWSHELF:     filter.setLowShelfParams(normalizedFrequency, gain); break;
            case FilterType::HIGHSHELF:    filter.setHighShelfParams(normalizedFrequency, gain); break;
            case FilterType::PEAKING:      filter.setPeakingParams(normalizedFrequency, q_val, gain); break;
            case FilterType::NOTCH:        filter.setNotchParams(normalizedFrequency, q_val); break;
            case FilterType::ALLPASS:      filter.setAllpassParams(normalizedFrequency, q_val); break;
            case FilterType::LOWSHELF_Q:   filter.setLowShelfQParams(normalizedFrequency, q_val, gain); break;
            case FilterType::HIGHSHELF_Q:  filter.setHighShelfQParams(normalizedFrequency, q_val, gain); break;
            default: break;
        }
    }

    static double normalizedFrequencyFor(double freq, double detune, double sampleRate)
    {
        const double nyquist = sampleRate * 0.5;
        double normalizedFrequency = freq / nyquist;
        if (detune)
            normalizedFrequency *= std::pow(2.0, detune / 1200.0);
        return normalizedFrequency;
    }

    void updateCoefficientsIfNecessary(ContextRenderLock & r, bool useSmoothing, bool forceUpdate)
    {
        /* bool isStable1 = */ m_frequency->smooth(r);
        /* bool isStable2 = */ m_q->smooth(r);
        /* bool isStable3 = */ m_gain->smooth(r);
        /* bool isStable4 = */ m_detune->smooth(r);
        
        if (forceUpdate || m_filterCoefficientsDirty)
        {
            double freq;
            double q_val;
            double gain;
            double detune;

            if (m_hasSampleAccurateValues)
            {
                /// @fixme these values should be per sample, not per quantum
                freq = m_frequency->finalValue(r);
                q_val = m_q->finalValue(r);
                gain = m_gain->finalValue(r);
                detune = m_detune->finalValue(r);
            }
            else if (useSmoothing)
            {
                /// @fixme these values should be per sample, not per quantum
                freq = m_frequency->smoothedValue();
                q_val = m_q->smoothedValue();
                gain = m_gain->smoothedValue();
                detune = m_detune->smoothedValue();
            }
            else
            {
                freq = m_frequency->value();
                q_val = m_q->value();
                gain = m_gain->value();
                detune = m_detune->value();
            }

            const double normalizedFrequency = normalizedFrequencyFor(
                freq, detune, r.context()->sampleRate());
            const uint32_t type = m_type->valueUint32();

            // Configure all biquad filters with the new filter parameters for the appropriate type of filter.
            for (auto& filter : m_filters)
                configureFilter(*filter, type, normalizedFrequency, q_val, gain);
        }
    }

    void getFrequencyResponse(ContextRenderLock & r, const std::vector<float> & frequencyHz, std::vector<float> & magResponse, std::vector<float> & phaseResponse)
    {
        if (frequencyHz.size() != magResponse.size() ||
            frequencyHz.size() != phaseResponse.size())
        {
            throw std::invalid_argument(
                "BiquadFilterNode::getFrequencyResponse requires equal-length arrays");
        }
        if (frequencyHz.empty() || !r.context())
            return;

        const double sampleRate = r.context()->sampleRate();
        const double nyquist = sampleRate * 0.5;
        if (!(nyquist > 0.0))
            return;

        // Use the AudioParam values for the current block, matching W3C
        // getFrequencyResponse semantics rather than stale smoothed kernel state.
        const double freq = m_frequency->finalValue(r);
        const double q_val = m_q->finalValue(r);
        const double gain = m_gain->finalValue(r);
        const double detune = m_detune->finalValue(r);
        const double normalized = normalizedFrequencyFor(freq, detune, sampleRate);
        const uint32_t type = m_type->valueUint32();

        Biquad probe;
        configureFilter(probe, type, normalized, q_val, gain);

        for (size_t i = 0; i < frequencyHz.size(); ++i)
        {
            const float hz = frequencyHz[i];
            if (!std::isfinite(hz) || hz < 0.0f || hz > nyquist)
            {
                magResponse[i] = std::numeric_limits<float>::quiet_NaN();
                phaseResponse[i] = std::numeric_limits<float>::quiet_NaN();
                continue;
            }
            const float probeFrequency = static_cast<float>(hz / nyquist);
            float mag = 0.0f;
            float phase = 0.0f;
            probe.getFrequencyResponse(1, &probeFrequency, &mag, &phase);
            magResponse[i] = mag;
            phaseResponse[i] = phase;
        }
    }

    // so DSP kernels know when to re-compute coefficients
    bool m_filterCoefficientsDirty {true};

    // Set to true if any of the filter parameters are sample-accurate.
    bool m_hasSampleAccurateValues {false};

    bool m_hasJustReset {true};

    std::shared_ptr<AudioSetting> m_type;
    std::shared_ptr<AudioParam> m_frequency;
    std::shared_ptr<AudioParam> m_q;
    std::shared_ptr<AudioParam> m_gain;
    std::shared_ptr<AudioParam> m_detune;

    std::vector<std::unique_ptr<Biquad>> m_filters;
};
 
BiquadFilterNode::BiquadFilterNode(AudioContext & ac)
    : AudioBasicProcessorNode(ac, *desc())
{
    biquad_impl = new BiquadFilterNodeInternal(this);
    m_processor.reset(biquad_impl);
    initialize();
}

BiquadFilterNode::~BiquadFilterNode()
{
    if (isInitialized()) uninitialize();
}

void BiquadFilterNode::setType(FilterType type)
{
    biquad_impl->m_type->setUint32(uint32_t(type));
}

void BiquadFilterNode::getFrequencyResponse(ContextRenderLock & r, const std::vector<float> & frequencyHz, std::vector<float> & magResponse, std::vector<float> & phaseResponse)
{
    biquad_impl->getFrequencyResponse(r, frequencyHz, magResponse, phaseResponse);
}

FilterType BiquadFilterNode::type() const
{
    return (FilterType) biquad_impl->m_type->valueUint32();
}

std::shared_ptr<AudioParam> BiquadFilterNode::frequency()
{
    return biquad_impl->m_frequency;
}

std::shared_ptr<AudioParam> BiquadFilterNode::q()
{
    return biquad_impl->m_q;
}

std::shared_ptr<AudioParam> BiquadFilterNode::gain()
{
    return biquad_impl->m_gain;
}

std::shared_ptr<AudioParam> BiquadFilterNode::detune()
{
    return biquad_impl->m_detune;
}

}  // namespace lab
