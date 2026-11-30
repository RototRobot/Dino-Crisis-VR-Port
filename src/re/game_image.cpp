#include "game_image.h"
#include "../common/log.h"

#include <cstdio>
#include <cstring>

namespace dcvr
{
    GameImage g_game;

    namespace
    {
        // GOG English DINO.exe (FINDINGS.md section 1).
        const DWORD kGogEnglishTimestamp = 0x3949D1A6;
        const DWORD kGogEnglishSizeOfImage = 0x315000;
        const uintptr_t kGogEnglishTextEnd = 0x61FA82;

        bool IsCallBefore(uintptr_t r)
        {
            const uint8_t* p = (const uint8_t*)r;
            if (p[-5] == 0xE8)
                return true;  // call rel32
            // call r/m32 is FF /2: modrm reg field == 2.
            if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0)
                return true;  // call reg
            if (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10 && (p[-2] & 0xC0) == 0x40)
                return true;  // call [reg+disp8]
            if (p[-6] == 0xFF && ((p[-5] & 0x38) == 0x10) &&
                ((p[-5] & 0xC0) == 0x80 || (p[-5] & 0xC7) == 0x05))
                return true;  // call [reg+disp32] / call [abs32]
            if (p[-7] == 0xFF && (p[-6] & 0x38) == 0x10 && (p[-6] & 0x07) == 0x04)
                return true;  // call [sib+disp32]
            if (p[-4] == 0xFF && (p[-3] & 0x38) == 0x10 && (p[-3] & 0x07) == 0x04 &&
                (p[-3] & 0xC0) == 0x40)
                return true;  // call [sib+disp8]
            return false;
        }

        bool ModuleOf(uintptr_t addr, char* name, size_t len, uintptr_t* base)
        {
            HMODULE mod = nullptr;
            if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    (LPCSTR)addr, &mod))
                return false;
            char path[MAX_PATH];
            GetModuleFileNameA(mod, path, MAX_PATH);
            const char* slash = strrchr(path, '\\');
            snprintf(name, len, "%s", slash ? slash + 1 : path);
            if (char* dot = strrchr(name, '.'))
                *dot = 0;
            *base = (uintptr_t)mod;
            return true;
        }
    }

    void GameImageInit()
    {
        HMODULE exe = GetModuleHandleA(nullptr);
        auto* dos = (IMAGE_DOS_HEADER*)exe;
        auto* nt = (IMAGE_NT_HEADERS32*)((uint8_t*)exe + dos->e_lfanew);
        g_game.base = (uintptr_t)exe;
        g_game.timestamp = nt->FileHeader.TimeDateStamp;
        g_game.sizeOfImage = nt->OptionalHeader.SizeOfImage;

        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec)
        {
            if (memcmp(sec->Name, ".text", 5) == 0)
            {
                g_game.textBegin = g_game.base + sec->VirtualAddress;
                g_game.textEnd = g_game.textBegin + sec->Misc.VirtualSize;
            }
        }

        g_game.knownBuild = g_game.base == 0x400000 &&
                            g_game.timestamp == kGogEnglishTimestamp &&
                            g_game.sizeOfImage == kGogEnglishSizeOfImage &&
                            g_game.textEnd == kGogEnglishTextEnd;

        char path[MAX_PATH];
        GetModuleFileNameA(exe, path, MAX_PATH);
        Log("game: %s base=0x%08X timestamp=0x%08X sizeOfImage=0x%X .text=0x%08X-0x%08X -> %s",
            path, (unsigned)g_game.base, (unsigned)g_game.timestamp, (unsigned)g_game.sizeOfImage,
            (unsigned)g_game.textBegin, (unsigned)g_game.textEnd,
            g_game.knownBuild ? "GOG English (known build)"
                              : "UNKNOWN BUILD: addresses in FINDINGS.md will not match");
    }

    int ScanGameReturns(const void* from, uintptr_t* out, int max, int maxBytes)
    {
        if (!g_game.textBegin)
            return 0;
        auto* tib = (NT_TIB*)NtCurrentTeb();
        uintptr_t top = (uintptr_t)tib->StackBase;
        uintptr_t p = (uintptr_t)from & ~(uintptr_t)3;
        uintptr_t end = p + (uintptr_t)maxBytes;
        if (end > top)
            end = top;

        // The +7 keeps IsCallBefore's look-back inside .text.
        const uintptr_t lo = g_game.textBegin + 7;
        const uintptr_t hi = g_game.textEnd;
        int n = 0;
        for (; p < end && n < max; p += 4)
        {
            uintptr_t v = *(const uintptr_t*)p;
            // A return address is often also left in a nearby stale slot;
            // keep only the first of a run.
            if (v >= lo && v < hi && (n == 0 || out[n - 1] != v) && IsCallBefore(v))
                out[n++] = v;
        }
        return n;
    }

    uintptr_t DirectCallee(uintptr_t ret)
    {
        if (ret < g_game.textBegin + 5 || ret >= g_game.textEnd)
            return 0;
        const uint8_t* p = (const uint8_t*)ret;
        if (p[-5] != 0xE8)
            return 0;
        return ret + *(const int32_t*)(p - 4);
    }

    const char* DescribeAddress(uintptr_t addr, char* buf, size_t len)
    {
        char name[64];
        uintptr_t base = 0;
        if (addr >= g_game.textBegin && addr < g_game.textEnd)
            snprintf(buf, len, "0x%08X", (unsigned)addr);  // exe: absolute, matches FINDINGS
        else if (ModuleOf(addr, name, sizeof(name), &base))
            snprintf(buf, len, "%s+0x%X", name, (unsigned)(addr - base));
        else
            snprintf(buf, len, "0x%08X", (unsigned)addr);
        return buf;
    }
}
