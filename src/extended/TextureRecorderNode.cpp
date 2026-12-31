// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

#include "LabSound/extended/TextureRecorderNode.h"

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioContext.h"
#include "LabSound/core/AudioDevice.h"
#include "LabSound/core/AudioNodeInput.h"
#include "LabSound/core/AudioNodeOutput.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/DynamicsCompressorNode.h"
#include "LabSound/extended/Registry.h"

#include "internal/Assertions.h"

#include <algorithm>
#include <cmath>

using namespace lab;

namespace lab
{

AudioNodeDescriptor * TextureRecorderNode::desc()
{
    static AudioNodeDescriptor d { nullptr, nullptr, 1 };
    return &d;
}

TextureRecorderNode::TextureRecorderNode(AudioContext & ac, int width, int height, bool mirror)
    : AudioNode(ac, *desc())
    , m_width(width)
    , m_height(height)
    , m_mirror(mirror)
{
    m_sampleRate = ac.sampleRate();

    // three inputs, interpreted as R (low), G (band), B (high)
    addInput(std::unique_ptr<AudioNodeInput>(new AudioNodeInput(this)));
    addInput(std::unique_ptr<AudioNodeInput>(new AudioNodeInput(this)));
    addInput(std::unique_ptr<AudioNodeInput>(new AudioNodeInput(this)));

    initialize();
}

TextureRecorderNode::~TextureRecorderNode()
{
    uninitialize();
}

void TextureRecorderNode::setSize(int w, int h)
{
    m_width = w;
    m_height = h;
}

void TextureRecorderNode::setMirror(bool mirror)
{
    m_mirror = mirror;
}

void TextureRecorderNode::setOverlap(float overlap)
{
    m_overlap = std::max(1.0f, overlap);
}

void TextureRecorderNode::setColorGamma(float gamma)
{
    m_gamma = std::max(0.1f, gamma);
}

// append the first channel of one input to its stream; guards unconnected inputs
static void accumulateInput(ContextRenderLock & r, AudioNode * node, int inputIndex,
                            int bufferSize, std::vector<float> & stream)
{
    auto in = node->input(inputIndex);
    if (!in || !in->isConnected())
        return;

    AudioBus * bus = in->bus(r);
    if (!bus || bus->numberOfChannels() == 0)
        return;

    const float * src = bus->channel(0)->data();
    if (!src)
        return;

    if (stream.capacity() == 0)
        stream.reserve(1024 * 1024);

    for (int i = 0; i < bufferSize; ++i)
        stream.push_back(src[i]);
}

void TextureRecorderNode::process(ContextRenderLock & r, int bufferSize)
{
    AudioBus * outputBus = output(0)->bus(r);

    if (m_recording)
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        accumulateInput(r, this, 0, bufferSize, m_streamR);
        accumulateInput(r, this, 1, bufferSize, m_streamG);
        accumulateInput(r, this, 2, bufferSize, m_streamB);
    }

    // output(0): sum the three inputs to mono, so the node remains pullable
    // (and optionally monitorable) when connected to a destination.
    if (!outputBus)
        return;

    outputBus->zero();
    AudioChannel * outChannel = outputBus->channel(0);
    float * dst = outChannel->mutableData();
    const int outLen = outputBus->length();

    for (int idx = 0; idx < 3; ++idx)
    {
        auto in = input(idx);
        if (!in || !in->isConnected())
            continue;

        AudioBus * inBus = in->bus(r);
        if (!inBus || inBus->numberOfChannels() == 0)
            continue;

        const float * src = inBus->channel(0)->data();
        if (!src)
            continue;

        const int n = std::min(outLen, inBus->length());
        for (int i = 0; i < n; ++i)
            dst[i] += src[i];
    }
}

float TextureRecorderNode::recordedLengthInSeconds() const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    size_t numSamples = m_streamR.size();
    numSamples = std::min(numSamples, m_streamG.size());
    numSamples = std::min(numSamples, m_streamB.size());
    if (m_sampleRate <= 0.f)
        return 0.f;
    return static_cast<float>(numSamples) / m_sampleRate;
}

AudioTextureData TextureRecorderNode::createTextureData() const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    AudioTextureConfig config;
    config.width = m_width;
    config.height = m_height;
    config.mirror = m_mirror;
    config.overlap = std::max(1.0f, m_overlap);
    config.gamma = std::max(0.1f, m_gamma);
    size_t numSamples = m_streamR.size();
    numSamples = std::min(numSamples, m_streamG.size());
    numSamples = std::min(numSamples, m_streamB.size());
    return RenderAudioTexture(m_streamR.data(), m_streamG.data(), m_streamB.data(),
                              static_cast<int>(numSamples),
                              static_cast<int>(m_sampleRate + 0.5f), config);
}

