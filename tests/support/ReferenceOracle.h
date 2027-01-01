// ReferenceOracle.h
//
// Reusable loader for checked-in independent reference exports used by
// spec/cross-implementation oracle tests. Exports are generated offline by
// tests/tools/generate_reference_exports.py from independent Python/NumPy
// formulas or analytic models; tests only need the C++ standard library at
// runtime.
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace lab
{

class AudioBus;

namespace testing
{

struct ReferenceExport
{
    std::string name;
    std::string source;
    int sampleRate = 0;
    int channels = 0;
    // samples[channel][frame]
    std::vector<std::vector<double>> samples;

    int frames() const
    {
        return samples.empty() ? 0 : static_cast<int>(samples[0].size());
    }
};

// Loads a whitespace-tolerant CSV reference export:
//   # name: <name>
//   # source: <independent generator description>
//   # sample_rate: <hz>
//   # channels: <n>
//   frame,ch0,ch1,...        (header, followed by frame-indexed rows)
bool LoadReferenceExport(const std::string & path, ReferenceExport & out, std::string & error);

// Converts a loaded export to an AudioBus at the exported sample rate.
std::unique_ptr<AudioBus> CreateReferenceAudioBus(const ReferenceExport & reference,
                                                   std::string & error);

} // namespace testing
} // namespace lab
