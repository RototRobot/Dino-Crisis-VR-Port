#include "depth_recover.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>

namespace dcvr
{
    namespace
    {
        // GTE registers (FINDINGS.md section 5) and GOG's float SXY FIFO.
        const uintptr_t kSxy0 = 0x686F20;       // SXY0..2: s16 x, s16 y each
        const uintptr_t kSz1 = 0x686F34;        // SZ1..3
        const uintptr_t kFloatSxy = 0x710680;   // (x0,y0),(x1,y1),(x2,y2) floats

        const uintptr_t kRtps = 0x5F5030;
        const uintptr_t kRtpt = 0x5F52B0;

        // Screen position (1/16 PS1 px) -> depth, open addressing, stamped
        // with a generation so a frame's entries expire without clearing.
        const unsigned kSize = 1u << 15;
        const unsigned kProbe = 8;
        struct Entry
        {
            uint32_t key;
            uint32_t gen;
            int32_t sz;
        };
        Entry* g_table = nullptr;

        // Coarse table: whole PS1 pixel -> depth, for the near-centre lookup.
        Entry* g_coarse = nullptr;
        const int kNearRadius = 8;  // PS1 px

        // Whole PS1 pixel -> the nearest depth projected there (step 78): the coarse
        // table keeps the last point, so a wall vertex could replace a keypad light's.
        // Scenery only (step 79, burst 4763: a keypad light behind her jumped on to
        // her); characters have their own table, for the lights they carry.
        Entry* g_coarseMin = nullptr;
        Entry* g_coarseChar = nullptr;
        // The object loop 0x44F560 is running: these are character points.
        volatile bool g_inCharacters = false;
        // Scene build: nearer character points are the player's own body, drawn in first
        // person and never what an effect lies on; kept out of the coarse table (step 78).
        volatile int32_t g_minSz = 0;

        uint32_t CoarseKey(int x, int y)
        {
            return ((uint32_t)(uint16_t)x) | ((uint32_t)(uint16_t)y << 16);
        }
        volatile uint32_t g_gen = 1;
        // Last scene build: outside 3D scenes (title, menus) the tables are stale
        // and must not be used (step 30: the title screen warped).
        volatile DWORD g_frameTick = 0;
        bool Fresh()
        {
            return GetTickCount() - g_frameTick < 250;
        }
        unsigned g_lookups = 0, g_hits = 0;
        unsigned g_baseLookups = 0, g_baseHits = 0, g_baseReal = 0, g_baseMissing = 0;

        uint32_t Key(float x, float y)
        {
            const int xi = (int)floorf(x * 16.0f + 0.5f);
            const int yi = (int)floorf(y * 16.0f + 0.5f);
            return ((uint32_t)(uint16_t)xi) | ((uint32_t)(uint16_t)yi << 16);
        }

        uint32_t Hash(uint32_t k)
        {
            k ^= k >> 16;
            k *= 0x7FEB352Du;
            k ^= k >> 15;
            return k & (kSize - 1);
        }

        void Insert(uint32_t key, int32_t sz, Entry* table = nullptr)
        {
            Entry* t = table ? table : g_table;
            const uint32_t gen = g_gen;
            unsigned h = Hash(key);
            for (unsigned i = 0; i < kProbe; ++i, h = (h + 1) & (kSize - 1))
            {
                Entry& e = t[h];
                if (e.gen != gen || e.key == key)
                {
                    e.key = key;
                    e.gen = gen;
                    e.sz = sz;
                    return;
                }
            }
        }

        void InsertMin(uint32_t key, int32_t sz, Entry* table)
        {
            const uint32_t gen = g_gen;
            unsigned h = Hash(key);
            for (unsigned i = 0; i < kProbe; ++i, h = (h + 1) & (kSize - 1))
            {
                Entry& e = table[h];
                if (e.gen != gen)
                {
                    e.key = key;
                    e.gen = gen;
                    e.sz = sz;
                    return;
                }
                if (e.key == key)
                {
                    if (sz < e.sz)
                        e.sz = sz;
                    return;
                }
            }
        }

