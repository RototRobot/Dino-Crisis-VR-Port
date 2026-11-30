#include "creature_model.h"
#include "../common/config.h"
#include "../common/log.h"
#include "mod_files.h"
#include "model_light.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <windows.h>

namespace dcvr
{
    namespace
    {
        // The game raptor's skeleton (FINDINGS 17): parents, and a few rest offsets that tell
        // it from other characters.
        const int kBones = 21, kMaxInstances = 8, kMaxTextures = 8;
        const int kParent[kBones] = {-1, 0, 1, 2, 3, 1, 5, 1, 7, 0, 9, 10, 11, 0, 13, 14, 15, 0, 17, 18, 19};
        const unsigned kMaxVerts = 65535, kMaxIndices = 300000, kMaxBatches = 16, kMaxTex = 4096;
        const DWORD kPoseHoldMs = 200;

        // The file's layout: body.bin's (body_model.cpp), version 3, every joint one game bone.
        struct Joint
        {
            int32_t parent, bone, group;
            float pivot[3], c[3][3], axis[3], curl;
        };
        struct Vertex
        {
            float p[3], n[3], uv[2];
            uint8_t joint[4];
            float weight[4];
        };
        struct Batch
        {
            uint32_t first, count, texture, flags;
        };
        struct Texture
        {
            unsigned w = 0, h = 0;
            std::vector<uint8_t> texels;
            IDirect3DTexture9* tex = nullptr;
        };
        static_assert(sizeof(Joint) == 76 && sizeof(Vertex) == 52 && sizeof(Batch) == 16, "the file's layout");

        bool g_tried = false, g_ok = false, g_texFailed = false;
        std::vector<Joint> g_joints;
        std::vector<Vertex> g_verts;
        std::vector<uint16_t> g_indices;
        std::vector<Batch> g_batches;
        Texture g_textures[kMaxTextures];

        // A build's raptors. As with her body, the next frame's bones are built before this
        // frame's draws end, so the poses apply from the latch.
        struct Instance
        {
            float m[kBones][3][3], t[kBones][3];
        };
        struct Build
        {
            Instance at[kMaxInstances];
            int count;
            float down[3];
            DWORD tick;
        };
        Build g_built = {};
        Build g_pose = {};
        bool g_builtReady = false;
        bool g_buildLive = false;  // between CreatureSetView and CreatureBuildDone: the mod draws this build
        bool g_posedValid = false;
        std::vector<float> g_posed;  // x, y, z per vertex per instance
        std::vector<DWORD> g_colour;

        void Load()
        {
            g_tried = true;
            char path[MAX_PATH], pack[MAX_PATH];
            if (!ModFindIn("enemy", "raptor", "creature.bin", path, sizeof(path), pack, sizeof(pack)))
                return;
            g_config.creatureModelLight = ModPackFloat(pack, "light", g_config.creatureModelLight);
            FILE* f = fopen(path, "rb");
            if (!f)
            {
                Log("creature model: no creature.bin in %s, the game's raptors stay", pack);
                return;
            }
            struct Header
            {
                char magic[4];
                uint32_t version, joints, verts, indices, batches, textures;
            } h;
            bool ok = fread(&h, sizeof(h), 1, f) == 1 && memcmp(h.magic, "DCBM", 4) == 0 && h.version == 3 &&
                      h.joints == (uint32_t)kBones && h.verts && h.verts <= kMaxVerts && h.indices &&
                      h.indices <= kMaxIndices && h.indices % 3 == 0 && h.batches && h.batches <= kMaxBatches &&
                      h.textures && h.textures <= kMaxTextures;
            if (ok)
            {
                g_joints.resize(h.joints);
                g_verts.resize(h.verts);
                g_batches.resize(h.batches);
                g_indices.resize(h.indices);
                ok = fread(g_joints.data(), sizeof(Joint), h.joints, f) == h.joints &&
                     fread(g_verts.data(), sizeof(Vertex), h.verts, f) == h.verts &&
                     fread(g_batches.data(), sizeof(Batch), h.batches, f) == h.batches &&
                     fread(g_indices.data(), 2, h.indices, f) == h.indices;
            }
            for (unsigned i = 0; ok && i < h.textures; ++i)
            {
                uint32_t size[2];
                ok = fread(size, sizeof(size), 1, f) == 1 && size[0] && size[1] && size[0] <= kMaxTex && size[1] <= kMaxTex;
                if (ok)
                {
                    g_textures[i].w = size[0];
                    g_textures[i].h = size[1];
                    g_textures[i].texels.resize((size_t)size[0] * size[1] * 4);
                    ok = fread(g_textures[i].texels.data(), 1, g_textures[i].texels.size(), f) == g_textures[i].texels.size();
                }
            }
            ok = ok && fgetc(f) == EOF;
            fclose(f);
            for (unsigned i = 0; ok && i < h.joints; ++i)
                ok = g_joints[i].bone == (int)i;
            for (unsigned i = 0; ok && i < h.verts; ++i)
                for (int k = 0; k < 4; ++k)
                    ok = ok && g_verts[i].joint[k] < h.joints;
            for (unsigned i = 0; ok && i < h.indices; ++i)
                ok = g_indices[i] < h.verts;
            for (unsigned i = 0; ok && i < h.batches; ++i)
                ok = g_batches[i].first + g_batches[i].count <= h.indices && g_batches[i].texture < h.textures;
            if (!ok)
            {
                Log("creature model: creature.bin is not valid, the game's raptors stay");
                g_joints.clear();
                g_verts.clear();
                g_batches.clear();
                g_indices.clear();
                return;
            }
            g_posed.resize((size_t)h.verts * 3 * kMaxInstances);
            g_colour.resize((size_t)h.verts * kMaxInstances);
            g_ok = true;
            Log("creature model: raptor, %u vertices, %u triangles, %u batches", h.verts, h.indices / 3, h.batches);
        }

