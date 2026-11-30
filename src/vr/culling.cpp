#include "culling.h"
#include "head_camera.h"
#include "depth_recover.h"
#include "hands.h"
#include "body_model.h"
#include "creature_model.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cstdint>
#include <cstring>

namespace dcvr
{
    namespace
    {
        struct Patch
        {
            uintptr_t addr;
            uint8_t len;
            uint8_t original[7];
            uint8_t replacement[7];
        };

        const uint8_t N = 0x90;

        // A: x<0, x>320, y<0, y>240 skips in each mesh renderer (tools scan, step 16).
#define JL6(a, b0, b1, b2, b3) {a, 6, {0x0F, 0x8C, b0, b1, b2, b3}, {N, N, N, N, N, N}}
#define JG6(a, b0, b1, b2, b3) {a, 6, {0x0F, 0x8F, b0, b1, b2, b3}, {N, N, N, N, N, N}}
#define JG2(a, b0) {a, 2, {0x7F, b0}, {N, N}}
        Patch g_rect[] = {
            JL6(0x5F1040, 0xA2, 0x02, 0, 0), JG6(0x5F1061, 0x81, 0x02, 0, 0),
            JL6(0x5F108D, 0x55, 0x02, 0, 0), JG6(0x5F10AC, 0x36, 0x02, 0, 0),
            JL6(0x5F13E8, 0x20, 0x02, 0, 0), JG6(0x5F1400, 0x08, 0x02, 0, 0),
            JL6(0x5F1422, 0xE2, 0x01, 0, 0), JG6(0x5F143B, 0xC9, 0x01, 0, 0),
            JL6(0x5F1757, 0xF2, 0x00, 0, 0), JG6(0x5F176F, 0xDA, 0x00, 0, 0),
            JL6(0x5F178D, 0xBC, 0x00, 0, 0), JG6(0x5F17AA, 0x9F, 0x00, 0, 0),
            JL6(0x5F195D, 0x3E, 0x01, 0, 0), JG6(0x5F197C, 0x1F, 0x01, 0, 0),
            JL6(0x5F19A0, 0xF7, 0x00, 0, 0), JG6(0x5F19C8, 0xCF, 0x00, 0, 0),
            JL6(0x5F1C9E, 0xCC, 0x00, 0, 0), JG6(0x5F1CB6, 0xB4, 0x00, 0, 0),
            JL6(0x5F1CD2, 0x98, 0x00, 0, 0), JG2(0x5F1CF1, 0x7D),
            JL6(0x5F1EDE, 0xE1, 0x00, 0, 0), JG6(0x5F1EFF, 0xC0, 0x00, 0, 0),
            JL6(0x5F1F23, 0x9C, 0x00, 0, 0), JG2(0x5F1F4B, 0x78),
        };
#undef JL6
#undef JG6
#undef JG2

        // B: room loop. `je skip` on the part's own bit 1, and the parent
        // check's `jne draw` made unconditional.
        Patch g_room[] = {
            {0x44D892, 6, {0x0F, 0x84, 0x3E, 0x05, 0x00, 0x00}, {N, N, N, N, N, N}},
            {0x44D8FD, 2, {0x75, 0x05}, {0xEB, 0x05}},
        };

        // C: GTE screen saturation (step 36). RTPS/RTPT and two other projecting
        // GTE functions clamp SX/SY to -1024..1023 and set FLAG 0x80004000 /
        // 0x80002000; the renderers drop a polygon when FLAG bit 31 is set. From
        // the head/chase camera big near polygons (walls, floor) cross that limit
        // and vanished as the view moved (random flicker). GOG draws from its own
        // unclamped float SXY (0x710680; its NCLIP uses them too), so only bit 31
        // is removed: the saturation bits stay, the clamp stays.
#define SAT(a, b1) {a, 4, {0x00, b1, 0x00, 0x80}, {0x00, b1, 0x00, 0x00}}
        Patch g_sat[] = {
            SAT(0x5F5230, 0x40), SAT(0x5F549B, 0x40), SAT(0x5F570E, 0x40), SAT(0x5F5955, 0x40),
            SAT(0x5F527B, 0x20), SAT(0x5F54E4, 0x20), SAT(0x5F5756, 0x20), SAT(0x5F59A0, 0x20),
        };
#undef SAT

