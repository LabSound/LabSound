// logging_policy_test.cpp
//
// Source policy guard: LabSound-owned src/include code must route diagnostics
// through the logging API rather than calling printf/cout/cerr directly.
// The logger backend itself (src/extended/LabSound.cpp) and vendored RtAudio
// are explicitly excluded.
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#ifndef LABSOUND_SOURCE_DIR
#error "LABSOUND_SOURCE_DIR must be defined"
#endif

namespace
{

namespace fs = std::filesystem;

bool IsSourceFile(const fs::path & path)
{
    const std::string ext = path.extension().string();
    return ext == ".h" || ext == ".hpp" || ext == ".cpp" || ext == ".cc" || ext == ".c" || ext == ".mm";
}

bool Excluded(const fs::path & relative)
{
    const std::string generic = relative.generic_string();
    if (generic == "src/extended/LabSound.cpp")
        return true;  // logging backend writes to configured FILE*/stderr
    if (generic == "src/backends/RtAudio/RtAudio.cpp" ||
        generic == "src/backends/RtAudio/RtAudio.h")
        return true;  // vendored third-party library
    return false;
}

std::string StripComments(const std::string & input)
{
    std::string output;
    output.reserve(input.size());

    bool in_line_comment = false;
    bool in_block_comment = false;
    bool in_string = false;
    bool in_char = false;
    bool escaped = false;

    for (size_t i = 0; i < input.size(); ++i)
    {
        const char c = input[i];
        const char next = (i + 1 < input.size()) ? input[i + 1] : '\0';

        if (in_line_comment)
        {
            if (c == '\n')
            {
                in_line_comment = false;
                output.push_back('\n');
            }
            continue;
        }
        if (in_block_comment)
        {
            if (c == '*' && next == '/')
            {
                in_block_comment = false;
                ++i;
            }
            else if (c == '\n')
            {
                output.push_back('\n');
            }
            continue;
        }
        if (in_string || in_char)
        {
            output.push_back(c);
            if (escaped)
            {
                escaped = false;
            }
            else if (c == '\\')
            {
                escaped = true;
            }
            else if ((in_string && c == '"') || (in_char && c == '\''))
            {
                in_string = false;
                in_char = false;
            }
            continue;
        }

        if (c == '/' && next == '/')
        {
            in_line_comment = true;
            ++i;
            continue;
        }
        if (c == '/' && next == '*')
        {
            in_block_comment = true;
            ++i;
            continue;
        }
        if (c == '"')
        {
            in_string = true;
            output.push_back(c);
            continue;
        }
        if (c == '\'')
        {
            in_char = true;
            output.push_back(c);
            continue;
        }
        output.push_back(c);
    }
    return output;
}

int LineNumberAt(const std::string & text, size_t offset)
{
    int line = 1;
    for (size_t i = 0; i < offset && i < text.size(); ++i)
    {
        if (text[i] == '\n')
            ++line;
    }
    return line;
}

} // namespace

int main()
{
    const fs::path root = fs::path(LABSOUND_SOURCE_DIR);
    const std::regex forbidden(
        R"(\b(printf|fprintf|vprintf|vfprintf|puts|putchar|std::cout|std::cerr|std::clog|ASN_PRINT|LOG_TRACE|LOG_DEBUG|LOG_INFO|LOG_WARN|LOG_ERROR|LOG_FATAL)\b)");

    int failures = 0;
    int files_scanned = 0;
    for (const char * dir_name : { "src", "include" })
    {
        const fs::path dir = root / dir_name;
        if (!fs::exists(dir))
        {
            std::fprintf(stderr, "FAIL: missing source directory %s\n", dir.string().c_str());
            ++failures;
            continue;
        }
        for (const auto & entry : fs::recursive_directory_iterator(dir))
        {
            if (!entry.is_regular_file() || !IsSourceFile(entry.path()))
                continue;
            const fs::path relative = fs::relative(entry.path(), root);
            if (Excluded(relative))
                continue;

            std::ifstream stream(entry.path(), std::ios::binary);
            if (!stream)
            {
                std::fprintf(stderr, "FAIL: could not read %s\n", relative.string().c_str());
                ++failures;
                continue;
            }
            std::ostringstream buffer;
            buffer << stream.rdbuf();
            const std::string original = buffer.str();
            const std::string stripped = StripComments(original);
            ++files_scanned;

            for (std::sregex_iterator it(stripped.begin(), stripped.end(), forbidden), end;
                 it != end; ++it)
            {
                const std::ptrdiff_t offset = it->position();
                const int line = LineNumberAt(stripped, static_cast<size_t>(offset));
                std::fprintf(stderr,
                             "FAIL: %s:%d uses forbidden logging/output token '%s'; use LAB_LOG_* or lab::LabSoundLog instead\n",
                             relative.generic_string().c_str(), line, it->str().c_str());
                ++failures;
            }
        }
    }

    if (files_scanned == 0)
    {
        std::fprintf(stderr, "FAIL: no source files scanned\n");
        ++failures;
    }

    if (failures == 0)
    {
        std::printf("logging_policy_test: OK (%d files)\n", files_scanned);
        return 0;
    }
    std::fprintf(stderr, "logging_policy_test: %d failure(s)\n", failures);
    return 1;
}