        bool Find(uint32_t key, uint32_t gen, int32_t* sz, const Entry* table = nullptr)
        {
            const Entry* t = table ? table : g_table;
            unsigned h = Hash(key);
            for (unsigned i = 0; i < kProbe; ++i, h = (h + 1) & (kSize - 1))
            {
                const Entry& e = t[h];
                if (e.gen == gen && e.key == key)
                {
                    *sz = e.sz;
                    return true;
                }
            }
            return false;
        }

        void RecordOne(int slot, int szSlot)
        {
            const int16_t* sxy = (const int16_t*)(kSxy0 + slot * 4);
            const int32_t sz = *(const int32_t*)(kSz1 + szSlot * 4);
            const float* f = (const float*)(kFloatSxy + slot * 8);
            if (sz <= 0)
                return;
            Insert(Key(f[0], f[1]), sz);
            const uint32_t ik = Key((float)sxy[0], (float)sxy[1]);
            if (ik != Key(f[0], f[1]))
                Insert(ik, sz);
            const uint32_t ck = CoarseKey((int)floorf(f[0] + 0.5f), (int)floorf(f[1] + 0.5f));
            InsertMin(ck, sz, g_inCharacters ? g_coarseChar : g_coarseMin);
            if (!g_inCharacters || sz >= g_minSz)
                Insert(ck, sz, g_coarse);
        }

        // After RTPS: the new point is SXY2 / SZ3 / floats (x2,y2).
        extern "C" void __cdecl DcvrRecordRtps()
        {
            RecordOne(2, 2);
        }

        // After RTPT: three points, SXY0..2 / SZ1..3 / floats 0..2.
        extern "C" void __cdecl DcvrRecordRtpt()
        {
            RecordOne(0, 0);
            RecordOne(1, 1);
            RecordOne(2, 2);
        }

        // Trampolines: the 6 relocated prologue bytes, then a jump back.
        uint8_t* g_rtpsTramp = nullptr;
        uint8_t* g_rtptTramp = nullptr;
        uint8_t* g_charsTramp = nullptr;
        const uintptr_t kDrawCharacters = 0x44F560;

        __declspec(naked) void CharactersHook()
        {
            __asm {
                mov byte ptr [g_inCharacters], 1
                call dword ptr [g_charsTramp]
                mov byte ptr [g_inCharacters], 0
                ret
            }
        }

        __declspec(naked) void RtpsHook()
        {
            __asm {
                call dword ptr [g_rtpsTramp]
                pushad
                call DcvrRecordRtps
                popad
                ret
            }
        }

        __declspec(naked) void RtptHook()
        {
            __asm {
                call dword ptr [g_rtptTramp]
                pushad
                call DcvrRecordRtpt
                popad
                ret
            }
        }

        uint8_t* MakeTrampoline(uintptr_t fn, unsigned len = 6)
        {
            uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!t)
                return nullptr;
            memcpy(t, (const void*)fn, len);
            t[len] = 0xE9;
            *(int32_t*)(t + len + 1) = (int32_t)((fn + len) - ((uintptr_t)t + len + 5));
            return t;
        }

        void JumpTo(uintptr_t at, void* target, unsigned len = 6)
        {
            DWORD old;
            VirtualProtect((void*)at, len, PAGE_EXECUTE_READWRITE, &old);
            uint8_t* p = (uint8_t*)at;
            p[0] = 0xE9;
            *(int32_t*)(p + 1) = (int32_t)((uintptr_t)target - (at + 5));
            for (unsigned i = 5; i < len; ++i)
                p[i] = 0x90;
            VirtualProtect((void*)at, len, old, &old);
        }