        // D: back faces of semi-transparent room polygons (step 49). The room
        // renderers drop a polygon whose NCLIP (MAC0) is negative; laser walls
        // were only ever seen from one side by the fixed cameras, so from the
        // head/chase camera they vanished from behind. The `jl skip` after NCLIP
        // goes to a cave that keeps the polygon when its PS1 code byte has the
        // semi-transparency bit (0x02): quads 0x5F1DB0 (source +0x27), triangles
        // 0x5F1BD0 (source +0x1F). Opaque back faces are still dropped.
        const uintptr_t kQuadNclipJl = 0x5F1E72, kQuadCont = 0x5F1E78, kQuadSkip = 0x5F1FC9;
        const uintptr_t kTriNclipJl = 0x5F1C6E, kTriCont = 0x5F1C74, kTriSkip = 0x5F1D70;
        uintptr_t g_quadCont = kQuadCont, g_quadSkip = kQuadSkip, g_triCont = kTriCont, g_triSkip = kTriSkip;

        // Step 173 (captures 1650 / 2198: a laser wall turned off, the room left and entered again, its lasers
        // showed): the game hides the off lasers in a room part it then shows (part 5, 44 quads) by having them
        // face away from the room's fixed camera, so its back-face drop hides them -- and the step 49 keep showed
        // them. A see-through back face is now kept only when it faces the fixed camera ([vr]
        // two_sided_fixed_cam, default 1), as the original game would show it. The test is the game's NCLIP on
        // the polygon's first three corners (+0x00, +0x08, +0x10: s16 x y z, the renderers load them so) put
        // through the game's own root camera (its matrix and translation before the head camera replaces them).
        float g_fixR[3][3], g_fixT[3];
        volatile bool g_fixOk = false;
        volatile LONG g_fixDropped = 0;  // back faces the fixed camera drops (for the log)
        int g_fixKeep = 0;               // the cave's answer

        int __cdecl FacesGameCamera(const uint8_t* poly)
        {
            if (!g_fixOk || !g_config.twoSidedFixedCam)
                return 1;
            // The GTE's matrix now (the part's own under the root the head camera set): back to the root's
            // space through that root, then into the game's own camera.
            const int16_t* gr = (const int16_t*)0x686E70;
            const int32_t* gtr = (const int32_t*)0x686E84;
            int16_t rr[9];
            int32_t rt[3];
            const bool over = HeadCameraRootNow(rr, rt);
            float sx[3], sy[3];
            for (int k = 0; k < 3; ++k)
            {
                const int16_t* v = (const int16_t*)(poly + 8 * k);
                float c[3], l[3], p[3];
                for (int i = 0; i < 3; ++i)
                    c[i] = (gr[i * 3] * (float)v[0] + gr[i * 3 + 1] * (float)v[1] + gr[i * 3 + 2] * (float)v[2]) / 4096.0f +
                           (float)gtr[i];
                if (over)
                {
                    const float d[3] = {c[0] - rt[0], c[1] - rt[1], c[2] - rt[2]};
                    for (int i = 0; i < 3; ++i)
                        l[i] = (rr[i] * d[0] + rr[3 + i] * d[1] + rr[6 + i] * d[2]) / 4096.0f;  // R'^T d
                    for (int i = 0; i < 3; ++i)
                        p[i] = g_fixR[i][0] * l[0] + g_fixR[i][1] * l[1] + g_fixR[i][2] * l[2] + g_fixT[i];
                }
                else
                    memcpy(p, c, sizeof(p));
                if (p[2] < 16.0f)
                    return 1;  // behind the fixed camera: it never judged it; kept as before
                sx[k] = p[0] / p[2];
                sy[k] = p[1] / p[2];
            }
            const float nclip = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (nclip >= 0.0f)
                return 1;
            InterlockedIncrement(&g_fixDropped);
            return 0;
        }

        __declspec(naked) void QuadNclipCave()
        {
            __asm {
                cmp dword ptr ds:[0x686F50], 0
                jge keep
                test byte ptr [edi + 0x27], 2
                jz skip
                pushad
                push edi
                call FacesGameCamera
                add esp, 4
                mov dword ptr [g_fixKeep], eax
                popad
                cmp dword ptr [g_fixKeep], 0
                jnz keep
            skip:
                jmp dword ptr [g_quadSkip]
            keep:
                jmp dword ptr [g_quadCont]
            }
        }

