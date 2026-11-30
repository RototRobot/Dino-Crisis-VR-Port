#include "quick_save.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cstdio>
#include <cstring>

namespace dcvr
{
    namespace
    {
        const uintptr_t kPacker = 0x41D380;    // 0x41D380(ctx, buf): header + progress block, checksums
        const uintptr_t kSnapshot = 0x40D9D9;  // copies Regina's spot + room state into the block, then the
                                               // block to the retry copy at G+0x9274 (step 127)
        const uintptr_t kSaveSize = 0x6BFA2C;  // the progress block's size, 0x840 (set at 0x41A847)
        const unsigned kBlockSize = 0x840;
        const unsigned kFileSize = (kBlockSize + 0x17F) & ~0x7Fu;  // 0x980, as the game rounds it
        const uintptr_t kRoomNow = 0x9AB0;     // G: stage, room (bytes)
        const uintptr_t kRoomResume = 0x9AEC;  // G: the room a save resumes in
        const uintptr_t kRetryCopy = 0x9274;   // G: the block's retry copy, 0x834 bytes (from G+0x9AA8)
        const unsigned kRetrySize = 0x834;
        const uintptr_t kSpotFrom = 0xA0F8;    // G: the part of the block the snapshot writes, to 0xA298
        const unsigned kSpotSize = 0xA298 - 0xA0F8;
        const DWORD kWaitMs = 3000;

        volatile bool g_request = false;
        volatile DWORD g_requestTick = 0;

        bool PackerLooksRight()
        {
            static const uint8_t kStart[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x8C, 0x00, 0x00, 0x00};
            static const uint8_t kSnapStart[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00};
            return g_game.knownBuild && memcmp((const void*)kPacker, kStart, sizeof(kStart)) == 0 &&
                   memcmp((const void*)kSnapshot, kSnapStart, sizeof(kSnapStart)) == 0;
        }

        unsigned Sum(const uint8_t* p, unsigned n)
        {
            unsigned s = 5;
            for (unsigned i = 0; i < n; ++i)
                s += p[i];
            return s;
        }

        bool WriteSave(const uint8_t* buf, int slot)
        {
            char dir[MAX_PATH], path[MAX_PATH];
            snprintf(dir, sizeof(dir), "%s\\Save", g_dllDir);
            CreateDirectoryA(dir, nullptr);
            snprintf(path, sizeof(path), "%s\\SAVENO%d.dns", dir, slot);
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
            {
                SYSTEMTIME t;
                GetLocalTime(&t);
                char bdir[MAX_PATH], bpath[MAX_PATH];
                snprintf(bdir, sizeof(bdir), "%s\\Save backups", g_dllDir);
                CreateDirectoryA(bdir, nullptr);
                snprintf(bdir, sizeof(bdir), "%s\\Save backups\\%04d-%02d-%02d %02d-%02d-%02d before quick save", g_dllDir,
                         t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
                CreateDirectoryA(bdir, nullptr);
                snprintf(bpath, sizeof(bpath), "%s\\SAVENO%d.dns", bdir, slot);
                if (!CopyFileA(path, bpath, FALSE))
                {
                    Log("quick save: could not back up %s (error %lu) -- not saved", path, GetLastError());
                    return false;
                }
                Log("quick save: the old save backed up to %s", bpath);
            }
            char tmp[MAX_PATH];
            snprintf(tmp, sizeof(tmp), "%s.tmp", path);
            HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                Log("quick save: could not create %s (error %lu)", tmp, GetLastError());
                return false;
            }
            DWORD done = 0;
            const BOOL ok = WriteFile(h, buf, kFileSize, &done, nullptr) && done == kFileSize;
            CloseHandle(h);
            if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING))
            {
                Log("quick save: could not write %s (error %lu)", path, GetLastError());
                DeleteFileA(tmp);
                return false;
            }
            return true;
        }
    }

    void QuickSaveRequest()
    {
        if (!g_config.quickSave)
        {
            Log("quick save: off ([save] quick_save = 0)");
            return;
        }
        g_requestTick = GetTickCount();
        g_request = true;
        Log("quick save: requested");
    }

    void QuickSaveOnScene(uint8_t* g, bool live)
    {
        if (!g_request)
            return;
        if (!live || !g)
        {
            if (GetTickCount() - g_requestTick > kWaitMs)
            {
                g_request = false;
                Log("quick save: not saved -- no gameplay within %lu s (cutscene, door or menu)", kWaitMs / 1000);
                MessageBeep(MB_ICONHAND);
            }
            return;
        }
        g_request = false;
        if (!PackerLooksRight())
        {
            Log("quick save: the game's save code is not where expected -- not saved");
            MessageBeep(MB_ICONHAND);
            return;
        }
        volatile uint32_t* size = (volatile uint32_t*)kSaveSize;
        if (*size != kBlockSize)
        {
            Log("quick save: the save size is 0x%X, not 0x%X -- not saved", *size, kBlockSize);
            MessageBeep(MB_ICONHAND);
            return;
        }
        int slot = g_config.quickSaveSlot;
        slot = slot < 1 ? 1 : (slot > 15 ? 15 : slot);
        // The game's packer, with the resume room set to the room now, then put back.
        uint8_t ctx[64] = {};
        ctx[8] = (uint8_t)(slot - 1);
        static uint8_t buf[kFileSize];
        memset(buf, 0, sizeof(buf));
        uint16_t* resume = (uint16_t*)(g + kRoomResume);
        const uint16_t now = *(const uint16_t*)(g + kRoomNow);
        const uint16_t old = *resume;
        // The game's own snapshot of where she stands (it runs at doors; without it the save kept the spot
        // from the last door and loaded her outside the room, step 127). What it changes is put back after.
        static uint8_t keepRetry[kRetrySize], keepSpot[kSpotSize];
        memcpy(keepRetry, g + kRetryCopy, kRetrySize);
        memcpy(keepSpot, g + kSpotFrom, kSpotSize);
        typedef void(__cdecl * Snapshot)();
        ((Snapshot)kSnapshot)();
        const int16_t spotX = *(const int16_t*)(g + kSpotFrom), spotZ = *(const int16_t*)(g + kSpotFrom + 4);
        *resume = now;
        typedef void(__cdecl * Packer)(void* ctx, void* buf);
        ((Packer)kPacker)(ctx, buf);
        *resume = old;
        memcpy(g + kSpotFrom, keepSpot, kSpotSize);
        memcpy(g + kRetryCopy, keepRetry, kRetrySize);
        // Checked as FINDINGS describes before anything is written.
        const uint8_t* b = buf + 0x100;
        const unsigned s0 = *(const uint32_t*)b, s4 = *(const uint32_t*)(b + 4);
        if (buf[0] != 'S' || buf[1] != 'C' || s0 != Sum(b + 8, kBlockSize - 8) || s4 != Sum(b + 8, 0x78) ||
            *(const uint16_t*)(b + 8) != now)
        {
            Log("quick save: the packed save does not check out (magic %02X %02X, sums %X %X, room %04X) -- not saved",
                buf[0], buf[1], s0, s4, *(const uint16_t*)(b + 8));
            MessageBeep(MB_ICONHAND);
            return;
        }
        if (WriteSave(buf, slot))
        {
            Log("quick save: saved stage %u room %u at (%d, %d) (the resume room was stage %u room %u) to SAVENO%d.dns",
                now >> 8, now & 0xFF, spotX, spotZ, old >> 8, old & 0xFF, slot);
            MessageBeep(MB_OK);
        }
        else
            MessageBeep(MB_ICONHAND);
    }
}
