#pragma once
// dcvr.log beside the DLL. Every line is flushed: the log has to survive a
// crash, and the volume is kept low by the callers (rate limits, on-change).

#include <cstdarg>

namespace dcvr
{
    void LogOpen(const char* dir);
    void LogClose();
    void Log(const char* fmt, ...);
    void LogV(const char* fmt, va_list args);
    unsigned LogMs();  // dcvr.log's clock (ms since it opened)

    // Logs only the first `limit` times this call site is reached. Use for
    // per-call events that would otherwise flood the log.
#define DCVR_LOG_FIRST(limit, ...)                                             \
    do {                                                                       \
        static int _dcvr_n = 0;                                                \
        if (_dcvr_n < (limit)) {                                               \
            ++_dcvr_n;                                                         \
            ::dcvr::Log(__VA_ARGS__);                                          \
        }                                                                      \
    } while (0)
}