        __declspec(naked) void TriNclipCave()
        {
            __asm {
                cmp dword ptr ds:[0x686F50], 0
                jge keep
                test byte ptr [edi + 0x1F], 2
                jz skip
                pushad
                push edi
                call FacesGameCamera
                add esp, 4
                mov dword ptr [g_fixKeep], eax
                popad
                cmp dword ptr [g_fixKeep], 0
                jnz keep
            skip:
                jmp dword ptr [g_triSkip]
            keep:
                jmp dword ptr [g_triCont]
            }
        }

        Patch g_twoSided[2];

        // E: back faces judged from the head (step 76). With the game camera
        // cull_pull_back behind the head, NCLIP answers for the wrong place: a polygon
        // facing the head but not that camera (close furniture, characters, a wall
        // beside the head, the floor when looking up) was dropped, and the reverse
        // kept. Every renderer's NCLIP ends in GOG's float code at 0x623E6A, which
        // stores MAC0; the cave flips the sign when the head and the camera are on
        // opposite sides of the polygon's plane.
        const uintptr_t kNclipStore = 0x623E6A;
        uintptr_t g_nclipCont = 0x623E70;
        volatile float g_nclipHeadZ = 0.0f;  // scene build only; 0 = leave NCLIP alone
        const uintptr_t kFloatSxy = 0x710680, kSz1 = 0x686F34, kOfx = 0x686ED0, kOfy = 0x686ED4, kH = 0x686ED8;

        // After the NCLIP call in 0x5F16A0 / 0x5F1890 (characters, objects): they load
        // SXY from the shared array by index with no RTPT, so the SZ FIFO is stale and
        // holes opened in Regina (step 76's bug; bursts 571, 2987).
        const uintptr_t kNclipRetTri = 0x5F1720, kNclipRetQuad = 0x5F1910;

        // F: the player's own model in first person (step 78). Characters are one
        // skinned mesh: 0x44F560 walks the entity's bones (first at e+0x4C, count
        // e+0x50, next at +0x34, parent at +0x38), transforms each bone's vertices
        // (+0x42 sets of three) into the shared array in that order, draws a bone's
        // rigid mesh (+0x3C) through 0x5F0F00, and at the end draws the polygons through
        // 0x5F1650(e+0x9C's mesh). So a shared index says which bone a polygon hangs
        // from: a polygon of a hidden bone reports a negative MAC0, the renderers' back
        // face. Those call sites go through us to know the player's mesh is being drawn.
        const uintptr_t kCallRigid = 0x44F8CC, kCallSkin = 0x44F8EC;
        const uintptr_t kRigidDraw = 0x5F0F00, kSkinDraw = 0x5F1650;
        // `call SetRotMatrix(bone)` in the same loop: the bone is complete, its vertices
        // not yet transformed. The arms are replaced here (hands.h).
        const uintptr_t kCallBoneLoad = 0x44F744, kSetRotMatrix = 0x5F3FA0;
        const int kMaxBones = 64;
        const int kPlayerBones = 15;
        const unsigned kBodyVerts = 4096;
        const double kHeadRadius = 200.0;  // polygons all this near the head are dropped
        const void* g_bodyMesh = nullptr;
        const void* g_bodyDrawn = nullptr;
        bool g_bodySkin = false;
        uint8_t g_bodyHide[kBodyVerts];
        const void* g_bodyHideRigid[kMaxBones];
        int g_bodyHideRigidCount = 0;
        // Her bones in the game's order, for the replacement models (step 90).
        const uint8_t* g_playerBone[kMaxBones];
        int g_playerBoneCount = 0;
        int g_lastPlayerBone = -1;  // the bone being built, -1 for another character's
        int g_bodyMode = 0;
        int g_playerChestVerts = 0;

        // Every character's skeleton, logged once per model (step 96, for replacing the
        // dinosaurs): the bones loaded since the last skin draw belong to that draw's mesh.
        const uint8_t* g_drawBone[kMaxBones];
        int g_drawBoneCount = 0;
        struct SeenModel
        {
            const void* mesh;
            int bones, verts;
        };
        SeenModel g_seen[128];
        int g_seenCount = 0;

