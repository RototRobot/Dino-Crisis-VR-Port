#include "hand_debug.h"
#include "controller_hands.h"
#include "steamvr_input.h"
#include "vr_input.h"
#include "vr_session.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <vector>

namespace dcvr
{
    namespace
    {
        bool g_on = false;
        DWORD g_recordAt = 0, g_recordedAt = 0, g_recordSpan = 10000;
        unsigned g_recordings = 0;

        // OpenVR's hand skeleton: each bone's parent (-1 none); 26..30 are helpers, not drawn.
        const int kBones = 31;
        const int kParent[kBones] = {-1, 0, 1, 2, 3, 4, 1, 6, 7, 8, 9, 1, 11, 12, 13, 14, 1, 16, 17, 18, 19,
                                     1, 21, 22, 23, 24, -1, -1, -1, -1, -1};

        struct V
        {
            float x, y, z, rhw;
            DWORD c;
        };
        std::vector<V> g_tris;

        // A segment as a screen-space strip in both eyes (pixels wide), into g_tris.
        void Segment(const float a[3], const float b[3], float px, DWORD colour, unsigned width, unsigned height)
        {
            const float half = width * 0.5f;
            for (int eye = 0; eye < 2; ++eye)
            {
                float tan[4], ea[3], eb[3];
                VrEyeTangents(eye, tan);
                VrRoomToEye(eye, a, ea);
                VrRoomToEye(eye, b, eb);
                const float qa[3] = {ea[0], -ea[1], -ea[2]}, qb[3] = {eb[0], -eb[1], -eb[2]};
                if (qa[2] < 0.03f || qb[2] < 0.03f)
                    continue;
                const float ax = (qa[0] / qa[2] - tan[0]) / (tan[1] - tan[0]) * half + (eye ? half : 0.0f);
                const float ay = (qa[1] / qa[2] - tan[2]) / (tan[3] - tan[2]) * height;
                const float bx = (qb[0] / qb[2] - tan[0]) / (tan[1] - tan[0]) * half + (eye ? half : 0.0f);
                const float by = (qb[1] / qb[2] - tan[2]) / (tan[3] - tan[2]) * height;
                float nx = -(by - ay), ny = bx - ax;
                const float nl = sqrtf(nx * nx + ny * ny);
                if (nl < 1e-3f)
                {
                    nx = px;  // a dot
                    ny = 0.0f;
                    const V d[6] = {{ax - px, ay - px, 0, 1, colour}, {ax + px, ay - px, 0, 1, colour}, {ax - px, ay + px, 0, 1, colour},
                                    {ax - px, ay + px, 0, 1, colour}, {ax + px, ay - px, 0, 1, colour}, {ax + px, ay + px, 0, 1, colour}};
                    g_tris.insert(g_tris.end(), d, d + 6);
                    continue;
                }
                nx = nx / nl * px;
                ny = ny / nl * px;
                const V l[6] = {{ax - nx, ay - ny, 0, 1, colour}, {ax + nx, ay + ny, 0, 1, colour}, {bx - nx, by - ny, 0, 1, colour},
                                {bx - nx, by - ny, 0, 1, colour}, {ax + nx, ay + ny, 0, 1, colour}, {bx + nx, by + ny, 0, 1, colour}};
                g_tris.insert(g_tris.end(), l, l + 6);
            }
        }

        // A point of the hand's model space in the room.
        void ToRoom(const float o[3], const float X[3], const float Y[3], const float Z[3], float x, float y, float z, float out[3])
        {
            for (int i = 0; i < 3; ++i)
                out[i] = o[i] + X[i] * x + Y[i] * y + Z[i] * z;
        }

        void Record()
        {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\dcvr_hand_poses.txt", g_dllDir);
            FILE* f = fopen(path, "a");
            if (!f)
            {
                Log("hand debug: could not write %s", path);
                return;
            }
            SYSTEMTIME t;
            GetLocalTime(&t);
            ++g_recordings;
            fprintf(f, "# pose %u, %04d-%02d-%02d %02d:%02d:%02d\n", g_recordings, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                    t.wSecond);
            for (int h = 0; h < 2; ++h)
            {
                vr::VRBoneTransform_t b[kBones];
                float curls[5], splays[4];
                int level = 0;
                if (!SvrInputSkeleton(h, b, curls, splays, &level))
                {
                    fprintf(f, "%s none\n", h ? "right" : "left");
                    continue;
                }
                fprintf(f, "%s level %d curls %.3f %.3f %.3f %.3f %.3f splays %.3f %.3f %.3f %.3f given %.3f %.3f %.3f\n",
                        h ? "right" : "left", level, curls[0], curls[1], curls[2], curls[3], curls[4], splays[0], splays[1],
                        splays[2], splays[3], VrInputFinger(h, 0), VrInputFinger(h, 1), VrInputFinger(h, 2));
                for (int i = 0; i < kBones; ++i)
                    fprintf(f, "  bone %2d pos %.4f %.4f %.4f rot %.4f %.4f %.4f %.4f\n", i, b[i].position.v[0], b[i].position.v[1],
                            b[i].position.v[2], b[i].orientation.w, b[i].orientation.x, b[i].orientation.y, b[i].orientation.z);
            }
            fclose(f);
            Log("hand debug: pose %u recorded into %s", g_recordings, path);
        }
    }

