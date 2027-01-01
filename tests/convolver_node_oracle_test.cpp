// convolver_node_oracle_test.cpp
//
// Independent oracle tests for ConvolverNode (Convolver_1_0):
//  - unnormalized output versus direct time-domain convolution reference
//    (including documented 8192-frame partition latency and exact tail);
//  - normalized output versus independent normalization-scale formula and
//    shape equivalence to direct convolution;
//  - mono channel behavior, tail silence, and missing/invalid impulse
//    diagnostics/cleanup.
#include "support/NodeTestFixture.h"
#include "support/FixtureTemp.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConvolverNode.h"
#include "LabSound/core/SampledAudioNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

constexpr int kConvolverLatency = 8192;

class ConvolverOracleFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Convolver"; }

    void createDefaultInputs(AudioNode &) override
    {
        inputSource = std::make_shared<SampledAudioNode>(context());
        inputSource->setBus(inputBus);
        inputSource->start(0.0f);
        connect(inputSource, nodePtr(), 0, 0);
    }

    void pinDefaults(AudioNode & node) override
    {
        auto & convolver = static_cast<ConvolverNode &>(node);
        convolver.setNormalize(normalize);
        if (impulse)
            convolver.setImpulse(impulse);
        else
            convolver.setImpulse(nullptr);
    }

    void teardownGraph() override
    {
        inputSource.reset();
        inputBus.reset();
        impulse.reset();
    }

    std::shared_ptr<AudioBus> inputBus;
    std::shared_ptr<AudioBus> impulse;
    bool normalize = false;
    std::shared_ptr<SampledAudioNode> inputSource;
};

std::shared_ptr<AudioBus> MakeInputBus(int frames)
{
    auto bus = std::make_shared<AudioBus>(1, frames);
    bus->setSampleRate(48000.0f);
    float * data = bus->channel(0)->mutableData();
    for (int i = 0; i < frames; ++i)
        data[i] = static_cast<float>(0.4 * std::sin(2.0 * 3.14159265358979323846 * 600.0 * i / 48000.0) +
                                    0.1 * ((i % 17) - 8) / 8.0);
    return bus;
}

std::shared_ptr<AudioBus> MakeImpulseBus()
{
    auto bus = std::make_shared<AudioBus>(1, 16);
    bus->setSampleRate(48000.0f);
    float * data = bus->channel(0)->mutableData();
    for (int i = 0; i < 16; ++i)
        data[i] = 0.0f;
    data[0] = 0.5f;
    data[3] = -0.25f;
    data[7] = 0.125f;
    return bus;
}

std::vector<double> DirectConvolution(const AudioBus & input, const AudioBus & impulse)
{
    const int inFrames = input.length();
    const int irFrames = impulse.length();
    std::vector<double> out(static_cast<size_t>(inFrames + irFrames), 0.0);
    const float * x = input.channel(0)->data();
    const float * h = impulse.channel(0)->data();
    for (int n = 0; n < inFrames; ++n)
        for (int k = 0; k < irFrames; ++k)
            out[static_cast<size_t>(n + k)] += double(x[n]) * double(h[k]);
    return out;
}

double ReferenceNormalizationScale(const AudioBus & impulse)
{
    const int len = impulse.length();
    double power = 0.0;
    const float * h = impulse.channel(0)->data();
    for (int i = 0; i < len; ++i)
        power += double(h[i]) * double(h[i]);
    power = std::sqrt(power / double(len));
    if (power < 0.000125)
        power = 0.000125;
    double scale = (1.0 / power) * std::pow(10.0, -58.0 * 0.05);
    scale *= 44100.0 / double(impulse.sampleRate());
    return scale;
}

} // namespace