        void LogCharacter(const void* mesh)
        {
            const int n = g_drawBoneCount > kMaxBones ? kMaxBones : g_drawBoneCount;
            g_drawBoneCount = 0;
            if (!mesh || n <= 0)
                return;
            int verts = 0;
            for (int i = 0; i < n; ++i)
                verts += g_drawBone[i][0x42] * 3;
            for (int i = 0; i < g_seenCount; ++i)
                if (g_seen[i].mesh == mesh && g_seen[i].bones == n && g_seen[i].verts == verts)
                    return;
            if (g_seenCount >= (int)(sizeof(g_seen) / sizeof(g_seen[0])))
                return;
            g_seen[g_seenCount++] = {mesh, n, verts};
            Log("character: model %p, %d bones, %d vertices%s", mesh, n, verts, mesh == g_bodyMesh ? " (the player)" : "");
            for (int i = 0; i < n; ++i)
            {
                const uint8_t* b = g_drawBone[i];
                const uint8_t* up = *(const uint8_t* const*)(b + 0x38);
                int parent = -1;
                for (int j = 0; j < n; ++j)
                    if (g_drawBone[j] == up && j != i)
                        parent = j;
                const int16_t* o = (const int16_t*)(b + 0x44);
                Log("character: %p bone %d parent %d verts %d rigid %d offset (%d %d %d)", mesh, i, parent, b[0x42] * 3,
                    *(const void* const*)(b + 0x3C) ? 1 : 0, o[0], o[1], o[2]);
            }
        }

        extern "C" void __cdecl DcvrSkinDraw(const void* mesh)
        {
            bool taken = false;
            __try
            {
                // A raptor drawn by its pack instead (step 98), from the bones loaded for it.
                if (mesh != g_bodyMesh && g_drawBoneCount <= kMaxBones)
                    taken = CreatureTake(mesh, g_drawBone, g_drawBoneCount);
                LogCharacter(mesh);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                g_drawBoneCount = 0;
                taken = false;
            }
            if (taken)
                return;
            BodyGameSoftRestore();
            g_bodySkin = g_bodyMesh && mesh == g_bodyMesh;
            if (g_bodySkin && g_playerBoneCount == kPlayerBones && BodyModelOn())
            {
                BodyPoseDone(g_bodyMode);
                g_bodySkin = false;
                return;
            }
            ((void(__cdecl*)(const void*))kSkinDraw)(mesh);
            g_bodySkin = false;
        }

        volatile bool g_rigidPlayer = false;  // one of her rigid meshes is being drawn

        extern "C" void __cdecl DcvrRigidDraw(const void* mesh, int shift)
        {
            if (g_bodyMesh)
                for (int i = 0; i < g_bodyHideRigidCount; ++i)
                    if (g_bodyHideRigid[i] == mesh)
                        return;
            if (g_bodyMesh && g_lastPlayerBone >= 0 && HandsGunSkip(mesh, g_playerBone[g_lastPlayerBone]))
                return;
            // Her rigid meshes (the gun) are mirrored with her when left-handed (step 100).
            g_rigidPlayer = g_bodyMesh && g_lastPlayerBone >= 0;
            ((void(__cdecl*)(const void*, int))kRigidDraw)(mesh, shift);
            g_rigidPlayer = false;
        }

        extern "C" void __cdecl DcvrBoneLoad(uint8_t* bone)
        {
            if (g_drawBoneCount < kMaxBones)
                g_drawBone[g_drawBoneCount] = bone;
            ++g_drawBoneCount;
            if (g_bodyMesh)
            {
                __try
                {
                    HandsBone(bone);
                    g_lastPlayerBone = -1;
                    for (int i = 0; i < g_playerBoneCount; ++i)
                        if (g_playerBone[i] == bone)
                            g_lastPlayerBone = i;
                    if (g_lastPlayerBone >= 0 && g_playerBoneCount == kPlayerBones)
                        BodyPoseBone(g_lastPlayerBone, bone);
                    // The chest's vertices are transformed between its load and the next bone's.
                    if (g_lastPlayerBone == 0 && g_playerBoneCount == kPlayerBones)
                        BodyGameSoft(bone, g_bodyMesh, g_playerChestVerts);
                    else
                        BodyGameSoftRestore();
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    HandsEndBuild();
                }
            }
            ((void(__cdecl*)(const void*))kSetRotMatrix)(bone);
        }

        Patch g_bodyCalls[3];

