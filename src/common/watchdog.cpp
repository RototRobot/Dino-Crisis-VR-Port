#include "watchdog.h"
#include "log.h"
#include "safety.h"

#include <windows.h>

namespace dcvr
{
    namespace
    {
        // One slot per thread that names its activities (step 110: the 90 Hz eye thread has its
        // own, so the game thread's idle does not hide a stalled eye frame, and the reverse).
        struct Slot
        {
            const char* volatile what;
            volatile DWORD since;
            volatile DWORD tid;
        };
        const int kSlots = 4;
        Slot g_slots[kSlots] = {};
        volatile LONG g_slotCount = 0;
        __declspec(thread) int t_slot = -1;
        volatile LONG g_frame = 0;
        HANDLE g_thread = nullptr;

        DWORD WINAPI Watch(LPVOID)
        {
            const char* reported[kSlots] = {};
            DWORD reportedSince[kSlots] = {};
            for (;;)
            {
                Sleep(500);
                for (int i = 0; i < kSlots; ++i)
                {
                    const char* what = g_slots[i].what;
                    const DWORD since = g_slots[i].since;
                    if (!what)
                        continue;
                    const DWORD age = GetTickCount() - since;
                    if (age > 2000 && (what != reported[i] || since != reportedSince[i]))
                    {
                        Log("watchdog: thread %lu stuck in '%s' for %lu ms (frame %ld)", g_slots[i].tid, what, age, g_frame);
                        // A stalled VR call is the GPU hanging: no more VR work this session.
                        SafetyTrip(what);
                        reported[i] = what;
                        reportedSince[i] = since;
                    }
                }
            }
        }
    }

    void WatchdogStart()
    {
        if (!g_thread)
            g_thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr);
    }

    void Activity(const char* what)
    {
        if (t_slot < 0)
        {
            const LONG n = InterlockedIncrement(&g_slotCount) - 1;
            t_slot = n < kSlots ? (int)n : kSlots - 1;  // more threads than slots share the last
            g_slots[t_slot].tid = GetCurrentThreadId();
        }
        g_slots[t_slot].since = GetTickCount();
        g_slots[t_slot].what = what;
    }

    void WatchdogFrame(unsigned frame)
    {
        InterlockedExchange(&g_frame, (LONG)frame);
    }
}
