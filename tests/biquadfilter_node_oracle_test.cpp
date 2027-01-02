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
#include "LabSound/extended/AudioContextLock.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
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
    case LOWSHELF_Q:
    case HIGHSHELF_Q:
    {
        const bool high = (type == HIGHSHELF || type == HIGHSHELF_Q);
        const bool useQ = (type == LOWSHELF_Q || type == HIGHSHELF_Q);
        const double clamped = std::max(0.0, std::min(norm, 1.0));
        if (clamped <= 0.0)
        {
            if (!high)
                return c;
            c.b0 = A * A;
            return c;
        }
        if (clamped >= 1.0)
        {
            if (high)
                return c;
            c.b0 = A * A;
            return c;
        }
        const double w0 = kPi * clamped;
        double alpha = 0.0;
        if (useQ)
        {
            const double qq = std::max(q, 1.0e-4);
            alpha = std::sin(w0) / (2.0 * qq);
        }
        else
        {
            const double S = 1.0;
            alpha = 0.5 * std::sin(w0) *
                    std::sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
        }
        const double k = std::cos(w0);
        const double k2 = 2.0 * std::sqrt(A) * alpha;
        const double aPlusOne = A + 1.0;
        const double aMinusOne = A - 1.0;
        double b0, b1, b2, a0, a1, a2;
        if (!high)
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
                                HIGHSHELF, PEAKING, NOTCH, ALLPASS,
                                LOWSHELF_Q, HIGHSHELF_Q};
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

    // Shelf semantics: W3C lowshelf/highshelf honor gain (requiring nonzero
    // gain to see a curve), ignore Q (S=1 fixed shelf), and boost/cut the
    // proper end of the spectrum. The _Q extension uses alpha_Q.
    {
        auto QueryResponse = [](BiquadOracleFixture & fixture, const std::vector<float> & freqs) {
            std::vector<float> mags(freqs.size(), 0.0f);
            std::vector<float> phases(freqs.size(), 0.0f);
            ContextRenderLock lock(&fixture.context(), "biquad shelf response");
            auto * filter = fixture.nodeAs<BiquadFilterNode>();
            if (filter)
                filter->getFrequencyResponse(lock, freqs, mags, phases);
            return mags;
        };

        const std::vector<float> probes = {20.0f, 1000.0f, 23000.0f};
        struct ShelfCase
        {
            FilterType type;
            float gainDb;
            const char * name;
            double low;
            double mid;
            double high;
        };
        const ShelfCase shelfCases[] = {
            {LOWSHELF, 12.0f, "W3C lowshelf +12 dB", 3.9810717, 1.9952623, 1.0},
            {LOWSHELF, -12.0f, "W3C lowshelf -12 dB", 0.25118864, 0.50118723, 1.0},
            {HIGHSHELF, 12.0f, "W3C highshelf +12 dB", 1.0, 1.9952623, 3.9810717},
            {HIGHSHELF, -12.0f, "W3C highshelf -12 dB", 1.0, 0.50118723, 0.25118864},
            {LOWSHELF_Q, 12.0f, "Q lowshelf +12 dB Q=1", 3.9810717, 1.9952623, 1.0},
            {HIGHSHELF_Q, 12.0f, "Q highshelf +12 dB Q=1", 1.0, 1.9952623, 3.9810717},
        };
        for (const ShelfCase & c : shelfCases)
        {
            BiquadOracleFixture fixture;
            fixture.type = c.type;
            fixture.frequency = 1000.0f;
            fixture.q = 1.0f;
            fixture.gainDb = c.gainDb;
            fixture.expect(fixture.setUp(),
                           std::string(c.name) + " fixture sets up: " + fixture.error());
            const std::vector<float> mags = QueryResponse(fixture, probes);
            fixture.expect(mags.size() == probes.size(), std::string(c.name) + " response size");
            if (mags.size() == probes.size())
            {
                fixture.expect(std::fabs(double(mags[0]) - c.low) <= 0.01 * std::max(1.0, c.low),
                               std::string(c.name) + " low-frequency plateau: " +
                                   std::to_string(mags[0]) + " expected " + std::to_string(c.low));
                fixture.expect(std::fabs(double(mags[1]) - c.mid) <= 0.01 * std::max(1.0, c.mid),
                               std::string(c.name) + " midpoint gain: " +
                                   std::to_string(mags[1]) + " expected " + std::to_string(c.mid));
                fixture.expect(std::fabs(double(mags[2]) - c.high) <= 0.01 * std::max(1.0, c.high),
                               std::string(c.name) + " high-frequency plateau: " +
                                   std::to_string(mags[2]) + " expected " + std::to_string(c.high));
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // Default gain=0 shelf is flat (the behavior behind issue #171).
        for (FilterType type : {LOWSHELF, HIGHSHELF})
        {
            BiquadOracleFixture fixture;
            fixture.type = type;
            fixture.frequency = 1000.0f;
            fixture.gainDb = 0.0f;
            fixture.expect(fixture.setUp(), "zero-gain shelf sets up");
            const std::vector<float> mags = QueryResponse(fixture, probes);
            for (float mag : mags)
                fixture.expect(std::fabs(double(mag) - 1.0) < 1e-4,
                               "zero-gain W3C shelf is flat");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        // W3C shelf types intentionally ignore Q (S = 1 fixed slope).
        {
            BiquadOracleFixture lowQ;
            lowQ.type = LOWSHELF;
            lowQ.frequency = 1000.0f;
            lowQ.gainDb = 12.0f;
            lowQ.q = 0.25f;
            BiquadOracleFixture highQ;
            highQ.type = LOWSHELF;
            highQ.frequency = 1000.0f;
            highQ.gainDb = 12.0f;
            highQ.q = 25.0f;
            lowQ.expect(lowQ.setUp() && highQ.setUp(), "W3C shelf Q-ignore fixtures set up");
            const std::vector<float> a = QueryResponse(lowQ, {250.0f, 500.0f, 2000.0f});
            const std::vector<float> b = QueryResponse(highQ, {250.0f, 500.0f, 2000.0f});
            for (size_t i = 0; i < a.size() && i < b.size(); ++i)
                lowQ.expect(std::fabs(double(a[i]) - double(b[i])) < 1e-5,
                            "W3C lowshelf ignores Q");
            lowQ.tearDown();
            highQ.tearDown();
            totalFailures += lowQ.failures();
            totalFailures += highQ.failures();
        }

        // LabSound Q-shelf extension: Q changes transition shape while the
        // plateau and midpoint stay fixed.
        for (FilterType type : {LOWSHELF_Q, HIGHSHELF_Q})
        {
            BiquadOracleFixture lowQ;
            lowQ.type = type;
            lowQ.frequency = 1000.0f;
            lowQ.gainDb = 12.0f;
            lowQ.q = 0.5f;
            BiquadOracleFixture highQ;
            highQ.type = type;
            highQ.frequency = 1000.0f;
            highQ.gainDb = 12.0f;
            highQ.q = 4.0f;
            lowQ.expect(lowQ.setUp() && highQ.setUp(), "Q shelf fixtures set up");
            const float transitionHz = type == LOWSHELF_Q ? 500.0f : 2000.0f;
            const std::vector<float> a =
                QueryResponse(lowQ, {transitionHz, 1000.0f});
            const std::vector<float> b =
                QueryResponse(highQ, {transitionHz, 1000.0f});
            lowQ.expect(a.size() == 2 && b.size() == 2 &&
                            std::fabs(double(a[1]) - 1.9952623) < 0.03 &&
                            std::fabs(double(b[1]) - 1.9952623) < 0.03,
                        "Q shelf midpoint gain fixed");
            lowQ.expect(a.size() == 2 && b.size() == 2 && b[0] > a[0] * 1.5,
                        "Q shelf Q controls transition shape");
            lowQ.tearDown();
            highQ.tearDown();
            totalFailures += lowQ.failures();
            totalFailures += highQ.failures();
        }
    }

    // W3C getFrequencyResponse alignment: matches analytic H(e^jw) for every
    // type, validates array lengths, and returns NaN outside [0, Nyquist].
    {
        const FilterType types[] = {FILTER_NONE, LOWPASS, HIGHPASS, BANDPASS,
                                    LOWSHELF, HIGHSHELF, PEAKING, NOTCH,
                                    ALLPASS, LOWSHELF_Q, HIGHSHELF_Q};
        const std::vector<float> freqs = {0.0f, 100.0f, 1000.0f, 3000.0f, 12000.0f, 24000.0f};
        for (FilterType type : types)
        {
            BiquadOracleFixture fixture;
            fixture.type = type;
            fixture.frequency = 3000.0f;
            fixture.q = 2.0f;
            fixture.gainDb = 6.0f;
            fixture.detune = 0.0f;
            const std::string label = "getFrequencyResponse type " + std::to_string(int(type));
            fixture.expect(fixture.setUp(), label + " fixture sets up");
            std::vector<float> mags(freqs.size(), 0.0f);
            std::vector<float> phases(freqs.size(), 0.0f);
            auto * filter = fixture.nodeAs<BiquadFilterNode>();
            if (filter)
            {
                ContextRenderLock lock(&fixture.context(), "getFrequencyResponse test");
                filter->getFrequencyResponse(lock, freqs, mags, phases);
                const BiquadCoeffs coeffs =
                    ReferenceCoeffs(type, 3000.0, 2.0, 6.0, 0.0, 48000.0);
                for (size_t i = 0; i < freqs.size(); ++i)
                {
                    const std::complex<double> expected =
                        AnalyticResponse(coeffs, double(freqs[i]), 48000.0);
                    const double expectedMag = std::abs(expected);
                    const double expectedPhase = std::arg(expected);
                    fixture.expect(std::isfinite(mags[i]) && std::isfinite(phases[i]),
                                   label + " finite response at " + std::to_string(freqs[i]));
                    fixture.expect(std::fabs(double(mags[i]) - expectedMag) <=
                                       2e-3 * std::max(1.0, expectedMag),
                                   label + " magnitude matches analytic at " +
                                       std::to_string(freqs[i]));
                    // Phase is numerically meaningless where the magnitude is
                    // vanishing (e.g. notch centered on the probe frequency).
                    if (expectedMag > 1e-4)
                    {
                        double phaseDiff = std::fabs(double(phases[i]) - expectedPhase);
                        phaseDiff = std::min(phaseDiff, std::fabs(2.0 * kPi - phaseDiff));
                        fixture.expect(phaseDiff < 2e-3,
                                       label + " phase matches analytic at " +
                                           std::to_string(freqs[i]));
                    }
                }

                std::vector<float> outOfRange = {-1.0f, 24000.1f,
                                                 std::numeric_limits<float>::quiet_NaN(),
                                                 std::numeric_limits<float>::infinity()};
                std::vector<float> oobMag(outOfRange.size(), 0.0f);
                std::vector<float> oobPhase(outOfRange.size(), 0.0f);
                filter->getFrequencyResponse(lock, outOfRange, oobMag, oobPhase);
                for (size_t i = 0; i < outOfRange.size(); ++i)
                    fixture.expect(std::isnan(oobMag[i]) && std::isnan(oobPhase[i]),
                                   label + " out-of-range response is NaN");

                bool threw = false;
                try
                {
                    std::vector<float> shortMag(1, 0.0f);
                    std::vector<float> shortPhase(freqs.size(), 0.0f);
                    filter->getFrequencyResponse(lock, freqs, shortMag, shortPhase);
                }
                catch (const std::invalid_argument &)
                {
                    threw = true;
                }
                fixture.expect(threw, label + " mismatched array lengths throw invalid_argument");
            }
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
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