        // Which bones show. The chest is the deepest bone with three or more children.
        // Its biggest branch is the hips and legs (burst 2264, log: chest, then upper
        // arm + forearm + hand twice, a lone head, and hips with two legs of three
        // bones; taking the hips for an arm showed the legs and hid an arm). Of the
        // others the two biggest are the arms, the rest the head. An arm's first bone
        // is the upper arm; its hand bone carries the gun as a rigid mesh.
        void ClassifyBody(const uint8_t* e, int mode)
        {
            const uint8_t* bone[kMaxBones];
            int first[kMaxBones], verts[kMaxBones], parent[kMaxBones], size[kMaxBones], depth[kMaxBones], kids[kMaxBones];
            int cls[kMaxBones];  // 0 body or legs, 1 head, 2 forearm or hand
            int count = *(const int32_t*)(e + 0x50);
            count = count > kMaxBones ? kMaxBones : count;
            const uint8_t* b = *(const uint8_t* const*)(e + 0x4C);
            int at = 0, n = 0;
            for (; n < count && b; ++n)
            {
                bone[n] = b;
                first[n] = at;
                verts[n] = b[0x42] * 3;
                at += verts[n];
                b = *(const uint8_t* const*)(b + 0x34);
            }
            for (int i = 0; i < n; ++i)
            {
                parent[i] = -1;
                size[i] = 1;
                depth[i] = 0;
                kids[i] = 0;
                cls[i] = 0;
                const uint8_t* up = *(const uint8_t* const*)(bone[i] + 0x38);
                for (int j = 0; j < n; ++j)
                    if (bone[j] == up && j != i)
                        parent[i] = j;
            }
            for (int i = 0; i < n; ++i)
            {
                if (parent[i] >= 0)
                    ++kids[parent[i]];
                int guard = 0;
                for (int j = parent[i]; j >= 0 && guard < kMaxBones; j = parent[j], ++guard)
                {
                    ++size[j];
                    ++depth[i];
                }
            }
            int chest = -1;
            for (int i = 0; i < n; ++i)
                if (kids[i] >= 3 && (chest < 0 || depth[i] > depth[chest]))
                    chest = i;
            int hips = -1, arm0 = -1, arm1 = -1;
            if (chest >= 0)
            {
                for (int i = 0; i < n; ++i)
                    if (parent[i] == chest && size[i] >= 5 && (hips < 0 || size[i] > size[hips]))
                        hips = i;
                for (int i = 0; i < n; ++i)
                {
                    if (parent[i] != chest || i == hips)
                        continue;
                    if (arm0 < 0 || size[i] > size[arm0])
                    {
                        arm1 = arm0;
                        arm0 = i;
                    }
                    else if (arm1 < 0 || size[i] > size[arm1])
                        arm1 = i;
                }
                for (int i = 0; i < n; ++i)
                {
                    int top = i, guard = 0;
                    while (top >= 0 && parent[top] != chest && guard++ < kMaxBones)
                        top = parent[top];
                    if (top < 0 || parent[top] != chest)
                        continue;
                    if (top == hips)
                        continue;
                    if (top != arm0 && top != arm1)
                        cls[i] = 1;
                    else if (i != top || size[top] == 1)
                        cls[i] = 2;
                }
            }
            memset(g_bodyHide, 0, sizeof(g_bodyHide));
            g_bodyHideRigidCount = 0;
            g_playerBoneCount = n;
            g_playerChestVerts = n > 0 ? verts[0] : 0;
            for (int i = 0; i < n; ++i)
                g_playerBone[i] = bone[i];
            for (int i = 0; i < n; ++i)
            {
                const bool hide = mode == 3 ? false : (mode == 2 ? cls[i] != 2 : cls[i] == 1);
                if (!hide)
                    continue;
                for (int k = first[i]; k < first[i] + verts[i] && k < (int)kBodyVerts; ++k)
                    g_bodyHide[k] = 1;
                const void* rigid = *(const void* const*)(bone[i] + 0x3C);
                if (rigid)
                    g_bodyHideRigid[g_bodyHideRigidCount++] = rigid;
            }
            Log("body: %d bones, %d vertices, chest %d, hips %d, arms %d and %d, mode %d", n, at, chest, hips, arm0, arm1, mode);
            if (arm0 >= 0 && arm1 >= 0)
            {
                // Each arm: its top bone, that bone's child, and the child's.
                const uint8_t* arms[2][3] = {};
                bool whole = true;
                for (int a = 0; a < 2; ++a)
                {
                    int at2 = a ? arm1 : arm0;
                    arms[a][0] = bone[at2];
                    for (int d = 1; d < 3; ++d)
                    {
                        int next = -1;
                        for (int i = 0; i < n; ++i)
                            if (parent[i] == at2)
                                next = i;
                        if (next < 0)
                        {
                            whole = false;
                            break;
                        }
                        at2 = next;
                        arms[a][d] = bone[at2];
                    }
                }
                // The head: the chest's lone child with the most vertices.
                int head = -1;
                for (int i = 0; i < n; ++i)
                    if (parent[i] == chest && size[i] == 1 && (head < 0 || verts[i] > verts[head]))
                        head = i;
                if (whole)
                    HandsSetArms(arms, bone[chest], head >= 0 ? bone[head] : nullptr, hips >= 0 ? bone[hips] : nullptr);
            }
            for (int i = 0; i < n; ++i)
                Log("body: bone %d parent %d verts %d (first %d) branch %d depth %d rigid %d class %d offset (%d %d %d)", i,
                    parent[i], verts[i], first[i], size[i], depth[i], *(const void* const*)(bone[i] + 0x3C) ? 1 : 0, cls[i],
                    ((const int16_t*)(bone[i] + 0x44))[0], ((const int16_t*)(bone[i] + 0x44))[1],
                    ((const int16_t*)(bone[i] + 0x44))[2]);
            if (chest < 0)
                Log("body: no chest bone found: nothing but the part near the head is hidden");
        }