        // ---- Exact depth for the object renderers (step 33) ----
        // Characters and objects are drawn by 0x5F1890 (quads) and 0x5F16A0
        // (triangles) from a shared pre-transformed vertex array: 0x5F5E80
        // stores SXY0..2 after each RTPT at 0x6B86C0 + index*4. GOG's caves
        // 0x61FB80 / 0x61FBA0 then write the placeholder SZ 0xCCD into the
        // packet, so the screen-position lookup had to guess (misses flickered,
        // chairs drew over Regina). Here the real SZ is kept per index when the
        // array is filled, and written into the packet by the vertex indices.
        const uintptr_t kStoreSxy = 0x5F5E80;
        const uintptr_t kSharedSxy = 0x6B86C0;
        const uintptr_t kQuadJump = 0x5F1A37;  // jmp 0x61FB80
        const uintptr_t kQuadBack = 0x5F1A3D;
        const uintptr_t kTriJump = 0x5F1800;   // jmp 0x61FBA0
        const uintptr_t kTriBack = 0x5F1806;
        const unsigned kObjMax = 4096;
        int32_t g_objSz[kObjMax];
        uint32_t g_objGen[kObjMax];
        uint8_t* g_storeTramp = nullptr;
        uintptr_t g_quadBack = kQuadBack, g_triBack = kTriBack;
        volatile unsigned g_objReal = 0, g_objMissing = 0;

        extern "C" void __cdecl DcvrRecordShared(uintptr_t dest)
        {
            const uintptr_t idx = (dest - kSharedSxy) / 4;
            if (dest < kSharedSxy || idx + 3 > kObjMax)
                return;
            const int32_t* sz = (const int32_t*)kSz1;
            const uint32_t gen = g_gen;
            for (int k = 0; k < 3; ++k)
            {
                g_objSz[idx + k] = sz[k];
                g_objGen[idx + k] = gen;
            }
        }

        extern "C" void __cdecl DcvrFillPacketSz(const uint16_t* indices, uint8_t* packet, int n)
        {
            const uint32_t gen = g_gen;
            int32_t* out = (int32_t*)(packet + 0x34);
            for (int k = 0; k < n; ++k)
            {
                const unsigned i = indices[k];
                int32_t sz = 0xCCD;
                if (i < kObjMax && (g_objGen[i] == gen || g_objGen[i] == gen - 1) && g_objSz[i] > 0)
                {
                    sz = g_objSz[i];
                    ++g_objReal;
                }
                else
                {
                    ++g_objMissing;
                }
                out[k] = sz;
            }
            if (n == 3)
                out[3] = out[2];
        }

        // 0x5F5E80 entry: `mov eax, [esp+4]` (the destination) -- record, then
        // run the relocated original.
        __declspec(naked) void StoreSxyHook()
        {
            __asm {
                pushad
                push dword ptr [esp + 0x24]
                call DcvrRecordShared
                add esp, 4
                popad
                jmp dword ptr [g_storeTramp]
            }
        }

        // In place of GOG's caves: esi = packet, edi = vertex indices, ax = the
        // word GOG stores; ecx = 0 after, like the cave.
        __declspec(naked) void QuadCave()
        {
            __asm {
                pushad
                push 4
                push esi
                push edi
                call DcvrFillPacketSz
                add esp, 12
                popad
                xor ecx, ecx
                mov word ptr [esi + 0x30], ax
                jmp dword ptr [g_quadBack]
            }
        }

        __declspec(naked) void TriCave()
        {
            __asm {
                pushad
                push 3
                push esi
                push edi
                call DcvrFillPacketSz
                add esp, 12
                popad
                xor ecx, ecx
                mov word ptr [esi + 0x24], ax
                jmp dword ptr [g_triBack]
            }
        }

        // ---- The two per-polygon renderers (step 34) ----
        // 0x5F1330 (triangles, cave 0x61FBC0 from 0x5F15DF) and 0x5F0F60
        // (quads, cave 0x61FBE0 from 0x5F12A4) run RTPT per polygon with
        // lighting calls between, then GOG writes 0xCCD. Their packets (edi)
        // hold the integer screen positions at +0x08, +0x14, +0x20 (, +0x2C),
        // exactly the SXY the RTPT hook recorded with its SZ this frame.
        const uintptr_t kPolyTriJump = 0x5F15DF;   // jmp 0x61FBC0
        const uintptr_t kPolyTriBack = 0x5F15E5;
        const uintptr_t kPolyQuadJump = 0x5F12A4;  // jmp 0x61FBE0
        const uintptr_t kPolyQuadBack = 0x5F12AA;
        uintptr_t g_polyTriBack = kPolyTriBack, g_polyQuadBack = kPolyQuadBack;

