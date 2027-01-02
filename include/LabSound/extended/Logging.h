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

#define LOG_VERSION "0.1.0"

typedef void (*log_LockFn)(void *udata, int lock);

enum { LOGLEVEL_TRACE = 0, LOGLEVEL_DEBUG, LOGLEVEL_INFO, 
       LOGLEVEL_WARN, LOGLEVEL_ERROR, LOGLEVEL_FATAL };

typedef void (*log_WriteFn)(void *udata, int level, const char* message);

#define LOG_TRACE(...) LabSoundLog(LOGLEVEL_TRACE, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_DEBUG(...) LabSoundLog(LOGLEVEL_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_INFO(...)  LabSoundLog(LOGLEVEL_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_WARN(...)  LabSoundLog(LOGLEVEL_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_ERROR(...) LabSoundLog(LOGLEVEL_ERROR, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_FATAL(...) LabSoundLog(LOGLEVEL_FATAL, __FILE__, __LINE__, __VA_ARGS__)

void log_set_udata(void *udata);
void log_set_lock(log_LockFn fn);
void log_set_fp(FILE *fp);
void log_set_level(int level);
void log_set_quiet(int enable);
void log_set_write(log_WriteFn fn);

// Library diagnostics must go through these macros (or LabSoundLog) rather than
// writing directly to stdout/stderr or iostreams. Use LOG_TRACE for high-volume
// render/scheduler tracing, LOG_DEBUG for developer diagnostics, LOG_INFO for
// lifecycle/status, LOG_WARN/LOG_ERROR for recoverable failures, and LOG_FATAL
// for fatal paths. Install log_set_write() to receive messages programmatically;
// log_set_quiet(1) suppresses console/file sinks, while a write sink still runs.
void LabSoundLog(int level, const char *file, int line, const char *fmt, ...);
void LabSoundAssertLog(const char * file, int line, const char * function, const char * assertion);

#endif
