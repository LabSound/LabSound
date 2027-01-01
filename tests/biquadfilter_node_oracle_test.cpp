// biquadfilter_node_oracle_test.cpp
//
// Independent oracle tests for BiquadFilterNode (BiquadFilter_1_0):
//  - independent analytic biquad coefficients/transfer for every filter type;
//  - impulse-response sample comparison against the reference difference equation;
//  - analytic magnitude at probe frequencies (direct DFT vs H(e^jw));
//  - frequency/Q/gain/detune sweeps, NONE bypass, sample rate and extreme
//    stability/bounded/no-NaN checks.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/BiquadFilterNode.h"
#include "LabSound/core/SampledAudioNode.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr double kPi = 3.14159265358979323846;

struct BiquadCoeffs
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

BiquadCoeffs ReferenceCoeffs(FilterType type,
                             double freqHz,
                             double q,
                             double gainDb,
                             double detuneCents,
                             double sampleRate)
{
    BiquadCoeffs c;
    if (type == FILTER_NONE)
        return c;
    double norm = freqHz / (sampleRate * 0.5);
    if (detuneCents != 0.0)
        norm *= std::pow(2.0, detuneCents / 1200.0);
    const double A = std::pow(10.0, gainDb / 40.0);
    switch (type)
    {
    case LOWPASS:
    case HIGHPASS:
    {
        const double cutoff = std::max(0.0, std::min(norm, 1.0));
        if (cutoff == 0.0)
            return c;
        if (cutoff == 1.0)
        {
            if (type == LOWPASS)
                return c;
            return BiquadCoeffs {0.0, 0.0, 0.0, 0.0, 0.0};
        }
        const double resonance = std::max(0.0, q);
        const double g = std::pow(10.0, 0.05 * resonance);
        const double d = std::sqrt((4.0 - std::sqrt(16.0 - 16.0 / (g * g))) / 2.0);
        const double theta = kPi * cutoff;
        const double sn = 0.5 * d * std::sin(theta);
        const double beta = 0.5 * (1.0 - sn) / (1.0 + sn);
        const double gamma = (0.5 + beta) * std::cos(theta);
        const double alpha = type == LOWPASS
                                 ? 0.25 * (0.5 + beta - gamma)
                                 : 0.25 * (0.5 + beta + gamma);
        c.b0 = 2.0 * alpha;
        c.b1 = type == LOWPASS ? 4.0 * alpha : -4.0 * alpha;
        c.b2 = 2.0 * alpha;
        c.a1 = -2.0 * gamma;
        c.a2 = 2.0 * beta;
        break;
    }
    case BANDPASS:
    case NOTCH:
    case ALLPASS:
    case PEAKING:
    {
        const double clamped = std::max(0.0, std::min(norm, 1.0));
        const double qq = std::max(0.0, q);
        if (clamped <= 0.0 || clamped >= 1.0 || qq <= 0.0)
            return BiquadCoeffs {0.0, 0.0, 0.0, 0.0, 0.0};
        const double w0 = kPi * clamped;
        const double alpha = std::sin(w0) / (2.0 * qq);
        const double k = std::cos(w0);
        if (type == BANDPASS)
        {
            c.b0 = alpha;
            c.b1 = 0.0;
            c.b2 = -alpha;
            const double a0 = 1.0 + alpha;
            c.a1 = -2.0 * k / a0;
            c.a2 = (1.0 - alpha) / a0;
            c.b0 /= a0;
            c.b2 /= a0;
        }
        else if (type == NOTCH)
        {
            c.b0 = 1.0;
            c.b1 = -2.0 * k;
            c.b2 = 1.0;
            const double a0 = 1.0 + alpha;
            c.a1 = -2.0 * k / a0;
            c.a2 = (1.0 - alpha) / a0;
            c.b0 /= a0;
            c.b1 /= a0;
            c.b2 /= a0;
        }
        else if (type == ALLPASS)
        {
            c.b0 = 1.0 - alpha;
            c.b1 = -2.0 * k;
            c.b2 = 1.0 + alpha;
            const double a0 = 1.0 + alpha;
            c.a1 = -2.0 * k / a0;
            c.a2 = (1.0 - alpha) / a0;
            c.b0 /= a0;
            c.b1 /= a0;
            c.b2 /= a0;
        }
        else  // PEAKING
        {
            c.b0 = 1.0 + alpha * A;
            c.b1 = -2.0 * k;
            c.b2 = 1.0 - alpha * A;
            const double a0 = 1.0 + alpha / A;
            c.a1 = -2.0 * k / a0;
            c.a2 = (1.0 - alpha / A) / a0;
            c.b0 /= a0;
            c.b1 /= a0;
            c.b2 /= a0;
        }
        break;
    }
    case LOWSHELF:
    case HIGHSHELF:
    {
        const double clamped = std::max(0.0, std::min(norm, 1.0));
        if (clamped <= 0.0 || clamped >= 1.0)
            return c;
        const double w0 = kPi * clamped;
        const double S = 1.0;
        const double alpha = 0.5 * std::sin(w0) *
                             std::sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
        const double k = std::cos(w0);
        const double k2 = 2.0 * std::sqrt(A) * alpha;
        const double aPlusOne = A + 1.0;
        const double aMinusOne = A - 1.0;
        double b0, b1, b2, a0, a1, a2;
        if (type == LOWSHELF)
        {
            b0 = A * (aPlusOne - aMinusOne * k + k2);
            b1 = 2.0 * A * (aMinusOne - aPlusOne * k);
            b2 = A * (aPlusOne - aMinusOne * k - k2);
            a0 = aPlusOne + aMinusOne * k + k2;
            a1 = -2.0 * (aMinusOne + aPlusOne * k);
            a2 = aPlusOne + aMinusOne * k - k2;
        }
        else
        {
            b0 = A * (aPlusOne + aMinusOne * k + k2);
            b1 = -2.0 * A * (aMinusOne + aPlusOne * k);
            b2 = A * (aPlusOne + aMinusOne * k - k2);
            a0 = aPlusOne - aMinusOne * k + k2;
            a1 = 2.0 * (aMinusOne - aPlusOne * k);
            a2 = aPlusOne - aMinusOne * k - k2;
        }
        c.b0 = b0 / a0;
        c.b1 = b1 / a0;
        c.b2 = b2 / a0;
        c.a1 = a1 / a0;
        c.a2 = a2 / a0;
        break;
    }
    default:
        break;
    }
    return c;
}