int main()
{
    int totalFailures = 0;

    // Unnormalized direct-convolution oracle + latency/tail.
    {
        ConvolverOracleFixture fixture;
        fixture.inputBus = MakeInputBus(200);
        fixture.impulse = MakeImpulseBus();
        fixture.normalize = false;
        fixture.expect(fixture.setUp(), "convolver unnormalized fixture sets up");
        const int renderFrames = kConvolverLatency + 200 + 16 + 512;
        fixture.render(renderFrames);
        fixture.expectCapturedFrames(renderFrames, "convolver frames");
        fixture.expectCapturedFinite("convolver finite");
        const std::vector<double> ref = DirectConvolution(*fixture.inputBus, *fixture.impulse);
        const float * got = fixture.captured().channelData(0);
        double maxErr = 0.0;
        for (int n = 0; n < kConvolverLatency && got; ++n)
            maxErr = std::max(maxErr, std::fabs(double(got[n])));
        fixture.expect(maxErr < 1e-6, "convolver pre-latency output is silent");
        maxErr = 0.0;
        for (size_t n = 0; n < ref.size(); ++n)
        {
            const int outIndex = kConvolverLatency + int(n);
            if (outIndex < renderFrames && got)
                maxErr = std::max(maxErr, std::fabs(double(got[outIndex]) - ref[n]));
        }
        fixture.expect(maxErr < 2e-4,
                       "unnormalized convolver matches direct convolution reference");
        bool tailSilent = true;
        const int tailStart = kConvolverLatency + int(ref.size()) + 2;
        for (int n = tailStart; n < renderFrames && got; ++n)
            if (std::fabs(double(got[n])) > 1e-5)
                tailSilent = false;
        fixture.expect(tailSilent, "convolver tail returns to silence");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Normalized convolver matches independent normalization scale and shape.
    {
        ConvolverOracleFixture fixture;
        fixture.inputBus = MakeInputBus(200);
        fixture.impulse = MakeImpulseBus();
        fixture.normalize = true;
        fixture.expect(fixture.setUp(), "convolver normalized fixture sets up");
        auto * conv = fixture.nodeAs<ConvolverNode>();
        fixture.expect(conv && conv->normalize() == true, "normalize stays true");
        const int renderFrames = kConvolverLatency + 200 + 16 + 256;
        fixture.render(renderFrames);
        fixture.expectCapturedFinite("normalized convolver finite");
        const std::vector<double> ref = DirectConvolution(*fixture.inputBus, *fixture.impulse);
        const double scale = ReferenceNormalizationScale(*fixture.impulse);
        const float * got = fixture.captured().channelData(0);
        double maxErr = 0.0;
        for (size_t n = 0; n < ref.size(); ++n)
        {
            const int outIndex = kConvolverLatency + int(n);
            if (outIndex < renderFrames && got)
                maxErr = std::max(maxErr,
                                  std::fabs(double(got[outIndex]) - ref[n] * scale));
        }
        fixture.expect(maxErr < 2e-4,
                       "normalized convolver matches direct conv * analytic scale");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Missing/null impulse diagnostics: clean silence and no crash.
    {
        ConvolverOracleFixture fixture;
        fixture.inputBus = MakeInputBus(64);
        fixture.impulse = nullptr;
        fixture.expect(fixture.setUp(), "null-impulse convolver sets up");
        auto * conv = fixture.nodeAs<ConvolverNode>();
        fixture.expect(conv && conv->getImpulse() == nullptr, "null impulse not installed");
        fixture.render(512);
        fixture.expectCapturedFinite("null-impulse finite");
        fixture.expectCapturedSilent(1e-7, "null-impulse convolver is silent");

        TempDir temp("convolver_oracle_assets");
        std::ofstream out(temp.file("bad_ir.wav"), std::ios::binary);
        out << "not a wav";
        out.close();
        fixture.expect(fixture.loadAudioAsset(temp.file("bad_ir.wav"), true) == nullptr,
                       "corrupt impulse file returns null");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("convolver_node_oracle_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "convolver_node_oracle_test: %d failure(s)\n", totalFailures);
    return 1;
}