        extern "C" int32_t __cdecl DcvrNclip(int32_t mac0, uintptr_t ret, const uint16_t* indices)
        {
            const double d = g_nclipHeadZ;
            const bool indexed = ret == kNclipRetTri || ret == kNclipRetQuad;
            const bool body = indexed && g_bodySkin;
            // Left-handed, her model mirrored: her polygons wind the other way, so the
            // facing is taken with the normal reversed (step 100).
            const bool mirrored = (body || (!indexed && g_rigidPlayer)) && HandsMirrored();
            const double flip = mirrored ? -1.0 : 1.0;
            if (mirrored)
                mac0 = -mac0;
            if (d <= 0.0)
                return mac0;
            const float* s = (const float*)kFloatSxy;
            int32_t shared[3];
            const int32_t* sz = (const int32_t*)kSz1;
            if (body)
                for (int i = 0; i < 3; ++i)
                    if (indices[i] < kBodyVerts && g_bodyHide[indices[i]])
                        return -1;
            if (indexed)
            {
                if (!DepthRecoverObjectSz(indices, shared))
                    return mac0;
                sz = shared;
            }
            const int32_t h = *(const int32_t*)kH;
            if (h <= 0 || sz[0] <= 0 || sz[1] <= 0 || sz[2] <= 0)
                return mac0;  // behind the camera: the renderer drops it anyway
            const double ox = *(const int32_t*)kOfx, oy = *(const int32_t*)kOfy, ih = 1.0 / h;
            double v[3][3];
            for (int i = 0; i < 3; ++i)
            {
                const double z = sz[i];
                v[i][0] = (s[i * 2] - ox) * z * ih;
                v[i][1] = (s[i * 2 + 1] - oy) * z * ih;
                v[i][2] = z;
            }
            if (body)
            {
                // Inside her own head and hair, whatever bone they hang from.
                bool nearHead = true;
                for (int i = 0; i < 3 && nearHead; ++i)
                {
                    const double dz = v[i][2] - d;
                    nearHead = v[i][0] * v[i][0] + v[i][1] * v[i][1] + dz * dz < kHeadRadius * kHeadRadius;
                }
                if (nearHead)
                    return -1;
            }
            const double a[3] = {v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2]};
            const double b[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]};
            const double n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            const double fromCamera = flip * (n[0] * v[0][0] + n[1] * v[0][1] + n[2] * v[0][2]);
            const double fromHead = fromCamera - flip * n[2] * d;
            if ((fromCamera < 0.0) == (fromHead < 0.0))
                return mac0;
            return mac0 ? -mac0 : (fromCamera < 0.0 ? 1 : -1);
        }

        __declspec(naked) void NclipCave()
        {
            __asm {
                push dword ptr [esp]         // the caller's edi (saved): vertex indices
                push dword ptr [esp + 0x10]  // the return address into the renderer
                push edi
                call DcvrNclip
                add esp, 12
                mov edi, eax
                mov dword ptr ds:[0x686F50], edi
                jmp dword ptr [g_nclipCont]
            }
        }

        Patch g_headFacing[1];

        // G: the view translation read in full (step 86). 0x44FA6B (shadows and other
        // floor objects) and 0x463CE7 add the root's translation shorts (R+0x38..3C) to
        // their own. The head and chase cameras need 32 bits (R+0x14..1C, SetTransHook):
        // far from the game's camera target the z short, which is unsigned, clamps at 0,
        // so those objects moved with the head and landed metres off (bursts 12167,
        // 11008, 11127, on the roof, target 14 m from her).
