// License: BSD 2 Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "LabSound/extended/ADSRNode.h"
#include "LabSound/extended/AudioContextLock.h"
#include "LabSound/core/AudioNodeInput.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/core/AudioProcessor.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/extended/Registry.h"
#include "LabSound/extended/VectorMath.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace lab
{
    ///////////////////////////////////////////
    // ADSRNode::ADSRNodeImpl Implementation //
    ///////////////////////////////////////////

    static AudioParamDescriptor s_adsrParams[] = {{"gate", "GATE", 0, 0, 1}, nullptr};
    static AudioSettingDescriptor s_adsrSettings[] = {
        {"oneShot",      "ONE!", SettingType::Bool},
        {"attackTime",   "ATKT", SettingType::Float},
        {"attackLevel",  "ATKL", SettingType::Float},
        {"decayTime",    "DCYT", SettingType::Float},
        {"sustainTime",  "SUST", SettingType::Float},
        {"sustainLevel", "SUSL", SettingType::Float},
        {"releaseTime",  "RELT", SettingType::Float}, nullptr};

    AudioNodeDescriptor * ADSRNode::desc()
    {
        static AudioNodeDescriptor d {s_adsrParams, s_adsrSettings, 1};
        return &d;
    }

    class ADSRNode::ADSRNodeImpl : public lab::AudioProcessor
    {
    public:
        float cached_sample_rate = 48000.f;   // typical default

        ADSRNodeImpl() : AudioProcessor()
        {
            envelope.reserve(AudioNode::ProcessingSizeInFrames * 4);
        }

        virtual ~ADSRNodeImpl() {}

        virtual void initialize() override { }
        virtual void uninitialize() override { }

        static float SanitizeDuration(float seconds)
        {
            return (std::isfinite(seconds) && seconds > 0.f) ? seconds : 0.f;
        }

        static float SanitizeLevel(float level)
        {
            if (!std::isfinite(level))
                return 0.f;
            return std::max(0.f, level);
        }

        void resetEnvelope()
        {
            state = ADSRState::IDLE;
            gateOpen = false;
            currentEnvelope = 0.f;
            rampTarget = 0.f;
            rampRemaining = 0.f;
            rampStep = 0.f;
            sustainRemaining = 0.f;
            autoReleaseAfterSustain = false;
        }

        void startRamp(ADSRState newState, float target, float frames)
        {
            state = newState;
            rampTarget = target;
            const float delta = target - currentEnvelope;
            if (std::isfinite(frames) && frames > 0.f && delta != 0.f)
            {
                rampRemaining = frames;
                rampStep = delta / frames;
            }
            else
            {
                rampRemaining = 0.f;
                rampStep = 0.f;
            }
        }

        void beginAttack(bool gateConnected, bool oneShot)
        {
            const float attackLevel = SanitizeLevel(m_attackLevel->valueFloat());
            const float attackTime = SanitizeDuration(m_attackTime->valueFloat());
            const float delta = attackLevel - currentEnvelope;

            // Preserve LabSound's retrigger timing: attack duration is
            // proportionally shorter when starting from a non-zero level.
            float frames = 0.f;
            if (attackTime > 0.f && delta != 0.f)
            {
                if (attackLevel > 0.f && delta > 0.f)
                    frames = attackTime * cached_sample_rate * (delta / attackLevel);
                else
                    frames = attackTime * cached_sample_rate;
            }

            autoReleaseAfterSustain = (!gateConnected || oneShot);
            startRamp(ADSRState::ATTACK, attackLevel, frames);
        }

        void enterDecay()
        {
            const float sustainLevel = SanitizeLevel(m_sustainLevel->valueFloat());
            const float decayTime = SanitizeDuration(m_decayTime->valueFloat());
            startRamp(ADSRState::DECAY, sustainLevel, decayTime * cached_sample_rate);
        }

        void enterSustain()
        {
            state = ADSRState::SUSTAIN;
            rampRemaining = 0.f;
            rampStep = 0.f;
            if (autoReleaseAfterSustain)
            {
                const float sustainFrames = SanitizeDuration(m_sustainTime->valueFloat()) * cached_sample_rate;
                sustainRemaining = std::isfinite(sustainFrames) ? sustainFrames : 0.f;
            }
            else
                sustainRemaining = 0.f;
        }

        void enterRelease()
        {
            const float releaseTime = SanitizeDuration(m_releaseTime->valueFloat());
            startRamp(ADSRState::RELEASE, 0.f, releaseTime * cached_sample_rate);
        }

        void advanceEnvelope()
        {
            // A loop is used so zero-duration segments can be crossed in the
            // same sample, matching the original queued-segment semantics.
            for (int guard = 0; guard < 8; ++guard)
            {
                switch (state)
                {
                    case ADSRState::IDLE:
                        currentEnvelope = 0.f;
                        return;

                    case ADSRState::ATTACK:
                        if (rampRemaining <= 0.f)
                        {
                            currentEnvelope = rampTarget;
                            enterDecay();
                            continue;
                        }
                        currentEnvelope += rampStep;
                        rampRemaining -= 1.f;
                        if (rampRemaining <= 0.f)
                        {
                            currentEnvelope = rampTarget;
                            enterDecay();
                        }
                        return;

                    case ADSRState::DECAY:
                        if (rampRemaining <= 0.f)
                        {
                            currentEnvelope = rampTarget;
                            enterSustain();
                            continue;
                        }
                        currentEnvelope += rampStep;
                        rampRemaining -= 1.f;
                        if (rampRemaining <= 0.f)
                        {
                            currentEnvelope = rampTarget;
                            enterSustain();
                        }
                        return;

                    case ADSRState::SUSTAIN:
                        if (!autoReleaseAfterSustain)
                            return;
                        if (sustainRemaining <= 0.f)
                        {
                            enterRelease();
                            continue;
                        }
                        sustainRemaining -= 1.f;
                        return;

                    case ADSRState::RELEASE:
                        if (rampRemaining <= 0.f)
                        {
                            currentEnvelope = 0.f;
                            state = ADSRState::IDLE;
                            return;
                        }
                        currentEnvelope += rampStep;
                        rampRemaining -= 1.f;
                        if (rampRemaining <= 0.f)
                        {
                            currentEnvelope = 0.f;
                            state = ADSRState::IDLE;
                        }
                        return;
                }
            }
        }

        // Processes the source to destination bus. The number of channels must match in source and destination.
        virtual void process(ContextRenderLock & r, const lab::AudioBus * sourceBus, lab::AudioBus* destinationBus, int framesToProcess) override
        {
            if (!destinationBus->numberOfChannels())
                return;

            if (!sourceBus->numberOfChannels())
            {
                destinationBus->zero();
                return;
            }

            if (framesToProcess != _gateArray.size())
                _gateArray.resize(framesToProcess);
            if (envelope.size() != framesToProcess)
                envelope.resize(framesToProcess);

            // scan the gate signal
            const bool gate_is_connected = m_gate->hasSampleAccurateValues();
            if (gate_is_connected)
            {
                m_gate->calculateSampleAccurateValues(r, _gateArray.data(), framesToProcess);

                // threshold the gate to on or off
                for (int i = 0; i < framesToProcess; ++i)
                    _gateArray[i] = _gateArray[i] > 0 ? 1.f : 0.f;
            }
            else
            {
                float g = m_gate->value();
                // threshold the gate to on or off
                for (int i = 0; i < framesToProcess; ++i)
                    _gateArray[i] = g > 0 ? 1.f : 0.f;
            }

            // oneshot == false means gate controls Attack/Sustain
            // oneshot == true means sustainTime controls sustain and auto-release
            const bool oneshot = m_oneShot->valueBool();

            cached_sample_rate = r.context()->sampleRate();
            for (int i = 0; i < framesToProcess; ++i)
            {
                const bool gateOn = _gateArray[i] > 0.f;
                if (!gateOpen && gateOn)
                {
                    // Rising gate edge: start attack from the current envelope level.
                    gateOpen = true;
                    beginAttack(gate_is_connected, oneshot);
                    envelope[i] = currentEnvelope;
                }
                else if (gateOpen && !gateOn)
                {
                    // Falling gate edge: release from the current level.
                    gateOpen = false;
                    if (state != ADSRState::IDLE && currentEnvelope > 0.f)
                        enterRelease();
                    else
                    {
                        currentEnvelope = 0.f;
                        state = ADSRState::IDLE;
                    }
                    envelope[i] = currentEnvelope;
                }
                else
                {
                    advanceEnvelope();
                    envelope[i] = currentEnvelope;
                }
            }

            destinationBus->copyWithSampleAccurateGainValuesFrom(*sourceBus, envelope.data(), framesToProcess);
        }

        virtual void reset() override
        {
            resetEnvelope();
        }

        virtual double tailTime(ContextRenderLock & r) const override { return 0; }
        virtual double latencyTime(ContextRenderLock & r) const override { return 0; }

        ADSRState state{ ADSRState::IDLE };
        bool gateOpen{ false };

        float currentEnvelope{ 0.f };
        float rampTarget{ 0.f };
        float rampRemaining{ 0.f };
        float rampStep{ 0.f };
        float sustainRemaining{ 0.f };
        bool autoReleaseAfterSustain{ false };

        std::vector<float> envelope;
        std::vector<float> _gateArray;

        std::shared_ptr<AudioParam> m_gate;

        std::shared_ptr<AudioSetting> m_oneShot;
        std::shared_ptr<AudioSetting> m_attackTime;
        std::shared_ptr<AudioSetting> m_attackLevel;
        std::shared_ptr<AudioSetting> m_decayTime;
        std::shared_ptr<AudioSetting> m_sustainTime;
        std::shared_ptr<AudioSetting> m_sustainLevel;
        std::shared_ptr<AudioSetting> m_releaseTime;
    };

    /////////////////////
    // Public ADSRNode //
    /////////////////////

    ADSRNode::ADSRNode(AudioContext& ac)
        : AudioNode(ac, *desc())
        , adsr_impl(new ADSRNodeImpl)
    {
        addInput(std::unique_ptr<AudioNodeInput>(new AudioNodeInput(this)));

        adsr_impl->m_gate = param("gate");

        adsr_impl->m_oneShot = setting("oneShot");
        adsr_impl->m_oneShot->setBool(true);

        adsr_impl->m_attackTime = setting("attackTime");
        adsr_impl->m_attackTime->setFloat(1.125f);  // 125ms

        adsr_impl->m_attackLevel = setting("attackLevel");
        adsr_impl->m_attackLevel->setFloat(1.0f);  // 1.0f

        adsr_impl->m_decayTime = setting("decayTime");
        adsr_impl->m_decayTime->setFloat(0.125f);  // 125ms

        adsr_impl->m_sustainTime = setting("sustainTime");
        adsr_impl->m_sustainTime->setFloat(0.125f);  // 125ms

        adsr_impl->m_sustainLevel = setting("sustainLevel");
        adsr_impl->m_sustainLevel->setFloat(0.5f);  // 0.5f

        adsr_impl->m_releaseTime = setting("releaseTime");
        adsr_impl->m_releaseTime->setFloat(0.125f);  // 125ms

        initialize();
    }

    ADSRNode::~ADSRNode()
    {
        uninitialize();
        delete adsr_impl;
    }

    std::shared_ptr<AudioParam> ADSRNode::gate() const
    {
        return adsr_impl->m_gate;
    }

    void ADSRNode::set(float attack_time, float attack_level,
        float decay_time, float sustain_time, float sustain_level,
        float release_time)
    {
        adsr_impl->m_attackTime->setFloat(attack_time);
        adsr_impl->m_attackLevel->setFloat(attack_level);
        adsr_impl->m_decayTime->setFloat(decay_time);
        adsr_impl->m_sustainTime->setFloat(sustain_time);
        adsr_impl->m_sustainLevel->setFloat(sustain_level);
        adsr_impl->m_releaseTime->setFloat(release_time);
    }

    // clang-format off
    std::shared_ptr<AudioSetting> ADSRNode::oneShot() const      { return adsr_impl->m_oneShot;      }
    std::shared_ptr<AudioSetting> ADSRNode::attackTime() const   { return adsr_impl->m_attackTime;   }
    std::shared_ptr<AudioSetting> ADSRNode::attackLevel() const  { return adsr_impl->m_attackLevel;  }
    std::shared_ptr<AudioSetting> ADSRNode::decayTime() const    { return adsr_impl->m_decayTime;    }
    std::shared_ptr<AudioSetting> ADSRNode::sustainTime() const  { return adsr_impl->m_sustainTime;  }
    std::shared_ptr<AudioSetting> ADSRNode::sustainLevel() const { return adsr_impl->m_sustainLevel; }
    std::shared_ptr<AudioSetting> ADSRNode::releaseTime() const  { return adsr_impl->m_releaseTime;  }
    // clang-format on

    bool ADSRNode::finished(ContextRenderLock& r)
    {
        if (!r.context())
            return true;
        return adsr_impl->state == ADSRState::IDLE;
    }

    ADSRState ADSRNode::state() const
    {
        return adsr_impl->state;
    }

    void ADSRNode::process(ContextRenderLock& r, int bufferSize)
    {
        AudioBus* destinationBus = output(0)->bus(r);
        AudioBus* sourceBus = input(0)->bus(r);
        if (!isInitialized() || !input(0)->isConnected())
        {
            destinationBus->zero();
            return;
        }

        int numberOfInputChannels = input(0)->numberOfChannels(r);
        if (numberOfInputChannels != output(0)->numberOfChannels())
        {
            output(0)->setNumberOfChannels(r, numberOfInputChannels);
            destinationBus = output(0)->bus(r);
        }

        // process entire buffer
        adsr_impl->process(r, sourceBus, destinationBus, bufferSize);
    }

    void ADSRNode::reset(ContextRenderLock&)
    {
        gate()->setValue(0.f);
        adsr_impl->reset();
    }

} // End namespace lab