        // Vertices off the game's screen have their integer SXY clamped to +-1024
        // (kept since step 36), so many share a key and the lookup returned another
        // vertex's depth: big polygons crossing the screen edge warped, depending on
        // where the player looked (step 58). At this point the GTE's SZ FIFO still
        // holds this polygon's own depths (RTPT, plus RTPS for a quad's 4th vertex;
        // the lighting calls in between leave it alone): triangles SZ1..3, quads
        // SZ0..3. Checked against the key lookup on unclamped vertices first; once
        // they agree (>= 95% of 500), clamped vertices take the FIFO value.
        volatile unsigned g_fifoSamples = 0, g_fifoAgree = 0;
        volatile bool g_fifoTrusted = false;

        extern "C" void __cdecl DcvrFillPacketByXy(uint8_t* packet, int n)
        {
            static const int kXy[4] = {0x08, 0x14, 0x20, 0x2C};
            const uint32_t gen = g_gen;
            int32_t* out = (int32_t*)(packet + 0x34);
            const int32_t* fifo = (const int32_t*)(n == 3 ? 0x686F34 : 0x686F30);
            for (int k = 0; k < n; ++k)
            {
                const int16_t* xy = (const int16_t*)(packet + kXy[k]);
                const bool clamped = xy[0] <= -1024 || xy[0] >= 1023 || xy[1] <= -1024 || xy[1] >= 1023;
                const int32_t fz = fifo[k];
                int32_t sz = 0;
                if (clamped)
                {
                    if (g_fifoTrusted && fz > 0)
                    {
                        sz = fz;
                        ++g_objReal;
                    }
                    else
                    {
                        sz = 0xCCD;  // unknown: the draw-time lookup / median handles it
                        ++g_objMissing;
                    }
                }
                else
                {
                    const uint32_t key = ((uint32_t)(uint16_t)(xy[0] * 16)) | ((uint32_t)(uint16_t)(xy[1] * 16) << 16);
                    if ((Find(key, gen, &sz) || Find(key, gen - 1, &sz)) && sz > 0)
                    {
                        ++g_objReal;
                        if (!g_fifoTrusted)
                        {
                            ++g_fifoSamples;
                            if (abs(fz - sz) <= 1)
                                ++g_fifoAgree;
                            if (g_fifoSamples >= 500)
                            {
                                g_fifoTrusted = g_fifoAgree * 100 >= g_fifoSamples * 95;
                                DCVR_LOG_FIRST(6, "depth: per-polygon GTE depth registers agree with the lookup on %u of %u vertices: %s",
                                    g_fifoAgree, g_fifoSamples,
                                    g_fifoTrusted ? "used for off-screen vertices" : "NOT used");
                                if (!g_fifoTrusted)
                                    g_fifoSamples = g_fifoAgree = 0;  // sample again (logged each time it fails)
                            }
                        }
                    }
                    else
                    {
                        sz = (g_fifoTrusted && fz > 0) ? fz : 0xCCD;
                        if (sz == 0xCCD)
                            ++g_objMissing;
                        else
                            ++g_objReal;
                    }
                }
                out[k] = sz;
            }
            if (n == 3)
                out[3] = out[2];
        }

        // GOG's cave 0x61FBC0: placeholder, then `mov ecx, [esp+0x30]` /
        // `shr ebp, cl`, back to 0x5F15E5.
        __declspec(naked) void PolyTriCave()
        {
            __asm {
                pushad
                push 3
                push edi
                call DcvrFillPacketByXy
                add esp, 8
                popad
                mov ecx, dword ptr [esp + 0x30]
                shr ebp, cl
                jmp dword ptr [g_polyTriBack]
            }
        }

        // GOG's cave 0x61FBE0: placeholder, then `mov ecx, [0x686F48]`, back to
        // 0x5F12AA.
        __declspec(naked) void PolyQuadCave()
        {
            __asm {
                pushad
                push 4
                push edi
                call DcvrFillPacketByXy
                add esp, 8
                popad
                mov ecx, dword ptr ds:[0x686F48]
                jmp dword ptr [g_polyQuadBack]
            }
        }

