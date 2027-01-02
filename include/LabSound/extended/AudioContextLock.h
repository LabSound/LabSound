// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.

//#define DEBUG_LOCKS
#pragma once

#ifndef AUDIO_CONTEXT_LOCK_H
#define AUDIO_CONTEXT_LOCK_H

#include "LabSound/core/AudioContext.h"
#include "LabSound/extended/Logging.h"

#include <iostream>
#include <mutex>

namespace lab {

class ContextGraphLock
{
    AudioContext * m_context = nullptr;

    void acquire(AudioContext * context, const char * lockSuitor)
    {
#if defined(DEBUG_LOCKS)
        if (context)
        {
            bool reentrant = context->m_graphLocker.size() > 1 && context->m_graphLocker.back() != '~';
            if (reentrant)
            {
                LAB_LOG_ERROR("%s cannot acquire an AudioContext ContextGraphLock. Currently held by: %s.",
                          lockSuitor ? lockSuitor : "", context->m_graphLocker.c_str());
            }
        }
#endif
        if (context)
        {
            context->m_graphLock.lock();
            m_context = context;
#if defined(DEBUG_LOCKS)
            m_context->m_graphLocker = lockSuitor ? lockSuitor : "";
#else
            (void) lockSuitor;
#endif
        }
    }

public:
    ContextGraphLock(AudioContext * context, const std::string & lockSuitor)
    {
        acquire(context, lockSuitor.c_str());
    }

    ContextGraphLock(AudioContext * context, const char * lockSuitor)
    {
        acquire(context, lockSuitor);
    }

    ~ContextGraphLock()
    {
        if (m_context)
        {
#if defined(DEBUG_LOCKS)
            m_context->m_graphLocker += '~';
#endif
            m_context->m_graphLock.unlock();
        }
    }

    AudioContext * context() { return m_context; }
};

class ContextRenderLock
{
    AudioContext * m_context = nullptr;

    void acquire(AudioContext * context, const char * lockSuitor)
    {
#if defined(DEBUG_LOCKS)
        if (context)
        {
            bool reentrant = context->m_renderLocker.size() > 1 && context->m_renderLocker.back() != '~';
            if (reentrant)
            {
                LAB_LOG_ERROR("%s cannot acquire an AudioContext ContextRenderLock. Currently held by: %s.",
                          lockSuitor ? lockSuitor : "", context->m_renderLocker.c_str());
            }
        }
#endif
        if (context)
        {
            context->m_renderLock.lock();
            m_context = context;
#if defined(DEBUG_LOCKS)
            m_context->m_renderLocker = lockSuitor ? lockSuitor : "";
#else
            (void) lockSuitor;
#endif
        }
    }

public:
    ContextRenderLock(AudioContext * context, const std::string & lockSuitor)
    {
        acquire(context, lockSuitor.c_str());
    }

    ContextRenderLock(AudioContext * context, const char * lockSuitor)
    {
        acquire(context, lockSuitor);
    }

    ~ContextRenderLock()
    {
        if (m_context)
        {
#if defined(DEBUG_LOCKS)
            m_context->m_renderLocker += '~';
#endif
            m_context->m_renderLock.unlock();
        }
    }

    AudioContext * context() { return m_context; }
};

}  // end namespace lab

#endif
