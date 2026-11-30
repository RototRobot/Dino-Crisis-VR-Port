#include "safety.h"
#include "config.h"
#include "log.h"

#include <windows.h>
#include <cstdio>

namespace dcvr
{
    namespace
    {
        char g_marker[MAX_PATH] = {};
        bool g_safeMode = false;          // last session ended badly
        volatile LONG g_tripped = 0;      // a fault in this session
        bool g_notified = false;
    }

    void SafetyStart(const char* dir)
    {
        snprintf(g_marker, sizeof(g_marker), "%s\\dcvr.running", dir);
        const bool leftOver = GetFileAttributesA(g_marker) != INVALID_FILE_ATTRIBUTES;
        if (leftOver && g_config.safetyRespectCrashMarker)
        {
            g_safeMode = true;
            g_config.vrEnabled = 0;
            Log("SAFETY: the last session did not end cleanly (dcvr.running was left behind: crash, hang or "
                "system crash). VR is OFF for this launch. Exit the game normally once and VR comes back; "
                "[safety] respect_crash_marker = 0 overrides.");
        }
        else if (leftOver)
        {
            Log("SAFETY: dcvr.running left behind, but [safety] respect_crash_marker = 0: VR stays on");
        }
        FILE* f = fopen(g_marker, "w");
        if (f)
        {
            fputs("Dino Crisis VR session running. If this file is here while the game is closed, the last "
                  "session crashed; the next launch starts with VR off.\n", f);
            fclose(f);
        }
    }

    void SafetyCleanExit()
    {
        if (g_tripped)
        {
            Log("SAFETY: a VR fault happened this session; dcvr.running is kept so the next launch is safe");
            return;
        }
        if (g_marker[0])
            DeleteFileA(g_marker);
    }

    bool SafetyVrBlocked()
    {
        return g_safeMode || g_tripped != 0;
    }

    void SafetyTrip(const char* why)
    {
        if (InterlockedExchange(&g_tripped, 1) == 0)
            Log("SAFETY: VR stopped for the rest of this session: %s", why);
    }

    void SafetyNotifyUser()
    {
        if (!g_safeMode || g_notified)
            return;
        g_notified = true;
        MessageBoxA(nullptr,
                    "The last Dino Crisis VR session did not end cleanly (crash, hang or system crash).\n\n"
                    "To protect your PC, VR is OFF for this launch; the game runs normally on the monitor.\n"
                    "Exit the game normally once and VR is back on the next launch.\n\n"
                    "Details are in dcvr.log.",
                    "Dino Crisis VR - safe mode", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
    }
}
