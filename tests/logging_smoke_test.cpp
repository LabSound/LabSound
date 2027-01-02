// logging_smoke_test.cpp
//
// Verifies that LabSound diagnostics flow through the LAB_LOG_* macros and
// lab::LabSoundLog facility (including the WARN default, level filtering,
// write callbacks, assertion logging, registry diagnostics, and scheduler
// state transitions) rather than writing directly to stdout/stderr.
#include "LabSound/LabSound.h"

#include "LabSound/core/AudioNode.h"
#include "LabSound/extended/Logging.h"
#include "LabSound/extended/Registry.h"

#include "support/NodeTestFixture.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{

struct LogRecord
{
    int level = 0;
    std::string message;
};

std::vector<LogRecord> g_records;
int g_failures = 0;

void CaptureLog(void *, int level, const char * message)
{
    g_records.push_back({ level, message ? message : "" });
}

void Check(bool condition, const char * what)
{
    if (!condition)
    {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

bool HasRecord(int level, const char * substring)
{
    for (const auto & record : g_records)
    {
        if (record.level == level && record.message.find(substring) != std::string::npos)
            return true;
    }
    return false;
}

class OscillatorFixture : public lab::testing::NodeTestFixture
{
public:
    const char * nodeTypeId() const override { return "Oscillator"; }

    void pinDefaults(lab::AudioNode & node) override
    {
        if (auto * osc = dynamic_cast<lab::OscillatorNode *>(&node))
        {
            osc->setType(lab::SINE);
            osc->frequency()->setValue(440.0f);
            osc->frequency()->resetSmoothedValue();
            osc->amplitude()->setValue(0.5f);
            osc->amplitude()->resetSmoothedValue();
        }
    }

    void scheduleScenario(lab::AudioNode & node) override
    {
        if (auto * osc = dynamic_cast<lab::OscillatorNode *>(&node))
            osc->start(0.0f);
    }
};

} // namespace

int main()
{
    lab::log_set_quiet(1);
    lab::log_set_udata(nullptr);
    lab::log_set_write(&CaptureLog);

    // Default level is WARN: INFO/DEBUG/TRACE are suppressed until raised.
    g_records.clear();
    LAB_LOG_TRACE("default suppressed trace");
    LAB_LOG_DEBUG("default suppressed debug");
    LAB_LOG_INFO("default suppressed info");
    LAB_LOG_WARN("default kept warn");
    Check(g_records.size() == 1, "default log level suppresses below WARN");
    Check(HasRecord(lab::LOGLEVEL_WARN, "default kept warn"),
          "default log level keeps WARN");

    lab::log_set_level(lab::LOGLEVEL_TRACE);

    // Registry registration diagnostics use the logging facility.
    g_records.clear();
    auto & registry = lab::NodeRegistry::Instance();
    Check(!registry.Names().empty(), "node registry initializes");
    Check(HasRecord(lab::LOGLEVEL_DEBUG, "Registering Oscillator"),
          "registry registration emits LAB_LOG_DEBUG");

    // Every level reaches the write callback with the expected level/message.
    g_records.clear();
    LAB_LOG_TRACE("trace %d", 1);
    LAB_LOG_DEBUG("debug %d", 2);
    LAB_LOG_INFO("info %d", 3);
    LAB_LOG_WARN("warn %d", 4);
    LAB_LOG_ERROR("error %d", 5);
    LAB_LOG_FATAL("fatal %d", 6);
    Check(g_records.size() == 6, "all six log levels invoke the write callback");
    if (g_records.size() == 6)
    {
        Check(g_records[0].level == lab::LOGLEVEL_TRACE && g_records[0].message == "trace 1",
              "LAB_LOG_TRACE level/message");
        Check(g_records[1].level == lab::LOGLEVEL_DEBUG && g_records[1].message == "debug 2",
              "LAB_LOG_DEBUG level/message");
        Check(g_records[2].level == lab::LOGLEVEL_INFO && g_records[2].message == "info 3",
              "LAB_LOG_INFO level/message");
        Check(g_records[3].level == lab::LOGLEVEL_WARN && g_records[3].message == "warn 4",
              "LAB_LOG_WARN level/message");
        Check(g_records[4].level == lab::LOGLEVEL_ERROR && g_records[4].message == "error 5",
              "LAB_LOG_ERROR level/message");
        Check(g_records[5].level == lab::LOGLEVEL_FATAL && g_records[5].message == "fatal 6",
              "LAB_LOG_FATAL level/message");
    }

    // Level filtering suppresses lower-severity records.
    lab::log_set_level(lab::LOGLEVEL_WARN);
    g_records.clear();
    LAB_LOG_TRACE("filtered trace");
    LAB_LOG_DEBUG("filtered debug");
    LAB_LOG_INFO("filtered info");
    LAB_LOG_WARN("kept warn");
    LAB_LOG_ERROR("kept error");
    Check(g_records.size() == 2, "level filter keeps only WARN and ERROR");
    Check(HasRecord(lab::LOGLEVEL_WARN, "kept warn"), "WARN passes level filter");
    Check(HasRecord(lab::LOGLEVEL_ERROR, "kept error"), "ERROR passes level filter");
    lab::log_set_level(lab::LOGLEVEL_TRACE);

    // Assertion diagnostics no longer bypass the logger via printf.
    g_records.clear();
    lab::LabSoundAssertLog("logging_test.cpp", 42, "unit", "synthetic assertion");
    Check(g_records.size() == 1, "assertion log emits one record");
    Check(HasRecord(lab::LOGLEVEL_ERROR, "Assertion: unit:logging_test.cpp:42 - synthetic assertion"),
          "assertion log routes through LAB_LOG_ERROR callback");

    // Scheduler transitions are emitted as trace records.
    g_records.clear();
    OscillatorFixture fixture;
    const bool fixtureReady = fixture.setUp();
    Check(fixtureReady, "oscillator fixture sets up");
    if (fixtureReady)
    {
        g_records.clear();
        fixture.render(256);
        fixture.expectCapturedFinite("logging fixture render finite");
        Check(HasRecord(lab::LOGLEVEL_TRACE, "Scheduler:"),
              "scheduler transition emits LAB_LOG_TRACE");
        Check(HasRecord(lab::LOGLEVEL_TRACE, "FADE_IN"),
              "scheduler transition includes target state");
        Check(HasRecord(lab::LOGLEVEL_TRACE, "Oscillator"),
              "scheduler transition includes node name");
        fixture.tearDown();
        g_failures += fixture.failures();
    }

    if (g_failures == 0)
    {
        std::printf("logging_smoke_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "logging_smoke_test: %d failure(s)\n", g_failures);
    return 1;
}