#define WIDE_X(a, b) {a, 7, {0x0F, 0xBF, b, 0xEC, 0, 0, 0}, {0x8B, b, 0xC8, 0, 0, 0, N}}
#define WIDE_Y(a, b) {a, 7, {0x0F, 0xBF, b, 0xEE, 0, 0, 0}, {0x8B, b, 0xCC, 0, 0, 0, N}}
#define WIDE_Z(a, b) {a, 7, {0x66, 0x8B, b, 0xF0, 0, 0, 0}, {0x8B, b, 0xD0, 0, 0, 0, N}}
        Patch g_wideTrans[] = {
            WIDE_X(0x450059, 0x88), WIDE_Y(0x4500BF, 0x91), WIDE_Z(0x450127, 0x82),
            WIDE_X(0x46427A, 0x91), WIDE_Y(0x46433C, 0x91), WIDE_Z(0x464400, 0x91),
            WIDE_X(0x464839, 0x91), WIDE_Y(0x4648FB, 0x91), WIDE_Z(0x4649BF, 0x91),
        };
#undef WIDE_X
#undef WIDE_Y
#undef WIDE_Z

        void MakeJmpPatch(Patch& p, uintptr_t at, void* target)
        {
            p.addr = at;
            p.len = 6;
            memcpy(p.original, (const void*)at, 6);
            p.replacement[0] = 0xE9;
            *(int32_t*)(p.replacement + 1) = (int32_t)((uintptr_t)target - (at + 5));
            p.replacement[5] = 0x90;
        }

        void MakeCallPatch(Patch& p, uintptr_t at, void* target)
        {
            p.addr = at;
            p.len = 5;
            memcpy(p.original, (const void*)at, 5);
            p.replacement[0] = 0xE8;
            *(int32_t*)(p.replacement + 1) = (int32_t)((uintptr_t)target - (at + 5));
        }

        bool g_rectOff = false;
        bool g_roomAll = false;

        // Applies (or undoes) a set, all or nothing: every site is checked first.
        bool Apply(Patch* set, int count, bool on, const char* name)
        {
            if (!g_game.knownBuild)
            {
                Log("culling: %s not applied, unknown game build", name);
                return false;
            }
            for (int i = 0; i < count; ++i)
            {
                const uint8_t* want = on ? set[i].original : set[i].replacement;
                if (memcmp((const void*)set[i].addr, want, set[i].len) != 0)
                {
                    Log("culling: %s: signature mismatch at 0x%08X, nothing changed", name, (unsigned)set[i].addr);
                    return false;
                }
            }
            for (int i = 0; i < count; ++i)
            {
                DWORD old;
                void* p = (void*)set[i].addr;
                VirtualProtect(p, set[i].len, PAGE_EXECUTE_READWRITE, &old);
                memcpy(p, on ? set[i].replacement : set[i].original, set[i].len);
                VirtualProtect(p, set[i].len, old, &old);
            }
            FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
            Log("culling: %s %s (%d sites)", name, on ? "OFF (patched)" : "restored", count);
            return true;
        }
    }

    void CullingSetGameCamera(const int16_t* rows, const float t[3])
    {
        if (!rows || !t)
        {
            g_fixOk = false;
            return;
        }
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
                g_fixR[i][j] = rows[i * 3 + j] / 4096.0f;
            g_fixT[i] = t[i];
        }
        g_fixOk = true;
        static DWORD s_log = 0;
        const LONG n = InterlockedExchange(&g_fixDropped, 0);
        if (n && GetTickCount() - s_log > 2000)
        {
            s_log = GetTickCount();
            DCVR_LOG_FIRST(40, "culling: %ld see-through back faces left hidden (they face away from the room's camera)", n);
        }
    }

    void CullingSetTwoSidedTransparent(bool on)
    {
        static bool s_on = false, s_built = false;
        if (on == s_on || !g_game.knownBuild)
            return;
        if (!s_built)
        {
            // jl rel32 to the skip targets, as found by the disassembly.
            static const uint8_t kQuadJl[6] = {0x0F, 0x8C, 0x51, 0x01, 0x00, 0x00};
            static const uint8_t kTriJl[6] = {0x0F, 0x8C, 0xFC, 0x00, 0x00, 0x00};
            if (memcmp((const void*)kQuadNclipJl, kQuadJl, 6) != 0 || memcmp((const void*)kTriNclipJl, kTriJl, 6) != 0)
            {
                Log("culling: back-face sites differ, two-sided transparent polygons not available");
                return;
            }
            MakeJmpPatch(g_twoSided[0], kQuadNclipJl, (void*)&QuadNclipCave);
            MakeJmpPatch(g_twoSided[1], kTriNclipJl, (void*)&TriNclipCave);
            s_built = true;
        }
        if (Apply(g_twoSided, 2, on, "back-face drop of semi-transparent room polygons"))
            s_on = on;
    }

    void CullingSetHeadFacing(bool on)
    {
        static bool s_on = false, s_built = false;
        if (on == s_on || !g_game.knownBuild)
            return;
        if (!s_built)
        {
            static const uint8_t kStore[6] = {0x89, 0x3D, 0x50, 0x6F, 0x68, 0x00};
            if (memcmp((const void*)kNclipStore, kStore, 6) != 0)
            {
                Log("culling: NCLIP site differs, head-relative back faces not available");
                return;
            }
            MakeJmpPatch(g_headFacing[0], kNclipStore, (void*)&NclipCave);
            Apply(g_wideTrans, (int)(sizeof(g_wideTrans) / sizeof(g_wideTrans[0])), true, "view translation shorts");
            // call rel32 to 0x5F0F00 and 0x5F1650, as found by the disassembly.
            static const uint8_t kRigid[5] = {0xE8, 0x2F, 0x16, 0x1A, 0x00};
            static const uint8_t kSkin[5] = {0xE8, 0x5F, 0x1D, 0x1A, 0x00};
            static const uint8_t kBoneLoad[5] = {0xE8, 0x57, 0x48, 0x1A, 0x00};
            if (memcmp((const void*)kCallRigid, kRigid, 5) == 0 && memcmp((const void*)kCallSkin, kSkin, 5) == 0 &&
                memcmp((const void*)kCallBoneLoad, kBoneLoad, 5) == 0)
            {
                MakeCallPatch(g_bodyCalls[0], kCallRigid, (void*)&DcvrRigidDraw);
                MakeCallPatch(g_bodyCalls[1], kCallSkin, (void*)&DcvrSkinDraw);
                MakeCallPatch(g_bodyCalls[2], kCallBoneLoad, (void*)&DcvrBoneLoad);
                Apply(g_bodyCalls, 3, true, "object mesh calls (player body filter, tracked arms)");
            }
            else
                Log("culling: object mesh calls differ, player body filter not available");
            s_built = true;
        }
        if (Apply(g_headFacing, 1, on, "back faces judged from the game camera"))
            s_on = on;
    }

    void CullingSetBody(const uint8_t* entity, int mode)
    {
        static int s_mode = 0;
        if (!entity || !mode || !g_bodyCalls[0].addr)
        {
            g_bodyMesh = nullptr;
            return;
        }
        __try
        {
            const void* mesh = *(const void* const*)(entity + 0x9C);
            g_bodyMode = mode;
            if (mesh != g_bodyDrawn || mode != s_mode)
            {
                ClassifyBody(entity, mode);
                g_bodyDrawn = mesh;
                s_mode = mode;
            }
            g_bodyMesh = mesh;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_bodyMesh = nullptr;
        }
    }

    void CullingSetHeadZ(float z)
    {
        g_nclipHeadZ = z;
    }

    void CullingSetRect(bool off)
    {
        if (off != g_rectOff && Apply(g_rect, (int)(sizeof(g_rect) / sizeof(g_rect[0])), off, "screen-rectangle cull"))
        {
            g_rectOff = off;
            Apply(g_sat, (int)(sizeof(g_sat) / sizeof(g_sat[0])), off, "GTE screen-saturation polygon drop");
        }
    }

    void CullingSetRoomParts(bool all)
    {
        if (all != g_roomAll && Apply(g_room, (int)(sizeof(g_room) / sizeof(g_room[0])), all, "room-part visibility"))
            g_roomAll = all;
    }

    bool CullingRectOff()
    {
        return g_rectOff;
    }

    bool CullingRoomPartsAll()
    {
        return g_roomAll;
    }
}
