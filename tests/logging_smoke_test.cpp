// logging_smoke_test.cpp
//
// Verifies that LabSound diagnostics flow through the LOG_* / LabSoundLog
// facility (including level filtering, write callbacks, assertion logging,
// registry diagnostics, and scheduler state transitions) rather than writing
// directly to stdout/stderr.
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
    log_set_quiet(1);
    log_set_udata(nullptr);
    log_set_write(&CaptureLog);
    log_set_level(LOGLEVEL_TRACE);

    // Registry registration diagnostics use the logging facility.
    g_records.clear();
    auto & registry = lab::NodeRegistry::Instance();
    Check(!registry.Names().empty(), "node registry initializes");
    Check(HasRecord(LOGLEVEL_DEBUG, "Registering Oscillator"),
          "registry registration emits LOG_DEBUG");

    // Every level reaches the write callback with the expected level/message.
    g_records.clear();
    LOG_TRACE("trace %d", 1);
    LOG_DEBUG("debug %d", 2);
    LOG_INFO("info %d", 3);
    LOG_WARN("warn %d", 4);
    LOG_ERROR("error %d", 5);
    LOG_FATAL("fatal %d", 6);
    Check(g_records.size() == 6, "all six log levels invoke the write callback");
    if (g_records.size() == 6)
    {
        Check(g_records[0].level == LOGLEVEL_TRACE && g_records[0].message == "trace 1",
              "LOG_TRACE level/message");
        Check(g_records[1].level == LOGLEVEL_DEBUG && g_records[1].message == "debug 2",
              "LOG_DEBUG level/message");
        Check(g_records[2].level == LOGLEVEL_INFO && g_records[2].message == "info 3",
              "LOG_INFO level/message");
        Check(g_records[3].level == LOGLEVEL_WARN && g_records[3].message == "warn 4",
              "LOG_WARN level/message");
        Check(g_records[4].level == LOGLEVEL_ERROR && g_records[4].message == "error 5",
              "LOG_ERROR level/message");
        Check(g_records[5].level == LOGLEVEL_FATAL && g_records[5].message == "fatal 6",
              "LOG_FATAL level/message");
    }

    // Level filtering suppresses lower-severity records.
    log_set_level(LOGLEVEL_WARN);
    g_records.clear();
    LOG_TRACE("filtered trace");
    LOG_DEBUG("filtered debug");
    LOG_INFO("filtered info");
    LOG_WARN("kept warn");
    LOG_ERROR("kept error");
    Check(g_records.size() == 2, "level filter keeps only WARN and ERROR");
    Check(HasRecord(LOGLEVEL_WARN, "kept warn"), "WARN passes level filter");
    Check(HasRecord(LOGLEVEL_ERROR, "kept error"), "ERROR passes level filter");
    log_set_level(LOGLEVEL_TRACE);

    // Assertion diagnostics no longer bypass the logger via printf.
    g_records.clear();
    LabSoundAssertLog("logging_test.cpp", 42, "unit", "synthetic assertion");
    Check(g_records.size() == 1, "assertion log emits one record");
    Check(HasRecord(LOGLEVEL_ERROR, "Assertion: unit:logging_test.cpp:42 - synthetic assertion"),
          "assertion log routes through LOG_ERROR callback");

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
        Check(HasRecord(LOGLEVEL_TRACE, "Scheduler:"),
              "scheduler transition emits LOG_TRACE");
        Check(HasRecord(LOGLEVEL_TRACE, "FADE_IN"),
              "scheduler transition includes target state");
        Check(HasRecord(LOGLEVEL_TRACE, "Oscillator"),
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