    bool HandDebugOn()
    {
        return g_on;
    }

    void HandDebugSet(bool on)
    {
        if (on != g_on)
            Log("hand debug: %s%s", on ? "on (the game gets no controller input)" : "off",
                on && !g_config.steamvrInput ? " -- no skeleton without [controls] steamvr_input = 1" : "");
        g_on = on;
        g_recordAt = 0;
    }

    void HandDebugRecord()
    {
        if (g_recordAt)
            return;  // one countdown at a time (step 118: each press restarted it, unseen)
        // Long enough to put the controllers down and make the pose with bare hands (step 117).
        const int s = g_config.poseDelay < 1 ? 1 : (g_config.poseDelay > 60 ? 60 : g_config.poseDelay);
        g_recordAt = GetTickCount() + s * 1000;
        g_recordSpan = s * 1000;
        MessageBeep(MB_ICONASTERISK);  // heard in the headset: the countdown starts
        Log("hand debug: recording both hands in %d s", s);
    }

    void HandDebugDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        if (!g_on || !eyeTarget || !width || !height)
            return;
        const DWORD now = GetTickCount();
        if (g_recordAt && (int)(now - g_recordAt) >= 0)
        {
            g_recordAt = 0;
            g_recordedAt = now;
            Record();
            MessageBeep(MB_OK);  // and it is taken
        }
        g_tris.clear();
        for (int h = 0; h < 2; ++h)
        {
            float o[3], X[3], Y[3], Z[3];
            if (!ControllerFrame(h, o, X, Y, Z))
                continue;
            vr::VRBoneTransform_t b[kBones];
            float curls[5] = {}, splays[4] = {};
            int level = 0;
            const bool have = SvrInputSkeleton(h, b, curls, splays, &level);
            if (have)
            {
                // The skeleton: bones green (brighter when optically tracked), joints yellow.
                const DWORD bone = level == 2 ? 0xFF40FF60 : (level == 1 ? 0xFF40C0A0 : 0xFF308040);
                for (int i = 1; i < 26; ++i)
                {
                    float a[3], p[3];
                    ToRoom(o, X, Y, Z, b[i].position.v[0], b[i].position.v[1], b[i].position.v[2], a);
                    if (kParent[i] > 0)
                    {
                        const int k = kParent[i];
                        ToRoom(o, X, Y, Z, b[k].position.v[0], b[k].position.v[1], b[k].position.v[2], p);
                        Segment(p, a, 1.5f, bone, width, height);
                    }
                    Segment(a, a, 2.5f, 0xFFFFE040, width, height);
                }
            }
            // Bars over the hand: SteamVR's five curls (green), what Regina's hand gets (red).
            for (int i = 0; i < 5; ++i)
            {
                float a[3], c[3];
                const float x = (i - 2) * 0.012f;
                ToRoom(o, X, Y, Z, x, 0.07f, 0.0f, a);
                ToRoom(o, X, Y, Z, x, 0.07f + 0.05f * (have ? curls[i] : 0.0f), 0.0f, c);
                Segment(a, a, 1.0f, 0xFF606060, width, height);
                if (have)
                    Segment(a, c, 3.0f, 0xFF40FF60, width, height);
            }
            for (int i = 0; i < 3; ++i)
            {
                float a[3], c[3];
                const float x = (i - 1) * 0.012f;
                ToRoom(o, X, Y, Z, x, 0.14f, 0.0f, a);
                ToRoom(o, X, Y, Z, x, 0.14f + 0.05f * VrInputFinger(h, i), 0.0f, c);
                Segment(a, a, 1.0f, 0xFF606060, width, height);
                Segment(a, c, 3.0f, 0xFFFF5040, width, height);
            }
            // The recording: a white bar running down over the 3 s, a flash when it is taken.
            if (g_recordAt || now - g_recordedAt < 500)
            {
                const float left = g_recordAt ? (float)(LONG)(g_recordAt - now) / (float)g_recordSpan : 1.0f;
                float a[3], c[3];
                ToRoom(o, X, Y, Z, -0.04f, 0.21f, 0.0f, a);
                ToRoom(o, X, Y, Z, -0.04f + 0.08f * (left < 0.0f ? 0.0f : left), 0.21f, 0.0f, c);
                Segment(a, c, g_recordAt ? 3.0f : 6.0f, 0xFFFFFFFF, width, height);
            }
        }
        // The countdown in front of the eyes too (step 118: above the hands it went unseen): a white bar
        // 30 cm wide running down, 45 cm ahead and a little low; a broad flash when it is taken.
        if (g_recordAt || now - g_recordedAt < 600)
        {
            float head[3], fwd[3];
            if (VrHeadInRoom(head, fwd))
            {
                float f[3] = {fwd[0], 0.0f, fwd[2]};
                const float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
                if (l > 1e-3f)
                {
                    f[0] /= l;
                    f[2] /= l;
                    const float right[3] = {-f[2], 0.0f, f[0]};
                    const float left = g_recordAt ? (float)(LONG)(g_recordAt - now) / (float)g_recordSpan : 1.0f;
                    float a[3], c[3];
                    for (int i = 0; i < 3; ++i)
                    {
                        a[i] = head[i] + f[i] * 0.45f - right[i] * 0.15f;
                        c[i] = a[i] + right[i] * 0.30f * (left < 0.0f ? 0.0f : left);
                    }
                    a[1] -= 0.08f;
                    c[1] -= 0.08f;
                    Segment(a, c, g_recordAt ? 6.0f : 20.0f, g_recordAt ? 0xFFFFFFFF : 0xFF40FF60, width, height);
                }
            }
        }
        if (g_tris.empty())
            return;