        bool IsRaptor(const uint8_t* const* bones, int count)
        {
            if (count != kBones)
                return false;
            for (int i = 0; i < kBones; ++i)
            {
                const uint8_t* up = *(const uint8_t* const*)(bones[i] + 0x38);
                if (kParent[i] >= 0 && up != bones[kParent[i]])
                    return false;
            }
            const int16_t* arm = (const int16_t*)(bones[5] + 0x44);
            const int16_t* tail = (const int16_t*)(bones[13] + 0x44);
            return bones[3][0x42] == 17 && arm[0] == -207 && arm[1] == 10 && arm[2] == 380 && tail[2] == -256;
        }

        // Every latched raptor posed, with its light.
        void PoseAll()
        {
            const float light = g_config.creatureModelLight;
            const size_t n = g_verts.size();
            for (int k = 0; k < g_pose.count; ++k)
            {
                const Instance& in = g_pose.at[k];
                float xm[kBones][3][3], xt[kBones][3];
                for (int b = 0; b < kBones; ++b)
                {
                    const Joint& j = g_joints[b];
                    for (int r = 0; r < 3; ++r)
                    {
                        for (int c = 0; c < 3; ++c)
                            xm[b][r][c] = in.m[b][r][0] * j.c[0][c] + in.m[b][r][1] * j.c[1][c] + in.m[b][r][2] * j.c[2][c];
                        xt[b][r] = in.t[b][r] - xm[b][r][0] * j.pivot[0] - xm[b][r][1] * j.pivot[1] - xm[b][r][2] * j.pivot[2];
                    }
                }
                float* out = &g_posed[(size_t)k * n * 3];
                DWORD* colour = &g_colour[(size_t)k * n];
                for (size_t i = 0; i < n; ++i)
                {
                    const Vertex& v = g_verts[i];
                    float o[3] = {0.0f, 0.0f, 0.0f};
                    for (int w = 0; w < 4 && v.weight[w] > 0.0f; ++w)
                    {
                        const int b = v.joint[w];
                        for (int a = 0; a < 3; ++a)
                            o[a] += (xm[b][a][0] * v.p[0] + xm[b][a][1] * v.p[1] + xm[b][a][2] * v.p[2] + xt[b][a]) * v.weight[w];
                    }
                    memcpy(out + i * 3, o, sizeof(o));
                    const int b = v.joint[0];
                    float nv[3];  // the joint's stretch scales it: ModelShade takes any length
                    for (int a = 0; a < 3; ++a)
                        nv[a] = xm[b][a][0] * v.n[0] + xm[b][a][1] * v.n[1] + xm[b][a][2] * v.n[2];
                    const float shade = ModelShade(nv, g_pose.down, light, g_config.modelLighting);
                    const DWORD grey = (DWORD)(shade * 255.0f);
                    colour[i] = 0xFF000000u | (grey << 16) | (grey << 8) | grey;
                }
            }
            g_posedValid = true;
        }
    }

