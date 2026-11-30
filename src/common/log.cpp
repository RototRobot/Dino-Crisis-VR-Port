#include "log.h"

#include <windows.h>
#include <cstdio>

namespace dcvr
{
    namespace
    {
        FILE* g_file = nullptr;
        CRITICAL_SECTION g_lock;
        DWORD g_start = 0;
    }

    void LogOpen(const char* dir)
    {
        InitializeCriticalSection(&g_lock);
        g_start = GetTickCount();
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\dcvr.log", dir);
        // The last run's log is kept as dcvr_prev.log (step 125: a quick save's log was lost to the load run).
        char prev[MAX_PATH];
        snprintf(prev, sizeof(prev), "%s\\dcvr_prev.log", dir);
        MoveFileExA(path, prev, MOVEFILE_REPLACE_EXISTING);
        g_file = fopen(path, "w");
    }

    void LogClose()
    {
        if (!g_file)
            return;
        EnterCriticalSection(&g_lock);
        fclose(g_file);
        g_file = nullptr;
        LeaveCriticalSection(&g_lock);
    }

    void LogV(const char* fmt, va_list args)
    {
        if (!g_file)
            return;
        EnterCriticalSection(&g_lock);
        DWORD ms = GetTickCount() - g_start;
        fprintf(g_file, "[%6lu.%03lu t%05lu] ", ms / 1000, ms % 1000, GetCurrentThreadId());
        vfprintf(g_file, fmt, args);
        fputc('\n', g_file);
        fflush(g_file);
        LeaveCriticalSection(&g_lock);
    }

    unsigned LogMs()
    {
        return GetTickCount() - g_start;
    }

    void Log(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        LogV(fmt, args);
        va_end(args);
    }
}
