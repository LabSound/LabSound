// hrtf_objective_quality_test.cpp
//
// Automated objective HRTF/spatial quality checks on the checked-in IRCAM
// HRTF assets (no subjective listening in CI):
//  - ITD/ILD sign, magnitude, and smooth progression across azimuth;
//  - left/right spectral symmetry at front and head-shadow spectral changes
//    at lateral directions;
//  - spectral continuity across nearby elevations/azimuths and fractional
//    interpolation between adjacent HRTF grid directions;
//  - moving source and moving listener crossfade continuity/convergence;
//  - HRTF-unavailable safe silence plus EqualPower panning baseline;
//  - missing/corrupt HRTF diagnostics and valid reload/teardown determinism.
#include "support/AudioQuality.h"
#include "support/FixtureTemp.h"
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/core/SampledAudioNode.h"
#include "LabSound/extended/Logging.h"

// Internal loader checks are intentional for reload/teardown static safety.
#include "../src/internal/HRTFDatabase.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr int kSampleRate = 48000;
constexpr double kTwoPi = 6.283185307179586;

NodeFixtureConfig StereoConfig()
{
    NodeFixtureConfig config;
    config.sampleRate = static_cast<float>(kSampleRate);
    config.outputChannels = 2;
    config.renderQuantumFrames = 128;
    return config;
}

class HrtfImpulseFixture : public NodeTestFixture
{
public:
    explicit HrtfImpulseFixture(float angleDeg = 0.0f, float elevationDeg = 0.0f)
        : NodeTestFixture(StereoConfig())
    {
        const double az = double(angleDeg) * 3.14159265358979323846 / 180.0;
        const double el = double(elevationDeg) * 3.14159265358979323846 / 180.0;
        positionX = static_cast<float>(std::cos(el) * std::sin(az));
        positionY = static_cast<float>(std::sin(el));
        positionZ = static_cast<float>(-std::cos(el) * std::cos(az));
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void buildGraph() override
    {
        for (const std::string & path : preLoadPaths)
        {
            loadResults.push_back(context().loadHrtfDatabase(path));
            loadPointers.push_back(context().hrtfDatabaseLoader());
        }
        NodeTestFixture::buildGraph();
    }

    void createDefaultInputs(AudioNode &) override
    {
        impulseBus = std::make_shared<AudioBus>(1, 1);
        impulseBus->setSampleRate(static_cast<float>(kSampleRate));
        impulseBus->channel(0)->mutableData()[0] = 1.0f;
        source = std::make_shared<SampledAudioNode>(context());
        source->setBus(impulseBus);
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<PannerNode &>(node);
        panner.setPanningModel(HRTF);
        panner.setDistanceModel(PannerNode::INVERSE_DISTANCE);
        panner.setRefDistance(1.0f);
        panner.setMaxDistance(10000.0f);
        panner.setRolloffFactor(1.0f);
        panner.setPosition(positionX, positionY, positionZ);
    }

    void teardownGraph() override
    {
        source.reset();
        impulseBus.reset();
        loadPointers.clear();
    }

    float positionX = 0.0f;
    float positionY = 0.0f;
    float positionZ = -1.0f;
    std::vector<std::string> preLoadPaths;
    std::vector<bool> loadResults;
    std::vector<std::shared_ptr<HRTFDatabaseLoader>> loadPointers;
    std::shared_ptr<SampledAudioNode> source;
    std::shared_ptr<AudioBus> impulseBus;
};

class HrtfMovingFixture : public NodeTestFixture
{
public:
    enum class Mode { StaticSource, MoveSource, MoveListener };

