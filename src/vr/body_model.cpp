#include "body_model.h"
#include "vr_input.h"
#include "../common/config.h"
#include "../common/log.h"
#include "mod_files.h"
#include "model_light.h"
#include "grip_pose.h"
#include "hands.h"
#include "controller_hands.h"
#include "head_camera.h"
#include "vr_session.h"
#include "held_pose.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <windows.h>

namespace dcvr
{
    namespace
    {
        const int kBones = 15, kMaxJoints = 128, kMaxTextures = 16, kHandRight = 3, kHandLeft = 6, kHeadBone = 7;
        const int kGroupHair = 4, kGroupEye = 5;  // eye: step 148 (body_convert --eye-joints)
        const int kForeRight = 2, kForeLeft = 5, kHipsBone = 8;
        const unsigned kMaxVerts = 65535, kMaxIndices = 300000, kMaxBatches = 64, kMaxTex = 4096;
        const DWORD kPoseHoldMs = 200;
        const float kCurlAngle = 1.3f, kCurlOpen = 0.08f, kThumbShare = 0.6f;  // radians at the middle joint
        const float kHeadRadius = 120.0f;  // was 200: it cut a hole in the collar (burst 1420)
        const float kTwistMax = 2.6f;  // radians; past this the wrist's way round is unclear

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
        struct Affine
        {
            float m[3][3], t[3];
        };
        static_assert(sizeof(Joint) == 76 && sizeof(Vertex) == 52 && sizeof(Batch) == 16, "the file's layout");

        bool g_tried = false, g_ok = false, g_texFailed = false;
        std::vector<Joint> g_joints;
        std::vector<Vertex> g_verts;
        std::vector<uint16_t> g_indices;
        std::vector<Batch> g_batches;
        Texture g_textures[kMaxTextures];
        unsigned g_textureCount = 0;
        int g_side[kMaxJoints], g_root[kMaxJoints];  // hand side; the game bone a joint hangs from

        // A build's pose. The next frame's bones are built before this frame's draws
        // end, from a newer head pose than this frame's polygons, so she shifted against
        // the room as the head moved. The pose applies from the latch, as they do.
        struct Pose
        {
            float m[kBones][3][3], t[kBones][3];
            float down[3];
            float rows[3][3], trans[3];  // world to view
            float pull;
            // The game's lights per bone (step 141): light and colour matrices (4096 = 1.0 -> 1.0), and
            // whether the bone had any this build; the ambient colour.
            float lightL[kBones][3][3], lightC[kBones][3][3], amb[3];
            bool lit[kBones];
            bool holding;
            bool gripApplied;  // hands.cpp put the grip's correction into the hand bone already
            int mode;
            DWORD tick;
        };
        Pose g_built = {};
        Pose g_pose = {};
        bool g_builtReady = false;

        // Soft parts (step 93, after the Tomb Raider mod's jiggle spring): a mass on a
        // damped spring per side, in the world so walking, turning and stopping swing it,
        // its lag shown on the vertices by their weight. Damping acts on the motion
        // against the moving target, so steady motion leaves no lag.
        struct Spring
        {
            bool valid = false;
            float pos[3] = {}, vel[3] = {}, target[3] = {};
        };
        const float kSoftLimit = 25.0f;     // game units at amount 1
        const float kSoftReset = 300.0f;    // a target jump this large resets
        bool g_haveSoft = false;
        float g_packSoft = 1.0f;            // the pack's soft, times the setting
        float g_softCentre[2][3];
        std::vector<float> g_softWeight;    // 2 per vertex
        // The glutes (step 104, version 4): two more, their centres on the hips.
        bool g_haveGlute = false;
        float g_packGlute = 1.0f;           // the pack's glute, times the setting
        float g_gluteCentre[2][3];
        std::vector<float> g_gluteWeight;   // 2 per vertex
        Spring g_spring[4];                 // the chest's two, the glutes' two
        float g_softRadius = 0.0f, g_gluteRadius = 0.0f;  // the packs' own, model units

        // Touch (step 137): the hands push the soft parts in, and a grip while touching one holds it.
        // Each part has a second spring, its offset in the world, pulled toward what the hand asks
        // (pushed in by how deep the hand is, or held where the hand took it) and back to none, so a
        // let-go wobbles. The hands: the mean of each hand's vertices (fingers too) last build, in the world.
        struct Touch
        {
            float pos[3] = {}, vel[3] = {};
        };
        Touch g_touch[4];
        const float kHandRadius = 40.0f;   // game units, about the hand's half-thickness
        const float kPushMax = 35.0f;      // how far a part is pushed in at most
        const float kGrabMax = 55.0f;      // how far a held part is pulled at most
        const float kReachMore = 25.0f;    // a grip this far outside still takes hold
        float g_palmWorld[2][3];           // by model side
        bool g_palmValid[2] = {false, false};
        int g_physOfSide[2] = {0, 1};
        bool g_touchTracked = false;
        bool g_touchCtrl = false;          // step 143: the controller hands touch (not first person's)
        volatile bool g_softNear[2] = {false, false};  // by physical hand
        int g_grabPart[2] = {-1, -1};      // by model side: the part held
        float g_grabStart[2][3], g_grabOffset[2][3];
        LARGE_INTEGER g_springLast = {};

        // Hair (step 102): chains of joints from the head (group 4), each a segment, pivot to
        // the next pivot. Each point follows its place in the shape the head gives the chain on
        // a damped spring in the world, stiff at the head and slow at the tip, so the whole tail
        // trails and swings as she moves (step 103: step 102's free chain moved only its ends,
        // fast and flickering on the game's 30 Hz poses); a little gravity, the lengths kept, kept
        // out of spheres on her head and body; each joint then turns from the shape onto its points.
        struct Sphere
        {
            int32_t bone;
            float centre[3], radius;
        };
        struct Chain
        {
            int first = 0, count = 0;  // its joints, in order
            bool valid = false;
            float pos[32][3], vel[32][3], goal[32][3];  // count + 1 points, world
        };
        const int kMaxSpheres = 8, kMaxChains = 4, kMaxChainJoints = 31;
        const float kHairGravity = 10000.0f;   // game units/s^2: about 9.8 m/s^2
        const float kHairRootHz = 5.0f;        // the spring at the head; the tip's is the pack's
        const float kHairMargin = 45.0f;       // the hair's own thickness, off the spheres
        const float kHairReset = 400.0f;       // a jump this large puts it back in shape
        const float kHairClear = 300.0f;       // first person: hair this near the eyes is hidden
        static_assert(sizeof(Sphere) == 20, "the file's layout");
        Sphere g_spheres[kMaxSpheres];
        int g_sphereCount = 0;
        Chain g_chains[kMaxChains];
        int g_chainCount = 0;
        bool g_hairJoint[kMaxJoints];
        // Step 119: each finger joint's finger (0 thumb, 1 index, 2 middle, 3 ring, 4 pinky; 5 = one
        // joint chain standing for the last three, their mean) and its place along it (0..2); -1 none.
        int g_fingerOf[kMaxJoints], g_fingerSeg[kMaxJoints];
        // The grip tool's names and turns for the hands' finger joints (tools/grip_model.py makes the
        // same): "thumb_1" ... on the right, "off_thumb_1" ... on the left (2026-11-09); the bend axis, the
        // direction along the finger, the spread axis.
        char g_gripKey[kMaxJoints][24];
        float g_gripAxis[kMaxJoints][3], g_gripDir[kMaxJoints][3], g_gripSpread[kMaxJoints][3];
        bool g_packGameLights = false;
        const float kSoftWrap = 0.8f;  // Soft under the game's lights (step 142): far sides lifted
        float g_packGameLight = 1.0f;
        float g_hairHz = 1.1f, g_hairDamping = 0.3f, g_hairGravity = 0.2f;
        bool g_hairOn = true;

        std::vector<float> g_posed;      // x, y, z per vertex
        std::vector<DWORD> g_colour;
        std::vector<uint8_t> g_hideVertex;
        bool g_hideBone[kBones];

        float Clamp01(float v)
        {
            return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        }

        void GripFingers();

        void Load()
        {
            g_tried = true;
            char path[MAX_PATH], pack[MAX_PATH];
            if (!ModFind("regina", "body.bin", path, sizeof(path), pack, sizeof(pack)))
                return;
            g_config.bodyModelLight = ModPackFloat(pack, "light", g_config.bodyModelLight);
            // shading = ao (step 141): the pack's textures carry only creases (no baked sun), for the
            // game's own lights; they are its lighting unless the menu says Flat.
            g_packGameLights = ModPackIs(pack, "shading", "ao");
            // Under the game's lights the pack's brightness is game_light (1 = as the game lights it);
            // light stays for the made-up modes.
            g_packGameLight = ModPackFloat(pack, "game_light", 1.0f);
            g_packSoft = ModPackFloat(pack, "soft", 1.0f);
            g_packGlute = ModPackFloat(pack, "glute", 1.0f);
            g_hairOn = ModPackFloat(pack, "hair", 1.0f) > 0.0f;
            const float hz = ModPackFloat(pack, "hair_hz", g_hairHz);
            g_hairHz = hz < 0.3f ? 0.3f : (hz > kHairRootHz ? kHairRootHz : hz);
            g_hairDamping = Clamp01(ModPackFloat(pack, "hair_damping", g_hairDamping));
            g_hairGravity = Clamp01(ModPackFloat(pack, "hair_gravity", g_hairGravity));
            FILE* f = fopen(path, "rb");
            if (!f)
            {
                Log("body model: no body.bin in %s, the game's model stays", pack);
                return;
            }
            struct Header
            {
                char magic[4];
                uint32_t version, joints, verts, indices, batches, textures;
            } h;
            bool ok = fread(&h, sizeof(h), 1, f) == 1 && memcmp(h.magic, "DCBM", 4) == 0 && h.version >= 1 && h.version <= 4 &&
                      h.joints >= kBones && h.joints <= kMaxJoints && h.verts && h.verts <= kMaxVerts && h.indices &&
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
            if (ok && h.version >= 2)
            {
                char magic[4];
                float radius = 0.0f;
                g_softWeight.resize((size_t)h.verts * 2);
                ok = fread(magic, 4, 1, f) == 1 && memcmp(magic, "SOFT", 4) == 0 &&
                     fread(g_softCentre, sizeof(g_softCentre), 1, f) == 1 && fread(&radius, 4, 1, f) == 1 &&
                     fread(g_softWeight.data(), sizeof(float), g_softWeight.size(), f) == g_softWeight.size();
                g_softRadius = radius;
                for (size_t i = 0; ok && i < g_softWeight.size(); ++i)
                    ok = g_softWeight[i] >= 0.0f && g_softWeight[i] <= 1.0f;
                g_haveSoft = ok;
            }
            if (ok && h.version >= 3)
            {
                char magic[4];
                uint32_t spheres = 0;
                ok = fread(magic, 4, 1, f) == 1 && memcmp(magic, "HAIR", 4) == 0 && fread(&spheres, 4, 1, f) == 1 &&
                     spheres <= (uint32_t)kMaxSpheres && fread(g_spheres, sizeof(Sphere), spheres, f) == spheres;
                g_sphereCount = ok ? (int)spheres : 0;
                for (int i = 0; ok && i < g_sphereCount; ++i)
                    ok = g_spheres[i].bone >= 0 && g_spheres[i].bone < kBones && g_spheres[i].radius >= 0.0f;
            }
            if (ok && h.version >= 4)
            {
                char magic[4];
                float radius = 0.0f;
                g_gluteWeight.resize((size_t)h.verts * 2);
                ok = fread(magic, 4, 1, f) == 1 && memcmp(magic, "GLUT", 4) == 0 &&
                     fread(g_gluteCentre, sizeof(g_gluteCentre), 1, f) == 1 && fread(&radius, 4, 1, f) == 1 &&
                     fread(g_gluteWeight.data(), sizeof(float), g_gluteWeight.size(), f) == g_gluteWeight.size();
                g_gluteRadius = radius;
                for (size_t i = 0; ok && i < g_gluteWeight.size(); ++i)
                    ok = g_gluteWeight[i] >= 0.0f && g_gluteWeight[i] <= 1.0f;
                g_haveGlute = ok;
            }
            ok = ok && fgetc(f) == EOF;
            fclose(f);
            for (unsigned i = 0; ok && i < h.joints; ++i)
            {
                const Joint& j = g_joints[i];
                ok = i < (unsigned)kBones ? j.bone == (int)i : (j.bone == -1 && j.parent >= 0 && j.parent < (int)i);
            }
            for (unsigned i = 0; ok && i < h.verts; ++i)
                for (int k = 0; k < 4; ++k)
                    ok = ok && g_verts[i].joint[k] < h.joints;
            for (unsigned i = 0; ok && i < h.indices; ++i)
                ok = g_indices[i] < h.verts;
            for (unsigned i = 0; ok && i < h.batches; ++i)
                ok = g_batches[i].first + g_batches[i].count <= h.indices && g_batches[i].texture < h.textures;
            if (!ok)
            {
                Log("body model: body.bin is not valid, the game's model stays");
                g_joints.clear();
                g_verts.clear();
                g_batches.clear();
                g_indices.clear();
                return;
            }
            g_textureCount = h.textures;
            for (unsigned i = 0; i < h.joints; ++i)
            {
                int r = (int)i;
                while (g_joints[r].bone < 0)
                    r = g_joints[r].parent;
                g_root[i] = r;
                g_side[i] = r == kHandRight ? 1 : (r == kHandLeft ? 0 : -1);
                g_hairJoint[i] = g_joints[i].bone < 0 && g_joints[i].group == kGroupHair;
            }
            // Fingers by their chains: a finger joint on the hand starts one -- the thumb (group 1), the
            // index (2), then the others (3) in the converter's order, middle, ring, pinky.
            {
                int others[2] = {0, 0};
                for (unsigned i = 0; i < h.joints; ++i)
                {
                    g_fingerOf[i] = g_fingerSeg[i] = -1;
                    const Joint& j = g_joints[i];
                    if (j.bone >= 0 || j.group < 1 || j.group > 3 || g_side[i] < 0)
                        continue;
                    const int p = j.parent;
                    if (g_joints[p].bone >= 0)
                    {
                        g_fingerOf[i] = j.group == 1 ? 0 : (j.group == 2 ? 1 : 2 + others[g_side[i]]++);
                        g_fingerSeg[i] = 0;
                    }
                    else if (g_fingerOf[p] >= 0)
                    {
                        g_fingerOf[i] = g_fingerOf[p];
                        g_fingerSeg[i] = g_fingerSeg[p] < 2 ? g_fingerSeg[p] + 1 : 2;
                    }
                }
                for (unsigned i = 0; i < h.joints; ++i)
                    if (g_fingerOf[i] >= 2 && others[g_side[i]] == 1)
                        g_fingerOf[i] = 5;  // one chain for the three
                    else if (g_fingerOf[i] > 4)
                        g_fingerOf[i] = 4;
            }
            GripSetBodyPack(pack);
            HeldSetBodyPack(pack);
            GripFingers();
            // Hair chains: a hair joint whose parent is not hair starts one, the joints after it
            // with each one's parent the one before continue it.
            g_chainCount = 0;
            for (unsigned i = 0; i < h.joints; ++i)
            {
                if (!g_hairJoint[i] || g_hairJoint[g_joints[i].parent] || g_chainCount == kMaxChains)
                    continue;
                Chain& c = g_chains[g_chainCount++];
                c.first = (int)i;
                c.count = 1;
                while (c.count < kMaxChainJoints && i + c.count < h.joints && g_hairJoint[i + c.count] &&
                       g_joints[i + c.count].parent == (int)(i + c.count - 1))
                    ++c.count;
            }
            g_posed.resize((size_t)h.verts * 3);
            g_colour.resize(h.verts);
            g_hideVertex.resize(h.verts);
            g_ok = true;
            Log("body model: %u joints, %u vertices, %u triangles, %u batches, %d hair chains, %d spheres, glutes %s", h.joints,
                h.verts, h.indices / 3, h.batches, g_chainCount, g_sphereCount, g_haveGlute ? "yes" : "no");
        }

        void Mul(const float a[3][3], const float b[3][3], float o[3][3])
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        }

        float Dot(const float a[3], const float b[3])
        {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        }

        bool Norm(float a[3])
        {
            const float l = sqrtf(Dot(a, a));
            if (l < 1e-5f)
                return false;
            a[0] /= l;
            a[1] /= l;
            a[2] /= l;
            return true;
        }

        void Apply(const Affine& x, const float p[3], float o[3])
        {
            for (int i = 0; i < 3; ++i)
                o[i] = x.m[i][0] * p[0] + x.m[i][1] * p[1] + x.m[i][2] * p[2] + x.t[i];
        }

