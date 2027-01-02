// hrtf_loader_regression_test.cpp
//
// Regression coverage for HRTFDatabaseLoader singleton lifetime:
//  - failed HRTF loads do not become "loaded" or crash PannerNode HRTF fallback;
//  - loading missing then valid, and valid then missing then valid, on the same
//    context replaces the loader safely without a dangling static pointer;
//  - repeated context create -> load -> render -> destroy -> recreate cycles at
//    44.1k/48k keep HRTF availability consistent and release ownership;
//  - loader/static pointers are cleared when the last owning context dies, and
//    loaded HRTF output remains finite/audible after each valid load.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/core/ConstantSourceNode.h"
#include "LabSound/core/PannerNode.h"
#include "LabSound/extended/AudioFileReader.h"

// Internal loader access is intentional: this test pins the singleton
// ownership/availability contract after the dangling-pointer fix.
#include "../src/internal/HRTFDatabase.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace lab;
using namespace lab::testing;

namespace
{

class HrtfRegressionFixture : public NodeTestFixture
{
public:
    explicit HrtfRegressionFixture(const NodeFixtureConfig & config)
        : NodeTestFixture(config)
    {
    }

    const char * nodeTypeId() const override { return "Panner"; }

    void buildGraph() override
    {
        if (useCustomLoader)
        {
            const std::string dir = customLoaderDir;
            const bool returnEmpty = customLoaderReturnEmpty;
            HRTFResourceLoader loader = [this, dir, returnEmpty](
                                            const std::string & resourceName) {
                customLoaderCalls.fetch_add(1);
                if (resourceName.find('/') != std::string::npos ||
                    resourceName.find('\\') != std::string::npos)
                    customLoaderSawBareName.store(false);
                if (returnEmpty)
                    return std::shared_ptr<AudioBus>();
                return MakeBusFromFile(dir + "/" + resourceName, false);
            };
            const bool ok = context().loadHrtfDatabase(loader);
            loadResults.push_back(ok);
            loadPointers.push_back(context().hrtfDatabaseLoader());
        }
        else
        {
            for (const std::string & path : preLoadPaths)
            {
                const bool ok = context().loadHrtfDatabase(path);
                loadResults.push_back(ok);
                loadPointers.push_back(context().hrtfDatabaseLoader());
            }
        }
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
        panner.setPanningModel(HRTF);
        panner.setPosition(0.0f, 0.0f, -1.0f);
    }

    void teardownGraph() override
    {
        source.reset();
        loadPointers.clear();
    }

    std::vector<std::string> preLoadPaths;
    std::vector<bool> loadResults;
    std::vector<std::shared_ptr<HRTFDatabaseLoader>> loadPointers;
    bool useCustomLoader = false;
    bool customLoaderReturnEmpty = false;
    std::string customLoaderDir;
    std::atomic<int> customLoaderCalls { 0 };
    std::atomic<bool> customLoaderSawBareName { true };
    std::shared_ptr<ConstantSourceNode> source;
};

NodeFixtureConfig StereoHrtfConfig(float sampleRate)
{
    NodeFixtureConfig config;
    config.sampleRate = sampleRate;
    config.outputChannels = 2;
    return config;
}

} // namespace

