// FixtureTemp.h
//
// Small RAII temporary directory helper for fixture-based tests that need
// generated assets (impulse responses, synthetic WAV files, recording output,
// etc.). The fixture itself requires no assets; tests opt in when needed.
#pragma once

#include <filesystem>
#include <string>
#include <system_error>

namespace lab
{
namespace testing
{

class TempDir
{
public:
    // Creates <system-temp>/labsound_tests/<name>. By default any previous
    // directory at that path is removed first so fixtures start clean.
    explicit TempDir(const std::string & name, bool cleanOnCreate = true)
    {
        std::error_code ec;
        _path = std::filesystem::temp_directory_path(ec) / "labsound_tests" / name;
        if (ec)
        {
            _path.clear();
            return;
        }
        if (cleanOnCreate)
            std::filesystem::remove_all(_path, ec);
        ec.clear();
        std::filesystem::create_directories(_path, ec);
        if (ec)
            _path.clear();
    }

    ~TempDir()
    {
        if (!_path.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(_path, ec);
        }
    }

    TempDir(const TempDir &) = delete;
    TempDir & operator=(const TempDir &) = delete;

    bool valid() const { return !_path.empty(); }
    const std::filesystem::path & path() const { return _path; }
    std::string string() const { return _path.string(); }

    // Returns the full path string for a file inside this temp directory.
    std::string file(const std::string & filename) const
    {
        return (_path / filename).string();
    }

    void clear()
    {
        if (_path.empty())
            return;
        std::error_code ec;
        std::filesystem::remove_all(_path, ec);
        std::filesystem::create_directories(_path, ec);
    }

private:
    std::filesystem::path _path;
};

} // namespace testing
} // namespace lab
