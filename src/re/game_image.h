#pragma once
// Facts about DINO.exe as loaded, and the stack scan that turns a D3D9 call
// (made by GOG's ddraw.dll, not by the game) back into the game code that
// started it.

#include <windows.h>
#include <cstdint>

namespace dcvr
{
    struct GameImage
    {
        uintptr_t base = 0;
        uintptr_t textBegin = 0;
        uintptr_t textEnd = 0;
        DWORD timestamp = 0;
        DWORD sizeOfImage = 0;
        bool knownBuild = false;  // the GOG English exe FINDINGS.md describes
    };

    extern GameImage g_game;

    // Reads the exe's PE headers and logs which build it is.
    void GameImageInit();

    // Walks up the stack from `from` and collects values that look like
    // return addresses into the game's .text: inside .text and directly
    // preceded by a CALL instruction. Stale stack slots can also match, so
    // treat the result as candidates, nearest first. Returns how many.
    int ScanGameReturns(const void* from, uintptr_t* out, int max, int maxBytes);

    // For a return address preceded by `call rel32`, the called function;
    // 0 for indirect calls.
    uintptr_t DirectCallee(uintptr_t ret);

    // "ddraw+0x1234" / "DINO+0x1234" / "0x12345678" for log lines.
    const char* DescribeAddress(uintptr_t addr, char* buf, size_t len);
}