        void InstallPolyDepth()
        {
            static const uint8_t kTriJmp[5] = {0xE9, 0xDC, 0xE5, 0x02, 0x00};
            static const uint8_t kQuadJmp[5] = {0xE9, 0x37, 0xE9, 0x02, 0x00};
            static const uint8_t kTriCaveTail[6] = {0x8B, 0x4C, 0x24, 0x30, 0xD3, 0xED};
            static const uint8_t kQuadCaveTail[6] = {0x8B, 0x0D, 0x48, 0x6F, 0x68, 0x00};
            if (memcmp((const void*)kPolyTriJump, kTriJmp, 5) != 0 ||
                memcmp((const void*)kPolyQuadJump, kQuadJmp, 5) != 0 ||
                memcmp((const void*)0x61FBD1, kTriCaveTail, 6) != 0 ||
                memcmp((const void*)0x61FBF1, kQuadCaveTail, 6) != 0)
            {
                Log("depth: per-polygon renderer signatures differ; their exact depth not installed");
                return;
            }
            JumpTo(kPolyTriJump, (void*)&PolyTriCave, 5);
            JumpTo(kPolyQuadJump, (void*)&PolyQuadCave, 5);
            Log("depth: exact depth for the per-polygon renderers installed (0x5F1330 / 0x5F0F60 packets by screen "
                "position)");
        }

