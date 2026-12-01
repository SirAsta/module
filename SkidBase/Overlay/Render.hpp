#pragma once

#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <Services/logging/logging.h>

namespace Render
{
    inline void AddConsoleLog(const char* level, const char* source, const char* message)
    {
        char buf[1024];
        snprintf(buf, sizeof(buf), "[%s] %s: %s", level, source, message);
#ifdef _DEBUG
        OutputDebugStringA(buf);
        OutputDebugStringA("\n");
#endif
        log_mgr.add_log(buf);
    }

    inline void Initialize() {}
}
