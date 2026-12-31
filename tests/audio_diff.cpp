// audio_diff.cpp
#include "audio_diff.h"

#include "kissfft/kissfft.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <vector>

namespace lab
{
namespace testing
{
namespace
{

void AccSpectrum(const AudioBufferDesc & buf, int channel, int fftSize,
                 std::vector<double> * power)
{
    using Cpx = std::complex<float>;
    const int frames = buf.frames;
    if (!buf.channels || channel < 0 || channel >= buf.channelCount || frames <= 0)
        return;
    const float * src = buf.channels[channel];
    if (!src)
        return;
    const int nfft = std::max(2, fftSize);
    std::vector<float> window(static_cast<size_t>(nfft));
    for (int i = 0; i < nfft; ++i)
    {
        if (i == 0)
            window[static_cast<size_t>(i)] = 0.0f;
        else
            window[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(
                2.0f * 3.14159265358979323846f * float(i) /
                float(nfft - 1)));
    }
    kissfft<float> fft(nfft, false);
    std::vector<Cpx> in(static_cast<size_t>(nfft));
    std::vector<Cpx> out(static_cast<size_t>(nfft));
    const int hop = std::max(1, nfft / 2);
    for (int start = 0; start < frames; start += hop)
    {
        std::fill(in.begin(), in.end(), Cpx(0.0f, 0.0f));
        for (int i = 0; i < nfft && start + i < frames; ++i)
            in[static_cast<size_t>(i)] = Cpx(src[start + i] * window[static_cast<size_t>(i)], 0.0f);
        fft.transform(in.data(), out.data());
        if (power->size() < static_cast<size_t>(nfft))
            power->assign(static_cast<size_t>(nfft), 0.0);
        for (int i = 0; i <= nfft / 2; ++i)
        {
            const double re = double(out[static_cast<size_t>(i)].real());
            const double im = double(out[static_cast<size_t>(i)].imag());
            (*power)[static_cast<size_t>(i)] += re * re + im * im;
        }
        if (start + nfft >= frames)
            break;
    }
}

bool ValidDesc(const AudioBufferDesc & d)
{
    if (d.channelCount <= 0 || d.frames <= 0)
        return false;
    if (!d.channels)
        return false;
    for (int c = 0; c < d.channelCount; ++c)
        if (!d.channels[c])
            return false;
    return true;
}

} // namespace

AudioDiffMetrics DiffAudioBuffers(const AudioBufferDesc & reference,
                                  const AudioBufferDesc & test,
                                  double sampleTolerance, int fftSize)
{
    AudioDiffMetrics m;
    m.fftSize = std::max(2, fftSize);
    m.referenceFrames = reference.frames;
    m.testFrames = test.frames;
    m.channels = std::min(reference.channelCount, test.channelCount);
    m.sampleRate = reference.sampleRate;
    const bool valid = ValidDesc(reference) && ValidDesc(test);
    m.formatMatch = valid && reference.channelCount == test.channelCount &&
                    reference.frames == test.frames &&
                    reference.sampleRate == test.sampleRate;
    if (!m.formatMatch)
    {
        m.sampleAccurate = false;
        m.maxAbsError = std::numeric_limits<double>::infinity();
        m.rmsError = std::numeric_limits<double>::infinity();
        m.firstMismatchFrame = 0;
        return m;
    }

    const int frames = reference.frames;
    double maxErr = 0.0;
    double sumAbsErr = 0.0;
    double sumSqErr = 0.0;
    double sumSqRef = 0.0;
    int64_t firstMismatch = -1;
    std::vector<double> refPower(static_cast<size_t>(m.fftSize), 0.0);
    std::vector<double> errPower(static_cast<size_t>(m.fftSize), 0.0);
    for (int c = 0; c < m.channels; ++c)
    {
        const float * r = reference.channels[c];
        const float * t = test.channels[c];
        std::vector<float> errChannel(static_cast<size_t>(frames), 0.0f);
        for (int i = 0; i < frames; ++i)
        {
            const double d = double(t[i]) - double(r[i]);
            const double ad = std::fabs(d);
            if (ad > maxErr)
                maxErr = ad;
            sumAbsErr += ad;
            sumSqErr += d * d;
            sumSqRef += double(r[i]) * double(r[i]);
            errChannel[static_cast<size_t>(i)] = float(d);
            if (firstMismatch < 0 && ad > sampleTolerance)
                firstMismatch = int64_t(i);
        }
        const float * errPtr = errChannel.data();
        AudioBufferDesc errDesc;
        errDesc.channels = &errPtr;
        errDesc.channelCount = 1;
        errDesc.frames = frames;
        errDesc.sampleRate = reference.sampleRate;
        AccSpectrum(reference, c, m.fftSize, &refPower);
        AccSpectrum(errDesc, 0, m.fftSize, &errPower);
    }
    const double totalSamples = double(std::max(1, frames * m.channels));
    m.maxAbsError = maxErr;
    m.meanAbsError = sumAbsErr / totalSamples;
    m.rmsError = std::sqrt(sumSqErr / totalSamples);
    m.referenceRms = std::sqrt(sumSqRef / totalSamples);
    m.firstMismatchFrame = firstMismatch;
    m.sampleAccurate = firstMismatch < 0 && maxErr <= sampleTolerance;

    m.snrDb = sumSqErr <= 0.0 ? std::numeric_limits<double>::infinity()
                              : 10.0 * std::log10(std::max(sumSqRef, 1e-30) / sumSqErr);
    double sumRefP = 0.0, sumErrP = 0.0;
    for (int i = 0; i <= m.fftSize / 2; ++i)
    {
        sumRefP += refPower[static_cast<size_t>(i)];
        sumErrP += errPower[static_cast<size_t>(i)];
    }
    m.spectralSnrDb = sumErrP <= 0.0
                          ? std::numeric_limits<double>::infinity()
                          : 10.0 * std::log10(std::max(sumRefP, 1e-30) / sumErrP);
    double dot = 0.0, normRef = 0.0, normTest = 0.0;
    std::vector<double> testPower(static_cast<size_t>(m.fftSize), 0.0);
    for (int c = 0; c < m.channels; ++c)
        AccSpectrum(test, c, m.fftSize, &testPower);
    for (int i = 0; i <= m.fftSize / 2; ++i)
    {
        const double a = std::sqrt(refPower[static_cast<size_t>(i)]);
        const double b = std::sqrt(testPower[static_cast<size_t>(i)]);
        dot += a * b;
        normRef += a * a;
        normTest += b * b;
    }
    m.spectralCosine = (normRef > 0.0 && normTest > 0.0)
                           ? dot / std::sqrt(normRef * normTest)
                           : (normRef == 0.0 && normTest == 0.0 ? 1.0 : 0.0);
    m.spectralBlocks = (frames + m.fftSize / 2 - 1) / std::max(1, m.fftSize / 2);
    return m;
}

} // namespace testing
} // namespace lab