        void InstallObjectDepth()
        {
            static const uint8_t kStore[10] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x0D, 0x20, 0x6F, 0x68, 0x00};
            static const uint8_t kQuad[5] = {0xE9, 0x44, 0xE1, 0x02, 0x00};
            static const uint8_t kTri[5] = {0xE9, 0x9B, 0xE3, 0x02, 0x00};
            static const uint8_t kQuadCave[5] = {0xB9, 0xCD, 0x0C, 0x00, 0x00};
            if (memcmp((const void*)kStoreSxy, kStore, 10) != 0 || memcmp((const void*)kQuadJump, kQuad, 5) != 0 ||
                memcmp((const void*)kTriJump, kTri, 5) != 0 || memcmp((const void*)0x61FB80, kQuadCave, 5) != 0 ||
                memcmp((const void*)0x61FBA0, kQuadCave, 5) != 0)
            {
                Log("depth: object renderer signatures differ; exact object depth not installed");
                return;
            }
            g_storeTramp = MakeTrampoline(kStoreSxy, 10);
            if (!g_storeTramp)
                return;
            JumpTo(kStoreSxy, (void*)&StoreSxyHook, 10);
            JumpTo(kQuadJump, (void*)&QuadCave, 5);
            JumpTo(kTriJump, (void*)&TriCave, 5);
            Log("depth: exact object depth installed (0x5F5E80 recorded per vertex index; packets from 0x5F1890 / "
                "0x5F16A0 get the real SZ)");
        }
    }

    void DepthRecoverObjectStats(unsigned* real, unsigned* missing)
    {
        *real = g_objReal;
        *missing = g_objMissing;
        g_baseReal += *real;
        g_baseMissing += *missing;
        g_objReal = g_objMissing = 0;
    }

    void DepthRecoverInstall()
    {
        if (g_table || !g_game.knownBuild)
            return;
        // sub esp, 0x10 / push ebx / push ebp / push esi   and   sub esp, 0x14 / ...
        static const uint8_t kRtpsBytes[6] = {0x83, 0xEC, 0x10, 0x53, 0x55, 0x56};
        static const uint8_t kRtptBytes[6] = {0x83, 0xEC, 0x14, 0x53, 0x55, 0x56};
        if (memcmp((const void*)kRtps, kRtpsBytes, 6) != 0 || memcmp((const void*)kRtpt, kRtptBytes, 6) != 0)
        {
            Log("depth: signature mismatch at RTPS/RTPT, depth recovery not installed");
            return;
        }
        g_table = (Entry*)VirtualAlloc(nullptr, kSize * sizeof(Entry), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_coarse = (Entry*)VirtualAlloc(nullptr, kSize * sizeof(Entry), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_coarseMin = (Entry*)VirtualAlloc(nullptr, kSize * sizeof(Entry), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_coarseChar = (Entry*)VirtualAlloc(nullptr, kSize * sizeof(Entry), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_rtpsTramp = MakeTrampoline(kRtps);
        g_rtptTramp = MakeTrampoline(kRtpt);
        if (!g_table || !g_coarse || !g_coarseMin || !g_coarseChar || !g_rtpsTramp || !g_rtptTramp)
        {
            Log("depth: allocation failed, depth recovery not installed");
            g_table = nullptr;
            return;
        }
        JumpTo(kRtps, (void*)&RtpsHook);
        JumpTo(kRtpt, (void*)&RtptHook);
        // push ebp / mov ebp, esp / sub esp, 0x64; no arguments
        static const uint8_t kCharsBytes[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x64};
        if (memcmp((const void*)kDrawCharacters, kCharsBytes, 6) == 0 && (g_charsTramp = MakeTrampoline(kDrawCharacters)) != nullptr)
            JumpTo(kDrawCharacters, (void*)&CharactersHook);
        else
            Log("depth: object loop signature differs; character points not told from scenery");
        InstallObjectDepth();
        InstallPolyDepth();
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
        Log("depth: RTPS 0x%08X and RTPT 0x%08X hooked; depth-less vertices are looked up by screen position",
            (unsigned)kRtps, (unsigned)kRtpt);
    }

    void DepthRecoverFrame()
    {
        if (g_table)
        {
            g_gen = g_gen + 1;
            g_frameTick = GetTickCount();
        }
    }

    bool DepthRecoverLookup(const GteView& v, float sx, float sy, float* rhw)
    {
        if (!g_table || !v.valid || !Fresh())
            return false;
        ++g_lookups;
        const float px = (sx - v.drawOffset) / v.scaleX;
        const float py = (sy - v.drawOffset) / v.scaleY;
        // Exact 1/16 px key first, then its 8 neighbours (GOG's draw floats can
        // round differently from the GTE FIFO floats; step 29 found ~60%).
        const int xi = (int)floorf(px * 16.0f + 0.5f);
        const int yi = (int)floorf(py * 16.0f + 0.5f);
        static const int kOrder[9][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
        for (const auto& o : kOrder)
        {
            const uint32_t key = ((uint32_t)(uint16_t)(xi + o[0])) | ((uint32_t)(uint16_t)(yi + o[1]) << 16);
            int32_t sz = 0;
            if (Find(key, g_gen, &sz) || Find(key, g_gen - 1, &sz) || Find(key, g_gen - 2, &sz))
            {
                ++g_hits;
                *rhw = kRhwNumerator / (float)sz;
                return true;
            }
        }
        return false;
    }

    bool DepthRecoverLookupExact(const GteView& v, float sx, float sy, float* rhw)
    {
        if (!g_table || !v.valid || !Fresh())
            return false;
        const float px = (sx - v.drawOffset) / v.scaleX;
        const float py = (sy - v.drawOffset) / v.scaleY;
        const uint32_t key = Key(px, py);
        int32_t sz = 0;
        if ((Find(key, g_gen, &sz) || Find(key, g_gen - 1, &sz)) && sz > 0)
        {
            *rhw = kRhwNumerator / (float)sz;
            return true;
        }
        return false;
    }

    bool DepthRecoverLookupNear(const GteView& v, float sx, float sy, float* rhw)
    {
        if (!g_table || !g_coarse || !v.valid || !Fresh())
            return false;
        const int cx = (int)floorf((sx - v.drawOffset) / v.scaleX + 0.5f);
        const int cy = (int)floorf((sy - v.drawOffset) / v.scaleY + 0.5f);
        // Every recorded point within the radius; the FARTHEST wins. The shadow
        // lies on the floor under the character, so the character's own
        // points (nearer) must not pull it up (step 20: half the quad jumped
        // onto her legs when each triangle took its nearest point).
        int32_t best = 0;
        for (int dy = -kNearRadius; dy <= kNearRadius; ++dy)
        {
            for (int dx = -kNearRadius; dx <= kNearRadius; ++dx)
            {
                if (dx * dx + dy * dy > kNearRadius * kNearRadius)
                    continue;
                int32_t sz = 0;
                const uint32_t key = CoarseKey(cx + dx, cy + dy);
                if ((Find(key, g_gen, &sz, g_coarse) || Find(key, g_gen - 1, &sz, g_coarse)) && sz > best)
                    best = sz;
            }
        }
        if (best <= 0)
            return false;
        *rhw = kRhwNumerator / (float)best;
        ++g_hits;
        return true;
    }

    bool DepthRecoverObjectSz(const uint16_t* indices, int32_t sz[3])
    {
        const uint32_t gen = g_gen;
        for (int k = 0; k < 3; ++k)
        {
            const unsigned i = indices[k];
            if (i >= kObjMax || (g_objGen[i] != gen && g_objGen[i] != gen - 1) || g_objSz[i] <= 0)
                return false;
            sz[k] = g_objSz[i];
        }
        return true;
    }

    bool DepthRecoverLookupCentre(const GteView& v, float sx, float sy, float* rhw)
    {
        if (!g_table || !g_coarse || !v.valid || !Fresh())
            return false;
        const int cx = (int)floorf((sx - v.drawOffset) / v.scaleX + 0.5f);
        const int cy = (int)floorf((sy - v.drawOffset) / v.scaleY + 0.5f);
        // A billboard is built round its point's integer SXY, so the middle of its
        // box is within a pixel of it (step 77). Nearest offset first.
        static const int kOff[9][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (const auto& o : kOff)
        {
            int32_t sz = 0;
            const uint32_t key = CoarseKey(cx + o[0], cy + o[1]);
            if ((Find(key, g_gen, &sz, g_coarse) || Find(key, g_gen - 1, &sz, g_coarse)) && sz > 0)
            {
                *rhw = kRhwNumerator / (float)sz;
                ++g_hits;
                return true;
            }
        }
        return false;
    }

    bool DepthRecoverLookupNearest(const GteView& v, float sx, float sy, float* rhw)
    {
        if (!g_table || !g_coarseMin || !v.valid || !Fresh())
            return false;
        const int cx = (int)floorf((sx - v.drawOffset) / v.scaleX + 0.5f);
        const int cy = (int)floorf((sy - v.drawOffset) / v.scaleY + 0.5f);
        // The point itself is within a pixel or two; a light on a wall is in front of
        // whatever else shares its pixels, so the nearest wins, from the small radius
        // if it has anything (bursts 2019, 2866: the farthest put it 8 m behind).
        // Scenery first: a light on a wall stays there with her in front of it. Failing
        // that, a character's: the light on her arm (step 79, burst 2828).
        static const int kRadius[2] = {3, kNearRadius};
        for (const int radius : kRadius)
        {
            const Entry* const tables[2] = {g_coarseMin, g_coarseChar};
            for (const Entry* table : tables)
            {
                int32_t best = 0;
                for (int dy = -radius; dy <= radius; ++dy)
                {
                    for (int dx = -radius; dx <= radius; ++dx)
                    {
                        if (dx * dx + dy * dy > radius * radius)
                            continue;
                        const uint32_t key = CoarseKey(cx + dx, cy + dy);
                        int32_t sz = 0;
                        if (Find(key, g_gen, &sz, table) && sz > 0 && (!best || sz < best))
                            best = sz;
                        sz = 0;
                        if (Find(key, g_gen - 1, &sz, table) && sz > 0 && (!best || sz < best))
                            best = sz;
                    }
                }
                if (best > 0)
                {
                    *rhw = kRhwNumerator / (float)best;
                    ++g_hits;
                    return true;
                }
            }
        }
        return false;
    }

    void DepthRecoverSetMinSz(int32_t sz)
    {
        g_minSz = sz;
    }

    bool DepthRecoverLive()
    {
        return g_table && Fresh();
    }

    void DepthRecoverStats(unsigned* lookups, unsigned* hits)
    {
        *lookups = g_lookups;
        *hits = g_hits;
        g_baseLookups += *lookups;
        g_baseHits += *hits;
        g_lookups = g_hits = 0;
    }

    void DepthRecoverTotals(unsigned* lookups, unsigned* hits, unsigned* objReal, unsigned* objMissing)
    {
        *lookups = g_baseLookups + g_lookups;
        *hits = g_baseHits + g_hits;
        *objReal = g_baseReal + g_objReal;
        *objMissing = g_baseMissing + g_objMissing;
    }
}
