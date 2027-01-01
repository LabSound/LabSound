// sfxr_node_smoke_test.cpp
//
// NodeTestFixture-based smoke coverage for SFXR_1_0 (SfxrNode).
//
// Node-specific wiring notes:
//  - Scheduled source with one output and no inputs; must be started with
//    start(when). `preset` and `waveType` are enum AudioSettings; envelope,
//    pitch, filter, and phaser controls are AudioParams. Output is clamped to
//    [-1, 1]. The minimal graph connects output 0 directly to the destination.
//    Only deterministic presets/waveforms are exercised here.
#include "support/NodeTestFixture.h"

#include "LabSound/LabSound.h"
#include "LabSound/extended/SfxrNode.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace lab;
using namespace lab::testing;

namespace
{

class SfxrSmokeFixture : public NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "SFXR"; }

    void pinDefaults(AudioNode & node) override
    {
        auto & sfxr = static_cast<SfxrNode &>(node);
        if (applyPreset)
            sfxr.preset()->setEnumeration(0);  // Default deterministic beep
        if (!waveTypeName.empty())
        {
            const int index = sfxr.waveType()->enumFromName(waveTypeName.c_str());
            if (index >= 0)
                sfxr.waveType()->setEnumeration(index);
        }
    }

    void scheduleScenario(AudioNode & node) override
    {
        if (autoStart)
            static_cast<SfxrNode &>(node).start(0.0f);
    }

    bool applyPreset = true;
    std::string waveTypeName;
    bool autoStart = true;
};

} // namespace

int main()
{
    int totalFailures = 0;

    // Registry defaults, attributes, default beep playback, stop, teardown,
    // and restart.
    {
        SfxrSmokeFixture fixture;
        fixture.autoStart = false;
        fixture.applyPreset = false;
        fixture.expect(fixture.setUp(), "sfxr fixture sets up: " + fixture.error());
        auto * sfxr = fixture.nodeAs<SfxrNode>();
        fixture.expect(sfxr != nullptr, "constructed node is SfxrNode");
        if (sfxr)
        {
            fixture.expect(std::string(sfxr->name()) == "SFXR", "node name is SFXR");
            fixture.expect(sfxr->numberOfInputs() == 0, "sfxr source has no inputs");
            fixture.expect(sfxr->numberOfOutputs() == 1, "sfxr source has one output");
            fixture.expect(fixture.findSetting("preset") != nullptr, "preset setting exists");
            fixture.expect(fixture.findSetting("waveType") != nullptr, "waveType setting exists");
            fixture.expect(fixture.findParam("attack") != nullptr, "attack param exists");
            fixture.expect(fixture.findParam("startFrequency") != nullptr,
                           "startFrequency param exists");
            fixture.expect(fixture.findParam("lpFilterCutoff") != nullptr,
                           "lpFilterCutoff param exists");
        }

        fixture.render(512);
        fixture.expectCapturedFinite("unstarted sfxr finite");
        fixture.expectCapturedSilent(1e-7, "unstarted sfxr silent");

        fixture.resetCapture();
        if (auto * s = fixture.nodeAs<SfxrNode>())
            s->start(0.0f);
        fixture.render(4096);
        fixture.expectCapturedFrames(4096, "sfxr default frames");
        fixture.expectCapturedFinite("sfxr default finite");
        fixture.expectCapturedAudible(1e-3, "sfxr default audible");
        fixture.expect(fixture.capturedPeak(0) <= 1.0, "sfxr output clamped to [-1,1]");

        if (auto * s = fixture.nodeAs<SfxrNode>())
        {
            fixture.resetCapture();
            s->stop(0.0f);
            fixture.render(512);
            fixture.expectCapturedFinite("stopped sfxr finite");
            fixture.expectCapturedSilent(1e-7, "stopped sfxr silent");
        }

        fixture.tearDown();
        fixture.expect(!fixture.isSetUp(), "sfxr fixture tears down");
        fixture.applyPreset = true;
        fixture.autoStart = true;
        fixture.expect(fixture.restart(), "sfxr fixture restarts: " + fixture.error());
        fixture.render(2048);
        fixture.expectCapturedFinite("restarted sfxr finite");
        fixture.expectCapturedAudible(1e-3, "restarted sfxr audible");
        fixture.expect(fixture.failures() == 0, "sfxr default/start/stop checks pass");
        totalFailures += fixture.failures();
    }

    // Waveform setting choices produce finite bounded audio.
    {
        const char * waveforms[] = {"Square", "Sawtooth", "Sine", "Noise"};
        for (const char * waveform : waveforms)
        {
            SfxrSmokeFixture fixture;
            fixture.waveTypeName = waveform;
            const std::string label = std::string("sfxr wave ") + waveform;
            fixture.expect(fixture.setUp(), label + " fixture sets up: " + fixture.error());
            auto * sfxr = fixture.nodeAs<SfxrNode>();
            fixture.expect(sfxr && sfxr->waveType()->enumFromName(waveform) >= 0,
                           label + " enum name valid");
            fixture.render(4096);
            fixture.expectCapturedFrames(4096, label + " frames");
            fixture.expectCapturedFinite(label + " finite");
            fixture.expectCapturedAudible(1e-3, label + " audible");
            fixture.expect(fixture.capturedPeak(0) <= 1.0, label + " clamped");
            fixture.expect(fixture.failures() == 0, label + " smoke checks pass");
            totalFailures += fixture.failures();
        }
    }

    if (totalFailures == 0)
    {
        std::printf("sfxr_node_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "sfxr_node_smoke_test: %d failure(s)\n", totalFailures);
    return 1;
}