int main()
{
    int totalFailures = 0;
    const std::string hrtfDir = LABSOUND_TEST_HRTF_DIR;
    const std::string missingPath = hrtfDir + "/definitely_missing";
    const float sampleRates[] = {44100.0f, 48000.0f, 44100.0f};

    // No loader is left over from process startup/previous test binaries.
    {
        HrtfRegressionFixture probe(StereoHrtfConfig(48000.0f));
        probe.expect(HRTFDatabaseLoader::loader() == nullptr,
                     "no HRTF loader exists before first load");
        probe.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == nullptr,
                     "no default HRTF database exists before first load");
    }

    // Failed load: reported unavailable, static default null, Panner HRTF
    // safely renders silence (no throw/crash), and teardown clears ownership.
    {
        HrtfRegressionFixture fixture(StereoHrtfConfig(48000.0f));
        fixture.preLoadPaths = {missingPath};
        fixture.expect(fixture.setUp(), "failed-HRTF fixture sets up: " + fixture.error());
        fixture.expect(fixture.loadResults.size() == 1 && !fixture.loadResults[0],
                       "missing HRTF directory returns false");
        auto loader = fixture.context().hrtfDatabaseLoader();
        fixture.expect(loader != nullptr, "failed load still exposes context loader record");
        if (loader)
            fixture.expect(!loader->isLoaded(), "failed loader reports isLoaded()==false");
        fixture.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == nullptr,
                       "failed load leaves defaultHRTFDatabase null");
        fixture.render(512);
        fixture.expectCapturedFinite("HRTF panner after failed load finite");
        fixture.expectCapturedSilent(1e-7, "HRTF panner after failed load safely silent");
        std::weak_ptr<HRTFDatabaseLoader> weak = loader;
        loader.reset();
        fixture.tearDown();
        fixture.expect(weak.expired(), "failed loader is released on context teardown");
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "static loader pointer cleared after failed context teardown");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Same context: failed load followed by valid load must replace the failed
    // loader without old-loader destruction clobbering the new static pointer.
    {
        HrtfRegressionFixture fixture(StereoHrtfConfig(48000.0f));
        fixture.preLoadPaths = {missingPath, hrtfDir};
        fixture.expect(fixture.setUp(), "missing->valid HRTF fixture sets up: " + fixture.error());
        fixture.expect(fixture.loadResults.size() == 2 &&
                           !fixture.loadResults[0] && fixture.loadResults[1],
                       "missing then valid load returns false then true");
        auto loader = fixture.context().hrtfDatabaseLoader();
        fixture.expect(loader != nullptr && loader->isLoaded(),
                       "recovery context has loaded HRTF loader");
        if (loader && loader->isLoaded())
        {
            fixture.expect(loader->database() != nullptr &&
                               loader->database()->files_found_and_loaded(),
                           "recovered database reports files loaded");
            fixture.expect(loader->database()->numberOfElevations() > 0 &&
                               loader->database()->numberOfAzimuths() > 0,
                           "recovered database has elevations/azimuths");
            fixture.expect(HRTFDatabaseLoader::loader() == loader.get(),
                           "static loader points at recovered loader");
            fixture.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == loader->database(),
                           "default HRTF database resolves to recovered database");
        }
        fixture.render(512);
        fixture.expectCapturedFinite("missing->valid HRTF panner finite");
        fixture.expectCapturedAudible(1e-3, "missing->valid HRTF panner audible");
        std::weak_ptr<HRTFDatabaseLoader> weak = loader;
        loader.reset();
        fixture.tearDown();
        fixture.expect(weak.expired(), "recovered loader released on teardown");
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "static loader cleared after recovered context teardown");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Same context: valid -> missing -> valid switches loaders cleanly, and
    // selecting the missing path after success really reports failure.
    {
        HrtfRegressionFixture fixture(StereoHrtfConfig(48000.0f));
        fixture.preLoadPaths = {hrtfDir, missingPath, hrtfDir};
        fixture.expect(fixture.setUp(), "valid->missing->valid HRTF fixture sets up: " +
                                            fixture.error());
        fixture.expect(fixture.loadResults.size() == 3 &&
                           fixture.loadResults[0] && !fixture.loadResults[1] &&
                           fixture.loadResults[2],
                       "valid->missing->valid returns true,false,true");
        auto loader = fixture.context().hrtfDatabaseLoader();
        fixture.expect(loader != nullptr && loader->isLoaded(),
                       "final loader after reload is loaded");
        fixture.expect(HRTFDatabaseLoader::defaultHRTFDatabase() != nullptr,
                       "default HRTF database valid after reload");
        fixture.render(512);
        fixture.expectCapturedFinite("reloaded HRTF panner finite");
        fixture.expectCapturedAudible(1e-3, "reloaded HRTF panner audible");
        std::weak_ptr<HRTFDatabaseLoader> weak = loader;
        loader.reset();
        fixture.tearDown();
        fixture.expect(weak.expired(), "reloaded loader released on teardown");
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "static loader cleared after reload context teardown");
        fixture.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == nullptr,
                       "default HRTF database null after context teardown");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Selecting the already-loaded valid path reuses the same context-owned
    // loader rather than leaking/recreating it.
    {
        HrtfRegressionFixture fixture(StereoHrtfConfig(48000.0f));
        fixture.preLoadPaths = {hrtfDir, hrtfDir};
        fixture.expect(fixture.setUp(), "valid twice HRTF fixture sets up: " + fixture.error());
        fixture.expect(fixture.loadResults.size() == 2 &&
                           fixture.loadResults[0] && fixture.loadResults[1],
                       "two valid loads both return true");
        fixture.expect(fixture.loadPointers.size() == 2 &&
                           fixture.loadPointers[0] != nullptr &&
                           fixture.loadPointers[0] == fixture.loadPointers[1],
                       "second valid load reuses loaded loader ownership");
        fixture.expect(fixture.context().hrtfDatabaseLoader() == fixture.loadPointers[0],
                       "context owns the reused singleton loader");
        fixture.loadPointers.clear();
        fixture.tearDown();
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "reused loader cleared on context teardown");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    // Custom resource loader harvest: HRTF impulses can be supplied from a
    // virtual filesystem/bundle by bare filename without touching the
    // path-based process singleton.
    {
        HrtfRegressionFixture fixture(StereoHrtfConfig(48000.0f));
        fixture.useCustomLoader = true;
        fixture.customLoaderDir = hrtfDir;
        fixture.expect(fixture.setUp(), "custom-loader HRTF fixture sets up: " +
                                            fixture.error());
        fixture.expect(fixture.loadResults.size() == 1 && fixture.loadResults[0],
                       "custom-loader HRTF load returns true");
        fixture.expect(fixture.customLoaderCalls.load() > 0,
                       "custom-loader callback was invoked");
        fixture.expect(fixture.customLoaderSawBareName.load(),
                       "custom-loader callback receives bare resource filenames");
        auto loader = fixture.context().hrtfDatabaseLoader();
        fixture.expect(loader != nullptr && loader->isLoaded() &&
                           loader->database() && loader->database()->files_found_and_loaded(),
                       "custom-loader database reports files loaded");
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "custom loader does not replace process-wide path singleton");
        fixture.render(512);
        fixture.expectCapturedFinite("custom-loader HRTF panner finite");
        fixture.expectCapturedAudible(1e-3, "custom-loader HRTF panner audible");
        std::weak_ptr<HRTFDatabaseLoader> weak = loader;
        loader.reset();
        fixture.tearDown();
        fixture.expect(weak.expired(), "custom loader released on context teardown");
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "path singleton still null after custom-loader teardown");
        totalFailures += fixture.failures();
    }

    // Custom loader failure path: unavailable resources report false and the
    // HRTF panner remains safe silence.
    {
        HrtfRegressionFixture fixture(StereoHrtfConfig(48000.0f));
        fixture.useCustomLoader = true;
        fixture.customLoaderReturnEmpty = true;
        fixture.customLoaderDir = hrtfDir;
        fixture.expect(fixture.setUp(), "failing custom-loader HRTF fixture sets up: " +
                                            fixture.error());
        fixture.expect(fixture.loadResults.size() == 1 && !fixture.loadResults[0],
                       "failing custom-loader HRTF load returns false");
        fixture.expect(fixture.customLoaderCalls.load() > 0,
                       "failing custom-loader callback was invoked");
        fixture.render(512);
        fixture.expectCapturedFinite("failing custom-loader HRTF panner finite");
        fixture.expectCapturedSilent(1e-7,
                                     "failing custom-loader HRTF panner safe silence");
        fixture.tearDown();
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       "failing custom loader leaves path singleton null");
        totalFailures += fixture.failures();
    }

    // Repeated create -> load -> render -> destroy -> recreate across sample
    // rates: every cycle loads fresh HRTF data, renders finite audible HRTF
    // output, and leaves no dangling static loader after teardown.
    for (int i = 0; i < 3; ++i)
    {
        const float sampleRate = sampleRates[i];
        HrtfRegressionFixture fixture(StereoHrtfConfig(sampleRate));
        fixture.preLoadPaths = {hrtfDir};
        const std::string label = "HRTF cycle " + std::to_string(i) +
                                  " rate=" + std::to_string(sampleRate);
        fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
        fixture.expect(fixture.loadResults.size() == 1 && fixture.loadResults[0],
                       label + " load returns true");
        auto loader = fixture.context().hrtfDatabaseLoader();
        fixture.expect(loader != nullptr && loader->isLoaded(),
                       label + " loader loaded");
        if (loader)
            fixture.expect(std::fabs(loader->databaseSampleRate() - sampleRate) < 1e-3f,
                           label + " database sample rate matches context");
        fixture.expect(HRTFDatabaseLoader::defaultHRTFDatabase() != nullptr,
                       label + " default HRTF database available");
        fixture.render(512);
        fixture.expectCapturedFinite(label + " panner finite");
        fixture.expectCapturedAudible(1e-3, label + " panner audible");
        std::weak_ptr<HRTFDatabaseLoader> weak = loader;
        loader.reset();
        fixture.tearDown();
        fixture.expect(weak.expired(), label + " loader released after teardown");
        fixture.expect(HRTFDatabaseLoader::loader() == nullptr,
                       label + " static loader null after teardown");
        fixture.expect(HRTFDatabaseLoader::defaultHRTFDatabase() == nullptr,
                       label + " static database null after teardown");
        fixture.tearDown();
        totalFailures += fixture.failures();
    }

    if (totalFailures == 0)
    {
        std::printf("hrtf_loader_regression_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "hrtf_loader_regression_test: %d failure(s)\n", totalFailures);
    return 1;
}
