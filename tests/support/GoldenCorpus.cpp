// GoldenCorpus.cpp

#include "GoldenCorpus.h"

#include "support/AudioQuality.h"
#include "LabSound/core/AudioBus.h"
#include "LabSound/core/AudioChannel.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace lab
{
namespace testing
{

namespace
{

// ---------------------------------------------------------------------------
// Minimal JSON value/parser/writer (no external dependency).
// ---------------------------------------------------------------------------
struct Json
{
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Json> array;
    std::map<std::string, Json> object;

    const Json * find(const std::string & key) const
    {
        if (type != Type::Object)
            return nullptr;
        auto it = object.find(key);
        return it == object.end() ? nullptr : &it->second;
    }
};

class JsonParser
{
public:
    explicit JsonParser(std::string text)
        : _text(std::move(text))
    {
    }

    bool parse(Json & out, std::string & error)
    {
        _pos = 0;
        if (!parseValue(out, error))
            return false;
        skipWhitespace();
        if (_pos != _text.size())
        {
            error = "unexpected trailing JSON content at offset " + std::to_string(_pos);
            return false;
        }
        return true;
    }

private:
    void skipWhitespace()
    {
        while (_pos < _text.size() &&
               (_text[_pos] == ' ' || _text[_pos] == '\n' ||
                _text[_pos] == '\r' || _text[_pos] == '\t'))
            ++_pos;
    }

    bool parseString(std::string & out, std::string & error)
    {
        if (_pos >= _text.size() || _text[_pos] != '"')
        {
            error = "expected JSON string at offset " + std::to_string(_pos);
            return false;
        }
        ++_pos;
        out.clear();
        while (_pos < _text.size())
        {
            const char c = _text[_pos++];
            if (c == '"')
                return true;
            if (c == '\\')
            {
                if (_pos >= _text.size())
                {
                    error = "unterminated JSON escape";
                    return false;
                }
                const char esc = _text[_pos++];
                switch (esc)
                {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default:
                    error = "unsupported JSON escape";
                    return false;
                }
            }
            else
            {
                out.push_back(c);
            }
        }
        error = "unterminated JSON string";
        return false;
    }

    bool parseNumber(double & out, std::string & error)
    {
        const char * start = _text.c_str() + _pos;
        char * end = nullptr;
        const double value = std::strtod(start, &end);
        if (end == start)
        {
            error = "invalid JSON number at offset " + std::to_string(_pos);
            return false;
        }
        if (!std::isfinite(value))
        {
            error = "non-finite JSON number at offset " + std::to_string(_pos);
            return false;
        }
        _pos += static_cast<size_t>(end - start);
        out = value;
        return true;
    }

    bool parseValue(Json & out, std::string & error)
    {
        skipWhitespace();
        if (_pos >= _text.size())
        {
            error = "unexpected end of JSON";
            return false;
        }
        const char c = _text[_pos];
        if (c == '{')
        {
            out.type = Json::Type::Object;
            ++_pos;
            skipWhitespace();
            if (_pos < _text.size() && _text[_pos] == '}')
            {
                ++_pos;
                return true;
            }
            while (true)
            {
                skipWhitespace();
                std::string key;
                if (!parseString(key, error))
                    return false;
                skipWhitespace();
                if (_pos >= _text.size() || _text[_pos] != ':')
                {
                    error = "expected ':' in JSON object at offset " + std::to_string(_pos);
                    return false;
                }
                ++_pos;
                Json value;
                if (!parseValue(value, error))
                    return false;
                out.object[key] = std::move(value);
                skipWhitespace();
                if (_pos >= _text.size())
                {
                    error = "unterminated JSON object";
                    return false;
                }
                if (_text[_pos] == ',')
                {
                    ++_pos;
                    continue;
                }
                if (_text[_pos] == '}')
                {
                    ++_pos;
                    return true;
                }
                error = "expected ',' or '}' in JSON object at offset " + std::to_string(_pos);
                return false;
            }
        }
        if (c == '[')
        {
            out.type = Json::Type::Array;
            ++_pos;
            skipWhitespace();
            if (_pos < _text.size() && _text[_pos] == ']')
            {
                ++_pos;
                return true;
            }
            while (true)
            {
                Json value;
                if (!parseValue(value, error))
                    return false;
                out.array.push_back(std::move(value));
                skipWhitespace();
                if (_pos >= _text.size())
                {
                    error = "unterminated JSON array";
                    return false;
                }
                if (_text[_pos] == ',')
                {
                    ++_pos;
                    continue;
                }
                if (_text[_pos] == ']')
                {
                    ++_pos;
                    return true;
                }
                error = "expected ',' or ']' in JSON array at offset " + std::to_string(_pos);
                return false;
            }
        }
        if (c == '"')
        {
            out.type = Json::Type::String;
            return parseString(out.string, error);
        }
        if (c == 't' && _text.compare(_pos, 4, "true") == 0)
        {
            out.type = Json::Type::Bool;
            out.boolean = true;
            _pos += 4;
            return true;
        }
        if (c == 'f' && _text.compare(_pos, 5, "false") == 0)
        {
            out.type = Json::Type::Bool;
            out.boolean = false;
            _pos += 5;
            return true;
        }
        if (c == 'n' && _text.compare(_pos, 4, "null") == 0)
        {
            out.type = Json::Type::Null;
            _pos += 4;
            return true;
        }
        out.type = Json::Type::Number;
        return parseNumber(out.number, error);
    }

    std::string _text;
    size_t _pos = 0;
};

std::string JsonEscape(const std::string & text)
{
    std::string out;
    for (char c : text)
    {
        switch (c)
        {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

bool ReadJsonFile(const std::string & path, Json & out, std::string & error)
{
    std::ifstream file(path);
    if (!file.is_open())
    {
        error = "could not open JSON file: " + path;
        return false;
    }
    std::stringstream stream;
    stream << file.rdbuf();
    JsonParser parser(stream.str());
    if (!parser.parse(out, error))
    {
        error = path + ": " + error;
        return false;
    }
    return true;
}

const Json * RequireMember(const Json & object, const std::string & key,
                           const std::string & context, std::string & error)
{
    const Json * member = object.find(key);
    if (!member)
        error = context + ": missing member '" + key + "'";
    return member;
}

bool ReadString(const Json & object, const std::string & key, const std::string & context,
                std::string & out, std::string & error)
{
    const Json * member = RequireMember(object, key, context, error);
    if (!member)
        return false;
    if (member->type != Json::Type::String)
    {
        error = context + ": '" + key + "' must be a string";
        return false;
    }
    out = member->string;
    return true;
}

bool ReadNumber(const Json & object, const std::string & key, const std::string & context,
                double & out, std::string & error)
{
    const Json * member = RequireMember(object, key, context, error);
    if (!member)
        return false;
    if (member->type != Json::Type::Number)
    {
        error = context + ": '" + key + "' must be a number";
        return false;
    }
    out = member->number;
    return true;
}

bool ReadInt(const Json & object, const std::string & key, const std::string & context,
             int & out, std::string & error)
{
    double value = 0.0;
    if (!ReadNumber(object, key, context, value, error))
        return false;
    out = static_cast<int>(std::llround(value));
    return true;
}

std::vector<float> MixToMono(const std::vector<std::vector<float>> & channels)
{
    if (channels.empty())
        return {};
    const size_t frames = channels[0].size();
    std::vector<float> mono(frames, 0.0f);
    for (const auto & channel : channels)
    {
        for (size_t i = 0; i < frames && i < channel.size(); ++i)
            mono[i] += channel[i];
    }
    const float scale = 1.0f / static_cast<float>(channels.size());
    for (float & value : mono)
        value *= scale;
    return mono;
}

std::string FormatValue(double value)
{
    std::ostringstream out;
    out << std::setprecision(12) << value;
    return out.str();
}

} // namespace

GoldenMetrics ComputeGoldenMetrics(const std::vector<std::vector<float>> & channels,
                                   int sampleRate)
{
    GoldenMetrics metrics;
    if (channels.empty() || channels[0].empty() || sampleRate <= 0)
        return metrics;

    const int frames = static_cast<int>(channels[0].size());
    const int channelCount = static_cast<int>(channels.size());
    double sumSquares = 0.0;
    double sumAbs = 0.0;
    double peak = 0.0;
    for (const auto & channel : channels)
    {
        for (int i = 0; i < frames && i < static_cast<int>(channel.size()); ++i)
        {
            const double value = static_cast<double>(channel[static_cast<size_t>(i)]);
            peak = std::max(peak, std::fabs(value));
            sumAbs += std::fabs(value);
            sumSquares += value * value;
        }
    }
    const double sampleCount = double(frames) * double(channelCount);
    metrics.peak = peak;
    metrics.meanAbs = sampleCount > 0.0 ? sumAbs / sampleCount : 0.0;
    metrics.rms = sampleCount > 0.0 ? std::sqrt(sumSquares / sampleCount) : 0.0;

    const std::vector<float> mono = MixToMono(channels);
    const Spectrum spectrum = ComputeSpectrum(mono, sampleRate, 0);
    if (!spectrum.valid())
        return metrics;

    const ToneMeasurement tone = MeasureTone(mono, sampleRate, 0);
    if (tone.valid)
    {
        metrics.dominantHz = tone.frequencyHz;
        metrics.dominantAmplitude = tone.amplitude;
    }

    double magnitudeSum = 0.0;
    double weightedFrequency = 0.0;
    double logSum = 0.0;
    double linearSum = 0.0;
    const int bins = spectrum.binCount();
    const double binHz = spectrum.binHz();
    const double edges[9] = {0.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0,
                             std::max(24000.0, double(sampleRate) * 0.5)};
    double bandPower[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double totalBandPower = 0.0;
    for (int k = 0; k < bins; ++k)
    {
        const double mag = spectrum.magnitude[static_cast<size_t>(k)];
        const double freq = double(k) * binHz;
        magnitudeSum += mag;
        weightedFrequency += mag * freq;
        logSum += std::log(std::max(mag, 1e-12));
        linearSum += mag;
        int band = 7;
        for (int b = 0; b < 8; ++b)
        {
            if (freq >= edges[b] && (b == 7 || freq < edges[b + 1]))
            {
                band = b;
                break;
            }
        }
        const double power = mag * mag;
        bandPower[band] += power;
        totalBandPower += power;
    }
    metrics.spectralCentroidHz = magnitudeSum > 0.0 ? weightedFrequency / magnitudeSum : 0.0;
    if (bins > 0 && linearSum > 0.0)
    {
        const double geometric = std::exp(logSum / double(bins));
        metrics.spectralFlatness = geometric / (linearSum / double(bins));
    }
    if (totalBandPower > 0.0)
    {
        for (int b = 0; b < 8; ++b)
            metrics.bandEnergy[static_cast<size_t>(b)] = bandPower[b] / totalBandPower;
    }
    return metrics;
}

bool LoadGoldenManifest(const std::string & path, GoldenManifest & out, std::string & error)
{
    Json root;
    if (!ReadJsonFile(path, root, error))
        return false;
    if (root.type != Json::Type::Object)
    {
        error = "manifest root must be a JSON object";
        return false;
    }
    out = GoldenManifest {};
    if (!ReadInt(root, "corpus_version", "manifest", out.corpusVersion, error) ||
        !ReadString(root, "labsound_commit", "manifest", out.labSoundCommit, error) ||
        !ReadInt(root, "sample_rate", "manifest", out.sampleRate, error))
        return false;

    const Json * policy = RequireMember(root, "tolerance_policy", "manifest", error);
    if (!policy)
        return false;
    if (policy->type != Json::Type::Object)
    {
        error = "manifest: tolerance_policy must be an object";
        return false;
    }
    if (!ReadNumber(*policy, "audio_max_abs_error", "tolerance_policy",
                    out.tolerance.audioMaxAbsError, error) ||
        !ReadNumber(*policy, "audio_rms_error", "tolerance_policy",
                    out.tolerance.audioRmsError, error) ||
        !ReadNumber(*policy, "spectral_cosine_min", "tolerance_policy",
                    out.tolerance.spectralCosineMin, error) ||
        !ReadNumber(*policy, "amplitude_abs_tolerance", "tolerance_policy",
                    out.tolerance.amplitudeAbsTolerance, error) ||
        !ReadNumber(*policy, "amplitude_rel_tolerance", "tolerance_policy",
                    out.tolerance.amplitudeRelTolerance, error) ||
        !ReadNumber(*policy, "dominant_hz_abs_tolerance", "tolerance_policy",
                    out.tolerance.dominantHzAbsTolerance, error) ||
        !ReadNumber(*policy, "centroid_abs_tolerance", "tolerance_policy",
                    out.tolerance.centroidAbsTolerance, error) ||
        !ReadNumber(*policy, "centroid_rel_tolerance", "tolerance_policy",
                    out.tolerance.centroidRelTolerance, error) ||
        !ReadNumber(*policy, "spectral_flatness_abs_tolerance", "tolerance_policy",
                    out.tolerance.spectralFlatnessAbsTolerance, error) ||
        !ReadNumber(*policy, "band_energy_abs_tolerance", "tolerance_policy",
                    out.tolerance.bandEnergyAbsTolerance, error))
        return false;

    const Json * scenarios = RequireMember(root, "scenarios", "manifest", error);
    if (!scenarios)
        return false;
    if (scenarios->type != Json::Type::Array)
    {
        error = "manifest: scenarios must be an array";
        return false;
    }
    for (size_t i = 0; i < scenarios->array.size(); ++i)
    {
        const Json & entry = scenarios->array[i];
        const std::string context = "manifest scenario[" + std::to_string(i) + "]";
        if (entry.type != Json::Type::Object)
        {
            error = context + ": must be an object";
            return false;
        }
        GoldenScenarioHeader header;
        if (!ReadString(entry, "id", context, header.id, error) ||
            !ReadString(entry, "description", context, header.description, error) ||
            !ReadString(entry, "wav", context, header.wav, error) ||
            !ReadInt(entry, "frames", context, header.frames, error) ||
            !ReadInt(entry, "channels", context, header.channels, error) ||
            !ReadInt(entry, "sample_rate", context, header.sampleRate, error))
            return false;
        out.scenarios.push_back(std::move(header));
    }
    return true;
}

bool WriteGoldenManifest(const std::string & path, const GoldenManifest & manifest,
                         std::string & error)
{
    std::ofstream file(path);
    if (!file.is_open())
    {
        error = "could not write manifest: " + path;
        return false;
    }
    const GoldenTolerancePolicy & p = manifest.tolerance;
    file << "{\n";
    file << "  \"corpus_version\": " << manifest.corpusVersion << ",\n";
    file << "  \"labsound_commit\": \"" << JsonEscape(manifest.labSoundCommit) << "\",\n";
    file << "  \"sample_rate\": " << manifest.sampleRate << ",\n";
    file << "  \"tolerance_policy\": {\n";
    file << "    \"audio_max_abs_error\": " << FormatValue(p.audioMaxAbsError) << ",\n";
    file << "    \"audio_rms_error\": " << FormatValue(p.audioRmsError) << ",\n";
    file << "    \"spectral_cosine_min\": " << FormatValue(p.spectralCosineMin) << ",\n";
    file << "    \"amplitude_abs_tolerance\": " << FormatValue(p.amplitudeAbsTolerance) << ",\n";
    file << "    \"amplitude_rel_tolerance\": " << FormatValue(p.amplitudeRelTolerance) << ",\n";
    file << "    \"dominant_hz_abs_tolerance\": " << FormatValue(p.dominantHzAbsTolerance) << ",\n";
    file << "    \"centroid_abs_tolerance\": " << FormatValue(p.centroidAbsTolerance) << ",\n";
    file << "    \"centroid_rel_tolerance\": " << FormatValue(p.centroidRelTolerance) << ",\n";
    file << "    \"spectral_flatness_abs_tolerance\": "
         << FormatValue(p.spectralFlatnessAbsTolerance) << ",\n";
    file << "    \"band_energy_abs_tolerance\": " << FormatValue(p.bandEnergyAbsTolerance)
         << "\n";
    file << "  },\n";
    file << "  \"scenarios\": [\n";
    for (size_t i = 0; i < manifest.scenarios.size(); ++i)
    {
        const GoldenScenarioHeader & s = manifest.scenarios[i];
        file << "    {\"id\": \"" << JsonEscape(s.id) << "\", \"description\": \""
             << JsonEscape(s.description) << "\", \"wav\": \"" << JsonEscape(s.wav)
             << "\", \"frames\": " << s.frames << ", \"channels\": " << s.channels
             << ", \"sample_rate\": " << s.sampleRate << "}";
        if (i + 1 < manifest.scenarios.size())
            file << ",";
        file << "\n";
    }
    file << "  ]\n";
    file << "}\n";
    return file.good();
}

bool LoadGoldenMetrics(const std::string & path,
                       std::map<std::string, GoldenMetrics> & out,
                       std::string & error)
{
    Json root;
    if (!ReadJsonFile(path, root, error))
        return false;
    if (root.type != Json::Type::Object)
    {
        error = "metrics JSON root must be an object";
        return false;
    }
    int version = 0;
    if (!ReadInt(root, "corpus_version", "metrics", version, error))
        return false;
    const Json * entries = RequireMember(root, "metrics", "metrics", error);
    if (!entries)
        return false;
    if (entries->type != Json::Type::Object)
    {
        error = "metrics: 'metrics' must be an object";
        return false;
    }
    out.clear();
    for (const auto & item : entries->object)
    {
        const std::string context = "metrics['" + item.first + "']";
        const Json & entry = item.second;
        if (entry.type != Json::Type::Object)
        {
            error = context + ": must be an object";
            return false;
        }
        GoldenMetrics m;
        if (!ReadNumber(entry, "peak", context, m.peak, error) ||
            !ReadNumber(entry, "rms", context, m.rms, error) ||
            !ReadNumber(entry, "mean_abs", context, m.meanAbs, error) ||
            !ReadNumber(entry, "dominant_hz", context, m.dominantHz, error) ||
            !ReadNumber(entry, "dominant_amplitude", context, m.dominantAmplitude, error) ||
            !ReadNumber(entry, "spectral_centroid_hz", context, m.spectralCentroidHz, error) ||
            !ReadNumber(entry, "spectral_flatness", context, m.spectralFlatness, error))
            return false;
        const Json * bands = RequireMember(entry, "band_energy", context, error);
        if (!bands)
            return false;
        if (bands->type != Json::Type::Array || bands->array.size() != 8)
        {
            error = context + ": band_energy must be an array of 8 numbers";
            return false;
        }
        for (size_t b = 0; b < 8; ++b)
        {
            if (bands->array[b].type != Json::Type::Number)
            {
                error = context + ": band_energy entry must be numeric";
                return false;
            }
            m.bandEnergy[b] = bands->array[b].number;
        }
        out[item.first] = m;
    }
    return true;
}

bool WriteGoldenMetrics(const std::string & path,
                        const std::vector<std::pair<std::string, GoldenMetrics>> & metrics,
                        std::string & error)
{
    std::ofstream file(path);
    if (!file.is_open())
    {
        error = "could not write metrics: " + path;
        return false;
    }
    file << "{\n  \"corpus_version\": 1,\n  \"metrics\": {\n";
    for (size_t i = 0; i < metrics.size(); ++i)
    {
        const GoldenMetrics & m = metrics[i].second;
        file << "    \"" << JsonEscape(metrics[i].first) << "\": {\n";
        file << "      \"peak\": " << FormatValue(m.peak) << ",\n";
        file << "      \"rms\": " << FormatValue(m.rms) << ",\n";
        file << "      \"mean_abs\": " << FormatValue(m.meanAbs) << ",\n";
        file << "      \"dominant_hz\": " << FormatValue(m.dominantHz) << ",\n";
        file << "      \"dominant_amplitude\": " << FormatValue(m.dominantAmplitude) << ",\n";
        file << "      \"spectral_centroid_hz\": " << FormatValue(m.spectralCentroidHz) << ",\n";
        file << "      \"spectral_flatness\": " << FormatValue(m.spectralFlatness) << ",\n";
        file << "      \"band_energy\": [";
        for (size_t b = 0; b < 8; ++b)
        {
            if (b)
                file << ", ";
            file << FormatValue(m.bandEnergy[b]);
        }
        file << "]\n    }";
        if (i + 1 < metrics.size())
            file << ",";
        file << "\n";
    }
    file << "  }\n}\n";
    return file.good();
}

GoldenAudioComparison CompareGoldenAudio(const std::vector<std::vector<float>> & currentChannels,
                                         const AudioBus & golden,
                                         int sampleRate,
                                         const GoldenTolerancePolicy & policy)
{
    GoldenAudioComparison result;
    const int channels = static_cast<int>(currentChannels.size());
    if (channels <= 0 || golden.numberOfChannels() != channels)
    {
        result.error = "channel mismatch: current=" + std::to_string(channels) +
                       " golden=" + std::to_string(golden.numberOfChannels());
        return result;
    }
    const int frames = static_cast<int>(currentChannels[0].size());
    if (frames <= 0 || golden.length() != frames)
    {
        result.error = "frame mismatch: current=" + std::to_string(frames) +
                       " golden=" + std::to_string(golden.length());
        return result;
    }
    if (std::fabs(double(golden.sampleRate()) - double(sampleRate)) > 1e-3)
    {
        result.error = "sample rate mismatch: current=" + std::to_string(sampleRate) +
                       " golden=" + std::to_string(golden.sampleRate());
        return result;
    }
    result.formatMatch = true;

    double sumSquares = 0.0;
    for (int c = 0; c < channels; ++c)
    {
        const float * reference = golden.channel(c)->data();
        const std::vector<float> & current = currentChannels[static_cast<size_t>(c)];
        if (!reference)
        {
            result.formatMatch = false;
            result.error = "golden WAV has null channel data";
            return result;
        }
        for (int i = 0; i < frames; ++i)
        {
            const double diff = double(current[static_cast<size_t>(i)]) - double(reference[i]);
            result.maxAbsError = std::max(result.maxAbsError, std::fabs(diff));
            sumSquares += diff * diff;
        }
    }
    result.rmsError = std::sqrt(sumSquares / (double(frames) * double(channels)));

    std::vector<std::vector<float>> goldenChannels(static_cast<size_t>(channels));
    for (int c = 0; c < channels; ++c)
    {
        const float * reference = golden.channel(c)->data();
        goldenChannels[static_cast<size_t>(c)].assign(reference, reference + frames);
    }
    const std::vector<float> currentMono = MixToMono(currentChannels);
    const std::vector<float> goldenMono = MixToMono(goldenChannels);
    const Spectrum currentSpectrum =
        ComputeSpectrum(currentMono, sampleRate, 0);
    const Spectrum goldenSpectrum =
        ComputeSpectrum(goldenMono, sampleRate, 0);
    const SpectralComparison spectral = CompareSpectra(goldenSpectrum, currentSpectrum);
    result.spectralCosine = spectral.cosineSimilarity;

    result.passed = result.formatMatch &&
                    result.maxAbsError <= policy.audioMaxAbsError &&
                    result.rmsError <= policy.audioRmsError &&
                    result.spectralCosine >= policy.spectralCosineMin;
    if (!result.passed)
    {
        result.error = "maxAbsError=" + FormatValue(result.maxAbsError) +
                       " rmsError=" + FormatValue(result.rmsError) +
                       " spectralCosine=" + FormatValue(result.spectralCosine) +
                       " policy(maxAbs<=" + FormatValue(policy.audioMaxAbsError) +
                       ", rms<=" + FormatValue(policy.audioRmsError) +
                       ", cosine>=" + FormatValue(policy.spectralCosineMin) + ")";
    }
    return result;
}

GoldenMetricsComparison CompareGoldenMetrics(const GoldenMetrics & golden,
                                             const GoldenMetrics & current,
                                             const GoldenTolerancePolicy & policy)
{
    GoldenMetricsComparison result;
    auto check = [&](const std::string & name, double expected, double actual, double tolerance) {
        if (!std::isfinite(actual) || std::fabs(actual - expected) > tolerance)
        {
            result.passed = false;
            result.failures.push_back(name + ": current=" + FormatValue(actual) +
                                      " golden=" + FormatValue(expected) +
                                      " tolerance=" + FormatValue(tolerance));
        }
    };
    auto amplitudeTolerance = [&](double goldenValue) {
        return policy.amplitudeAbsTolerance +
               policy.amplitudeRelTolerance * std::fabs(goldenValue);
    };
    check("peak", golden.peak, current.peak, amplitudeTolerance(golden.peak));
    check("rms", golden.rms, current.rms, amplitudeTolerance(golden.rms));
    check("mean_abs", golden.meanAbs, current.meanAbs, amplitudeTolerance(golden.meanAbs));
    check("dominant_hz", golden.dominantHz, current.dominantHz,
          policy.dominantHzAbsTolerance);
    check("dominant_amplitude", golden.dominantAmplitude, current.dominantAmplitude,
          amplitudeTolerance(golden.dominantAmplitude));
    check("spectral_centroid_hz", golden.spectralCentroidHz, current.spectralCentroidHz,
          policy.centroidAbsTolerance +
              policy.centroidRelTolerance * std::fabs(golden.spectralCentroidHz));
    check("spectral_flatness", golden.spectralFlatness, current.spectralFlatness,
          policy.spectralFlatnessAbsTolerance);
    for (size_t b = 0; b < 8; ++b)
    {
        check("band_energy[" + std::to_string(b) + "]", golden.bandEnergy[b],
              current.bandEnergy[b], policy.bandEnergyAbsTolerance);
    }
    return result;
}

} // namespace testing
} // namespace lab