        // The grip tool's finger names and axes (tools/grip_model.py read_body does the same).
        void GripFingers()
        {
            const int n = (int)g_joints.size();
            int seg[kMaxJoints] = {}, other[kMaxJoints], others[2] = {0, 0};
            const char* name[kMaxJoints] = {};
            for (int i = 0; i < n; ++i)
            {
                g_gripKey[i][0] = 0;
                other[i] = -1;
                const Joint& j = g_joints[i];
                if (j.bone >= 0 || j.group < 1 || j.group > 3 || g_side[i] < 0)
                    continue;
                const int p = j.parent;
                if (g_joints[p].bone >= 0)
                {
                    name[i] = j.group == 1 ? "thumb" : (j.group == 2 ? "index" : "other");
                    if (j.group == 3)
                        other[i] = others[g_side[i]]++;
                    seg[i] = 1;
                }
                else if (name[p])
                {
                    name[i] = name[p];
                    other[i] = other[p];
                    seg[i] = seg[p] + 1;
                }
            }
            static const char* const kOthers[3] = {"middle", "ring", "pinky"};
            for (int i = 0; i < n; ++i)
            {
                if (!name[i])
                    continue;
                char finger[16];
                if (other[i] < 0)
                    snprintf(finger, sizeof(finger), "%s", name[i]);
                else if (others[g_side[i]] == 1)
                    snprintf(finger, sizeof(finger), "others");
                else if (other[i] < 3)
                    snprintf(finger, sizeof(finger), "%s", kOthers[other[i]]);
                else
                    snprintf(finger, sizeof(finger), "pinky%d", other[i]);
                snprintf(g_gripKey[i], sizeof(g_gripKey[i]), "%s%s_%d", g_side[i] == 0 ? "off_" : "", finger, seg[i]);
                const Joint& j = g_joints[i];
                float a[3] = {j.axis[0], j.axis[1], j.axis[2]};
                if (!Norm(a))
                {
                    a[0] = 1.0f;
                    a[1] = a[2] = 0.0f;
                }
                int child = -1;
                for (int k = i + 1; k < n && child < 0; ++k)
                    if (g_joints[k].parent == i)
                        child = k;
                const float* from = child >= 0 ? j.pivot : g_joints[j.parent].pivot;
                const float* to = child >= 0 ? g_joints[child].pivot : j.pivot;
                float d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
                float s[3] = {a[1] * d[2] - a[2] * d[1], a[2] * d[0] - a[0] * d[2], a[0] * d[1] - a[1] * d[0]};
                if (!Norm(d) || !Norm(s))
                {
                    // Degenerate: any directions square to the bend axis.
                    const float t[3] = {fabsf(a[2]) < 0.9f ? 0.0f : 1.0f, 0.0f, fabsf(a[2]) < 0.9f ? 1.0f : 0.0f};
                    s[0] = a[1] * t[2] - a[2] * t[1];
                    s[1] = a[2] * t[0] - a[0] * t[2];
                    s[2] = a[0] * t[1] - a[1] * t[0];
                    Norm(s);
                    d[0] = s[1] * a[2] - s[2] * a[1];
                    d[1] = s[2] * a[0] - s[0] * a[2];
                    d[2] = s[0] * a[1] - s[1] * a[0];
                    Norm(d);
                }
                memcpy(g_gripAxis[i], a, sizeof(a));
                memcpy(g_gripDir[i], d, sizeof(d));
                memcpy(g_gripSpread[i], s, sizeof(s));
            }
            char list[512] = "";
            int count = 0;
            for (int i = 0; i < n; ++i)
                if (g_gripKey[i][0] && strlen(list) + strlen(g_gripKey[i]) + 2 < sizeof(list))
                {
                    strcat(list, count++ ? " " : "");
                    strcat(list, g_gripKey[i]);
                }
            Log("body model: %d finger joints for the grip tool: %s", count, list);
        }

        // Rotation about the unit axis.
        void Rotation(const float a[3], float angle, float r[3][3])
        {
            const float c = cosf(angle), s = sinf(angle), t = 1.0f - c;
            r[0][0] = t * a[0] * a[0] + c;
            r[0][1] = t * a[0] * a[1] - s * a[2];
            r[0][2] = t * a[0] * a[2] + s * a[1];
            r[1][0] = t * a[0] * a[1] + s * a[2];
            r[1][1] = t * a[1] * a[1] + c;
            r[1][2] = t * a[1] * a[2] - s * a[0];
            r[2][0] = t * a[0] * a[2] - s * a[1];
            r[2][1] = t * a[1] * a[2] + s * a[0];
            r[2][2] = t * a[2] * a[2] + c;
        }

