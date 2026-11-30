#include "controller_hands.h"
#include "stereo.h"
#include "held_pose.h"
#include "head_camera.h"
#include "vr_input.h"
#include "mod_files.h"
#include "vr_session.h"
#include "vr_submit.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace dcvr
{
    namespace
    {
        struct Tri
        {
            float p[3][3], n[3][3];  // the right hand, the controller's space (OpenVR axes), metres
        };
        struct V
        {
            float x, y, z, rhw;
            DWORD c;
        };

        bool g_tried = false, g_ok = false;
        std::vector<Tri> g_tris;
        std::vector<DWORD> g_cols;  // step 144: 3 per triangle (file version 2), else empty
        // Step 145 (file version 3): per triangle, per finger group (thumb, index, the other three), halfway then
        // fully curled: the change of p[9] then n[9] from the open hand. Empty for older packs.
        const size_t kCurlFloats = 3 * 2 * 18;
        std::vector<float> g_curl;
        float g_off[3] = {0.0f, 0.0f, 0.0f};  // metres, the right hand's (x right, y up, z back)
        float g_tilt = 0.0f;                   // radians, fingers down
        float g_light = 1.0f;
        float g_centre[3] = {0.0f, 0.0f, 0.0f};  // the right hand's mean vertex, its own space
        std::vector<V> g_out, g_outR;  // the left eye's triangles, the right eye's (step 157: drawn apart)

        void Load()
        {
            g_tried = true;
            char path[MAX_PATH], pack[MAX_PATH];
            if (!ModFind("hands", "hands.bin", path, sizeof(path), pack, sizeof(pack)))
                return;
            FILE* f = fopen(path, "rb");
            if (!f)
                return;
            char magic[4];
            uint32_t version = 0, count = 0;
            bool ok = fread(magic, 4, 1, f) == 1 && memcmp(magic, "DCHN", 4) == 0 && fread(&version, 4, 1, f) == 1 &&
                      version >= 1 && version <= 3 && fread(&count, 4, 1, f) == 1 && count && count <= 100000;
            if (ok)
            {
                g_tris.resize(count);
                if (version == 1)
                    ok = fread(g_tris.data(), sizeof(Tri), count, f) == count;
                else
                {
                    // Version 2 (tools/hand_from_rig.py): each triangle's corners also carry an ARGB colour.
                    g_cols.resize(3 * (size_t)count);
                    if (version == 3)
                        g_curl.resize(kCurlFloats * count);
                    for (uint32_t i = 0; i < count && ok; ++i)
                    {
                        ok = fread(&g_tris[i], sizeof(Tri), 1, f) == 1 && fread(&g_cols[3 * (size_t)i], sizeof(DWORD), 3, f) == 3;
                        if (ok && version == 3)
                            ok = fread(&g_curl[kCurlFloats * i], sizeof(float), kCurlFloats, f) == kCurlFloats;
                    }
                    for (size_t i = 0; ok && i < g_curl.size(); ++i)
                        ok = _finite(g_curl[i]) && fabsf(g_curl[i]) < 2.0f;
                }
            }
            fclose(f);
            for (size_t i = 0; ok && i < g_tris.size(); ++i)
                for (int k = 0; k < 3 && ok; ++k)
                    for (int a = 0; a < 3 && ok; ++a)
                        ok = _finite(g_tris[i].p[k][a]) && fabsf(g_tris[i].p[k][a]) < 1.0f;
            if (!ok)
            {
                g_tris.clear();
                g_cols.clear();
                g_curl.clear();
                Log("hands: %s is not valid", path);
                return;
            }
            // pack.ini: offset (cm; right hand: + right, + up, + back), tilt (degrees, fingers down), light.
            g_off[0] = ModPackFloat(pack, "offset_x", 0.0f) / 100.0f;
            g_off[1] = ModPackFloat(pack, "offset_y", -1.0f) / 100.0f;
            g_off[2] = ModPackFloat(pack, "offset_z", 5.0f) / 100.0f;
            g_tilt = ModPackFloat(pack, "tilt", 20.0f) * 3.14159265f / 180.0f;
            g_light = ModPackFloat(pack, "light", 1.0f);
            double sum[3] = {0.0, 0.0, 0.0};
            for (const Tri& t : g_tris)
                for (int k = 0; k < 3; ++k)
                    for (int a = 0; a < 3; ++a)
                        sum[a] += t.p[k][a];
            for (int a = 0; a < 3; ++a)
                g_centre[a] = (float)(sum[a] / (3.0 * g_tris.size()));
            g_ok = true;
            Log("hands: %u triangles from %s%s", count, pack, g_curl.empty() ? "" : " (fingers curl)");
        }

        void Norm(float v[3])
        {
            const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1e-6f)
                for (int i = 0; i < 3; ++i)
                    v[i] /= l;
        }

    }

    // The controller's axes in the room (columns x right, y up, z back) and its position.
    bool ControllerFrame(int hand, float o[3], float X[3], float Y[3], float Z[3])
    {
        {
            float dir[3], dn[3];
            if (!VrControllerRay(hand, o, dir) || !VrControllerDown(hand, dn))
                return false;
            for (int i = 0; i < 3; ++i)
            {
                Z[i] = -dir[i];
                Y[i] = -dn[i];
            }
            Norm(Z);
            X[0] = Y[1] * Z[2] - Y[2] * Z[1];  // y x z
            X[1] = Y[2] * Z[0] - Y[0] * Z[2];
            X[2] = Y[0] * Z[1] - Y[1] * Z[0];
            Norm(X);
            Y[0] = Z[1] * X[2] - Z[2] * X[1];  // z x x
            Y[1] = Z[2] * X[0] - Z[0] * X[2];
            Y[2] = Z[0] * X[1] - Z[1] * X[0];
            return true;
        }
    }

    namespace
    {

        // Both eyes' triangles for one hand into g_out (mirror: the left hand).
        void Build(int hand, unsigned width, unsigned height, bool ghost)
        {
            float o[3], X[3], Y[3], Z[3];
            if (!ControllerFrame(hand, o, X, Y, Z))
                return;
            const float mirror = hand == 0 ? -1.0f : 1.0f;
            const float ct = cosf(g_tilt), st = sinf(g_tilt);
            const float upm = VrUnitsPerMetre();
            const float half = width * 0.5f, kDepthNear = 4.0f;
            const float L[3] = {0.28f, 0.92f, 0.28f};  // light from above, a little ahead
            float tan[2][4];
            VrEyeTangents(0, tan[0]);
            VrEyeTangents(1, tan[1]);
            // Step 145: each finger group's curl from this controller (0 open .. 1 closed), between the open,
            // half and full shapes.
            float wHalf[3] = {0.0f, 0.0f, 0.0f}, wFull[3] = {0.0f, 0.0f, 0.0f};
            const bool curl = !g_curl.empty();
            for (int g = 0; g < 3 && curl; ++g)
            {
                float c = VrInputFinger(hand, g);
                HeldHandCurl(hand, g, &c);  // step 159: held.ini's curl while this hand holds a character
                c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
                wHalf[g] = c <= 0.5f ? 2.0f * c : 2.0f - 2.0f * c;
                wFull[g] = c <= 0.5f ? 0.0f : 2.0f * c - 1.0f;
            }
            for (size_t ti = 0; ti < g_tris.size(); ++ti)
            {
                const Tri& t = g_tris[ti];
                float room[3][3];
                DWORD col[3];
                for (int k = 0; k < 3; ++k)
                {
                    // Tilted about x (the fingers down), mirrored for the left, moved by the pack's offset.
                    float pc[3] = {t.p[k][0], t.p[k][1], t.p[k][2]}, ncv[3] = {t.n[k][0], t.n[k][1], t.n[k][2]};
                    for (int g = 0; g < 3 && curl; ++g)
                    {
                        if (wHalf[g] == 0.0f && wFull[g] == 0.0f)
                            continue;
                        const float* cHalf = &g_curl[kCurlFloats * ti + (size_t)g * 36];
                        const float* cFull = cHalf + 18;
                        for (int a = 0; a < 3; ++a)
                        {
                            pc[a] += wHalf[g] * cHalf[3 * k + a] + wFull[g] * cFull[3 * k + a];
                            ncv[a] += wHalf[g] * cHalf[9 + 3 * k + a] + wFull[g] * cFull[9 + 3 * k + a];
                        }
                    }
                    if (curl)
                        Norm(ncv);
                    const float* p = pc;
                    const float px = p[0] * mirror, py = p[1] * ct + p[2] * st, pz = -p[1] * st + p[2] * ct;
                    const float lx = px + g_off[0] * mirror, ly = py + g_off[1], lz = pz + g_off[2];
                    const float* n = ncv;
                    const float nx = n[0] * mirror, ny = n[1] * ct + n[2] * st, nz = -n[1] * st + n[2] * ct;
                    float nr[3];
                    for (int a = 0; a < 3; ++a)
                    {
                        room[k][a] = o[a] + X[a] * lx + Y[a] * ly + Z[a] * lz;
                        nr[a] = X[a] * nx + Y[a] * ny + Z[a] * nz;
                    }
                    float d = nr[0] * L[0] + nr[1] * L[1] + nr[2] * L[2];
                    d = d < 0.0f ? 0.0f : d;
                    float s = (ghost ? 0.65f + 0.35f * d : 0.45f + 0.55f * d) * g_light;
                    s = s > 1.0f ? 1.0f : s;
                    if (ghost)
                        col[k] = 0x70000000u | ((DWORD)(110 * s) << 16) | ((DWORD)(185 * s) << 8) | (DWORD)(255 * s);
                    else if (!g_cols.empty())
                    {
                        const DWORD c = g_cols[3 * ti + k];  // the model's own colour (step 144)
                        col[k] = 0xFF000000u | ((DWORD)(((c >> 16) & 0xFF) * s) << 16) | ((DWORD)(((c >> 8) & 0xFF) * s) << 8) |
                                 (DWORD)((c & 0xFF) * s);
                    }
                    else
                        col[k] = 0xFF000000u | ((DWORD)(226 * s) << 16) | ((DWORD)(184 * s) << 8) | (DWORD)(156 * s);
                }
                for (int eye = 0; eye < 2; ++eye)
                {
                    V v[3];
                    bool ok = true;
                    for (int k = 0; k < 3 && ok; ++k)
                    {
                        float e[3];
                        VrRoomToEye(eye, room[k], e);
                        const float q[3] = {e[0], -e[1], -e[2]};  // the GTE's axes, metres
                        if (q[2] < 0.03f)
                        {
                            ok = false;
                            break;
                        }
                        const float* tn = tan[eye];
                        v[k].x = (q[0] / q[2] - tn[0]) / (tn[1] - tn[0]) * half + (eye ? half : 0.0f);
                        v[k].y = (q[1] / q[2] - tn[2]) / (tn[3] - tn[2]) * height;
                        v[k].z = 1.0f - kDepthNear / (q[2] * upm);  // as the scene's depth
                        v[k].z = v[k].z < 0.0f ? 0.0f : v[k].z;
                        v[k].rhw = 1.0f / q[2];
                        v[k].c = col[k];
                    }
                    if (ok)
                        (eye ? g_outR : g_out).insert((eye ? g_outR : g_out).end(), v, v + 3);
                }
            }
        }
    }

    bool ControllerHandsShown()
    {
        if (g_config.vrHands <= 0 || (HeadCameraChase() && HeadCameraFirstPerson() && g_config.fpBody != 0))
            return false;
        if (!g_tried)
            Load();
        return g_ok;
    }

    bool ControllerHandPalm(int hand, float room[3])
    {
        float o[3], X[3], Y[3], Z[3];
        if (!ControllerHandsShown() || !ControllerFrame(hand, o, X, Y, Z))
            return false;
        // As Build places each vertex.
        const float mirror = hand == 0 ? -1.0f : 1.0f;
        const float ct = cosf(g_tilt), st = sinf(g_tilt);
        const float* p = g_centre;
        const float lx = p[0] * mirror + g_off[0] * mirror;
        const float ly = p[1] * ct + p[2] * st + g_off[1];
        const float lz = -p[1] * st + p[2] * ct + g_off[2];
        for (int a = 0; a < 3; ++a)
            room[a] = o[a] + X[a] * lx + Y[a] * ly + Z[a] * lz;
        return true;
    }

    bool ControllerHandModelFrame(int hand, float o[3], float ax[3], float ay[3], float az[3])
    {
        float c[3], X[3], Y[3], Z[3];
        if (!ControllerFrame(hand, c, X, Y, Z))
            return false;
        // As Build: x mirrored for the left, tilted about x (fingers down), moved by the pack's offset.
        const float mirror = hand == 0 ? -1.0f : 1.0f;
        const float ct = cosf(g_tilt), st = sinf(g_tilt);
        for (int a = 0; a < 3; ++a)
        {
            o[a] = c[a] + X[a] * g_off[0] * mirror + Y[a] * g_off[1] + Z[a] * g_off[2];
            ax[a] = X[a];
            ay[a] = Y[a] * ct - Z[a] * st;
            az[a] = Y[a] * st + Z[a] * ct;
        }
        return true;
    }

    void ControllerHandsDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        const int mode = g_config.vrHands;
        if (mode <= 0 || !eyeTarget || !width || !height)
            return;
        // First person shows her own hands, unless her body is hidden.
        if (HeadCameraChase() && HeadCameraFirstPerson() && g_config.fpBody != 0)
            return;
        if (!g_tried)
            Load();
        if (!g_ok)
            return;
        const bool ghost = mode == 2;
        g_out.clear();
        g_outR.clear();
        Build(0, width, height, ghost);
        Build(1, width, height, ghost);
        if (g_out.empty() && g_outR.empty())
            return;

        // Save what is touched.
        IDirect3DSurface9* oldRt = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        IDirect3DBaseTexture9* oldTex = nullptr;
        IDirect3DPixelShader9* oldPs = nullptr;
        IDirect3DVertexShader9* oldVs = nullptr;
        IDirect3DVertexDeclaration9* oldDecl = nullptr;
        DWORD oldFvf = 0;
        D3DVIEWPORT9 oldVp;
        RECT oldScissor = {};
        device->GetScissorRect(&oldScissor);
        device->GetRenderTarget(0, &oldRt);
        device->GetDepthStencilSurface(&oldDepth);
        device->GetTexture(0, &oldTex);
        device->GetPixelShader(&oldPs);
        device->GetVertexShader(&oldVs);
        device->GetVertexDeclaration(&oldDecl);
        device->GetFVF(&oldFvf);
        device->GetViewport(&oldVp);
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,     D3DRS_ZWRITEENABLE,    D3DRS_ZFUNC,
                                                 D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,   D3DRS_DESTBLEND,
                                                 D3DRS_BLENDOP,     D3DRS_CULLMODE,        D3DRS_ALPHATESTENABLE,
                                                 D3DRS_COLORWRITEENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE,
                                                 D3DRS_LIGHTING,    D3DRS_SHADEMODE};
        const int nRs = (int)(sizeof(kRs) / sizeof(kRs[0]));
        DWORD oldRs[sizeof(kRs) / sizeof(kRs[0])];
        for (int i = 0; i < nRs; ++i)
            device->GetRenderState(kRs[i], &oldRs[i]);
        static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
        DWORD oldTs[4];
        for (int i = 0; i < 4; ++i)
            device->GetTextureStageState(0, kTs[i], &oldTs[i]);

        IDirect3DSurface9* depth = VrEyeDepth();
        device->SetRenderTarget(0, eyeTarget);
        device->SetDepthStencilSurface(depth);
        if (depth && StereoVideoThisFrame())
        {
            // Step 171 (capture 220): a video frame writes no depth; the last room's was still there and cut
            // the hands up. Cleared (SetRenderTarget set the whole target as the viewport).
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
            device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
            DCVR_LOG_FIRST(1, "controller hands: video frame -- depth cleared under the hands");
        }
        device->SetTexture(0, nullptr);
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        device->SetRenderState(D3DRS_ZENABLE, depth ? D3DZB_TRUE : D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        // Step 157 (capture 2194): each eye's triangles inside its own half only. With the whole target open, a
        // hand close to the face projects far past its eye's edge and showed a second copy in the other eye.
        const UINT tris = (UINT)((g_out.size() + g_outR.size()) / 3);
        for (int eye = 0; eye < 2; ++eye)
        {
            const std::vector<V>& list = eye ? g_outR : g_out;
            if (list.empty())
                continue;
            const RECT half = {eye ? (LONG)(width / 2) : 0, 0, eye ? (LONG)width : (LONG)(width / 2), (LONG)height};
            device->SetScissorRect(&half);
            const UINT n = (UINT)(list.size() / 3);
            if (!ghost)
            {
                device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
                device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
                device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n, list.data(), sizeof(V));
            }
            else
            {
                // The nearest surface's depth first, then one see-through layer on it (no doubling
                // where the fingers overlap).
                device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
                device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
                device->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n, list.data(), sizeof(V));
                device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
                device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
                device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n, list.data(), sizeof(V));
            }
        }
        DCVR_LOG_FIRST(1, "hands: drawn at the controllers (%s, %u triangles)", ghost ? "ghost" : "solid", tris);

        // Restore.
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
        device->SetScissorRect(&oldScissor);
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