bool TextureRecorderNode::writePNG(const std::string & filename)
{
    const AudioTextureData data = createTextureData();
    if (!data.valid())
        return false;
    return WriteAudioTexturePng(data, filename);
}

void TextureRecorderNode::reset(ContextRenderLock & r)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_streamR.clear();
    m_streamG.clear();
    m_streamB.clear();
}

//--------------------------------------------------------------------------
// AudioTextureFixture
//--------------------------------------------------------------------------

AudioTextureFixture::AudioTextureFixture(AudioContext & ac, int width, int height, bool mirror)
{
    m_tex = std::make_shared<TextureRecorderNode>(ac, width, height, mirror);

    m_lowFilter = std::make_shared<BiquadFilterNode>(ac);
    m_bandFilter = std::make_shared<BiquadFilterNode>(ac);
    m_highFilter = std::make_shared<BiquadFilterNode>(ac);

    // Speech-oriented split (R = voicing/body, G = vowels/intelligibility,
    // B = consonants/transients):
    //
    //  Low  (R): LOWPASS 300 Hz  - vocal fundamental + body. Male F0 ~85-180 Hz
    //            and female F0 ~165-255 Hz both sit under this, plus low-formant
    //            energy, so voiced speech reads as a warm base for either gender.
    m_lowFilter->setType(lab::LOWPASS);
    m_lowFilter->frequency()->setValue(300.f);

    //  Band (G): BANDPASS ~1500 Hz, Q ~0.9 - the vowel-formant / intelligibility
    //            core (F1-F2 for both male and female voices, roughly 500-2500 Hz).
    //            This is the "speech presence" band; a moderate Q keeps it broad
    //            enough to track either voice without being smeared into the body.
    m_bandFilter->setType(lab::BANDPASS);
    m_bandFilter->frequency()->setValue(1500.f);
    m_bandFilter->q()->setValue(0.9f);

    //  High (B): HIGHPASS 3500 Hz - sibilants (s, sh, f) and plosive bursts
    //            (t, k, p). Isolating this transient/fricative band (rather than
    //            the old 800 Hz, which overlapped the voiced formants) lets
    //            plosives bleed into the high channel as useful blue signal.
    m_highFilter->setType(lab::HIGHPASS);
    m_highFilter->frequency()->setValue(3500.f);

    m_lowComp = std::make_shared<DynamicsCompressorNode>(ac);
    m_bandComp = std::make_shared<DynamicsCompressorNode>(ac);
    m_highComp = std::make_shared<DynamicsCompressorNode>(ac);

    // Lift the sibilants. LabSound's compressor applies an internal makeup gain
    // that grows as the threshold drops and the ratio rises, so a low threshold
    // + strong ratio on the high band raises quiet fricative/plosive energy to a
    // visible level. A fast attack lets the meter catch transient plosive bursts.
    m_highComp->threshold()->setValue(-45.f);  // dB; well below the quiet sibilant floor
    m_highComp->knee()->setValue(10.f);
    m_highComp->ratio()->setValue(6.f);
    m_highComp->attack()->setValue(0.002f);    // seconds; snappy onset
    m_highComp->release()->setValue(0.08f);

    // filter -> compressor
    ac.connect(m_lowComp, m_lowFilter, 0, 0);
    ac.connect(m_bandComp, m_bandFilter, 0, 0);
    ac.connect(m_highComp, m_highFilter, 0, 0);

    // compressor -> tex input 0/1/2 (R/G/B)
    ac.connect(m_tex, m_lowComp, 0, 0);
    ac.connect(m_tex, m_bandComp, 1, 0);
    ac.connect(m_tex, m_highComp, 2, 0);

    // tex -> destination (so the graph is pulled)
    ac.connect(ac.destinationNode(), m_tex, 0, 0);
}

void AudioTextureFixture::connectInput(AudioContext & ac, std::shared_ptr<AudioNode> source)
{
    ac.connect(m_lowFilter, source, 0, 0);
    ac.connect(m_bandFilter, source, 0, 0);
    ac.connect(m_highFilter, source, 0, 0);
}

}  // namespace lab