        // dt seconds in fixed sub-steps, the target moving straight across them; out: the
        // lag shown, eased toward the limit (limit x tanh(lag / limit)). Past the limit the
        // spring stiffens, and the mass is held within three times it. A first step, a dt
        // outside (0, 0.25] or a target jump puts the mass on the target at rest.
        void SpringStep(Spring& s, const float target[3], float dt, float amount, float out[3])
        {
            float jump2 = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
                const float d = target[k] - s.target[k];
                jump2 += d * d;
            }
            if (!s.valid || !(dt > 0.0f && dt <= 0.25f) || jump2 > kSoftReset * kSoftReset || !_finite(s.pos[0] + s.vel[0]))
            {
                for (int k = 0; k < 3; ++k)
                {
                    s.pos[k] = s.target[k] = target[k];
                    s.vel[k] = 0.0f;
                    out[k] = 0.0f;
                }
                s.valid = true;
                return;
            }
            const float limit = kSoftLimit * amount;
            const float hz = g_config.bodySoftHz > 0.2f ? g_config.bodySoftHz : 0.2f;
            const float damping = g_config.bodySoftDamping > 0.0f ? g_config.bodySoftDamping : 0.0f;
            const float omega = 6.2831853f * hz, kSpring = omega * omega, cDamp = 2.0f * damping * omega;
            const float kStiff = 6.0f * kSpring, cStiff = 2.0f * sqrtf(6.0f) * omega;
            int steps = (int)ceilf(dt * 480.0f);
            steps = steps < 1 ? 1 : (steps > 128 ? 128 : steps);
            const float h = dt / steps;
            float vt[3];
            for (int k = 0; k < 3; ++k)
                vt[k] = (target[k] - s.target[k]) / dt;
            for (int i = 1; i <= steps; ++i)
            {
                const float f0 = (float)(i - 1) / steps, f1 = (float)i / steps;
                float t0[3], t1[3], acc[3], lag[3];
                for (int k = 0; k < 3; ++k)
                {
                    t0[k] = s.target[k] + (target[k] - s.target[k]) * f0;
                    t1[k] = s.target[k] + (target[k] - s.target[k]) * f1;
                    acc[k] = kSpring * (t0[k] - s.pos[k]) - cDamp * (s.vel[k] - vt[k]);
                    lag[k] = s.pos[k] - t0[k];
                }
                const float len = sqrtf(Dot(lag, lag));
                if (limit > 0.0f && len > limit)
                {
                    float outV = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        outV += (s.vel[k] - vt[k]) * lag[k] / len;
                    const float push = kStiff * (len - limit) + (outV > 0.0f ? cStiff * outV : 0.0f);
                    for (int k = 0; k < 3; ++k)
                        acc[k] -= push * lag[k] / len;
                }
                float d[3];
                for (int k = 0; k < 3; ++k)
                {
                    s.vel[k] += acc[k] * h;
                    s.pos[k] += s.vel[k] * h;
                    d[k] = s.pos[k] - t1[k];
                }
                const float dl = sqrtf(Dot(d, d));
                if (dl > 3.0f * limit && dl > 0.0f)
                {
                    float outV = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        outV += (s.vel[k] - vt[k]) * d[k] / dl;
                    for (int k = 0; k < 3; ++k)
                    {
                        s.pos[k] = t1[k] + d[k] * (3.0f * limit / dl);
                        if (outV > 0.0f)
                            s.vel[k] -= outV * d[k] / dl;
                    }
                }
            }
            float lag[3];
            for (int k = 0; k < 3; ++k)
            {
                s.target[k] = target[k];
                lag[k] = s.pos[k] - target[k];
            }
            const float len = sqrtf(Dot(lag, lag));
            const float scale = len > 1e-6f && limit > 0.0f ? limit * tanhf(len / limit) / len : 0.0f;
            for (int k = 0; k < 3; ++k)
                out[k] = lag[k] * scale;
        }

        // The pose's view to the world and back (its rows are a rotation).
        void ToWorld(const float v[3], float w[3])
        {
            const float rel[3] = {v[0] - g_pose.trans[0], v[1] - g_pose.trans[1], v[2] - g_pose.trans[2]};
            for (int a = 0; a < 3; ++a)
                w[a] = g_pose.rows[0][a] * rel[0] + g_pose.rows[1][a] * rel[1] + g_pose.rows[2][a] * rel[2];
        }

        void ToView(const float w[3], float v[3], bool point)
        {
            for (int a = 0; a < 3; ++a)
                v[a] = g_pose.rows[a][0] * w[0] + g_pose.rows[a][1] * w[1] + g_pose.rows[a][2] * w[2] +
                       (point ? g_pose.trans[a] : 0.0f);
        }

        // Look-at (step 146): idle in play, her head turns toward the headset (in her view space the head
        // space's origin, z = pull). The head bone's own axes: x her right, y down, z forward. Turned about the
        // bone's origin (the neck), within 55 degrees aside and 20 down / 25 up; not when the headset is behind
        // her (over 110 degrees); eased in and out over about a third of a second.
        float g_lookAmount = 0.0f;  // how far into the look the head is (0..1), for the eyes

        void LookAtHead(float m[3][3])
        {
            static float s_yaw = 0.0f, s_pitch = 0.0f, s_amount = 0.0f;
            static LARGE_INTEGER s_last = {};
            static bool s_logged = false;
            LARGE_INTEGER now, freq;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&freq);
            float dt = s_last.QuadPart ? (float)(now.QuadPart - s_last.QuadPart) / (float)freq.QuadPart : 0.0f;
            dt = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
            s_last = now;
            const float kDeg = 3.14159265f / 180.0f, kEyeAbove = 110.0f;
            // Mode 3: third person and the fixed cameras (1 / 2 are first person; step 147: was "== 0", never true).
            bool want = g_config.lookAt && g_pose.mode == 3 &&
                        HeadCameraIdleMs() >= (unsigned)(g_config.lookAtDelay * 1000.0f);
            float yaw = 0.0f, pitch = 0.0f;
            if (want)
            {
                const float* t = g_pose.t[kHeadBone];
                const float d[3] = {-(t[0] - m[0][1] * kEyeAbove), -(t[1] - m[1][1] * kEyeAbove),
                                    g_pose.pull - (t[2] - m[2][1] * kEyeAbove)};
                const float l[3] = {m[0][0] * d[0] + m[1][0] * d[1] + m[2][0] * d[2],
                                    m[0][1] * d[0] + m[1][1] * d[1] + m[2][1] * d[2],
                                    m[0][2] * d[0] + m[1][2] * d[1] + m[2][2] * d[2]};
                yaw = atan2f(l[0], l[2]);
                pitch = atan2f(-l[1], sqrtf(l[0] * l[0] + l[2] * l[2]));
                if (!_finite(yaw + pitch) || fabsf(yaw) > 110.0f * kDeg)
                    want = false;
                yaw = yaw > 55.0f * kDeg ? 55.0f * kDeg : (yaw < -55.0f * kDeg ? -55.0f * kDeg : yaw);
                pitch = pitch > 25.0f * kDeg ? 25.0f * kDeg : (pitch < -20.0f * kDeg ? -20.0f * kDeg : pitch);
            }
            const float k = 1.0f - expf(-dt / 0.35f);
            s_amount += ((want ? 1.0f : 0.0f) - s_amount) * k;
            if (want)
            {
                s_yaw += (yaw - s_yaw) * k;
                s_pitch += (pitch - s_pitch) * k;
            }
            if (want && !s_logged)
            {
                s_logged = true;
                Log("look-at: idle %u ms, she turns to the headset (yaw %.0f, pitch %.0f degrees)", HeadCameraIdleMs(),
                    yaw / kDeg, pitch / kDeg);
            }
            g_lookAmount = s_amount;
            if (s_amount < 0.001f)
                return;
            // In the head's axes: pitch (forward toward up, -y) then yaw (forward toward her right, +x).
            const float cy = cosf(s_yaw * s_amount), sy = sinf(s_yaw * s_amount);
            const float cp = cosf(s_pitch * s_amount), sp = sinf(s_pitch * s_amount);
            const float ry[3][3] = {{cy, 0.0f, sy}, {0.0f, 1.0f, 0.0f}, {-sy, 0.0f, cy}};
            const float rp[3][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, cp, -sp}, {0.0f, sp, cp}};
            float r[3][3], o[3][3];
            Mul(ry, rp, r);
            Mul(m, r, o);
            memcpy(m, o, sizeof(o));
        }

        // Eyes (step 148): an eye joint is its head's shape turned about the eyeball's centre (pivot, rest space)
        // toward the headset, from that centre, in the head's rest axes (x right, y down, z forward), as far as the
        // head's look has come in: 30 degrees aside, 25 down, 20 up at most; none past 80 degrees round.
        void EyeJoint(const Affine& head, const float c[3], Affine& out)
        {
            out = head;
            const float amt = g_lookAmount, kDeg = 3.14159265f / 180.0f;
            if (amt < 0.001f || g_pose.mode != 3)
                return;
            float e[3];
            Apply(head, c, e);
            const float d[3] = {-e[0], -e[1], g_pose.pull - e[2]};
            const float l[3] = {head.m[0][0] * d[0] + head.m[1][0] * d[1] + head.m[2][0] * d[2],
                                head.m[0][1] * d[0] + head.m[1][1] * d[1] + head.m[2][1] * d[2],
                                head.m[0][2] * d[0] + head.m[1][2] * d[1] + head.m[2][2] * d[2]};
            float yaw = atan2f(l[0], l[2]), pitch = atan2f(-l[1], sqrtf(l[0] * l[0] + l[2] * l[2]));
            if (!_finite(yaw + pitch) || fabsf(yaw) > 80.0f * kDeg)
                return;
            yaw = (yaw > 30.0f * kDeg ? 30.0f * kDeg : (yaw < -30.0f * kDeg ? -30.0f * kDeg : yaw)) * amt;
            pitch = (pitch > 20.0f * kDeg ? 20.0f * kDeg : (pitch < -25.0f * kDeg ? -25.0f * kDeg : pitch)) * amt;
            const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
            const float ry[3][3] = {{cy, 0.0f, sy}, {0.0f, 1.0f, 0.0f}, {-sy, 0.0f, cy}};
            const float rp[3][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, cp, -sp}, {0.0f, sp, cp}};
            float r[3][3];
            Mul(ry, rp, r);
            Mul(head.m, r, out.m);
            float rc[3];
            for (int a = 0; a < 3; ++a)
                rc[a] = c[a] - (r[a][0] * c[0] + r[a][1] * c[1] + r[a][2] * c[2]);
            for (int a = 0; a < 3; ++a)
                out.t[a] = head.m[a][0] * rc[0] + head.m[a][1] * rc[1] + head.m[a][2] * rc[2] + head.t[a];
        }

        // Touch (step 137): the part's surface lies about 0.55 of its radius in front of its centre
        // (body_convert puts the centre that far inside the front-most point).
        float SurfaceOf(int s)
        {
            return 0.55f * (s < 2 ? g_softRadius : g_gluteRadius);
        }

        void TouchStep(int s, const float anchor[3], float dt)
        {
            Touch& t = g_touch[s];
            const float surface = SurfaceOf(s);
            const bool on = g_config.bodySoftTouch && (g_touchTracked || g_touchCtrl) && surface > 1.0f;
            float want[3] = {0.0f, 0.0f, 0.0f};
            for (int h = 0; h < 2 && on; ++h)
            {
                if (!g_palmValid[h])
                    continue;
                const float* p = g_palmWorld[h];
                if (g_grabPart[h] == s)
                {
                    for (int a = 0; a < 3; ++a)
                        want[a] += g_grabOffset[h][a] + p[a] - g_grabStart[h][a];
                    continue;
                }
                const float d[3] = {anchor[0] + t.pos[0] - p[0], anchor[1] + t.pos[1] - p[1], anchor[2] + t.pos[2] - p[2]};
                const float len = sqrtf(Dot(d, d)), reach = surface + kHandRadius;
                if (len < reach && len > 1e-3f)
                {
                    const float pen = reach - len < kPushMax ? reach - len : kPushMax;
                    for (int a = 0; a < 3; ++a)
                        want[a] += d[a] / len * pen;
                }
            }
            const float wl = sqrtf(Dot(want, want));
            if (wl > kGrabMax)
                for (int a = 0; a < 3; ++a)
                    want[a] *= kGrabMax / wl;
            if (!(dt > 0.0f && dt <= 0.25f) || !_finite(t.pos[0] + t.vel[0]))
            {
                for (int a = 0; a < 3; ++a)
                {
                    t.pos[a] = on ? want[a] : 0.0f;
                    t.vel[a] = 0.0f;
                }
                return;
            }
            // Quick enough to follow a hand, loose enough to wobble when let go.
            const float omega = 6.2831853f * 4.0f, k = omega * omega, c = 2.0f * 0.3f * omega;
            int steps = (int)ceilf(dt * 480.0f);
            steps = steps < 1 ? 1 : (steps > 128 ? 128 : steps);
            const float hstep = dt / steps;
            for (int i = 0; i < steps; ++i)
                for (int a = 0; a < 3; ++a)
                {
                    t.vel[a] += (k * (want[a] - t.pos[a]) - c * t.vel[a]) * hstep;
                    t.pos[a] += t.vel[a] * hstep;
                }
            const float pl = sqrtf(Dot(t.pos, t.pos));
            if (pl > 1.3f * kGrabMax)
                for (int a = 0; a < 3; ++a)
                    t.pos[a] *= 1.3f * kGrabMax / pl;
        }

        // After the parts: which hands are near one (for the controls) and the grabs held or let go.
        void TouchFinish()
        {
            bool nearHand[2] = {false, false};
            const bool on = (g_touchTracked || g_touchCtrl) && g_config.bodySoftTouch;
            for (int h = 0; h < 2; ++h)
            {
                const int phys = g_physOfSide[h];
                const bool held = on && VrInputBodyGrab(phys);
                int best = -1;
                float bestGap = kReachMore;
                for (int s = 0; s < 4 && g_palmValid[h] && on; ++s)
                {
                    if (!g_spring[s].valid || SurfaceOf(s) <= 1.0f)
                        continue;
                    float d[3];
                    for (int a = 0; a < 3; ++a)
                        d[a] = g_spring[s].target[a] + g_touch[s].pos[a] - g_palmWorld[h][a];
                    const float gap = sqrtf(Dot(d, d)) - SurfaceOf(s) - kHandRadius;
                    if (gap < bestGap)
                    {
                        bestGap = gap;
                        best = s;
                    }
                }
                nearHand[phys] = best >= 0;
                if (held && g_grabPart[h] < 0 && best >= 0)
                {
                    g_grabPart[h] = best;
                    for (int a = 0; a < 3; ++a)
                    {
                        g_grabStart[h][a] = g_palmWorld[h][a];
                        g_grabOffset[h][a] = g_touch[best].pos[a];
                    }
                    Log("soft body: %s hand holds part %d", h ? "right" : "left", best);
                }
                else if (!held && g_grabPart[h] >= 0)
                    g_grabPart[h] = -1;
            }
            g_softNear[0] = nearHand[0];
            g_softNear[1] = nearHand[1];
        }

        // The shortest turn taking direction a onto b; none when they are opposite.
        void Between(float a[3], float b[3], float r[3][3])
        {
            memset(r, 0, sizeof(float) * 9);
            r[0][0] = r[1][1] = r[2][2] = 1.0f;
            if (!Norm(a) || !Norm(b))
                return;
            const float v[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            const float c = Dot(a, b);
            if (c < -0.999f)
                return;
            const float k = 1.0f / (1.0f + c);
            r[0][0] = v[0] * v[0] * k + c;
            r[0][1] = v[0] * v[1] * k - v[2];
            r[0][2] = v[0] * v[2] * k + v[1];
            r[1][0] = v[1] * v[0] * k + v[2];
            r[1][1] = v[1] * v[1] * k + c;
            r[1][2] = v[1] * v[2] * k - v[0];
            r[2][0] = v[2] * v[0] * k - v[1];
            r[2][1] = v[2] * v[1] * k + v[0];
            r[2][2] = v[2] * v[2] * k + c;
        }

        // dt seconds of the hair; x: the joints, the hair's as their parents' (its shape), turned
        // here onto the points. A first step, a dt outside (0, 0.25] or a jump puts it in shape.
        void HairStep(Affine* x, float dt)
        {
            float centre[kMaxSpheres][3];
            for (int s = 0; s < g_sphereCount; ++s)
            {
                float v[3];
                Apply(x[g_spheres[s].bone], g_spheres[s].centre, v);
                ToWorld(v, centre[s]);
            }
            const float down[3] = {0.0f, 1.0f, 0.0f};  // the world's y is down
            for (int c = 0; c < g_chainCount; ++c)
            {
                Chain& ch = g_chains[c];
                const Affine& root = x[g_joints[ch.first].parent];
                const int n = ch.count;
                float goal[kMaxChainJoints + 1][3], len[kMaxChainJoints];
                for (int k = 0; k <= n; ++k)
                {
                    const Joint& j = g_joints[ch.first + (k < n ? k : n - 1)];
                    float p[3] = {j.pivot[0], j.pivot[1], j.pivot[2]}, v[3];
                    if (k == n)
                        for (int a = 0; a < 3; ++a)
                            p[a] += j.axis[a];
                    Apply(root, p, v);
                    ToWorld(v, goal[k]);
                    if (k < n)
                        len[k] = sqrtf(Dot(j.axis, j.axis));
                }
                float jump[3] = {goal[0][0] - ch.goal[0][0], goal[0][1] - ch.goal[0][1], goal[0][2] - ch.goal[0][2]};
                if (!ch.valid || !(dt > 0.0f && dt <= 0.25f) || Dot(jump, jump) > kHairReset * kHairReset ||
                    !_finite(ch.pos[n][0] + ch.pos[n][1] + ch.pos[n][2]))
                {
                    memcpy(ch.pos, goal, sizeof(float) * 3 * (n + 1));
                    memset(ch.vel, 0, sizeof(float) * 3 * (n + 1));
                    memcpy(ch.goal, goal, sizeof(float) * 3 * (n + 1));
                    ch.valid = true;
                    continue;  // in shape: the joints stay as they are
                }
                int steps = (int)ceilf(dt * 240.0f);
                steps = steps < 1 ? 1 : (steps > 60 ? 60 : steps);
                const float h = dt / steps;
                // Each point's spring: from the root's rate down to the tip's, evenly by ratio.
                float kSpring[kMaxChainJoints + 1], cDamp[kMaxChainJoints + 1];
                for (int k = 1; k <= n; ++k)
                {
                    const float omega = 6.2831853f * kHairRootHz * powf(g_hairHz / kHairRootHz, (float)k / n);
                    kSpring[k] = omega * omega;
                    cDamp[k] = 2.0f * g_hairDamping * omega;
                }
                for (int i = 1; i <= steps; ++i)
                {
                    const float f = (float)i / steps;
                    float g[kMaxChainJoints + 1][3];
                    for (int k = 0; k <= n; ++k)
                        for (int a = 0; a < 3; ++a)
                            g[k][a] = ch.goal[k][a] + (goal[k][a] - ch.goal[k][a]) * f;
                    memcpy(ch.pos[0], g[0], sizeof(g[0]));
                    for (int k = 1; k <= n; ++k)
                        for (int a = 0; a < 3; ++a)
                        {
                            // Damped against its motion in the room: moving, the tail trails.
                            const float acc = kSpring[k] * (g[k][a] - ch.pos[k][a]) - cDamp[k] * ch.vel[k][a] +
                                              down[a] * kHairGravity * g_hairGravity;
                            ch.vel[k][a] += acc * h;
                            ch.pos[k][a] += ch.vel[k][a] * h;
                        }
                    // Each segment its length from the one above, then out of the spheres.
                    for (int k = 1; k <= n; ++k)
                    {
                        float d[3] = {ch.pos[k][0] - ch.pos[k - 1][0], ch.pos[k][1] - ch.pos[k - 1][1],
                                      ch.pos[k][2] - ch.pos[k - 1][2]};
                        const float l = sqrtf(Dot(d, d));
                        if (l > 1e-3f)
                            for (int a = 0; a < 3; ++a)
                                ch.pos[k][a] = ch.pos[k - 1][a] + d[a] * (len[k - 1] / l);
                        for (int s = 0; s < g_sphereCount; ++s)
                        {
                            float e[3] = {ch.pos[k][0] - centre[s][0], ch.pos[k][1] - centre[s][1],
                                          ch.pos[k][2] - centre[s][2]};
                            const float r = g_spheres[s].radius + kHairMargin, el = sqrtf(Dot(e, e));
                            if (el < r && el > 1e-3f)
                                for (int a = 0; a < 3; ++a)
                                    ch.pos[k][a] = centre[s][a] + e[a] * (r / el);
                        }
                    }
                }
                memcpy(ch.goal, goal, sizeof(float) * 3 * (n + 1));
                // Each joint: its segment in the shape turned onto its points.
                for (int k = 0; k < n; ++k)
                {
                    Affine& xj = x[ch.first + k];
                    const Joint& j = g_joints[ch.first + k];
                    float shape[3], world[3], sim[3], r[3][3], at[3];
                    for (int a = 0; a < 3; ++a)
                    {
                        shape[a] = root.m[a][0] * j.axis[0] + root.m[a][1] * j.axis[1] + root.m[a][2] * j.axis[2];
                        world[a] = ch.pos[k + 1][a] - ch.pos[k][a];
                    }
                    ToView(world, sim, false);
                    Between(shape, sim, r);
                    Mul(r, root.m, xj.m);
                    ToView(ch.pos[k], at, true);
                    for (int a = 0; a < 3; ++a)
                        xj.t[a] = at[a] - xj.m[a][0] * j.pivot[0] - xj.m[a][1] * j.pivot[1] - xj.m[a][2] * j.pivot[2];
                }
            }
        }
    }

    bool BodyModelOn()
    {
        if (!g_config.customModels || !g_config.bodyModel || g_config.vrEyeFrames)
            return false;
        if (!g_tried)
            Load();
        return g_ok && !g_texFailed;
    }

    void BodySetView(const int16_t* viewRows, const int32_t* trans, float pull)
    {
        g_built.pull = pull;
        for (int i = 0; i < 3; ++i)
        {
            g_built.down[i] = viewRows[i * 3 + 1] / 4096.0f;
            g_built.trans[i] = (float)trans[i];
            for (int j = 0; j < 3; ++j)
                g_built.rows[i][j] = viewRows[i * 3 + j] / 4096.0f;
        }
    }

    namespace
    {
        void LightLog(int index, const uint8_t* bone);  // below (step 136)
    }

    void BodyPoseBone(int index, const uint8_t* bone)
    {
        if (index < 0 || index >= kBones)
            return;
        const int16_t* s = (const int16_t*)bone;
        const int32_t* t = (const int32_t*)(bone + 0x14);
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
                g_built.m[index][i][j] = s[i * 3 + j] / 4096.0f;
            g_built.t[index][i] = (float)t[i];
        }
        LightLog(index, bone);
        {
            // The lights the game loads for this part (0x44F64A SetLightMatrix(part + 0x6C), 0x44F65C
            // SetColorMatrix(part + 0x8C)), in the view; ambient: GTE back colour (0x686EA4..).
            const int16_t* L = (const int16_t*)(bone + 0x6C);
            const int16_t* C = (const int16_t*)(bone + 0x8C);
            bool any = false;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    g_built.lightL[index][i][j] = L[i * 3 + j] / 4096.0f;
                    g_built.lightC[index][i][j] = C[i * 3 + j] / 4096.0f;
                    any = any || L[i * 3 + j] != 0;
                }
            // The first frame in a room carries a default light row and no colours.
            g_built.lit[index] = any && (C[0] | C[3] | C[6]) != 0;
            const int32_t* amb = (const int32_t*)0x686EA4;
            for (int c = 0; c < 3; ++c)
                g_built.amb[c] = amb[c] / 4096.0f;
        }
        if (index == kHandRight)
        {
            g_built.holding = *(const void* const*)(bone + 0x3C) != nullptr;
            g_built.gripApplied = HandsGripApplied(bone);
        }
    }

    namespace
    {
        // Held sway (step 158): while god hands hold her, each leg (and, gentler, each arm) swings as a pendulum
        // from its hip / shoulder, driven by how her held position speeds up and slows down. Worked in the room's
        // metres (her size in the room: a diorama doll swings fast and light), as two angles per limb (the tip's
        // lean along world x and z); the whole limb is turned about its top joint, so the bones below follow.
        volatile bool g_heldNow = false;
        float g_heldAccel[3];  // world units / s^2, scene thread
        volatile int g_gripType = -1;              // step 166: kGrip*, -1 none (scene thread)
        volatile int g_gripPhys = 1;               // step 167: the physical hand holding her (0 left: mirrored)
        bool g_ragdollNow = false;                 // step 168: the rag doll poses her this build
        float g_gripPalm[3], g_gripNormal[3];      // step 166: the holding palm and its normal (recentred room)
        bool g_armFloppy[2], g_armRaised[2];      // this build: arm (0 her right, bone 1; 1 left, bone 4)
        struct Swing
        {
            float a[2], v[2];  // lean (radians) along world x, z, and its rate
        };
        Swing g_swing[4];  // legs 9, 12; arms 1, 4
        DWORD g_swingTick = 0;

        void SwingLimbs(Pose& p)
        {
            // Step 160 (user: "way more subtle", a fixed amount, not the soft-body slider): a quarter of step 158's
            // drive, 20 degrees at most, settling sooner. god_sway is only 0 off / 1 on now.
            const float amount = g_config.godSway > 0.0f ? 0.25f : 0.0f;
            const DWORD now = GetTickCount();
            float dt = g_swingTick ? (now - g_swingTick) / 1000.0f : 0.0f;
            g_swingTick = now;
            if (amount <= 0.0f || p.mode != 3 || g_ragdollNow)
            {
                memset(g_swing, 0, sizeof(g_swing));
                return;
            }
            dt = dt > 0.1f ? 0.1f : dt;
            const float upm = VrUnitsPerMetre() > 1.0f ? VrUnitsPerMetre() : 1000.0f;
            static const int kTop[4] = {9, 12, 1, 4}, kCount[4] = {3, 3, 3, 3};
            static const float kLen[4] = {850.0f, 850.0f, 650.0f, 650.0f};  // game units, top joint to tip
            static const float kShare[4] = {1.0f, 1.0f, 0.5f, 0.5f};          // arms swing half as much
            static const float kTune[4] = {1.0f, 1.07f, 0.95f, 1.03f};        // each a little apart
            const bool held = g_heldNow;
            bool any = false;
            for (int l = 0; l < 4; ++l)
            {
                Swing& s = g_swing[l];
                if (l >= 2 && (g_armFloppy[l - 2] || g_armRaised[l - 2]))
                {
                    s.a[0] = s.a[1] = s.v[0] = s.v[1] = 0.0f;  // step 166: gravity has that arm
                    continue;
                }
                const float len = kLen[l] / upm;  // metres in the room
                const float w = sqrtf(9.81f / len) * kTune[l];
                const float zeta = held ? 0.3f : 0.7f;  // let go: settles quickly as she lands
                const float ax = held ? g_heldAccel[0] / upm : 0.0f, az = held ? g_heldAccel[2] / upm : 0.0f;
                // A few sub-steps: stiff at doll size.
                const int n = 4;
                for (int k = 0; k < n; ++k)
                {
                    const float h = dt / n;
                    const float acc[2] = {-w * w * s.a[0] - 2.0f * zeta * w * s.v[0] - ax / len * amount * kShare[l],
                                          -w * w * s.a[1] - 2.0f * zeta * w * s.v[1] - az / len * amount * kShare[l]};
                    for (int c = 0; c < 2; ++c)
                    {
                        s.v[c] += acc[c] * h;
                        s.a[c] += s.v[c] * h;
                    }
                }
                const float mag = sqrtf(s.a[0] * s.a[0] + s.a[1] * s.a[1]);
                const float maxA = 0.35f;  // ~20 degrees
                if (mag > maxA)
                {
                    s.a[0] *= maxA / mag;
                    s.a[1] *= maxA / mag;
                    s.v[0] *= 0.5f;
                    s.v[1] *= 0.5f;
                }
                if (mag < 1e-3f)
                    continue;
                any = true;
                // The lean's direction (world x, 0, z) and the world's down, into the view.
                const float dirW[3] = {s.a[0] / mag, 0.0f, s.a[1] / mag};
                float dirV[3], downV[3];
                for (int i = 0; i < 3; ++i)
                {
                    dirV[i] = p.rows[i][0] * dirW[0] + p.rows[i][1] * dirW[1] + p.rows[i][2] * dirW[2];
                    downV[i] = p.down[i];
                }
                // Down turned toward the lean: about down x dir.
                float axis[3] = {downV[1] * dirV[2] - downV[2] * dirV[1], downV[2] * dirV[0] - downV[0] * dirV[2],
                                 downV[0] * dirV[1] - downV[1] * dirV[0]};
                const float al = sqrtf(Dot(axis, axis));
                if (al < 1e-4f)
                    continue;
                for (int i = 0; i < 3; ++i)
                    axis[i] /= al;
                float r[3][3];
                Rotation(axis, mag, r);
                const float pivot[3] = {p.t[kTop[l]][0], p.t[kTop[l]][1], p.t[kTop[l]][2]};
                for (int b = kTop[l]; b < kTop[l] + kCount[l]; ++b)
                {
                    float m[3][3];
                    Mul(r, p.m[b], m);
                    memcpy(p.m[b], m, sizeof(m));
                    const float d[3] = {p.t[b][0] - pivot[0], p.t[b][1] - pivot[1], p.t[b][2] - pivot[2]};
                    for (int i = 0; i < 3; ++i)
                        p.t[b][i] = pivot[i] + r[i][0] * d[0] + r[i][1] * d[1] + r[i][2] * d[2];
                }
            }
            if (any)
                DCVR_LOG_FIRST(1, "body model: held sway on (legs and arms swing while held)");
        }
    }

    namespace
    {
        // Held pose (step 159, held_pose.h): the game's bones rebuilt from the chest down with each bone's turn
        // against its parent blended from the game's own toward held.ini's, the game's bone offsets kept.
        const int kParent[15] = {-1, 0, 1, 2, 0, 4, 5, 0, 0, 8, 9, 10, 8, 12, 13};
        const float kOffset[15][3] = {{0, -1174, 0},    {145, -282, -49}, {50, 251, 1},   {42, 223, 36},
                                      {-145, -282, -49}, {-50, 251, 1},    {-42, 223, 36}, {0, -291, -41},
                                      {0, -7, 0},        {87, 198, -20},   {-9, 433, 0},   {-7, 444, -49},
                                      {-87, 198, -20},   {9, 433, 0},      {7, 444, -49}};  // body_convert.py OFFSET
        float g_heldWeight = 0.0f;
        DWORD g_heldTick = 0;

        void ToQuat(const float m[3][3], float q[4])
        {
            const float tr = m[0][0] + m[1][1] + m[2][2];
            if (tr > 0.0f)
            {
                const float s = sqrtf(tr + 1.0f) * 2.0f;
                q[0] = 0.25f * s;
                q[1] = (m[2][1] - m[1][2]) / s;
                q[2] = (m[0][2] - m[2][0]) / s;
                q[3] = (m[1][0] - m[0][1]) / s;
            }
            else if (m[0][0] > m[1][1] && m[0][0] > m[2][2])
            {
                const float s = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
                q[0] = (m[2][1] - m[1][2]) / s;
                q[1] = 0.25f * s;
                q[2] = (m[0][1] + m[1][0]) / s;
                q[3] = (m[0][2] + m[2][0]) / s;
            }
            else if (m[1][1] > m[2][2])
            {
                const float s = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
                q[0] = (m[0][2] - m[2][0]) / s;
                q[1] = (m[0][1] + m[1][0]) / s;
                q[2] = 0.25f * s;
                q[3] = (m[1][2] + m[2][1]) / s;
            }
            else
            {
                const float s = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
                q[0] = (m[1][0] - m[0][1]) / s;
                q[1] = (m[0][2] + m[2][0]) / s;
                q[2] = (m[1][2] + m[2][1]) / s;
                q[3] = 0.25f * s;
            }
        }

        void FromQuat(const float q[4], float m[3][3])
        {
            const float w = q[0], x = q[1], y = q[2], z = q[3];
            m[0][0] = 1 - 2 * (y * y + z * z);
            m[0][1] = 2 * (x * y - z * w);
            m[0][2] = 2 * (x * z + y * w);
            m[1][0] = 2 * (x * y + z * w);
            m[1][1] = 1 - 2 * (x * x + z * z);
            m[1][2] = 2 * (y * z - x * w);
            m[2][0] = 2 * (x * z - y * w);
            m[2][1] = 2 * (y * z + x * w);
            m[2][2] = 1 - 2 * (x * x + y * y);
        }

        // Blend of two turns (normalised lerp of their quaternions, the short way round).
        void Blend(const float a[3][3], const float b[3][3], float w, float o[3][3])
        {
            float qa[4], qb[4], q[4];
            ToQuat(a, qa);
            ToQuat(b, qb);
            const float d = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
            const float sgn = d < 0.0f ? -1.0f : 1.0f;
            float l = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                q[i] = qa[i] * (1.0f - w) + qb[i] * sgn * w;
                l += q[i] * q[i];
            }
            l = sqrtf(l);
            for (int i = 0; i < 4; ++i)
                q[i] /= l > 1e-6f ? l : 1.0f;
            FromQuat(q, o);
        }

        // Orthonormal (the game's s16 matrices are close, not exact).
        void Orthonormal(const float m[3][3], float o[3][3])
        {
            float x[3] = {m[0][0], m[1][0], m[2][0]}, y[3] = {m[0][1], m[1][1], m[2][1]}, z[3];
            float l = sqrtf(Dot(x, x));
            for (int i = 0; i < 3; ++i)
                x[i] /= l > 1e-6f ? l : 1.0f;
            const float d = Dot(x, y);
            for (int i = 0; i < 3; ++i)
                y[i] -= x[i] * d;
            l = sqrtf(Dot(y, y));
            for (int i = 0; i < 3; ++i)
                y[i] /= l > 1e-6f ? l : 1.0f;
            z[0] = x[1] * y[2] - x[2] * y[1];
            z[1] = x[2] * y[0] - x[0] * y[2];
            z[2] = x[0] * y[1] - x[1] * y[0];
            for (int i = 0; i < 3; ++i)
            {
                o[i][0] = x[i];
                o[i][1] = y[i];
                o[i][2] = z[i];
            }
        }

        void ApplyHeldPose(Pose& p)
        {
            const DWORD now = GetTickCount();
            const float dt = g_heldTick ? (now - g_heldTick) / 1000.0f : 0.0f;
            g_heldTick = now;
            // Step 167: the held grab's own set (mirrored in the left hand), kept for the blend out.
            static int s_grip = -1;
            static bool s_left = false;
            if (g_heldNow)
            {
                s_grip = g_gripType;
                s_left = g_gripType >= 0 && g_gripPhys == 0;
            }
            const HeldPose* hp = HeldPoseFor(s_grip, s_left);
            const bool want = g_heldNow && hp && hp->have && p.mode == 3;
            const float rate = hp && hp->blend > 0.01f ? dt / hp->blend : 1.0f;
            g_heldWeight += want ? rate : -rate;
            g_heldWeight = g_heldWeight < 0.0f ? 0.0f : (g_heldWeight > 1.0f ? 1.0f : g_heldWeight);
            if (g_heldWeight <= 0.0f || !hp || !hp->have)
                return;
            const float w = g_heldWeight * g_heldWeight * (3.0f - 2.0f * g_heldWeight);  // eased
            float game[15][3][3], out[15][3][3];
            for (int b = 0; b < 15; ++b)
                Orthonormal(p.m[b], game[b]);
            for (int b = 0; b < 15; ++b)
            {
                const int par = kParent[b];
                float local[3][3], target[3][3], mine[3][3];
                if (par < 0)
                {
                    // The chest: the game's own, turned by bone_0.
                    Mul(game[0], hp->rot[0], target);
                    Blend(game[0], target, w, out[0]);
                    continue;
                }
                // The game's turn against its parent, and held.ini's (or the game's where not given).
                float pt[3][3];
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        pt[i][j] = game[par][j][i];
                Mul(pt, game[b], local);
                Blend(local, hp->set[b] ? hp->rot[b] : local, w, mine);
                Mul(out[par], mine, out[b]);
                // Its origin from the parent's, by the game's offset.
                for (int i = 0; i < 3; ++i)
                    p.t[b][i] = p.t[par][i] + out[par][i][0] * kOffset[b][0] + out[par][i][1] * kOffset[b][1] +
                                out[par][i][2] * kOffset[b][2];
            }
            memcpy(p.m, out, sizeof(out));
            DCVR_LOG_FIRST(1, "body model: held pose applied (held.ini)");
        }
    }

    namespace
    {
        // Step 167 (user: the waist hold "didn't line up to how it was posed in the tool"): with a [place] for the
        // grab in held.ini, her whole model is set in the holding hand's model as the held tool shows the two:
        // her axes B = H * A^T (H the hand model's axes in the view, A its axes in hers) and her chest bone at the
        // hand's origin less B * c. The game's chest (before the held pose's bone_0 turn) is taken as her axes.
        // Eased in over 0.25 s from where the game had her; it replaces step 160's turn with the hand (the hand
        // carries her in full) and step 166's pin at the palm.
        float g_placeW = 0.0f;
        DWORD g_placeTick = 0;
        bool g_placedNow = false;          // this build
        float g_placedRoot[3], g_placedFacing[2];
        volatile bool g_placedOk = false;  // the two above are good (scene thread)

        void Sub3v(const float a[3], const float b[3], float o[3])
        {
            for (int i = 0; i < 3; ++i)
                o[i] = a[i] - b[i];
        }

        void ViewToWorld(const Pose& p, const float v[3], float w[3])
        {
            const float rel[3] = {v[0] - p.trans[0], v[1] - p.trans[1], v[2] - p.trans[2]};
            for (int a = 0; a < 3; ++a)
                w[a] = p.rows[0][a] * rel[0] + p.rows[1][a] * rel[1] + p.rows[2][a] * rel[2];
        }

        void PlaceInHand(Pose& p, const float g0[3][3], const float t0[3])
        {
            const DWORD now = GetTickCount();
            float dt = g_placeTick ? (now - g_placeTick) / 1000.0f : 0.0f;
            g_placeTick = now;
            dt = dt > 0.1f ? 0.1f : dt;
            g_placedNow = false;
            const HeldPose* hp = g_gripType >= 0 ? HeldPoseFor(g_gripType, g_gripPhys == 0) : nullptr;
            if (!(g_heldNow && hp && hp->placeSet && p.mode == 3))
            {
                g_placeW = 0.0f;
                g_placedOk = false;
                return;
            }
            float o[3], ax[3][3];
            if (!ControllerHandModelFrame(g_gripPhys, o, ax[0], ax[1], ax[2]))
            {
                g_placedOk = false;
                return;
            }
            // The hand model's frame into the view (the head's space, the camera's pull back added).
            float ov[3], h[3][3];
            VrRoomToHeadCamera(o, ov);
            for (int c = 0; c < 3; ++c)
            {
                const float tip[3] = {o[0] + ax[c][0] * 0.1f, o[1] + ax[c][1] * 0.1f, o[2] + ax[c][2] * 0.1f};
                float tv[3];
                VrRoomToHeadCamera(tip, tv);
                for (int i = 0; i < 3; ++i)
                    h[i][c] = tv[i] - ov[i];
            }
            ov[2] += p.pull;
            float hn[3][3];
            Orthonormal(h, hn);
            if (!_finite(ov[0] + ov[1] + ov[2] + hn[0][0] + hn[1][1] + hn[2][2]))
                return;
            // B = H A^T; the chest's target; Q = B G0^T takes the game's chest to it.
            float at[3][3], b[3][3], gt[3][3], q[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    at[i][j] = hp->placeA[j][i];
                    gt[i][j] = g0[j][i];
                }
            Mul(hn, at, b);
            Mul(b, gt, q);
            float chest[3];
            for (int i = 0; i < 3; ++i)
                chest[i] = ov[i] - (b[i][0] * hp->placeC[0] + b[i][1] * hp->placeC[1] + b[i][2] * hp->placeC[2]);
            g_placeW = g_placeW + dt / 0.25f > 1.0f ? 1.0f : g_placeW + dt / 0.25f;
            const float w = g_placeW * g_placeW * (3.0f - 2.0f * g_placeW);
            static const float kI[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            float qw[3][3], cw[3];
            Blend(kI, q, w, qw);
            for (int i = 0; i < 3; ++i)
                cw[i] = t0[i] + (chest[i] - t0[i]) * w;
            for (int bn = 0; bn < kBones; ++bn)
            {
                float m[3][3];
                Mul(qw, p.m[bn], m);
                memcpy(p.m[bn], m, sizeof(m));
                const float d[3] = {p.t[bn][0] - t0[0], p.t[bn][1] - t0[1], p.t[bn][2] - t0[2]};
                for (int i = 0; i < 3; ++i)
                    p.t[bn][i] = cw[i] + qw[i][0] * d[0] + qw[i][1] * d[1] + qw[i][2] * d[2];
            }
            g_placedNow = true;
            // Her feet (1174 below the chest bone, her y down) and facing (her z), in the game's world.
            float her[3][3];
            Mul(qw, g0, her);
            float rootV[3], fw[3];
            const float fv[3] = {her[0][2], her[1][2], her[2][2]};
            for (int i = 0; i < 3; ++i)
                rootV[i] = cw[i] + her[i][1] * 1174.0f;
            // Step 170 (user: she still lands off from where she is held): from the palm, turned into the world
            // by the view's rows alone. The view's translation (rows / trans) is not the space the bones are in
            // (the root's target and the pull back differ), so ViewToWorld put her feet off by a fixed amount.
            {
                float pv[3], d[3];
                VrRoomToHeadCamera(g_gripPalm, pv);
                pv[2] += p.pull;
                Sub3v(rootV, pv, d);
                for (int a = 0; a < 3; ++a)
                    g_placedRoot[a] = p.rows[0][a] * d[0] + p.rows[1][a] * d[1] + p.rows[2][a] * d[2];
            }
            for (int k = 0; k < 3; ++k)  // as DirToWorld (below)
                fw[k] = p.rows[0][k] * fv[0] + p.rows[1][k] * fv[1] + p.rows[2][k] * fv[2];
            g_placedFacing[0] = fw[0];
            g_placedFacing[1] = fw[2];
            g_placedOk = true;
            DCVR_LOG_FIRST(1, "body model: held, set in the hand as held.ini's [place]");
        }
    }

    namespace
    {
        // Step 160: her whole model turned with the holding hand about its palm.
        volatile bool g_turnOn = false;
        float g_turnW[3][3], g_turnRoom[3];

        void TurnWithHand(Pose& p)
        {
            if (!g_turnOn || p.mode != 3 || g_placedNow)
                return;
            // The turn into the view: V R V^T (rows: world to view); the palm into the view: the head's space
            // with the camera's pull back added (as BodyTouchHands).
            float rv[3][3], tmp[3][3], vt[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    vt[i][j] = p.rows[j][i];
            Mul(p.rows, g_turnW, tmp);
            Mul(tmp, vt, rv);
            float pv[3];
            VrRoomToHeadCamera(g_turnRoom, pv);
            pv[2] += p.pull;
            if (!_finite(pv[0] + pv[1] + pv[2]))
                return;
            for (int b = 0; b < kBones; ++b)
            {
                float m[3][3];
                Mul(rv, p.m[b], m);
                memcpy(p.m[b], m, sizeof(m));
                const float d[3] = {p.t[b][0] - pv[0], p.t[b][1] - pv[1], p.t[b][2] - pv[2]};
                for (int i = 0; i < 3; ++i)
                    p.t[b][i] = pv[i] + rv[i][0] * d[0] + rv[i][1] * d[1] + rv[i][2] * d[2];
            }
            DCVR_LOG_FIRST(1, "body model: held, she turns with the hand");
        }
    }

    namespace
    {
        // Step 161: while held, each knee hangs with gravity in its own bend (forward / back): the shin (and foot)
        // turned about the thigh's x (her right) toward the world's down, as a damped pendulum (shaken by her
        // held acceleration too), the knee kept between straight (+5 deg) and folded (-140 deg). The hips' side
        // to side sway stays SwingLimbs'. Step 162: a knee set in held.ini is where it starts; gravity still hangs it.
        struct Knee
        {
            float a, v;  // the shin's extra turn about the thigh's x (radians) and its rate
        };
        Knee g_knee[2];
        Knee g_hip[2];  // step 163: each whole leg's turn at the hip (forward / back)
        float g_kneeWeight = 0.0f;

        float Signed(const float axis[3], const float from[3], const float to[3]);

        void TurnBones(Pose& p, const float axis[3], float ang, const float pivot[3], const int* bones, int n)
        {
            float r[3][3];
            Rotation(axis, ang, r);
            for (int k = 0; k < n; ++k)
            {
                const int b = bones[k];
                float m[3][3];
                Mul(r, p.m[b], m);
                memcpy(p.m[b], m, sizeof(m));
                const float d[3] = {p.t[b][0] - pivot[0], p.t[b][1] - pivot[1], p.t[b][2] - pivot[2]};
                for (int i = 0; i < 3; ++i)
                    p.t[b][i] = pivot[i] + r[i][0] * d[0] + r[i][1] * d[1] + r[i][2] * d[2];
            }
        }

        // Step 163: before the knees, each whole leg swings at the hip toward hanging down (a damped pendulum about
        // the thigh's x), the hip kept between 15 deg back and 100 deg forward against her hips; the hips bone
        // (pelvis) takes a quarter of the legs' mean turn. So held on her belly, where the knees can't bend toward
        // the floor, the legs fold forward at the hip instead.
        void HipGravity(Pose& p, const float accV[3], float dt, float upm)
        {
            static const int kThigh[2] = {9, 12};
            const float len = 600.0f / upm;  // the leg's middle, metres in the room
            const float w = sqrtf(9.81f / len), zeta = 0.4f;
            const float hipsDown0[3] = {p.m[8][0][1], p.m[8][1][1], p.m[8][2][1]};
            for (int l = 0; l < 2; ++l)
            {
                const int th = kThigh[l];
                float axis[3] = {p.m[th][0][0], p.m[th][1][0], p.m[th][2][0]};
                const float al = sqrtf(Dot(axis, axis));
                if (al < 1e-4f)
                    continue;
                for (int i = 0; i < 3; ++i)
                    axis[i] /= al;
                const float thighDown[3] = {p.m[th][0][1], p.m[th][1][1], p.m[th][2][1]};
                const float ad = Dot(axis, p.down);
                const float target = Signed(axis, thighDown, p.down) * (1.0f - ad * ad);
                const float bend = Signed(axis, hipsDown0, thighDown);
                const float e[3] = {axis[1] * thighDown[2] - axis[2] * thighDown[1], axis[2] * thighDown[0] - axis[0] * thighDown[2],
                                    axis[0] * thighDown[1] - axis[1] * thighDown[0]};
                const float push = -Dot(accV, e) / len * 0.5f;
                Knee& k = g_hip[l];
                for (int s = 0; s < 4; ++s)
                {
                    const float h = dt / 4;
                    k.v += (w * w * (target - k.a) - 2.0f * zeta * w * k.v + push) * h;
                    k.a += k.v * h;
                }
                const float lo = -0.26f - bend, hi = 1.75f - bend;  // 15 deg back .. 100 deg forward
                if (k.a < lo) { k.a = lo; k.v = k.v < 0.0f ? 0.0f : k.v; }
                if (k.a > hi) { k.a = hi; k.v = k.v > 0.0f ? 0.0f : k.v; }
            }
            // The pelvis takes a quarter of the mean, the legs the rest.
            const float hipShare = 0.25f * 0.5f * (g_hip[0].a + g_hip[1].a) * g_kneeWeight;
            float hx[3] = {p.m[8][0][0], p.m[8][1][0], p.m[8][2][0]};
            const float hl = sqrtf(Dot(hx, hx));
            if (hl > 1e-4f && fabsf(hipShare) > 1e-4f)
            {
                for (int i = 0; i < 3; ++i)
                    hx[i] /= hl;
                static const int kLower[7] = {8, 9, 10, 11, 12, 13, 14};
                const float pv[3] = {p.t[8][0], p.t[8][1], p.t[8][2]};
                TurnBones(p, hx, hipShare, pv, kLower, 7);
            }
            for (int l = 0; l < 2; ++l)
            {
                const int th = kThigh[l];
                float axis[3] = {p.m[th][0][0], p.m[th][1][0], p.m[th][2][0]};
                const float al = sqrtf(Dot(axis, axis));
                const float ang = g_hip[l].a * g_kneeWeight - hipShare;
                if (al < 1e-4f || fabsf(ang) < 1e-4f)
                    continue;
                for (int i = 0; i < 3; ++i)
                    axis[i] /= al;
                const int leg[3] = {th, th + 1, th + 2};
                const float pv[3] = {p.t[th][0], p.t[th][1], p.t[th][2]};
                TurnBones(p, axis, ang, pv, leg, 3);
            }
        }
        DWORD g_kneeTick = 0;

        float Signed(const float axis[3], const float from[3], const float to[3])
        {
            // The turn about axis taking from to to, both made square to it.
            float f[3], t[3];
            const float df = Dot(axis, from), dt = Dot(axis, to);
            for (int i = 0; i < 3; ++i)
            {
                f[i] = from[i] - axis[i] * df;
                t[i] = to[i] - axis[i] * dt;
            }
            if (Dot(f, f) < 1e-6f || Dot(t, t) < 1e-6f)
                return 0.0f;
            const float c[3] = {f[1] * t[2] - f[2] * t[1], f[2] * t[0] - f[0] * t[2], f[0] * t[1] - f[1] * t[0]};
            return atan2f(Dot(axis, c), Dot(f, t));
        }

        void KneeGravity(Pose& p)
        {
            const DWORD now = GetTickCount();
            float dt = g_kneeTick ? (now - g_kneeTick) / 1000.0f : 0.0f;
            g_kneeTick = now;
            dt = dt > 0.1f ? 0.1f : dt;
            const bool on = g_heldNow && g_config.godSway > 0.0f && p.mode == 3 && !g_ragdollNow;
            g_kneeWeight += (on ? dt : -dt) / 0.25f;
            g_kneeWeight = g_kneeWeight < 0.0f ? 0.0f : (g_kneeWeight > 1.0f ? 1.0f : g_kneeWeight);
            if (g_kneeWeight <= 0.0f || p.mode != 3)
            {
                memset(g_knee, 0, sizeof(g_knee));
                memset(g_hip, 0, sizeof(g_hip));
                return;
            }
            const float upm = VrUnitsPerMetre() > 1.0f ? VrUnitsPerMetre() : 1000.0f;
            static const int kThigh[2] = {9, 12}, kShin[2] = {10, 13};
            const float len = 440.0f / upm;  // the shin and foot, metres in the room
            const float w = sqrtf(9.81f / len), zeta = 0.35f;
            float accV[3];
            for (int i = 0; i < 3; ++i)
                accV[i] = on ? (p.rows[i][0] * g_heldAccel[0] + p.rows[i][1] * g_heldAccel[1] + p.rows[i][2] * g_heldAccel[2]) / upm
                             : 0.0f;
            HipGravity(p, accV, dt, upm);
            for (int l = 0; l < 2; ++l)
            {
                const int th = kThigh[l], sh = kShin[l];
                float axis[3] = {p.m[th][0][0], p.m[th][1][0], p.m[th][2][0]};  // the thigh's x, in the view
                const float al = sqrtf(Dot(axis, axis));
                if (al < 1e-4f)
                    continue;
                for (int i = 0; i < 3; ++i)
                    axis[i] /= al;
                const float shinDown[3] = {p.m[sh][0][1], p.m[sh][1][1], p.m[sh][2][1]};
                const float thighDown[3] = {p.m[th][0][1], p.m[th][1][1], p.m[th][2][1]};
                // Where gravity would hang it (as a turn from the game's shin), and how bent the knee is now.
                // Lying on her side the knee's hinge points up and can't bend toward the floor: fade the pull.
                const float ad = Dot(axis, p.down);
                const float target = Signed(axis, shinDown, p.down) * (1.0f - ad * ad);
                const float bend = Signed(axis, thighDown, shinDown);
                // Her shaking: the push on the shin's tip along the way a + turn moves it (axis x shin down).
                const float e[3] = {axis[1] * shinDown[2] - axis[2] * shinDown[1], axis[2] * shinDown[0] - axis[0] * shinDown[2],
                                    axis[0] * shinDown[1] - axis[1] * shinDown[0]};
                const float push = -Dot(accV, e) / len * 0.5f;
                Knee& k = g_knee[l];
                const int n = 4;
                for (int s = 0; s < n; ++s)
                {
                    const float h = dt / n;
                    const float acc = w * w * (target - k.a) - 2.0f * zeta * w * k.v + push;
                    k.v += acc * h;
                    k.a += k.v * h;
                }
                // The knee's range: straight (+5 deg) to folded (-140 deg).
                const float lo = -2.44f - bend, hi = 0.09f - bend;
                if (k.a < lo)
                {
                    k.a = lo;
                    k.v = k.v < 0.0f ? 0.0f : k.v;
                }
                if (k.a > hi)
                {
                    k.a = hi;
                    k.v = k.v > 0.0f ? 0.0f : k.v;
                }
                const float ang = k.a * g_kneeWeight;
                if (fabsf(ang) < 1e-4f)
                    continue;
                float r[3][3];
                Rotation(axis, ang, r);
                const float pivot[3] = {p.t[sh][0], p.t[sh][1], p.t[sh][2]};
                for (int b = sh; b <= sh + 1; ++b)  // the shin and its foot
                {
                    float m[3][3];
                    Mul(r, p.m[b], m);
                    memcpy(p.m[b], m, sizeof(m));
                    const float d[3] = {p.t[b][0] - pivot[0], p.t[b][1] - pivot[1], p.t[b][2] - pivot[2]};
                    for (int i = 0; i < 3; ++i)
                        p.t[b][i] = pivot[i] + r[i][0] * d[0] + r[i][1] * d[1] + r[i][2] * d[2];
                }
            }
            DCVR_LOG_FIRST(1, "body model: held, her knees hang with gravity");
        }
    }

    namespace
    {
        // Step 166: grab types (body_model.h). After the hand's turn: the held arm raised over her head (hand
        // grabs), the grabbed point pinned to the palm, her whole body hung from it as a floppy pendulum (collar
        // and hands), and each arm not held hung with gravity at the shoulder (free) and the elbow (a hinge,
        // straight to 145 deg). Eased in and out over 0.25 s. The legs keep steps 161-163.
        int g_gripLast = kGripWaist;
        float g_gripW = 0.0f;
        DWORD g_gripTick = 0;
        struct Dangle
        {
            float d[3], v[3];  // the limb's (or body's) direction in the world, unit, and its rate
            bool init;
        };
        Dangle g_hang, g_arm[2];
        Knee g_elbow[2];

        void Unit(float a[3])
        {
            const float l = sqrtf(Dot(a, a));
            if (l > 1e-6f)
                for (int i = 0; i < 3; ++i)
                    a[i] /= l;
        }

        void DirToView(const Pose& p, const float w[3], float v[3])
        {
            for (int i = 0; i < 3; ++i)
                v[i] = p.rows[i][0] * w[0] + p.rows[i][1] * w[1] + p.rows[i][2] * w[2];
        }

        void DirToWorld(const Pose& p, const float v[3], float w[3])
        {
            for (int a = 0; a < 3; ++a)
                w[a] = p.rows[0][a] * v[0] + p.rows[1][a] * v[1] + p.rows[2][a] * v[2];
        }

        // Turns bones about pivot by the share w of the turn taking from to to.
        void TurnToward(Pose& p, const float from[3], const float to[3], float w, const float pivot[3], const int* bones,
                        int n)
        {
            float f[3] = {from[0], from[1], from[2]}, t[3] = {to[0], to[1], to[2]};
            Unit(f);
            Unit(t);
            float axis[3] = {f[1] * t[2] - f[2] * t[1], f[2] * t[0] - f[0] * t[2], f[0] * t[1] - f[1] * t[0]};
            const float s = sqrtf(Dot(axis, axis)), c = Dot(f, t);
            if (s < 1e-5f)
                return;
            for (int i = 0; i < 3; ++i)
                axis[i] /= s;
            TurnBones(p, axis, atan2f(s, c) * w, pivot, bones, n);
        }

        // A free pendulum: its direction (world, y down) pulled toward down, shaken by the held acceleration
        // (m/s^2), len metres in the room.
        void Swing3(Dangle& s, const float cur[3], float len, float zeta, const float acc[3], float dt)
        {
            if (!s.init)
            {
                memcpy(s.d, cur, sizeof(s.d));
                memset(s.v, 0, sizeof(s.v));
                s.init = true;
            }
            const float w = sqrtf(9.81f / (len > 0.005f ? len : 0.005f));
            for (int k = 0; k < 4; ++k)
            {
                const float h = dt / 4;
                float a[3];
                for (int i = 0; i < 3; ++i)
                    a[i] = w * w * ((i == 1 ? 1.0f : 0.0f) - s.d[i]) - acc[i] / len * 0.6f - 2.0f * zeta * w * s.v[i];
                const float rad = Dot(a, s.d);
                for (int i = 0; i < 3; ++i)
                {
                    s.v[i] += (a[i] - s.d[i] * rad) * h;
                    s.d[i] += s.v[i] * h;
                }
                Unit(s.d);
                const float rv = Dot(s.v, s.d);
                for (int i = 0; i < 3; ++i)
                    s.v[i] -= s.d[i] * rv;
            }
        }

        // The grabbed point on her, in the view.
        void Anchor(const Pose& p, int type, float a[3])
        {
            static const float kLocal[4][3] = {{0, 0, 0}, {0, 40, -50}, {0, 70, 0}, {0, 70, 0}};
            static const int kBone[4] = {0, kHeadBone, kHandRight, kHandLeft};
            const int b = kBone[type], k = type;
            for (int i = 0; i < 3; ++i)
                a[i] = p.t[b][i] + p.m[b][i][0] * kLocal[k][0] + p.m[b][i][1] * kLocal[k][1] + p.m[b][i][2] * kLocal[k][2];
        }

        void GripStage(Pose& p)
        {
            const DWORD now = GetTickCount();
            float dt = g_gripTick ? (now - g_gripTick) / 1000.0f : 0.0f;
            g_gripTick = now;
            dt = dt > 0.1f ? 0.1f : dt;
            const int type = g_gripType;
            const bool on = g_heldNow && type >= 0 && type <= kGripHandL && p.mode == 3;
            if (on)
                g_gripLast = type;
            g_ragdollNow = on && g_config.godRagdoll && g_config.godSway > 0.0f;
            g_gripW += (on ? dt : -dt) / 0.25f;
            g_gripW = g_gripW < 0.0f ? 0.0f : (g_gripW > 1.0f ? 1.0f : g_gripW);
            g_armFloppy[0] = g_armFloppy[1] = g_armRaised[0] = g_armRaised[1] = false;
            if (g_gripW <= 0.0f || p.mode != 3)
            {
                g_hang.init = g_arm[0].init = g_arm[1].init = false;
                memset(g_elbow, 0, sizeof(g_elbow));
                return;
            }
            const int t = g_gripLast;
            const float w = g_gripW * g_gripW * (3.0f - 2.0f * g_gripW);
            const float upm = VrUnitsPerMetre() > 1.0f ? VrUnitsPerMetre() : 1000.0f;
            float accW[3], accV[3];
            for (int i = 0; i < 3; ++i)
                accW[i] = on && g_config.godSway > 0.0f ? g_heldAccel[i] / upm : 0.0f;
            DirToView(p, accW, accV);
            static const int kAll[15] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};

            // Step 167: an arm the grab's held.ini set poses keeps its pose (not raised, not floppy).
            const HeldPose* hp = HeldPoseFor(t, g_gripPhys == 0);
            bool armSet[2];
            for (int side = 0; side < 2; ++side)
            {
                const int s = side == 0 ? 1 : 4;
                armSet[side] = hp && hp->have && (hp->set[s] || hp->set[s + 1] || hp->set[s + 2]);
            }

            // 1. A hand grab: that arm up over her head (the chest's up).
            if ((t == kGripHandR && !armSet[0]) || (t == kGripHandL && !armSet[1]))
            {
                const int s = t == kGripHandR ? 1 : 4;
                g_armRaised[s == 1 ? 0 : 1] = true;
                float a[3];
                Anchor(p, t, a);
                const float from[3] = {a[0] - p.t[s][0], a[1] - p.t[s][1], a[2] - p.t[s][2]};
                const float up[3] = {-p.m[0][0][1], -p.m[0][1][1], -p.m[0][2][1]};
                const int chain[3] = {s, s + 1, s + 2};
                TurnToward(p, from, up, w, p.t[s], chain, 3);
            }

            // 2. The grabbed point to the palm, pushed off it along its normal (step 167: not when placed in
            // the hand -- the placing set it).
            if (!g_placedNow)
            {
                static const float kOff[4] = {110.0f, 45.0f, 0.0f, 0.0f};  // game units
                float pv[3], tip[3], nv[3];
                const float pr[3] = {g_gripPalm[0], g_gripPalm[1], g_gripPalm[2]};
                const float trr[3] = {pr[0] + g_gripNormal[0] * 0.05f, pr[1] + g_gripNormal[1] * 0.05f,
                                      pr[2] + g_gripNormal[2] * 0.05f};
                VrRoomToHeadCamera(pr, pv);
                VrRoomToHeadCamera(trr, tip);
                for (int i = 0; i < 3; ++i)
                    nv[i] = tip[i] - pv[i];
                pv[2] += p.pull;
                Unit(nv);
                float a[3];
                Anchor(p, t, a);
                float d[3];
                for (int i = 0; i < 3; ++i)
                    d[i] = (pv[i] + nv[i] * kOff[t] - a[i]) * w;
                if (_finite(d[0] + d[1] + d[2]))
                    for (int b = 0; b < kBones; ++b)
                        for (int i = 0; i < 3; ++i)
                            p.t[b][i] += d[i];
            }

            // 3. Collar and hands: her whole body hangs from the grabbed point, a floppy pendulum (step 168: the
            // rag doll does it instead).
            if (t != kGripWaist && !g_ragdollNow)
            {
                float a[3];
                Anchor(p, t, a);
                float body[3] = {p.t[8][0] - a[0], p.t[8][1] - a[1], p.t[8][2] - a[2]};
                const float len = sqrtf(Dot(body, body));
                if (len > 1.0f)
                {
                    float cur[3], curW[3], tv[3];
                    for (int i = 0; i < 3; ++i)
                        cur[i] = body[i] / len;
                    DirToWorld(p, cur, curW);
                    Swing3(g_hang, curW, len / upm, 0.12f, accW, dt);
                    DirToView(p, g_hang.d, tv);
                    TurnToward(p, cur, tv, w, a, kAll, 15);
                }
            }
            else
                g_hang.init = false;

            // 4. The arms not held: free at the shoulder, a hinge at the elbow. The waist grab leaves an arm
            // posed in held.ini as posed.
            for (int side = 0; side < 2; ++side)
            {
                const int s = side == 0 ? 1 : 4;
                const bool held = (t == kGripHandR && s == 1) || (t == kGripHandL && s == 4);
                const bool floppy = !held && !armSet[side];
                if (!floppy || g_config.godSway <= 0.0f || g_ragdollNow)
                {
                    g_arm[side].init = false;
                    g_elbow[side].a = g_elbow[side].v = 0.0f;
                    continue;
                }
                g_armFloppy[side] = true;
                float cur[3] = {p.m[s][0][1], p.m[s][1][1], p.m[s][2][1]}, curW[3], tv[3];
                Unit(cur);
                DirToWorld(p, cur, curW);
                Swing3(g_arm[side], curW, 600.0f / upm, 0.22f, accW, dt);
                DirToView(p, g_arm[side].d, tv);
                const int chain[3] = {s, s + 1, s + 2};
                TurnToward(p, cur, tv, w, p.t[s], chain, 3);
                // The elbow: the forearm and hand about the upper arm's x toward down; bent forward only.
                float axis[3] = {p.m[s][0][0], p.m[s][1][0], p.m[s][2][0]};
                Unit(axis);
                const float upper[3] = {p.m[s][0][1], p.m[s][1][1], p.m[s][2][1]};
                const float fore[3] = {p.m[s + 1][0][1], p.m[s + 1][1][1], p.m[s + 1][2][1]};
                const float ad = Dot(axis, p.down);
                const float target = Signed(axis, fore, p.down) * (1.0f - ad * ad);
                const float bend = Signed(axis, upper, fore);
                const float e[3] = {axis[1] * fore[2] - axis[2] * fore[1], axis[2] * fore[0] - axis[0] * fore[2],
                                    axis[0] * fore[1] - axis[1] * fore[0]};
                const float len = 300.0f / upm;
                const float we = sqrtf(9.81f / len), ze = 0.3f;
                const float push = -Dot(accV, e) / len * 0.5f;
                Knee& k = g_elbow[side];
                for (int sub = 0; sub < 4; ++sub)
                {
                    const float h = dt / 4;
                    k.v += (we * we * (target - k.a) - 2.0f * ze * we * k.v + push) * h;
                    k.a += k.v * h;
                }
                const float lo = -0.09f - bend, hi = 2.53f - bend;  // straight (+5 deg past) .. 145 deg
                if (k.a < lo)
                {
                    k.a = lo;
                    k.v = k.v < 0.0f ? 0.0f : k.v;
                }
                if (k.a > hi)
                {
                    k.a = hi;
                    k.v = k.v > 0.0f ? 0.0f : k.v;
                }
                const int lower[2] = {s + 1, s + 2};
                TurnBones(p, axis, k.a * w, p.t[s + 1], lower, 2);
            }
            static const char* kName[4] = {"waist", "collar", "her right hand", "her left hand"};
            static int s_logged = -1;
            if (on && s_logged != t)
            {
                s_logged = t;
                Log("body model: held by the %s (%s%s; arms floppy: right %s, left %s)", kName[t],
                    g_placedNow ? "placed in the hand" : "pinned to the palm", t == kGripWaist ? "" : ", hanging",
                    g_armFloppy[0] ? "yes" : "no", g_armFloppy[1] ? "yes" : "no");
            }
        }
    }

    namespace
    {
        // Step 168 (user: "more like a rag doll", "the pivot should be from the part we are grabbing"): while held,
        // a rag doll of particles at her joints in the game's world (y down), pinned at the grabbed part and
        // hanging from it with gravity (her size in the room: a diorama doll swings fast), damped:
        //   0 waist (chest bone), 1 neck (head bone), 2-3 shoulders, 4-5 hip joints, 6-7 right elbow, wrist,
        //   8-9 left elbow, wrist, 10-11 right knee, ankle, 12-13 left knee, ankle.
        // The torso (0..5) is rigid (every pair held at its length). Pinned: waist grab the torso (the hand holds
        // it as placed), collar the neck, a hand grab that wrist. Elbows bend forward only and knees back only
        // (about each upper bone's own front, its z), to 145 deg; the thighs within 25 deg back and 45 out of
        // the torso. Limbs are pulled gently toward the grab's posed shape against their parent (held.ini
        // stiffness, 0 limp .. 1 holds the pose). Each bone is then turned the shortest way from its posed
        // direction to the rag doll's (its twist kept); hands, feet, head and hips ride on their parents.
        const int kRP = 14;
        const int kPBone[kRP] = {0, 7, 1, 4, 9, 12, 2, 3, 5, 6, 10, 11, 13, 14};
        const int kLimbP[4][3] = {{2, 6, 7}, {3, 8, 9}, {4, 10, 11}, {5, 12, 13}};  // top, middle, end
        const int kLimbB[4][2] = {{1, 2}, {4, 5}, {9, 10}, {12, 13}};               // upper, lower bone
        struct Rag
        {
            float x[kRP][3], o[kRP][3];  // now, last sub-step (world)
            float k[kRP][3];             // last build's posed (kinematic) points
            bool init;
            int type;
        };
        Rag g_rag = {};
        float g_ragWaist[3];          // step 169: the rag doll's waist (world), for the game position
        volatile bool g_ragOk = false;
        float g_ragW = 0.0f;
        LARGE_INTEGER g_ragClock = {};
        float g_ragAcc = 0.0f;  // step 169: time not yet stepped (fixed 1/240 s sub-steps)

        void WorldToView(const Pose& p, const float w[3], float v[3])
        {
            for (int a = 0; a < 3; ++a)
                v[a] = p.rows[a][0] * w[0] + p.rows[a][1] * w[1] + p.rows[a][2] * w[2] + p.trans[a];
        }

        void Sub3(const float a[3], const float b[3], float o[3])
        {
            for (int i = 0; i < 3; ++i)
                o[i] = a[i] - b[i];
        }

        void Cross(const float a[3], const float b[3], float o[3])
        {
            o[0] = a[1] * b[2] - a[2] * b[1];
            o[1] = a[2] * b[0] - a[0] * b[2];
            o[2] = a[0] * b[1] - a[1] * b[0];
        }

        void MulV(const float m[3][3], const float v[3], float o[3])
        {
            for (int i = 0; i < 3; ++i)
                o[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
        }

        // The shortest turn taking direction a to b.
        void TurnBetween(const float a[3], const float b[3], float r[3][3])
        {
            float x[3] = {a[0], a[1], a[2]}, y[3] = {b[0], b[1], b[2]}, ax[3];
            Unit(x);
            Unit(y);
            Cross(x, y, ax);
            const float s = sqrtf(Dot(ax, ax)), c = Dot(x, y);
            if (s < 1e-6f)
            {
                memset(r, 0, sizeof(float) * 9);
                r[0][0] = r[1][1] = r[2][2] = 1.0f;
                return;
            }
            for (int i = 0; i < 3; ++i)
                ax[i] /= s;
            Rotation(ax, atan2f(s, c), r);
        }

        // The torso's axes (columns: her right, down, forward) from its points.
        void TorsoFrame(const float (*x)[3], float f[3][3])
        {
            float r[3], d[3], fw[3];
            Sub3(x[2], x[3], r);
            Sub3(x[0], x[1], d);
            Cross(r, d, fw);
            Unit(fw);
            Unit(d);
            Cross(d, fw, r);
            for (int i = 0; i < 3; ++i)
            {
                f[i][0] = r[i];
                f[i][1] = d[i];
                f[i][2] = fw[i];
            }
        }

        // The torso's turn from posed to now (world).
        void TorsoTurn(const float (*k)[3], const float (*x)[3], float rt[3][3])
        {
            float fk[3][3], fx[3][3], fkt[3][3];
            TorsoFrame(k, fk);
            TorsoFrame(x, fx);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    fkt[i][j] = fk[j][i];
            Mul(fx, fkt, rt);
        }

        // A limb's upper bone turn now (world): the torso's, then the shortest way onto the rag doll's upper.
        void UpperTurn(const float (*k)[3], const float (*x)[3], int l, const float rt[3][3], float ru[3][3])
        {
            const int* q = kLimbP[l];
            float uk[3], ukr[3], ux[3], r[3][3];
            Sub3(k[q[1]], k[q[0]], uk);
            MulV(rt, uk, ukr);
            Sub3(x[q[1]], x[q[0]], ux);
            TurnBetween(ukr, ux, r);
            Mul(r, rt, ru);
        }

        void Ragdoll(Pose& p)
        {
            // Step 169 (captures 2491, 2948: limbs "exploding"): Verlet carries each sub-step's move into the next,
            // so sub-steps sized from uneven builds (16..47 ms by GetTickCount) put energy in. Now fixed 1/240 s
            // sub-steps from the precise clock, the rest carried over.
            static LARGE_INTEGER s_freq = {};
            if (!s_freq.QuadPart)
                QueryPerformanceFrequency(&s_freq);
            LARGE_INTEGER qc;
            QueryPerformanceCounter(&qc);
            float dt = g_ragClock.QuadPart ? (float)((double)(qc.QuadPart - g_ragClock.QuadPart) / (double)s_freq.QuadPart) : 0.0f;
            g_ragClock = qc;
            dt = dt > 0.1f ? 0.1f : (dt < 0.0f ? 0.0f : dt);
            const int type = g_gripType;
            if (!g_ragdollNow)
            {
                g_ragW = 0.0f;
                g_ragAcc = 0.0f;
                g_rag.init = false;
                g_ragOk = false;
                return;
            }
            const float upm = VrUnitsPerMetre() > 1.0f ? VrUnitsPerMetre() : 1000.0f;
            // The posed points (after the held pose, the placing and the pin), world.
            float k[kRP][3];
            for (int i = 0; i < kRP; ++i)
                ViewToWorld(p, p.t[kPBone[i]], k[i]);
            if (!_finite(k[0][0] + k[0][1] + k[0][2]))
                return;
            if (!g_rag.init || g_rag.type != type)
            {
                memcpy(g_rag.x, k, sizeof(k));
                memcpy(g_rag.o, k, sizeof(k));
                memcpy(g_rag.k, k, sizeof(k));
                g_rag.init = true;
                g_rag.type = type;
            }
            bool pin[kRP] = {};
            if (type == kGripWaist)
                for (int i = 0; i < 6; ++i)
                    pin[i] = true;
            else if (type == kGripCollar)
                pin[1] = true;
            else
                pin[type == kGripHandR ? 7 : 9] = true;
            const HeldPose* hp = HeldPoseFor(type, g_gripPhys == 0);
            const float stiff = hp ? hp->stiffness : 0.15f;
            const float grav = 9.81f * upm;
            const float tone = stiff * grav / 150.0f;  // per unit off the posed shape
            // The upper bones' own front (z) as posed, world.
            float zk[4][3];
            for (int l = 0; l < 4; ++l)
            {
                const float zv[3] = {p.m[kLimbB[l][0]][0][2], p.m[kLimbB[l][0]][1][2], p.m[kLimbB[l][0]][2][2]};
                for (int a = 0; a < 3; ++a)
                    zk[l][a] = p.rows[0][a] * zv[0] + p.rows[1][a] * zv[1] + p.rows[2][a] * zv[2];
            }
            // Rest lengths from the pose.
            auto len = [&](int a, int b) {
                float d[3];
                Sub3(k[a], k[b], d);
                return sqrtf(Dot(d, d));
            };
            const float h = 1.0f / 240.0f;
            const int kIter = 6;
            g_ragAcc += dt;
            int nSub = (int)(g_ragAcc / h);
            if (nSub > 24)
            {
                nSub = 24;
                g_ragAcc = 0.0f;
            }
            else
                g_ragAcc -= nSub * h;
            float (*x)[3] = g_rag.x;
            float (*o)[3] = g_rag.o;
            // A limit's correction moves the point without giving it speed (o moved with it).
            auto place = [&](int i, const float to[3]) {
                for (int a = 0; a < 3; ++a)
                {
                    o[i][a] += to[a] - x[i][a];
                    x[i][a] = to[a];
                }
            };
            const float vmax = 3.0f * upm * h;  // 3 m/s in the room a sub-step
            for (int sub = 0; sub < nSub; ++sub)
            {
                const float f = (sub + 1) / (float)nSub;
                float tgt[kRP][3];
                for (int i = 0; i < kRP; ++i)
                    for (int a = 0; a < 3; ++a)
                        tgt[i][a] = g_rag.k[i][a] + (k[i][a] - g_rag.k[i][a]) * f;
                // Tone targets: each limb point where the posed shape puts it against its parent now.
                float rt[3][3], toneAt[kRP][3];
                bool toned[kRP] = {};
                TorsoTurn(tgt, x, rt);
                for (int l = 0; l < 4; ++l)
                {
                    const int* q = kLimbP[l];
                    float uk[3], lk[3], v[3], ru[3][3];
                    Sub3(tgt[q[1]], tgt[q[0]], uk);
                    MulV(rt, uk, v);
                    for (int a = 0; a < 3; ++a)
                        toneAt[q[1]][a] = x[q[0]][a] + v[a];
                    UpperTurn(tgt, x, l, rt, ru);
                    Sub3(tgt[q[2]], tgt[q[1]], lk);
                    MulV(ru, lk, v);
                    for (int a = 0; a < 3; ++a)
                        toneAt[q[2]][a] = x[q[1]][a] + v[a];
                    toned[q[1]] = toned[q[2]] = true;
                }
                // Step 169 (capture 2764: held by a hand she spun): the torso is pulled toward its posed facing,
                // swung only (the shortest turn) so it still hangs from the pin -- the hand's grip holds her twist.
                float torsoAt[6][3];
                bool torsoToned = false;
                if (type != kGripWaist)
                {
                    const int pn = type == kGripCollar ? 1 : (type == kGripHandR ? 7 : 9);
                    float dk[3], dx[3], r[3][3];
                    Sub3(tgt[0], tgt[pn], dk);
                    Sub3(x[0], x[pn], dx);
                    TurnBetween(dk, dx, r);
                    for (int i = 0; i < 6; ++i)
                    {
                        float d[3], e[3];
                        Sub3(tgt[i], tgt[pn], d);
                        MulV(r, d, e);
                        for (int a = 0; a < 3; ++a)
                            torsoAt[i][a] = x[pn][a] + e[a];
                    }
                    torsoToned = true;
                }
                const float twist = grav / 600.0f;
                // Verlet: gravity, tone, air damping (step 169: 3 / s, was 1.5), at most 3 m/s.
                const float keep = 1.0f - 3.0f * h;
                for (int i = 0; i < kRP; ++i)
                {
                    if (pin[i])
                    {
                        memcpy(o[i], x[i], sizeof(x[i]));
                        memcpy(x[i], tgt[i], sizeof(x[i]));
                        continue;
                    }
                    float v[3];
                    for (int a = 0; a < 3; ++a)
                        v[a] = (x[i][a] - o[i][a]) * keep;
                    const float vl = sqrtf(Dot(v, v));
                    if (vl > vmax)
                        for (int a = 0; a < 3; ++a)
                            v[a] *= vmax / vl;
                    for (int a = 0; a < 3; ++a)
                    {
                        float acc = a == 1 ? grav : 0.0f;
                        if (toned[i])
                            acc += tone * (toneAt[i][a] - x[i][a]);
                        if (torsoToned && i < 6)
                            acc += twist * (torsoAt[i][a] - x[i][a]);
                        o[i][a] = x[i][a];
                        x[i][a] += v[a] + acc * h * h;
                    }
                }
                // Lengths, then the joints' limits.
                for (int it = 0; it < kIter; ++it)
                {
                    auto hold = [&](int a, int b, float rest) {
                        const float wa = pin[a] ? 0.0f : 1.0f, wb = pin[b] ? 0.0f : 1.0f;
                        if (wa + wb <= 0.0f)
                            return;
                        float d[3];
                        Sub3(x[b], x[a], d);
                        const float l = sqrtf(Dot(d, d));
                        if (l < 1e-3f)
                            return;
                        const float c = (l - rest) / (l * (wa + wb));
                        for (int i = 0; i < 3; ++i)
                        {
                            x[a][i] += d[i] * c * wa;
                            x[b][i] -= d[i] * c * wb;
                        }
                    };
                    for (int a = 0; a < 6; ++a)
                        for (int b = a + 1; b < 6; ++b)
                            hold(a, b, len(a, b));
                    for (int l = 0; l < 4; ++l)
                    {
                        hold(kLimbP[l][0], kLimbP[l][1], len(kLimbP[l][0], kLimbP[l][1]));
                        hold(kLimbP[l][1], kLimbP[l][2], len(kLimbP[l][1], kLimbP[l][2]));
                    }
                    float tf[3][3];
                    TorsoFrame(x, tf);
                    TorsoTurn(tgt, x, rt);
                    for (int l = 0; l < 4; ++l)
                    {
                        const int* q = kLimbP[l];
                        // The thighs: within 25 deg behind the torso and 45 deg out (10 in).
                        if (l >= 2 && !pin[q[1]])
                        {
                            float t[3];
                            Sub3(x[q[1]], x[q[0]], t);
                            const float L = sqrtf(Dot(t, t));
                            float c[3] = {0, 0, 0};
                            for (int a = 0; a < 3; ++a)
                                for (int b = 0; b < 3; ++b)
                                    c[b] += tf[a][b] * t[a] / (L > 1e-3f ? L : 1.0f);
                            const float out = l == 2 ? 1.0f : -1.0f;  // her right leg out is +x
                            bool moved = false;
                            if (c[2] < -0.42f)
                            {
                                c[2] = -0.42f;
                                moved = true;
                            }
                            if (c[0] * out > 0.7f)
                            {
                                c[0] = 0.7f * out;
                                moved = true;
                            }
                            if (c[0] * out < -0.17f)
                            {
                                c[0] = -0.17f * out;
                                moved = true;
                            }
                            if (moved)
                            {
                                Unit(c);
                                float to[3];
                                for (int a = 0; a < 3; ++a)
                                    to[a] = x[q[0]][a] + (tf[a][0] * c[0] + tf[a][1] * c[1] + tf[a][2] * c[2]) * L;
                                place(q[1], to);
                            }
                        }
                        // Elbows forward only, knees back only, to 145 deg.
                        if (pin[q[2]])
                            continue;
                        float ru[3][3], fr[3], u[3], lw[3];
                        {
                            float uk[3], ukr[3], ux[3];
                            Sub3(tgt[q[1]], tgt[q[0]], uk);
                            MulV(rt, uk, ukr);
                            Sub3(x[q[1]], x[q[0]], ux);
                            Unit(ukr);
                            Unit(ux);
                            if (Dot(ukr, ux) < -0.9f)
                                continue;  // step 169: turned near half round, the front is unsure
                        }
                        UpperTurn(tgt, x, l, rt, ru);
                        MulV(ru, zk[l], fr);
                        Sub3(x[q[1]], x[q[0]], u);
                        Unit(u);
                        const float fu = Dot(fr, u);
                        for (int a = 0; a < 3; ++a)
                            fr[a] -= u[a] * fu;
                        Unit(fr);
                        if (l >= 2)
                            for (int a = 0; a < 3; ++a)
                                fr[a] = -fr[a];  // knees bend back
                        Sub3(x[q[2]], x[q[1]], lw);
                        const float L = sqrtf(Dot(lw, lw));
                        if (L < 1e-3f)
                            continue;
                        bool moved = false;
                        const float c = Dot(lw, fr);
                        if (c < 0.0f)
                        {
                            for (int a = 0; a < 3; ++a)
                                lw[a] -= fr[a] * c;
                            moved = true;
                        }
                        Unit(lw);
                        if (Dot(lw, u) < -0.82f)
                        {
                            for (int a = 0; a < 3; ++a)
                                lw[a] = -0.82f * u[a] + 0.57f * fr[a];
                            moved = true;
                        }
                        if (moved || Dot(lw, lw) < 0.5f)
                        {
                            if (Dot(lw, lw) < 0.5f)
                                memcpy(lw, u, sizeof(lw));
                            Unit(lw);
                            float to[3];
                            for (int a = 0; a < 3; ++a)
                                to[a] = x[q[1]][a] + lw[a] * L;
                            place(q[2], to);
                        }
                    }
                }
            }
            memcpy(g_rag.k, k, sizeof(k));
            {
                // Step 170: from the palm (as the placed feet).
                float wv[3], pv[3], d[3];
                WorldToView(p, x[0], wv);
                VrRoomToHeadCamera(g_gripPalm, pv);
                pv[2] += p.pull;
                Sub3(wv, pv, d);
                for (int a = 0; a < 3; ++a)
                    g_ragWaist[a] = p.rows[0][a] * d[0] + p.rows[1][a] * d[1] + p.rows[2][a] * d[2];
            }
            g_ragOk = true;
            g_ragW = g_ragW + dt / 0.25f > 1.0f ? 1.0f : g_ragW + dt / 0.25f;
            const float w = g_ragW * g_ragW * (3.0f - 2.0f * g_ragW);
            // Back onto the bones: each turned the shortest way from its posed direction to the rag doll's.
            float rw[15][3][3], rt[3][3];
            TorsoTurn(k, x, rt);
            for (int b = 0; b < 15; ++b)
                memcpy(rw[b], rt, sizeof(rt));
            for (int l = 0; l < 4; ++l)
            {
                const int* q = kLimbP[l];
                float ru[3][3], lk[3], lkr[3], lx[3], r[3][3], rl[3][3];
                UpperTurn(k, x, l, rt, ru);
                Sub3(k[q[2]], k[q[1]], lk);
                MulV(ru, lk, lkr);
                Sub3(x[q[2]], x[q[1]], lx);
                TurnBetween(lkr, lx, r);
                Mul(r, ru, rl);
                memcpy(rw[kLimbB[l][0]], ru, sizeof(ru));
                memcpy(rw[kLimbB[l][1]], rl, sizeof(rl));
                memcpy(rw[kLimbB[l][1] + 1], rl, sizeof(rl));  // hand / foot
            }
            float newT[15][3], newM[15][3][3];
            for (int b = 0; b < 15; ++b)
            {
                float rv[3][3], tmp[3][3], vt[3][3];
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        vt[i][j] = p.rows[j][i];
                Mul(p.rows, rw[b], tmp);
                Mul(tmp, vt, rv);
                Mul(rv, p.m[b], newM[b]);
                if (b == 8)
                {
                    float x0[3], d[3];
                    WorldToView(p, x[0], x0);
                    Sub3(p.t[8], p.t[0], d);
                    float e[3];
                    MulV(rv, d, e);
                    for (int i = 0; i < 3; ++i)
                        newT[b][i] = x0[i] + e[i];
                }
            }
            for (int i = 0; i < kRP; ++i)
                WorldToView(p, x[i], newT[kPBone[i]]);
            for (int b = 0; b < 15; ++b)
            {
                if (!_finite(newT[b][0] + newT[b][1] + newT[b][2] + newM[b][0][0] + newM[b][1][1] + newM[b][2][2]))
                {
                    g_rag.init = false;
                    return;
                }
            }
            for (int b = 0; b < 15; ++b)
            {
                float m[3][3];
                Blend(p.m[b], newM[b], w, m);
                memcpy(p.m[b], m, sizeof(m));
                for (int i = 0; i < 3; ++i)
                    p.t[b][i] += (newT[b][i] - p.t[b][i]) * w;
            }
            DCVR_LOG_FIRST(1, "body model: held, rag doll on (pinned at the grabbed part)");
        }
    }

    int BodyGripPick(const float palmRoom[3], float cm[4])
    {
        if (!BodyModelPosed() || g_pose.mode != 3 || !palmRoom)
            return -1;
        // Step 168: in the view, as the model is drawn (step 167's world points were off by the camera's pull
        // back, so all four looked as far, ~20-35 cm). The torso counts anywhere from the waist up to mid chest.
        float pv[3];
        VrRoomToHeadCamera(palmRoom, pv);
        pv[2] += g_pose.pull;
        float d[4];
        for (int k = 0; k < 4; ++k)
        {
            float a[3], e[3];
            Anchor(g_pose, k, a);
            Sub3(a, pv, e);
            d[k] = sqrtf(Dot(e, e));
        }
        {
            float mid[3], e[3];
            for (int i = 0; i < 3; ++i)
                mid[i] = (g_pose.t[0][i] + g_pose.t[7][i]) * 0.5f;
            Sub3(mid, pv, e);
            const float dm = sqrtf(Dot(e, e));
            d[0] = dm < d[0] ? dm : d[0];
        }
        const float upm = VrUnitsPerMetre() > 1.0f ? VrUnitsPerMetre() : 1000.0f;
        for (int k = 0; k < 4; ++k)
            cm[k] = d[k] * 100.0f / upm;
        // The torso unless a hand or the collar is clearly nearer (within 4 cm in the room, and under 0.6 of it).
        int type = kGripWaist;
        for (int k = 1; k < 4; ++k)
            if (d[k] < 0.6f * d[0] && d[k] < 0.04f * upm && (type == kGripWaist || d[k] < d[type]))
                type = k;
        return type;
    }

    bool BodyGripPoints(float waist[3], float collar[3], float handR[3], float handL[3])
    {
        if (!BodyModelPosed() || g_pose.mode != 3)
            return false;
        float v[3];
        Anchor(g_pose, kGripWaist, v);
        ToWorld(v, waist);
        Anchor(g_pose, kGripCollar, v);
        ToWorld(v, collar);
        Anchor(g_pose, kGripHandR, v);
        ToWorld(v, handR);
        Anchor(g_pose, kGripHandL, v);
        ToWorld(v, handL);
        return true;
    }

    bool BodyRagdollWaist(float w[3])
    {
        if (!g_ragOk)
            return false;
        memcpy(w, g_ragWaist, sizeof(g_ragWaist));
        return true;
    }

    bool BodyPlacedRoot(float root[3], float facing[2])
    {
        if (!g_placedOk)
            return false;
        memcpy(root, g_placedRoot, sizeof(g_placedRoot));
        memcpy(facing, g_placedFacing, sizeof(g_placedFacing));
        return true;
    }

    void BodyHeldGrip(int type, int phys, const float palmRoom[3], const float normalRoom[3])
    {
        g_gripPhys = phys == 0 ? 0 : 1;
        if (type >= 0 && palmRoom && normalRoom)
        {
            memcpy(g_gripPalm, palmRoom, sizeof(g_gripPalm));
            memcpy(g_gripNormal, normalRoom, sizeof(g_gripNormal));
        }
        g_gripType = palmRoom && normalRoom ? type : -1;
    }

    void BodyHeldTurn(bool on, const float turnWorld[3][3], const float palmRoom[3])
    {
        if (on && turnWorld && palmRoom)
        {
            memcpy(g_turnW, turnWorld, sizeof(g_turnW));
            memcpy(g_turnRoom, palmRoom, sizeof(g_turnRoom));
        }
        g_turnOn = on && turnWorld && palmRoom;
    }

    void BodyHeldSway(bool held, const float accelWorld[3])
    {
        if (held && accelWorld)
            memcpy(g_heldAccel, accelWorld, sizeof(g_heldAccel));
        g_heldNow = held;
    }

    void BodyPoseDone(int mode)
    {
        g_built.mode = mode;
        float g0[3][3], t0[3];  // step 167: the game's own chest, before the held pose turns it
        Orthonormal(g_built.m[0], g0);
        memcpy(t0, g_built.t[0], sizeof(t0));
        ApplyHeldPose(g_built);
        PlaceInHand(g_built, g0, t0);
        TurnWithHand(g_built);
        GripStage(g_built);
        Ragdoll(g_built);
        SwingLimbs(g_built);
        KneeGravity(g_built);
        g_built.tick = GetTickCount();
        g_builtReady = true;
    }

    void BodyPoseLatch()
    {
        if (!g_builtReady)
            return;
        g_pose = g_built;
        g_builtReady = false;
    }

    bool BodyModelPosed()
    {
        return g_pose.tick && GetTickCount() - g_pose.tick <= kPoseHoldMs;
    }

    namespace
    {
        // Step 136 ([diag] light_log, research): the lights the game uses on her, to dcvr_lights.txt beside
        // the DLL. The object renderer (0x44F560) loads, for each part, SetLightMatrix(part + 0x6C) and
        // SetColorMatrix(part + 0x8C) (3x3 s16, 4096 = 1.0), and once per object the GTE colour register
        // from object + 0xB0; ambient (back colour) and far colour are GTE 0x686EA4.. and 0x686EC4..
        // (ints). A line for the chest (bone 0), the gun hand (3) and the head (7) whenever that bone's
        // matrices change, and every 2 s; at most 6000 lines a session.
        void LightLog(int index, const uint8_t* bone)
        {
            if (!g_config.lightLog || (index != 0 && index != kHandRight && index != kHeadBone))
                return;
            static FILE* s_file = nullptr;
            static bool s_tried = false;
            static int s_lines = 0;
            static int16_t s_last[3][18];
            static DWORD s_when[3] = {}, s_start = 0;
            if (!s_tried)
            {
                s_tried = true;
                char path[MAX_PATH];
                snprintf(path, sizeof(path), "%s\\dcvr_lights.txt", g_dllDir);
                s_file = fopen(path, "w");
                s_start = GetTickCount();
                if (s_file)
                    fprintf(s_file, "; Dino Crisis VR light log (step 136). t = seconds; room = stage, room (hex word); "
                                    "bone chest / hand / head;\n; L = light matrix rows (part + 0x6C), C = colour matrix "
                                    "rows (part + 0x8C), both s16 with 4096 = 1.0;\n; amb = GTE back colour, far = GTE far "
                                    "colour (ints as loaded); rgbc = GTE colour register; pos = the bone's place in the "
                                    "view;\n; M = the bone's own matrix rows (s16).\n");
                Log(s_file ? "light log: writing dcvr_lights.txt" : "light log: could not create dcvr_lights.txt");
            }
            if (!s_file || s_lines >= 6000)
                return;
            const int slot = index == 0 ? 0 : (index == kHandRight ? 1 : 2);
            int16_t now[18];
            memcpy(now, bone + 0x6C, 18);
            memcpy(now + 9, bone + 0x8C, 18);
            const DWORD tick = GetTickCount();
            if (memcmp(now, s_last[slot], sizeof(now)) == 0 && tick - s_when[slot] < 2000)
                return;
            memcpy(s_last[slot], now, sizeof(now));
            s_when[slot] = tick;
            unsigned room = 0;
            const uint8_t* const* scratch = *(const uint8_t* const* const*)0x67E108;
            if (scratch && *scratch)
                room = *(const uint16_t*)(*scratch + 0x9AB0);
            const int32_t* amb = (const int32_t*)0x686EA4;
            const int32_t* far_ = (const int32_t*)0x686EC4;
            const int16_t* m = (const int16_t*)bone;
            const int32_t* t = (const int32_t*)(bone + 0x14);
            fprintf(s_file,
                    "t=%.2f room=%04X bone=%s L=(%d %d %d | %d %d %d | %d %d %d) C=(%d %d %d | %d %d %d | %d %d %d) "
                    "amb=(%d %d %d) far=(%d %d %d) rgbc=%08X pos=(%d %d %d) M=(%d %d %d | %d %d %d | %d %d %d)\n",
                    (tick - s_start) / 1000.0, room, slot == 0 ? "chest" : (slot == 1 ? "hand" : "head"), now[0], now[1],
                    now[2], now[3], now[4], now[5], now[6], now[7], now[8], now[9], now[10], now[11], now[12], now[13],
                    now[14], now[15], now[16], now[17], amb[0], amb[1], amb[2], far_[0], far_[1], far_[2],
                    *(const uint32_t*)0x686F08, t[0], t[1], t[2], m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8]);
            if (++s_lines % 20 == 0)
                fflush(s_file);
        }
    }

    bool BodyModelHolding()
    {
        return g_pose.holding;
    }

    void BodyModelBuild(const float fingers[2][3], const float (*angles)[5][3], const bool* tracked,
                        const GripPose* grip, bool gripFingers, float pull, bool offFingers)
    {
        Affine x[kMaxJoints];
        const int count = (int)g_joints.size();
        float headM[3][3];
        memcpy(headM, g_pose.m[kHeadBone], sizeof(headM));
        LookAtHead(headM);
        for (int i = 0; i < count; ++i)
        {
            const Joint& j = g_joints[i];
            if (j.bone >= 0)
            {
                if (grip && j.bone == kHandRight && !g_pose.gripApplied)
                {
                    // The grip tool: the hand turned and moved in the hand bone's own space first.
                    float mw[3][3];
                    Mul(g_pose.m[j.bone], grip->w, mw);
                    Mul(mw, j.c, x[i].m);
                    for (int a = 0; a < 3; ++a)
                        x[i].t[a] = g_pose.t[j.bone][a] + g_pose.m[j.bone][a][0] * grip->wt[0] +
                                    g_pose.m[j.bone][a][1] * grip->wt[1] + g_pose.m[j.bone][a][2] * grip->wt[2] -
                                    x[i].m[a][0] * j.pivot[0] - x[i].m[a][1] * j.pivot[1] - x[i].m[a][2] * j.pivot[2];
                    continue;
                }
                Mul(j.bone == kHeadBone ? headM : g_pose.m[j.bone], j.c, x[i].m);
                for (int a = 0; a < 3; ++a)
                    x[i].t[a] = g_pose.t[j.bone][a] - x[i].m[a][0] * j.pivot[0] - x[i].m[a][1] * j.pivot[1] -
                                x[i].m[a][2] * j.pivot[2];
                continue;
            }
            if (g_hairJoint[i])
            {
                x[i] = x[j.parent];  // the head's shape; the hair step turns it
                continue;
            }
            if (j.group == kGroupEye && j.parent >= 0 && j.parent < i)
            {
                EyeJoint(x[j.parent], j.pivot, x[i]);
                continue;
            }
            // A finger joint: its bend about its pivot, in the rest space, under its parent.
            const int side = g_side[i], group = j.group >= 1 && j.group <= 3 ? j.group - 1 : 0;
            const float amount = side >= 0 ? Clamp01(fingers[side][group]) : 0.0f;
            float bend = j.curl * (kCurlOpen + kCurlAngle * amount);
            if (group == 0)
                bend *= kThumbShare;
            // Tracked fingers (step 119): each joint takes the real finger's bend at that joint, from
            // straight to closed, each finger its own.
            const int fid = g_fingerOf[i], seg = g_fingerSeg[i];
            if (angles && tracked && side >= 0 && tracked[side] && fid >= 0 && seg >= 0)
            {
                const float a = fid == 5 ? (angles[side][2][seg] + angles[side][3][seg] + angles[side][4][seg]) / 3.0f
                                         : angles[side][fid][seg];
                bend = fid == 0 ? a * 0.85f : a;
            }
            float r[3][3];
            Rotation(j.axis, bend, r);
            // The grip tool's pose for this joint: bend, spread, twist (grip_pose.h).
            if ((side == 1 ? gripFingers : offFingers) && grip && g_gripKey[i][0])
                for (int k = 0; k < grip->count; ++k)
                    if (side == 1 ? strcmp(grip->key[k], g_gripKey[i]) == 0
                                  : (strncmp(grip->key[k], grip->offPrefix, strlen(grip->offPrefix)) == 0 &&
                                     strcmp(grip->key[k] + strlen(grip->offPrefix), g_gripKey[i]) == 0))
                    {
                        const float* v = grip->value[k];
                        const float b = v[0] + (strncmp(g_gripKey[i], "index_", 6) == 0 ? grip->trigger * pull : 0.0f);
                        float rb[3][3], rs[3][3], rt[3][3], tmp[3][3];
                        Rotation(g_gripAxis[i], b, rb);
                        Rotation(g_gripSpread[i], v[1], rs);
                        Rotation(g_gripDir[i], v[2], rt);
                        Mul(rb, rs, tmp);
                        Mul(tmp, rt, r);
                        break;
                    }
            Affine l;
            memcpy(l.m, r, sizeof(r));
            for (int a = 0; a < 3; ++a)
                l.t[a] = j.pivot[a] - r[a][0] * j.pivot[0] - r[a][1] * j.pivot[1] - r[a][2] * j.pivot[2];
            const Affine& p = x[j.parent];
            Mul(p.m, l.m, x[i].m);
            Apply(p, l.t, x[i].t);
        }
        for (int b = 0; b < kBones; ++b)
            g_hideBone[b] = g_pose.mode == 1 ? b == kHeadBone
                                             : (g_pose.mode == 2 ? !(b == 2 || b == 3 || b == 5 || b == 6) : false);
        // The hand's roll against the forearm is shared along the forearm, as a real
        // one's bones share it: none at the elbow, all of it at the wrist.
        float twistAxis[2][3], twistLen[2], twistAngle[2];
        for (int s = 0; s < 2; ++s)
        {
            const int fore = s ? kForeRight : kForeLeft, hand = s ? kHandRight : kHandLeft;
            float f[3], h[3], c[3];
            twistAngle[s] = 0.0f;
            twistLen[s] = 1.0f;
            for (int a = 0; a < 3; ++a)
            {
                twistAxis[s][a] = g_pose.t[hand][a] - g_pose.t[fore][a];
                f[a] = x[fore].m[a][2];  // the rest pose's +z, across both
                h[a] = x[hand].m[a][2];
            }
            twistLen[s] = sqrtf(Dot(twistAxis[s], twistAxis[s]));
            if (!Norm(twistAxis[s]))
                continue;
            const float kf = Dot(f, twistAxis[s]), kh = Dot(h, twistAxis[s]);
            for (int a = 0; a < 3; ++a)
            {
                f[a] -= twistAxis[s][a] * kf;
                h[a] -= twistAxis[s][a] * kh;
            }
            if (!Norm(f) || !Norm(h))
                continue;
            c[0] = f[1] * h[2] - f[2] * h[1];
            c[1] = f[2] * h[0] - f[0] * h[2];
            c[2] = f[0] * h[1] - f[1] * h[0];
            const float angle = atan2f(Dot(c, twistAxis[s]), Dot(f, h));
            twistAngle[s] = angle > kTwistMax ? kTwistMax : (angle < -kTwistMax ? -kTwistMax : angle);
        }
        // Soft parts: each centre on the chest (the glutes' on the hips), into the world, the
        // spring stepped, its lag back into the view.
        float softOffset[4][3] = {};
        const bool soft = g_haveSoft && g_config.bodySoft && g_config.bodySoftAmount * g_packSoft > 0.0f;
        const bool glute = g_haveGlute && g_config.bodySoft && g_config.bodySoftAmount * g_packGlute > 0.0f;
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        const float dt = g_springLast.QuadPart ? (float)((double)(now.QuadPart - g_springLast.QuadPart) / freq.QuadPart) : 0.0f;
        g_springLast = now;
        if (g_hairOn && g_config.bodyHair)
            HairStep(x, dt);
        else
            for (int c = 0; c < g_chainCount; ++c)
                g_chains[c].valid = false;
        {
            for (int s = 0; s < 4; ++s)
            {
                const bool on = s < 2 ? soft : glute;
                if (!on)
                {
                    g_spring[s].valid = false;
                    continue;
                }
                float anchor[3], target[3];
                Apply(s < 2 ? x[0] : x[kHipsBone], s < 2 ? g_softCentre[s] : g_gluteCentre[s - 2], anchor);
                ToWorld(anchor, target);
                float lag[3];
                SpringStep(g_spring[s], target, dt, g_config.bodySoftAmount * (s < 2 ? g_packSoft : g_packGlute), lag);
                ToView(lag, softOffset[s], false);
                TouchStep(s, target, dt);
                float tv[3];
                ToView(g_touch[s].pos, tv, false);
                for (int a = 0; a < 3; ++a)
                    softOffset[s][a] += tv[a];
            }
            TouchFinish();
        }
        const float light = g_config.bodyModelLight;
        // Game lights (step 141): a shading = ao pack in Soft or Sharp (step 142: Soft wraps each light
        // round, Sharp is the game's own); each vertex lit with its bones' own lights (the lamp's
        // direction and strength differ head to hand), blended by its weights. Bones without lights this
        // build take the chest's; none at all, the made-up light of the same mode.
        const int lightMode = g_config.modelLighting;
        const float wrap = lightMode == 1 ? kSoftWrap : 0.0f;
        int litFrom[kBones];
        bool gameLights = g_packGameLights && (lightMode == 1 || lightMode == 2);
        if (gameLights)
        {
            const int fallback = g_pose.lit[0] ? 0 : -1;
            gameLights = false;
            for (int b = 0; b < kBones; ++b)
            {
                litFrom[b] = g_pose.lit[b] ? b : fallback;
                gameLights = gameLights || litFrom[b] >= 0;
            }
        }
        const bool firstPerson = g_pose.mode == 1 || g_pose.mode == 2;
        double handSum[2][3] = {};
        int handCount[2] = {0, 0};
        const float r2 = kHeadRadius * kHeadRadius;
        const size_t n = g_verts.size();
        for (size_t i = 0; i < n; ++i)
        {
            const Vertex& v = g_verts[i];
            float o[3] = {0.0f, 0.0f, 0.0f};
            for (int k = 0; k < 4 && v.weight[k] > 0.0f; ++k)
            {
                float q[3];
                Apply(x[v.joint[k]], v.p, q);
                if (v.joint[k] == kForeLeft || v.joint[k] == kForeRight)
                {
                    const int s = v.joint[k] == kForeRight ? 1 : 0;
                    const float* from = g_pose.t[v.joint[k]];
                    float rel[3] = {q[0] - from[0], q[1] - from[1], q[2] - from[2]};
                    const float t = twistLen[s] > 1.0f ? Clamp01(Dot(rel, twistAxis[s]) / twistLen[s]) : 0.0f;
                    float r[3][3];
                    Rotation(twistAxis[s], twistAngle[s] * t, r);
                    for (int a = 0; a < 3; ++a)
                        q[a] = from[a] + r[a][0] * rel[0] + r[a][1] * rel[1] + r[a][2] * rel[2];
                }
                for (int a = 0; a < 3; ++a)
                    o[a] += q[a] * v.weight[k];
            }
            if (soft)
                for (int s = 0; s < 2; ++s)
                {
                    const float w = g_softWeight[i * 2 + s];
                    for (int a = 0; a < 3 && w > 0.0f; ++a)
                        o[a] += softOffset[s][a] * w;
                }
            if (glute)
                for (int s = 0; s < 2; ++s)
                {
                    const float w = g_gluteWeight[i * 2 + s];
                    for (int a = 0; a < 3 && w > 0.0f; ++a)
                        o[a] += softOffset[s + 2][a] * w;
                }
            g_posed[i * 3] = o[0];
            g_posed[i * 3 + 1] = o[1];
            g_posed[i * 3 + 2] = o[2];
            {
                const int root = g_root[v.joint[0]];
                const int hs = root == kHandLeft ? 0 : (root == kHandRight ? 1 : -1);
                if (hs >= 0)
                {
                    for (int a = 0; a < 3; ++a)
                        handSum[hs][a] += o[a];
                    ++handCount[hs];
                }
            }
            const Affine& d = x[v.joint[0]];
            float nv[3];
            for (int a = 0; a < 3; ++a)
                nv[a] = d.m[a][0] * v.n[0] + d.m[a][1] * v.n[1] + d.m[a][2] * v.n[2];
            if (gameLights)
            {
                const float nl = sqrtf(nv[0] * nv[0] + nv[1] * nv[1] + nv[2] * nv[2]);
                const float un[3] = {nv[0] / (nl > 1e-6f ? nl : 1.0f), nv[1] / (nl > 1e-6f ? nl : 1.0f),
                                     nv[2] / (nl > 1e-6f ? nl : 1.0f)};
                float rgb[3] = {0.0f, 0.0f, 0.0f}, wsum = 0.0f;
                for (int k = 0; k < 4 && v.weight[k] > 0.0f; ++k)
                {
                    const int gb = g_joints[g_root[v.joint[k]]].bone;
                    const int b = gb >= 0 && gb < kBones ? litFrom[gb] : -1;
                    if (b < 0)
                        continue;
                    float c[3];
                    GameShade(g_pose.lightL[b], g_pose.lightC[b], g_pose.amb, un, wrap, c);
                    for (int a = 0; a < 3; ++a)
                        rgb[a] += c[a] * v.weight[k];
                    wsum += v.weight[k];
                }
                DWORD ch[3];
                for (int a = 0; a < 3; ++a)
                {
                    const float s = wsum > 0.0f ? rgb[a] / wsum * g_packGameLight : g_packGameLight;
                    ch[a] = (DWORD)((s > 1.0f ? 1.0f : (s < 0.0f ? 0.0f : s)) * 255.0f);
                }
                g_colour[i] = 0xFF000000u | (ch[0] << 16) | (ch[1] << 8) | ch[2];
            }
            else
            {
                const float shade = ModelShade(nv, g_pose.down, light, lightMode);
                const DWORD grey = (DWORD)(shade * 255.0f);
                g_colour[i] = 0xFF000000u | (grey << 16) | (grey << 8) | grey;
            }
            // Without the head, its hair still shows, but not near the eyes.
            const bool hair = g_hairJoint[v.joint[0]];
            bool hide = g_hideBone[g_root[v.joint[0]]] && !(hair && g_pose.mode == 1);
            if (firstPerson && !hide)
            {
                const float dz = o[2] - g_pose.pull;
                hide = o[0] * o[0] + o[1] * o[1] + dz * dz < (hair ? kHairClear * kHairClear : r2);  // the part at the eyes
            }
            g_hideVertex[i] = hide ? 1 : 0;
        }
        for (int h = 0; h < 2; ++h)
        {
            g_palmValid[h] = handCount[h] > 0;
            if (!g_palmValid[h])
                continue;
            const float mean[3] = {(float)(handSum[h][0] / handCount[h]), (float)(handSum[h][1] / handCount[h]),
                                   (float)(handSum[h][2] / handCount[h])};
            ToWorld(mean, g_palmWorld[h]);
        }
        // Step 143: the controller hands instead, their palm from the room into her view space (the head's
        // space with the camera's pull back added) and on to the world as her own hands'.
        if (g_touchCtrl && !g_touchTracked)
            for (int h = 0; h < 2; ++h)
            {
                float room[3], head[3];
                g_palmValid[h] = ControllerHandPalm(g_physOfSide[h], room);
                if (!g_palmValid[h])
                    continue;
                VrRoomToHeadCamera(room, head);
                head[2] += g_pose.pull;
                ToWorld(head, g_palmWorld[h]);
                g_palmValid[h] = _finite(g_palmWorld[h][0] + g_palmWorld[h][1] + g_palmWorld[h][2]) != 0;
            }
    }

    void BodyTouchHands(const int physOfSide[2], bool tracked, bool controllers)
    {
        if (controllers != g_touchCtrl)
            Log("soft body: the controller hands %s", controllers ? "touch her (third person / fixed camera)" : "no longer touch");
        g_touchCtrl = controllers;
        g_physOfSide[0] = physOfSide[0] ? 1 : 0;
        g_physOfSide[1] = physOfSide[1] ? 1 : 0;
        g_touchTracked = tracked;
    }

    bool BodySoftNear(int phys)
    {
        return phys >= 0 && phys < 2 && g_softNear[phys];
    }

    int BodyModelBatches()
    {
        return (int)g_batches.size();
    }

    bool BodyModelBatch(int batch, IDirect3DDevice9* device, std::vector<ModelVertex>& out, IDirect3DTexture9** tex,
                        bool* alphaTest)
    {
        const Batch& b = g_batches[batch];
        Texture& t = g_textures[b.texture];
        if (!t.tex)
        {
            D3DLOCKED_RECT lock;
            if (FAILED(device->CreateTexture(t.w, t.h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t.tex, nullptr)) ||
                FAILED(t.tex->LockRect(0, &lock, nullptr, 0)))
            {
                Log("body model: no texture, the game's model comes back");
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
        for (uint32_t i = 0; i + 2 < b.count; i += 3)
        {
            const uint16_t* id = &g_indices[b.first + i];
            if (g_hideVertex[id[0]] || g_hideVertex[id[1]] || g_hideVertex[id[2]])
                continue;
            for (int c = 0; c < 3; ++c)
            {
                ModelVertex m;
                memcpy(m.p, &g_posed[(size_t)id[c] * 3], sizeof(m.p));
                m.u = g_verts[id[c]].uv[0];
                m.v = g_verts[id[c]].uv[1];
                m.colour = g_colour[id[c]];
                m.id = id[c];
                out.push_back(m);
            }
        }
        *tex = t.tex;
        *alphaTest = (b.flags & 1) != 0;
        return !out.empty();
    }

    // The game's own model (step 94): no breast bones and 36 chest vertices, so the
    // chest's front-most vertices at bust height are moved by the same springs, in the
    // bone's own space, for the time the game transforms them.
    namespace
    {
        const int kGameChestMax = 128;
        const float kGameSoftRadius = 95.0f;
        const void* g_gameVerts = nullptr;
        int g_gameCount = 0;
        float g_gameWeight[kGameChestMax][2];
        float g_gameCentre[2][3];
        bool g_gameHave[2] = {false, false};
        int16_t g_gameSaved[kGameChestMax][3];
        int16_t* g_gameMoved = nullptr;
        Spring g_gameSpring[2];
        LARGE_INTEGER g_gameLast = {};

        void GameSoftFind(const int16_t* v, int count)
        {
            for (int s = 0; s < 2; ++s)
            {
                const float sign = s == 1 ? 1.0f : -1.0f;  // x is her right
                int tip = -1;
                for (int k = 0; k < count; ++k)
                {
                    const int16_t* p = v + k * 4;
                    if (p[1] > -260 && p[1] < -120 && p[0] * sign > 15.0f && (tip < 0 || p[2] > v[tip * 4 + 2]))
                        tip = k;
                }
                g_gameHave[s] = tip >= 0;
                int moved = 0;
                if (tip >= 0)
                {
                    g_gameCentre[s][0] = v[tip * 4];
                    g_gameCentre[s][1] = v[tip * 4 + 1];
                    g_gameCentre[s][2] = v[tip * 4 + 2] - 0.5f * kGameSoftRadius;
                }
                for (int k = 0; k < count; ++k)
                {
                    g_gameWeight[k][s] = 0.0f;
                    if (tip < 0)
                        continue;
                    const int16_t* p = v + k * 4;
                    const float d[3] = {p[0] - g_gameCentre[s][0], p[1] - g_gameCentre[s][1], p[2] - g_gameCentre[s][2]};
                    const float dist = sqrtf(Dot(d, d));
                    if (dist >= kGameSoftRadius || d[2] <= -0.15f * kGameSoftRadius || p[0] * sign < 0.0f)
                        continue;
                    const float t = Clamp01((kGameSoftRadius - dist) / (0.6f * kGameSoftRadius));
                    g_gameWeight[k][s] = t * t * (3.0f - 2.0f * t);
                    ++moved;
                }
                Log("soft body: game model, %s side, %d of %d chest vertices", s ? "right" : "left", moved, count);
            }
        }
    }

    void BodyGameSoftRestore()
    {
        if (!g_gameMoved)
            return;
        __try
        {
            for (int k = 0; k < g_gameCount; ++k)
                memcpy(g_gameMoved + k * 4, g_gameSaved[k], sizeof(g_gameSaved[k]));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        g_gameMoved = nullptr;
    }

    void BodyGameSoft(const uint8_t* chest, const void* mesh, int count)
    {
        BodyGameSoftRestore();
        if (!g_config.bodySoft || g_config.bodySoftAmount <= 0.0f || BodyModelOn() || !mesh || count <= 0 ||
            count > kGameChestMax)
        {
            g_gameSpring[0].valid = g_gameSpring[1].valid = false;
            return;
        }
        __try
        {
            int16_t* v = *(int16_t* const*)mesh;  // the mesh's vertices, SVECTORs, bone by bone
            if (!v)
                return;
            if (v != g_gameVerts || count != g_gameCount)
            {
                g_gameVerts = v;
                g_gameCount = count;
                GameSoftFind(v, count);
            }
            LARGE_INTEGER now, freq;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&freq);
            const float dt = g_gameLast.QuadPart ? (float)((double)(now.QuadPart - g_gameLast.QuadPart) / freq.QuadPart) : 0.0f;
            g_gameLast = now;
            const int16_t* sm = (const int16_t*)chest;
            const int32_t* st = (const int32_t*)(chest + 0x14);
            float m[3][3], t[3];
            for (int i = 0; i < 3; ++i)
            {
                t[i] = (float)st[i];
                for (int j = 0; j < 3; ++j)
                    m[i][j] = sm[i * 3 + j] / 4096.0f;
            }
            float local[2][3] = {};
            for (int s = 0; s < 2; ++s)
            {
                if (!g_gameHave[s])
                    continue;
                float anchor[3], rel[3], target[3], lag[3], view[3];
                for (int a = 0; a < 3; ++a)
                    anchor[a] = t[a] + m[a][0] * g_gameCentre[s][0] + m[a][1] * g_gameCentre[s][1] + m[a][2] * g_gameCentre[s][2];
                for (int a = 0; a < 3; ++a)
                    rel[a] = anchor[a] - g_built.trans[a];
                for (int a = 0; a < 3; ++a)
                    target[a] = g_built.rows[0][a] * rel[0] + g_built.rows[1][a] * rel[1] + g_built.rows[2][a] * rel[2];
                SpringStep(g_gameSpring[s], target, dt, g_config.bodySoftAmount, lag);
                for (int a = 0; a < 3; ++a)
                    view[a] = g_built.rows[a][0] * lag[0] + g_built.rows[a][1] * lag[1] + g_built.rows[a][2] * lag[2];
                for (int a = 0; a < 3; ++a)
                    local[s][a] = m[0][a] * view[0] + m[1][a] * view[1] + m[2][a] * view[2];
            }
            for (int k = 0; k < count; ++k)
            {
                int16_t* p = v + k * 4;
                memcpy(g_gameSaved[k], p, sizeof(g_gameSaved[k]));
                for (int a = 0; a < 3; ++a)
                {
                    const float d = local[0][a] * g_gameWeight[k][0] + local[1][a] * g_gameWeight[k][1];
                    const int q = p[a] + (int)lrintf(d);
                    p[a] = (int16_t)(q < -32768 ? -32768 : (q > 32767 ? 32767 : q));
                }
            }
            g_gameMoved = v;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_gameMoved = nullptr;
        }
    }
}