        // Over everything, no depth.
        IDirect3DSurface9* oldRt = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        IDirect3DBaseTexture9* oldTex = nullptr;
        IDirect3DPixelShader9* oldPs = nullptr;
        IDirect3DVertexShader9* oldVs = nullptr;
        IDirect3DVertexDeclaration9* oldDecl = nullptr;
        DWORD oldFvf = 0;
        D3DVIEWPORT9 oldVp;
        device->GetRenderTarget(0, &oldRt);
        device->GetDepthStencilSurface(&oldDepth);
        device->GetTexture(0, &oldTex);
        device->GetPixelShader(&oldPs);
        device->GetVertexShader(&oldVs);
        device->GetVertexDeclaration(&oldDecl);
        device->GetFVF(&oldFvf);
        device->GetViewport(&oldVp);
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_CULLMODE,
                                                 D3DRS_ALPHATESTENABLE, D3DRS_COLORWRITEENABLE, D3DRS_SCISSORTESTENABLE,
                                                 D3DRS_FOGENABLE, D3DRS_LIGHTING};
        const int nRs = (int)(sizeof(kRs) / sizeof(kRs[0]));
        DWORD oldRs[sizeof(kRs) / sizeof(kRs[0])];
        for (int i = 0; i < nRs; ++i)
            device->GetRenderState(kRs[i], &oldRs[i]);
        static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
        DWORD oldTs[4];
        for (int i = 0; i < 4; ++i)
            device->GetTextureStageState(0, kTs[i], &oldTs[i]);

        device->SetRenderTarget(0, eyeTarget);
        device->SetDepthStencilSurface(nullptr);
        device->SetTexture(0, nullptr);
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_tris.size() / 3), g_tris.data(), sizeof(V));
        DCVR_LOG_FIRST(1, "hand debug: skeleton drawn");

        for (int i = 0; i < 4; ++i)
            device->SetTextureStageState(0, kTs[i], oldTs[i]);
        for (int i = 0; i < nRs; ++i)
            device->SetRenderState(kRs[i], oldRs[i]);
        if (oldDecl)
            device->SetVertexDeclaration(oldDecl);
        else
            device->SetFVF(oldFvf);
        device->SetVertexShader(oldVs);
        device->SetPixelShader(oldPs);
        device->SetTexture(0, oldTex);
        device->SetRenderTarget(0, oldRt);
        device->SetDepthStencilSurface(oldDepth);
        device->SetViewport(&oldVp);
        if (oldRt)
            oldRt->Release();
        if (oldDepth)
            oldDepth->Release();
        if (oldTex)
            oldTex->Release();
        if (oldPs)
            oldPs->Release();
        if (oldVs)
            oldVs->Release();
        if (oldDecl)
            oldDecl->Release();
    }
}