    bool CreatureModelOn()
    {
        if (!g_config.customModels || !g_config.creatureModel || g_config.vrEyeFrames)
            return false;
        if (!g_tried)
            Load();
        return g_ok && !g_texFailed;
    }

    void CreatureSetView(const int16_t* viewRows)
    {
        g_built.count = 0;
        g_buildLive = true;
        for (int i = 0; i < 3; ++i)
            g_built.down[i] = viewRows[i * 3 + 1] / 4096.0f;
    }

    bool CreatureTake(const void* mesh, const uint8_t* const* bones, int count)
    {
        if (!g_buildLive || !mesh || !CreatureModelOn() || !IsRaptor(bones, count))
            return false;
        if (g_built.count >= kMaxInstances)
            return false;  // the game draws the rest
        Instance& in = g_built.at[g_built.count++];
        for (int b = 0; b < kBones; ++b)
        {
            const int16_t* s = (const int16_t*)bones[b];
            const int32_t* t = (const int32_t*)(bones[b] + 0x14);
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                    in.m[b][i][j] = s[i * 3 + j] / 4096.0f;
                in.t[b][i] = (float)t[i];
            }
        }
        DCVR_LOG_FIRST(1, "creature model: a raptor taken (model %p)", mesh);
        return true;
    }

    void CreatureBuildDone()
    {
        if (!g_buildLive)
            return;
        g_buildLive = false;
        g_built.tick = GetTickCount();
        g_builtReady = true;
    }

    void CreaturePoseLatch()
    {
        if (!g_builtReady)
            return;
        g_pose = g_built;
        g_builtReady = false;
        g_posedValid = false;
    }

    int CreatureCount()
    {
        if (!g_ok || !g_pose.tick || GetTickCount() - g_pose.tick > kPoseHoldMs)
            return 0;
        return g_pose.count;
    }

    int CreatureBatches()
    {
        return (int)g_batches.size();
    }

    bool CreatureBatch(int batch, IDirect3DDevice9* device, std::vector<ModelVertex>& out, IDirect3DTexture9** tex,
                       bool* alphaTest)
    {
        const int count = CreatureCount();
        if (!count || batch < 0 || batch >= (int)g_batches.size())
            return false;
        if (!g_posedValid)
            PoseAll();
        const Batch& b = g_batches[batch];
        Texture& t = g_textures[b.texture];
        if (!t.tex)
        {
            D3DLOCKED_RECT lock;
            if (FAILED(device->CreateTexture(t.w, t.h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t.tex, nullptr)) ||
                FAILED(t.tex->LockRect(0, &lock, nullptr, 0)))
            {
                Log("creature model: no texture, the game's raptors come back");
                if (t.tex)
                    t.tex->Release();
                t.tex = nullptr;
                g_texFailed = true;
                return false;
            }
            for (unsigned y = 0; y < t.h; ++y)
                memcpy((uint8_t*)lock.pBits + (size_t)y * lock.Pitch, t.texels.data() + (size_t)y * t.w * 4, t.w * 4);
            t.tex->UnlockRect(0);
            std::vector<uint8_t>().swap(t.texels);
        }
        out.clear();
        const size_t n = g_verts.size();
        for (int k = 0; k < count; ++k)
        {
            const float* posed = &g_posed[(size_t)k * n * 3];
            const DWORD* colour = &g_colour[(size_t)k * n];
            for (uint32_t i = 0; i + 2 < b.count; i += 3)
            {
                const uint16_t* id = &g_indices[b.first + i];
                for (int c = 0; c < 3; ++c)
                {
                    ModelVertex m;
                    memcpy(m.p, posed + (size_t)id[c] * 3, sizeof(m.p));
                    m.u = g_verts[id[c]].uv[0];
                    m.v = g_verts[id[c]].uv[1];
                    m.colour = colour[id[c]];
                    out.push_back(m);
                }
            }
        }
        *tex = t.tex;
        *alphaTest = (b.flags & 1) != 0;
        return !out.empty();
    }
}
