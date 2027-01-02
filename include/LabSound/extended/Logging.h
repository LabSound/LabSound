// SPDX-License-Identifier: MIT

/**
 * Copyright (c) 2017 rxi
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the MIT license. See `log.c` for details.
 */

// retrieved from https://github.com/rxi/log.c

#ifndef LABSOUND_LOGGING_H
#define LABSOUND_LOGGING_H

#include <assert.h>
#include <stdio.h>
#include <stdarg.h>

#define LAB_LOG_VERSION "0.1.0"

namespace lab
{

using LogLockFn = void (*)(void * udata, int lock);
using LogWriteFn = void (*)(void * udata, int level, const char * message);

enum LogLevel
{
    LOGLEVEL_TRACE = 0,
    LOGLEVEL_DEBUG,
    LOGLEVEL_INFO,
    LOGLEVEL_WARN,
    LOGLEVEL_ERROR,
    LOGLEVEL_FATAL
};

// Preserve the historical callback typedef names inside lab::.
using log_LockFn = LogLockFn;
using log_WriteFn = LogWriteFn;

void log_set_udata(void * udata);
void log_set_lock(LogLockFn fn);
void log_set_fp(FILE * fp);
void log_set_level(int level);
void log_set_quiet(int enable);
void log_set_write(LogWriteFn fn);

// Library diagnostics must go through these macros (or lab::LabSoundLog) rather
// than writing directly to stdout/stderr or iostreams. The default log level is
// WARN. Use LAB_LOG_TRACE for high-volume render/scheduler tracing, LAB_LOG_DEBUG
// for developer diagnostics, LAB_LOG_INFO for lifecycle/status,
// LAB_LOG_WARN/LAB_LOG_ERROR for recoverable failures, and LAB_LOG_FATAL for
// fatal paths. Install lab::log_set_write() to receive messages
// programmatically; lab::log_set_quiet(1) suppresses console/file sinks, while
// a write sink still runs.
void LabSoundLog(int level, const char * file, int line, const char * fmt, ...);
void LabSoundAssertLog(const char * file, int line, const char * function, const char * assertion);

} // namespace lab

// Macros are global by nature; use the LAB_ prefix so they do not collide with
// other logging libraries.
#define LAB_LOG_TRACE(...) lab::LabSoundLog(lab::LOGLEVEL_TRACE, __FILE__, __LINE__, __VA_ARGS__)
#define LAB_LOG_DEBUG(...) lab::LabSoundLog(lab::LOGLEVEL_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define LAB_LOG_INFO(...)  lab::LabSoundLog(lab::LOGLEVEL_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define LAB_LOG_WARN(...)  lab::LabSoundLog(lab::LOGLEVEL_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define LAB_LOG_ERROR(...) lab::LabSoundLog(lab::LOGLEVEL_ERROR, __FILE__, __LINE__, __VA_ARGS__)
#define LAB_LOG_FATAL(...) lab::LabSoundLog(lab::LOGLEVEL_FATAL, __FILE__, __LINE__, __VA_ARGS__)

#endif