    HrtfMovingFixture(Mode m, float initialAngle, float finalAngle)
        : NodeTestFixture(StereoConfig())
        , mode(m)
        , initialDeg(initialAngle)
        , finalDeg(finalAngle)
    {
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void buildGraph() override
    {
        loadResult = context().loadHrtfDatabase(hrtfDir);
        NodeTestFixture::buildGraph();
    }

    void createDefaultInputs(AudioNode &) override
    {
        sourceBus = std::make_shared<AudioBus>(1, kSampleRate);
        sourceBus->setSampleRate(static_cast<float>(kSampleRate));
        float * data = sourceBus->channel(0)->mutableData();
        const double freqs[] = {180.0, 420.0, 880.0, 1500.0, 2600.0, 4200.0, 6800.0, 9200.0};
        const double amps[] = {0.08, 0.07, 0.065, 0.06, 0.05, 0.04, 0.03, 0.02};
        for (int i = 0; i < kSampleRate; ++i)
        {
            double s = 0.0;
            for (int k = 0; k < 8; ++k)
                s += amps[k] * std::sin(kTwoPi * freqs[k] * i / kSampleRate + k * 0.7);
            data[i] = static_cast<float>(s);
        }
        source = std::make_shared<SampledAudioNode>(context());
        source->setBus(sourceBus);
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<PannerNode &>(node);
        panner.setPanningModel(HRTF);
        panner.setDistanceModel(PannerNode::INVERSE_DISTANCE);
        panner.setRefDistance(1.0f);
        panner.setMaxDistance(10000.0f);
        panner.setRolloffFactor(1.0f);
        if (mode == Mode::MoveListener)
        {
            panner.setPosition(0.0f, 0.0f, -1.0f);
            context().listener()->setPosition(-1.0f, 0.0f, 0.0f);
        }
        else
        {
            const float angle = mode == Mode::StaticSource ? finalDeg : initialDeg;
            const double rad = double(angle) * 3.14159265358979323846 / 180.0;
            panner.setPosition(static_cast<float>(std::sin(rad)), 0.0f,
                               static_cast<float>(-std::cos(rad)));
        }
    }

    void setSourceAngle(float angleDeg)
    {
        auto * panner = static_cast<PannerNode *>(node());
        const double rad = double(angleDeg) * 3.14159265358979323846 / 180.0;
        panner->setPosition(static_cast<float>(std::sin(rad)), 0.0f,
                            static_cast<float>(-std::cos(rad)));
    }

    void setListenerPosition(float x, float y, float z)
    {
        context().listener()->setPosition(x, y, z);
    }

    void teardownGraph() override
    {
        source.reset();
        sourceBus.reset();
    }

    Mode mode;
    float initialDeg;
    float finalDeg;
    bool loadResult = false;
    std::string hrtfDir = LABSOUND_TEST_HRTF_DIR;
    std::shared_ptr<SampledAudioNode> source;
    std::shared_ptr<AudioBus> sourceBus;
};

class EqualPowerQualityFixture : public NodeTestFixture
{
public:
    EqualPowerQualityFixture(float x, float z)
        : NodeTestFixture(StereoConfig())
        , positionX(x)
        , positionZ(z)
    {
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void buildGraph() override
    {
        for (const std::string & path : preLoadPaths)
            loadResults.push_back(context().loadHrtfDatabase(path));
        NodeTestFixture::buildGraph();
    }

    void createDefaultInputs(AudioNode &) override
    {
        source = std::make_shared<ConstantSourceNode>(context());
        source->offset()->setValue(1.0f);
        source->offset()->resetSmoothedValue();
        source->start(0.0f);
        connect(source, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & panner = static_cast<PannerNode &>(node);
        panner.setPanningModel(EQUALPOWER);
        panner.setDistanceModel(PannerNode::INVERSE_DISTANCE);
        panner.setRefDistance(1.0f);
        panner.setMaxDistance(10000.0f);
        panner.setRolloffFactor(1.0f);
        panner.setPosition(positionX, 0.0f, positionZ);
    }

    void teardownGraph() override { source.reset(); }

    float positionX = 0.0f;
    float positionZ = -1.0f;
    std::vector<std::string> preLoadPaths;
    std::vector<bool> loadResults;
    std::shared_ptr<ConstantSourceNode> source;
};

struct StereoFeatures
{
    double rmsL = 0.0;
    double rmsR = 0.0;
    double peak = 0.0;
    double ildDb = 0.0;
    int itdLag = 0;
};

std::vector<float> ChannelSlice(const CapturedAudio & audio, int channel, int begin, int length)
{
    std::vector<float> out(static_cast<size_t>(length), 0.0f);
    const float * data = audio.channelData(channel);
    if (!data)
        return out;
    for (int i = 0; i < length; ++i)
    {
        const int frame = begin + i;
        if (frame >= 0 && frame < audio.frames)
            out[static_cast<size_t>(i)] = data[frame];
    }
    return out;
}

StereoFeatures AnalyzeStereo(const CapturedAudio & audio, int begin, int end)
{
    StereoFeatures f;
    begin = std::max(0, begin);
    end = std::min(audio.frames, end);
    if (end <= begin || audio.channelCount() < 2)
        return f;
    const float * left = audio.channelData(0);
    const float * right = audio.channelData(1);
    double eL = 0.0, eR = 0.0;
    for (int i = begin; i < end; ++i)
    {
        eL += double(left[i]) * double(left[i]);
        eR += double(right[i]) * double(right[i]);
        f.peak = std::max(f.peak, double(std::fabs(left[i])));
        f.peak = std::max(f.peak, double(std::fabs(right[i])));
    }
    const double count = double(end - begin);
    f.rmsL = std::sqrt(eL / count);
    f.rmsR = std::sqrt(eR / count);
    f.ildDb = 10.0 * std::log10((eL + 1e-30) / (eR + 1e-30));

    double best = -1.0;
    int bestLag = 0;
    constexpr int kMaxLag = 64;
    for (int lag = -kMaxLag; lag <= kMaxLag; ++lag)
    {
        double sum = 0.0;
        for (int n = begin; n < end; ++n)
        {
            const int m = n + lag;
            if (m >= begin && m < end)
                sum += double(left[n]) * double(right[m]);
        }
        if (sum > best)
        {
            best = sum;
            bestLag = lag;
        }
    }
    f.itdLag = bestLag;
    return f;
}

double MaxFirstDiff(const CapturedAudio & audio, int begin, int end)
{
    begin = std::max(1, begin);
    end = std::min(audio.frames, end);
    double maxStep = 0.0;
    for (int c = 0; c < audio.channelCount(); ++c)
    {
        const float * data = audio.channelData(c);
        for (int i = begin; i < end && data; ++i)
            maxStep = std::max(maxStep, std::fabs(double(data[i]) - double(data[i - 1])));
    }
    return maxStep;
}

double BlockMinRms(const CapturedAudio & audio, int begin, int end, int block = 128)
{
    double minRms = 1e9;
    for (int start = begin; start + block <= end; start += block)
    {
        double sum = 0.0;
        for (int c = 0; c < audio.channelCount(); ++c)
        {
            const float * data = audio.channelData(c);
            for (int i = start; i < start + block && data; ++i)
                sum += double(data[i]) * double(data[i]);
        }
        minRms = std::min(minRms, std::sqrt(sum / double(block * audio.channelCount())));
    }
    return minRms == 1e9 ? 0.0 : minRms;
}

Spectrum ImpulseSpectrum(const CapturedAudio & audio, int channel)
{
    // Grab the HRTF response window after the FFT convolution latency.
    const std::vector<float> samples = ChannelSlice(audio, channel, 256, 512);
    return ComputeSpectrum(samples, kSampleRate, 512, WindowType::Hann);
}

double SpectrumCentroid(const Spectrum & spectrum)
{
    double weighted = 0.0, total = 0.0;
    for (int k = 0; k < spectrum.binCount(); ++k)
    {
        const double mag = spectrum.magnitude[static_cast<size_t>(k)];
        weighted += mag * double(k) * spectrum.binHz();
        total += mag;
    }
    return total > 0.0 ? weighted / total : 0.0;
}

double SpectralCosine(const Spectrum & a, const Spectrum & b)
{
    const SpectralComparison comparison = CompareSpectra(a, b);
    return comparison.valid ? comparison.cosineSimilarity : 0.0;
}

} // namespace

int main()
{
    lab::log_set_quiet(1);
    int totalFailures = 0;
    const std::string hrtfDir = LABSOUND_TEST_HRTF_DIR;

    // ---------------------------------------------------------------------
    // ITD/ILD and spectral continuity across azimuth on checked-in assets.
    // ---------------------------------------------------------------------
    {
        const double angles[] = {-90.0, -45.0, -15.0, 0.0, 15.0, 45.0, 90.0};
        std::vector<StereoFeatures> features;
        std::vector<Spectrum> leftSpectra, rightSpectra;
        std::vector<Spectrum> allLeft, allRight;
        for (double angle : angles)
        {
            HrtfImpulseFixture fixture(static_cast<float>(angle));
            fixture.preLoadPaths = {hrtfDir};
            const std::string label = "HRTF azimuth " + std::to_string(angle);
            fixture.expect(fixture.setUp(), label + " setUp: " + fixture.error());
            fixture.expect(!fixture.loadResults.empty() && fixture.loadResults[0],
                           label + " HRTF load succeeds");
            fixture.render(1024);
            const AudioMetrics metrics = fixture.capturedMetrics();
            fixture.expect(metrics.allFinite, label + " finite");
            fixture.expect(fixture.capturedPeak(0) > 1e-3, label + " audible");
            const StereoFeatures f = AnalyzeStereo(fixture.captured(), 0, 1024);
            features.push_back(f);
            leftSpectra.push_back(ImpulseSpectrum(fixture.captured(), 0));
            rightSpectra.push_back(ImpulseSpectrum(fixture.captured(), 1));
            allLeft.push_back(leftSpectra.back());
            allRight.push_back(rightSpectra.back());
            fixture.tearDown();
            totalFailures += fixture.failures();
        }

        if (features.size() == 7)
        {
            const StereoFeatures & front = features[3];
            const StereoFeatures & left45 = features[1];
            const StereoFeatures & right45 = features[5];
            const StereoFeatures & left15 = features[2];
            const StereoFeatures & right15 = features[4];
            const StereoFeatures & left90 = features[0];
            const StereoFeatures & right90 = features[6];

            auto expect = [&](bool condition, const std::string & message) {
                if (!condition)
                {
                    std::fprintf(stderr, "FAIL: %s\n", message.c_str());
                    ++totalFailures;
                }
            };

            expect(std::abs(front.itdLag) <= 1 && std::fabs(front.ildDb) < 0.25,
                   "front ITD/ILD centered: lag=" + std::to_string(front.itdLag) +
                       " ILD=" + std::to_string(front.ildDb));
            expect(SpectralCosine(allLeft[3], allRight[3]) > 0.9995,
                   "front left/right spectra symmetric");

            expect(left90.ildDb > 8.0 && left90.itdLag > 15,
                   "left source has strong positive ILD/ITD: ILD=" +
                       std::to_string(left90.ildDb) + " ITD=" +
                       std::to_string(left90.itdLag));
            expect(right90.ildDb < -8.0 && right90.itdLag < -15,
                   "right source has strong negative ILD/ITD: ILD=" +
                       std::to_string(right90.ildDb) + " ITD=" +
                       std::to_string(right90.itdLag));
            expect(std::fabs(left90.ildDb + right90.ildDb) < 3.5 &&
                       std::abs(left90.itdLag + right90.itdLag) <= 8,
                   "left/right lateral ITD/ILD approximately symmetric");

            expect(left45.ildDb > 6.0 && left45.itdLag > 10 &&
                       right45.ildDb < -6.0 && right45.itdLag < -10,
                   "diagonal directions have expected ILD/ITD signs/magnitudes");
            expect(left15.ildDb > 1.5 && left15.itdLag > 2 &&
                       right15.ildDb < -1.5 && right15.itdLag < -2,
                   "small azimuth offsets have expected ILD/ITD signs");

            bool ildMonotonic = true;
            bool itdMonotonic = true;
            for (size_t i = 1; i < features.size(); ++i)
            {
                if (!(features[i].ildDb <= features[i - 1].ildDb - 0.25))
                    ildMonotonic = false;
                if (!(features[i].itdLag <= features[i - 1].itdLag))
                    itdMonotonic = false;
            }
            expect(ildMonotonic, "ILD decreases smoothly from left to right");
            expect(itdMonotonic, "ITD decreases smoothly from left to right");

            // Head-shadow spectral asymmetry: lateral source brightens the
            // near ear and attenuates/high-frequencies of the far ear.
            const double leftNear = SpectrumCentroid(allLeft[0]);
            const double leftFar = SpectrumCentroid(allRight[0]);
            const double rightFar = SpectrumCentroid(allLeft[6]);
            const double rightNear = SpectrumCentroid(allRight[6]);
            expect(leftNear > leftFar * 1.5 && rightNear > rightFar * 1.5,
                   "near-ear spectral centroid brighter than shadowed ear");
            expect(SpectralCosine(allLeft[0], allRight[0]) < 0.95 &&
                       SpectralCosine(allLeft[6], allRight[6]) < 0.95,
                   "lateral left/right HRTF spectra differ (head shadow)");

            // Spectral continuity: nearby directions are more similar than
            // far directions on the same ear.
            const double frontTo15L = SpectralCosine(allLeft[3], allLeft[4]);
            const double frontTo45L = SpectralCosine(allLeft[3], allLeft[5]);
            const double frontTo90L = SpectralCosine(allLeft[3], allLeft[6]);
            const double fifteenTo45L = SpectralCosine(allLeft[4], allLeft[5]);
            const double fortyFiveTo90L = SpectralCosine(allLeft[5], allLeft[6]);
            expect(frontTo15L > 0.90, "front to 15deg spectrum continuous");
            expect(frontTo45L > 0.78, "front to 45deg spectrum continuity");
            expect(frontTo90L > 0.65, "front to 90deg spectrum remains coherent");
            expect(fifteenTo45L > 0.90 && fortyFiveTo90L > 0.90,
                   "adjacent lateral spectra are smooth");
            expect(fifteenTo45L > frontTo45L - 0.25 &&
                       fortyFiveTo90L > frontTo90L,
                   "nearby azimuth spectra are closer than far azimuth spectra");
        }

        // Elevation at front remains centered and finite.
        for (float elevation : {-45.0f, 45.0f})
        {
            HrtfImpulseFixture fixture(0.0f, elevation);
            fixture.preLoadPaths = {hrtfDir};
            fixture.expect(fixture.setUp(), "HRTF elevation fixture sets up");
            fixture.render(1024);
            fixture.expectCapturedFinite("HRTF elevation finite");
            fixture.expect(fixture.capturedPeak(0) > 1e-3, "HRTF elevation audible");
            const StereoFeatures f = AnalyzeStereo(fixture.captured(), 0, 1024);
            fixture.expect(std::abs(f.itdLag) <= 1 && std::fabs(f.ildDb) < 0.3,
                           "front elevation remains ITD/ILD centered");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // Interpolation between adjacent HRTF azimuth grid directions.
    // Grid spacing is 360/192 = 1.875 degrees; test grid points and midpoints.
    // ---------------------------------------------------------------------
    {
        const double angles[] = {26.25, 27.1875, 28.125, 29.0625, 30.0, 30.9375, 31.875};
        std::vector<StereoFeatures> features;
        std::vector<Spectrum> spectra;
        for (double angle : angles)
        {
            HrtfImpulseFixture fixture(static_cast<float>(angle));
            fixture.preLoadPaths = {hrtfDir};
            const std::string label = "HRTF interpolation " + std::to_string(angle);
            fixture.expect(fixture.setUp(), label + " setUp");
            fixture.render(1024);
            fixture.expectCapturedFinite(label + " finite");
            features.push_back(AnalyzeStereo(fixture.captured(), 0, 1024));
            spectra.push_back(ImpulseSpectrum(fixture.captured(), 0));
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
        if (features.size() == 7 && spectra.size() == 7)
        {
            for (size_t i = 1; i < features.size(); ++i)
            {
                const double ildDelta = std::fabs(features[i].ildDb - features[i - 1].ildDb);
                const int itdDelta = std::abs(features[i].itdLag - features[i - 1].itdLag);
                const double cosine = SpectralCosine(spectra[i - 1], spectra[i]);
                if (ildDelta > 2.0 || itdDelta > 2 || cosine < 0.995)
                {
                    std::fprintf(stderr,
                                 "FAIL: interpolation step %zu->%zu dILD=%g dITD=%d cos=%g\n",
                                 i - 1, i, ildDelta, itdDelta, cosine);
                    ++totalFailures;
                }
            }
            const double minAll = std::min_element(
                features.begin(), features.end(),
                [](const StereoFeatures & a, const StereoFeatures & b) {
                    return a.ildDb < b.ildDb;
                })->ildDb;
            const double maxAll = std::max_element(
                features.begin(), features.end(),
                [](const StereoFeatures & a, const StereoFeatures & b) {
                    return a.ildDb < b.ildDb;
                })->ildDb;
            if (maxAll - minAll > 3.5)
            {
                std::fprintf(stderr,
                             "FAIL: interpolation sweep ILD span too large: %g dB\n",
                             maxAll - minAll);
                ++totalFailures;
            }
        }
    }

    // ---------------------------------------------------------------------
    // Moving source and moving listener: crossfade continuity and convergence.
    // ---------------------------------------------------------------------
    {
        auto analyzeMove = [&](bool moveListener, const std::string & label) {
            // Static baseline at the destination orientation for continuity and
            // tail convergence comparisons.
            HrtfMovingFixture staticFixture(HrtfMovingFixture::Mode::StaticSource,
                                            -45.0f, 45.0f);
            staticFixture.expect(staticFixture.setUp(), label + " static setUp");
            staticFixture.render(10240);
            staticFixture.expectCapturedFinite(label + " static finite");
            const StereoFeatures staticTail =
                AnalyzeStereo(staticFixture.captured(), 10240 - 2048, 10240);
            const double staticMaxStep = MaxFirstDiff(staticFixture.captured(), 0, 10240);
            staticFixture.tearDown();
            totalFailures += staticFixture.failures();

            HrtfMovingFixture moving(
                moveListener ? HrtfMovingFixture::Mode::MoveListener
                             : HrtfMovingFixture::Mode::MoveSource,
                -45.0f, 45.0f);
            moving.expect(moving.setUp(), label + " moving setUp");
            moving.expect(moving.loadResult, label + " HRTF load succeeds");
            moving.render(2048);
            const StereoFeatures initial =
                AnalyzeStereo(moving.captured(), 1024, 2048);
            moving.resetCapture();
            if (moveListener)
                moving.setListenerPosition(1.0f, 0.0f, 0.0f);
            else
                moving.setSourceAngle(45.0f);
            moving.render(8192);
            moving.expectCapturedFinite(label + " transition finite");
            const StereoFeatures tail =
                AnalyzeStereo(moving.captured(), 8192 - 2048, 8192);
            const double movingMaxStep = MaxFirstDiff(moving.captured(), 0, 8192);
            const double minBlockRms =
                BlockMinRms(moving.captured(), 0, 8192, 128);
            const double movingRms =
                std::sqrt((tail.rmsL * tail.rmsL + tail.rmsR * tail.rmsR) * 0.5);

            if (moveListener)
            {
                // Source at (0,0,-1), listener moves from -X to +X:
                // initial relative source is right, final relative source is left.
                moving.expect(initial.ildDb < -1.0,
                              label + " listener initial source at right ILD");
                moving.expect(tail.ildDb > 1.0, label + " final source at left ILD");
            }
            else
            {
                moving.expect(initial.ildDb > 1.0, label + " initial source left ILD");
                moving.expect(tail.ildDb < -1.0, label + " final source right ILD");
                moving.expect(std::fabs(tail.ildDb - staticTail.ildDb) < 0.6,
                              label + " converged ILD matches static target");
                moving.expect(std::abs(tail.itdLag - staticTail.itdLag) <= 3,
                              label + " converged ITD matches static target");
            }
            moving.expect(movingMaxStep <= staticMaxStep * 1.6 + 0.02,
                          label + " no discontinuity during crossfade, maxStep=" +
                              std::to_string(movingMaxStep) + " static=" +
                              std::to_string(staticMaxStep));
            moving.expect(minBlockRms > movingRms * 0.15,
                          label + " no dropout/gap during crossfade");
            moving.tearDown();
            totalFailures += moving.failures();
        };
        analyzeMove(false, "moving source");
        analyzeMove(true, "moving listener");
    }

    // ---------------------------------------------------------------------
    // EqualPower fallback path: HRTF unavailable is safe silence, while the
    // EqualPower model remains analytic and independent of HRTF load state.
    // ---------------------------------------------------------------------
    {
        TempDir temp("hrtf_quality_fallback");
        const std::string missingPath = temp.file("missing_hrtf");
        const std::string corruptDir = temp.file("corrupt_hrtf");
        std::filesystem::create_directories(corruptDir);
        const std::string badFile =
            corruptDir + "/IRC_Composite_C_R0195_T000_P315.wav";
        {
            std::ofstream out(badFile, std::ios::binary);
            out << "not a valid HRTF wav file at all";
        }

        for (const std::string & badPath : {missingPath, corruptDir})
        {
            HrtfImpulseFixture hrtf(45.0f);
            hrtf.preLoadPaths = {badPath};
            hrtf.expect(hrtf.setUp(), "missing/corrupt HRTF fixture sets up");
            hrtf.expect(!hrtf.loadResults.empty() && !hrtf.loadResults[0],
                        "missing/corrupt HRTF load returns false");
            hrtf.expect(hrtf.context().hrtfDatabaseLoader() != nullptr,
                        "failed HRTF attempt exposes loader record");
            hrtf.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == nullptr,
                        "failed HRTF attempt leaves default database null");
            hrtf.render(512);
            hrtf.expectCapturedFinite("HRTF-unavailable panner finite");
            hrtf.expectCapturedSilent(1e-7, "HRTF-unavailable panner returns safe silence");
            hrtf.tearDown();
            totalFailures += hrtf.failures();
        }

        struct EqualCase
        {
            float x, z;
            double expectedL, expectedR;
            const char * name;
        };
        const double half = std::sqrt(0.5);
        const EqualCase cases[] = {
            {0.0f, -1.0f, half, half, "front"},
            {1.0f, 0.0f, 0.0, 1.0, "right"},
            {-1.0f, 0.0f, 1.0, 0.0, "left"},
        };
        for (const EqualCase & c : cases)
        {
            // Load a corrupt HRTF first to prove EqualPower is unaffected by
            // HRTF availability, then verify analytic equal-power gains.
            EqualPowerQualityFixture fixture(c.x, c.z);
            fixture.preLoadPaths = {corruptDir};
            const std::string label = std::string("EqualPower fallback ") + c.name;
            fixture.expect(fixture.setUp(), label + " setUp");
            fixture.expect(!fixture.loadResults.empty() && !fixture.loadResults[0],
                           label + " HRTF load fails");
            fixture.render(256);
            fixture.expectCapturedFinite(label + " finite");
            fixture.expect(
                std::fabs(fixture.capturedPeak(0) - c.expectedL) < 4e-3 &&
                    std::fabs(fixture.capturedPeak(1) - c.expectedR) < 4e-3,
                label + " analytic equal-power gains");
            fixture.tearDown();
            totalFailures += fixture.failures();
        }
    }

    // ---------------------------------------------------------------------
    // HRTF reload/teardown safety: valid -> corrupt -> valid on one context,
    // deterministic fresh-context output, and static pointer cleanup.
    // ---------------------------------------------------------------------
    {
        TempDir temp("hrtf_quality_reload");
        const std::string corruptDir = temp.file("corrupt_reload");
        std::filesystem::create_directories(corruptDir);
        {
            std::ofstream out(corruptDir + "/IRC_Composite_C_R0195_T000_P315.wav",
                              std::ios::binary);
            out << "corrupt";
        }

        HrtfImpulseFixture baseline(30.0f);
        baseline.preLoadPaths = {hrtfDir};
        baseline.expect(baseline.setUp(), "HRTF baseline fixture sets up");
        baseline.expect(!baseline.loadResults.empty() && baseline.loadResults[0],
                        "baseline HRTF load succeeds");
        baseline.render(1024);
        baseline.expectCapturedFinite("HRTF baseline finite");
        baseline.expectCapturedAudible(1e-3, "HRTF baseline audible");
        const std::vector<float> baselineLeft =
            ChannelSlice(baseline.captured(), 0, 0, 1024);
        auto baselineLoader = baseline.loadPointers.empty()
                                  ? std::shared_ptr<HRTFDatabaseLoader>()
                                  : baseline.loadPointers[0];
        std::weak_ptr<HRTFDatabaseLoader> weakBaseline = baselineLoader;
        baselineLoader.reset();
        baseline.tearDown();
        baseline.expect(weakBaseline.expired(), "baseline loader released on teardown");
        baseline.expect(HRTFDatabaseLoader::loader() == nullptr,
                        "static HRTF loader cleared after teardown");
        totalFailures += baseline.failures();

        HrtfImpulseFixture reloaded(30.0f);
        reloaded.preLoadPaths = {hrtfDir, corruptDir, hrtfDir};
        reloaded.expect(reloaded.setUp(), "HRTF reload fixture sets up");
        reloaded.expect(reloaded.loadResults.size() == 3 &&
                            reloaded.loadResults[0] && !reloaded.loadResults[1] &&
                            reloaded.loadResults[2],
                        "reload sequence valid->corrupt->valid returns true,false,true");
        reloaded.render(1024);
        reloaded.expectCapturedFinite("HRTF reload finite");
        reloaded.expectCapturedAudible(1e-3, "HRTF reload audible");
        const std::vector<float> reloadedLeft =
            ChannelSlice(reloaded.captured(), 0, 0, 1024);
        double maxDiff = 0.0;
        for (size_t i = 0; i < baselineLeft.size() && i < reloadedLeft.size(); ++i)
            maxDiff = std::max(maxDiff, std::fabs(double(baselineLeft[i]) -
                                                  double(reloadedLeft[i])));
        reloaded.expect(maxDiff < 1e-6,
                        "reloaded HRTF output matches fresh baseline, maxDiff=" +
                            std::to_string(maxDiff));
        reloaded.tearDown();
        reloaded.expect(HRTFDatabaseLoader::loader() == nullptr,
                        "static HRTF loader cleared after reload teardown");
        reloaded.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == nullptr,
                        "default HRTF database null after reload teardown");
        totalFailures += reloaded.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("hrtf_objective_quality_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "hrtf_objective_quality_test: %d failure(s)\n", totalFailures);
    return 1;
}