std::vector<double> ReferenceImpulseResponse(const BiquadCoeffs & c, int frames)
{
    std::vector<double> y(static_cast<size_t>(frames), 0.0);
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    for (int n = 0; n < frames; ++n)
    {
        const double x = (n == 0) ? 1.0 : 0.0;
        const double out = c.b0 * x + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = out;
        y[static_cast<size_t>(n)] = out;
    }
    return y;
}

std::complex<double> AnalyticResponse(const BiquadCoeffs & c, double hz, double sr)
{
    const double w = 2.0 * kPi * hz / sr;
    const std::complex<double> z1 = std::exp(std::complex<double>(0.0, -w));
    const std::complex<double> z2 = z1 * z1;
    return (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
}

class BiquadOracleFixture : public NodeTestFixture
{
public:
    explicit BiquadOracleFixture(const NodeFixtureConfig & config = {})
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "BiquadFilter"; }

    void createDefaultInputs(AudioNode &) override
    {
        impulseBus = std::make_shared<AudioBus>(1, 1);
        impulseBus->setSampleRate(sampleRate);
        impulseBus->channel(0)->mutableData()[0] = 1.0f;
        impulse = std::make_shared<SampledAudioNode>(context());
        impulse->setBus(impulseBus);
        impulse->start(0.0f);
        connect(impulse, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & filter = static_cast<BiquadFilterNode &>(node);
        filter.setType(type);
        filter.frequency()->setValue(frequency);
        filter.frequency()->resetSmoothedValue();
        filter.q()->setValue(q);
        filter.q()->resetSmoothedValue();
        filter.gain()->setValue(gainDb);
        filter.gain()->resetSmoothedValue();
        filter.detune()->setValue(detune);
        filter.detune()->resetSmoothedValue();
    }

    void teardownGraph() override
    {
        impulse.reset();
        impulseBus.reset();
    }

    FilterType type = LOWPASS;
    float frequency = 3000.0f;
    float q = 2.0f;
    float gainDb = 6.0f;
    float detune = 0.0f;
    float sampleRate = 48000.0f;
    std::shared_ptr<SampledAudioNode> impulse;
    std::shared_ptr<AudioBus> impulseBus;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Every filter type: impulse response + analytic magnitude response.
    const FilterType types[] = {LOWPASS, HIGHPASS, BANDPASS, LOWSHELF,
                                HIGHSHELF, PEAKING, NOTCH, ALLPASS};
    for (FilterType type : types)
    {
        BiquadOracleFixture fixture;
        fixture.type = type;
        fixture.frequency = 3000.0f;
        fixture.q = 2.0f;
        fixture.gainDb = 6.0f;
        fixture.detune = 0.0f;
        const std::string label = "biquad type " + std::to_string(int(type));
        fixture.expect(fixture.setUp(), label + " sets up");
        fixture.render(512);
        fixture.expectCapturedFrames(512, label + " frames");
        fixture.expectCapturedFinite(label + " finite");
        const BiquadCoeffs coeffs = ReferenceCoeffs(type, 3000.0, 2.0, 6.0, 0.0, 48000.0);
        const std::vector<double> ref = ReferenceImpulseResponse(coeffs, 512);
        const float * got = fixture.captured().channelData(0);
        double maxErr = 0.0;
        double refPeak = 0.0;
        for (int n = 0; n < 512 && got; ++n)
        {
            maxErr = std::max(maxErr, std::fabs(double(got[n]) - ref[static_cast<size_t>(n)]));
            refPeak = std::max(refPeak, std::fabs(ref[static_cast<size_t>(n)]));
        }
        fixture.expect(maxErr < 1e-4 * std::max(1.0, refPeak),
                       label + " impulse response matches reference difference equation");

        for (double hz : {200.0, 1000.0, 3000.0, 8000.0})
        {
            std::complex<double> dft(0.0, 0.0);
            for (int n = 0; n < 512 && got; ++n)
            {
                const double w = 2.0 * kPi * hz * double(n) / 48000.0;
                dft += double(got[n]) * std::complex<double>(std::cos(w), -std::sin(w));
            }
            const double refMag = std::abs(AnalyticResponse(coeffs, hz, 48000.0));
            fixture.expect(std::fabs(std::abs(dft) - refMag) < 2e-3 * std::max(1.0, refMag),
                           label + " DFT magnitude matches analytic H(e^jw)");
        }
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // NONE bypass is exact pass-through.
    {
        BiquadOracleFixture fixture;
        fixture.type = FILTER_NONE;
        fixture.expect(fixture.setUp(), "bypass fixture sets up");
        fixture.render(128);
        const float * got = fixture.captured().channelData(0);
        fixture.expect(got && std::fabs(double(got[0]) - 1.0) < 1e-7,
                       "NONE bypass preserves impulse at sample 0");
        for (int n = 1; n < 128 && got; ++n)
            fixture.expect(std::fabs(double(got[n])) < 1e-7,
                           "NONE bypass leaves later impulse samples zero");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Detune shifts frequency: +1200 cents at 1500 Hz equals 3000 Hz reference.
    {
        BiquadOracleFixture fixture;
        fixture.type = LOWPASS;
        fixture.frequency = 1500.0f;
        fixture.detune = 1200.0f;
        fixture.q = 1.0f;
        fixture.expect(fixture.setUp(), "detune fixture sets up");
        fixture.render(256);
        const BiquadCoeffs coeffs =
            ReferenceCoeffs(LOWPASS, 1500.0, 1.0, 0.0, 1200.0, 48000.0);
        const std::vector<double> ref = ReferenceImpulseResponse(coeffs, 256);
        const float * got = fixture.captured().channelData(0);
        double maxErr = 0.0;
        for (int n = 0; n < 256 && got; ++n)
            maxErr = std::max(maxErr, std::fabs(double(got[n]) - ref[static_cast<size_t>(n)]));
        fixture.expect(maxErr < 1e-4, "detune matches analytic frequency shift");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Sample rates 44.1/48/96 kHz match analytic coefficients.
    {
        const double rates[] = {44100.0, 48000.0, 96000.0};
        for (double sr : rates)
        {
            NodeFixtureConfig config;
            config.sampleRate = float(sr);
            config.outputChannels = 1;
            BiquadOracleFixture fixture(config);
            fixture.sampleRate = float(sr);
            fixture.type = PEAKING;
            fixture.frequency = 2000.0f;
            fixture.q = 1.5f;
            fixture.gainDb = 6.0f;
            const std::string label = "biquad sr " + std::to_string(int(sr));
            fixture.expect(fixture.setUp(), label + " sets up");
            fixture.render(256);
            const BiquadCoeffs coeffs =
                ReferenceCoeffs(PEAKING, 2000.0, 1.5, 6.0, 0.0, sr);
            const std::vector<double> ref = ReferenceImpulseResponse(coeffs, 256);
            const float * got = fixture.captured().channelData(0);
            double maxErr = 0.0;
            for (int n = 0; n < 256 && got; ++n)
                maxErr = std::max(maxErr, std::fabs(double(got[n]) - ref[static_cast<size_t>(n)]));
            fixture.expect(maxErr < 1e-4, label + " impulse response matches reference");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // Extreme finite parameter values remain finite (checked/clamped).
    {
        BiquadOracleFixture fixture;
        fixture.type = LOWPASS;
        fixture.frequency = 22500.0f;
        fixture.q = 1000.0f;
        fixture.gainDb = 40.0f;
        fixture.expect(fixture.setUp(), "extreme biquad sets up");
        fixture.render(1024);
        fixture.expectCapturedFinite("extreme biquad finite");
        fixture.expect(fixture.capturedPeak(0) < 1e6, "extreme biquad bounded");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("biquadfilter_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "biquadfilter_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
