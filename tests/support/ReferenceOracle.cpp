// ReferenceOracle.cpp

#include "ReferenceOracle.h"

#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioChannel.h"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace lab
{
namespace testing
{

namespace
{

std::string Trim(const std::string & value)
{
    size_t begin = 0;
    while (begin < value.size() &&
           (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\r'))
        ++begin;
    size_t end = value.size();
    while (end > begin &&
           (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r'))
        --end;
    return value.substr(begin, end - begin);
}

std::vector<std::string> SplitCsv(const std::string & line)
{
    std::vector<std::string> fields;
    std::stringstream stream(line);
    std::string field;
    while (std::getline(stream, field, ','))
        fields.push_back(Trim(field));
    return fields;
}

bool ParseInt(const std::string & text, int & out)
{
    if (text.empty())
        return false;
    char * end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (!end || *end != '\0')
        return false;
    out = static_cast<int>(value);
    return true;
}

bool ParseDouble(const std::string & text, double & out)
{
    if (text.empty())
        return false;
    char * end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(value))
        return false;
    out = value;
    return true;
}

} // namespace

bool LoadReferenceExport(const std::string & path, ReferenceExport & out, std::string & error)
{
    out = ReferenceExport {};
    error.clear();

    std::ifstream file(path);
    if (!file.is_open())
    {
        error = "could not open reference export: " + path;
        return false;
    }

    std::string line;
    bool sawHeader = false;
    bool sawData = false;
    int lineNumber = 0;
    while (std::getline(file, line))
    {
        ++lineNumber;
        const std::string trimmed = Trim(line);
        if (trimmed.empty())
            continue;

        if (trimmed[0] == '#')
        {
            const std::string body = Trim(trimmed.substr(1));
            const size_t colon = body.find(':');
            if (colon != std::string::npos)
            {
                const std::string key = Trim(body.substr(0, colon));
                const std::string value = Trim(body.substr(colon + 1));
                if (key == "name")
                    out.name = value;
                else if (key == "source")
                    out.source = value;
                else if (key == "sample_rate")
                {
                    if (!ParseInt(value, out.sampleRate) || out.sampleRate <= 0)
                    {
                        error = "invalid sample_rate metadata at line " +
                                std::to_string(lineNumber);
                        return false;
                    }
                }
                else if (key == "channels")
                {
                    if (!ParseInt(value, out.channels) || out.channels <= 0)
                    {
                        error = "invalid channels metadata at line " +
                                std::to_string(lineNumber);
                        return false;
                    }
                }
            }
            continue;
        }

        if (out.channels <= 0 || out.sampleRate <= 0)
        {
            error = "reference export missing channels/sample_rate metadata before data";
            return false;
        }

        const std::vector<std::string> fields = SplitCsv(trimmed);
        if (!sawHeader && fields.size() >= 1 && fields[0] == "frame")
        {
            sawHeader = true;
            continue;
        }

        if (fields.size() != static_cast<size_t>(out.channels) + 1)
        {
            error = "reference export row has wrong column count at line " +
                    std::to_string(lineNumber);
            return false;
        }

        int frame = -1;
        if (!ParseInt(fields[0], frame) || frame < 0)
        {
            error = "invalid frame index at line " + std::to_string(lineNumber);
            return false;
        }
        if (!sawData)
        {
            out.samples.assign(static_cast<size_t>(out.channels), {});
            sawData = true;
        }
        const int expectedFrame =
            out.samples.empty() || out.samples[0].empty()
                ? 0
                : static_cast<int>(out.samples[0].size());
        if (frame != expectedFrame)
        {
            error = "non-contiguous frame index at line " + std::to_string(lineNumber);
            return false;
        }
        for (int c = 0; c < out.channels; ++c)
        {
            double value = 0.0;
            if (!ParseDouble(fields[static_cast<size_t>(c) + 1], value))
            {
                error = "invalid numeric value at line " + std::to_string(lineNumber);
                return false;
            }
            out.samples[static_cast<size_t>(c)].push_back(value);
        }
    }

    if (!sawData || out.channels <= 0 || out.sampleRate <= 0 || out.frames() <= 0)
    {
        error = "reference export contains no sample data: " + path;
        return false;
    }
    if (out.name.empty())
        out.name = path;
    return true;
}

std::unique_ptr<AudioBus> CreateReferenceAudioBus(const ReferenceExport & reference,
                                                   std::string & error)
{
    error.clear();
    if (reference.channels <= 0 || reference.frames() <= 0 ||
        reference.samples.size() != static_cast<size_t>(reference.channels))
    {
        error = "reference export has invalid topology";
        return nullptr;
    }
    std::unique_ptr<AudioBus> bus(
        new AudioBus(reference.channels, reference.frames()));
    bus->setSampleRate(static_cast<float>(reference.sampleRate));
    for (int c = 0; c < reference.channels; ++c)
    {
        const std::vector<double> & src = reference.samples[static_cast<size_t>(c)];
        if (static_cast<int>(src.size()) != reference.frames())
        {
            error = "reference export channel lengths differ";
            return nullptr;
        }
        float * dst = bus->channel(c)->mutableData();
        for (int i = 0; i < reference.frames(); ++i)
            dst[i] = static_cast<float>(src[static_cast<size_t>(i)]);
    }
    return bus;
}

} // namespace testing
} // namespace lab
