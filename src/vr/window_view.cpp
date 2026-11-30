#include "window_view.h"
#include "head_camera.h"
#include "vr_session.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>

namespace dcvr
{
    namespace
    {
        struct V
        {
            float x, y, z, rhw;
            DWORD c;
        };
        const DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
        const DWORD kDark = 0xFF060606;   // outside the window
        const DWORD kFrame = 0xFF2B2622;  // the frame: dark wood

        // A room point (recentred room, OpenVR axes, metres) on this eye's half of the image; false if behind the eye.
        bool Project(int eye, const float room[3], const float tan[4], float half, float height, float* sx, float* sy)
        {
            float e[3];
            VrRoomToEye(eye, room, e);
            const float qx = e[0], qy = -e[1], qz = -e[2];
            if (qz < 0.05f)
                return false;
            *sx = (qx / qz - tan[0]) / (tan[1] - tan[0]) * half + (eye ? half : 0.0f);
            *sy = (qy / qz - tan[2]) / (tan[3] - tan[2]) * height;
            return true;
        }

        // The band between an outer and an inner quad (each TL, TR, BR, BL), as a strip of 8 triangles.
        void Band(V* v, const float (*o)[2], const float (*in)[2], DWORD c)
        {
            for (int i = 0; i <= 4; ++i)
            {
                const int k = i & 3;
                v[i * 2] = {o[k][0], o[k][1], 0.0f, 1.0f, c};
                v[i * 2 + 1] = {in[k][0], in[k][1], 0.0f, 1.0f, c};
            }
        }
    }

    void WindowViewDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        const Config& c = g_config;
        if (!c.windowView || !eyeTarget || !width || !height || !HeadCameraFrameActive())
            return;
        const float hw = (c.windowWidth > 0.1f ? c.windowWidth : 0.1f) * 0.5f;
        const float hh = (c.windowHeight > 0.1f ? c.windowHeight : 0.1f) * 0.5f;
        const float fr = c.windowFrame < 0.0f ? 0.0f : c.windowFrame;
        const float dist = c.windowDistance > 0.2f ? c.windowDistance : 0.2f;
        // In front of where you recentred, at eye level less window_drop: the recentred room's origin is moved by the
        // height offset (and the diorama's), so that is added back to keep the window at your eyes.
        const float cy = VrHeightOffset() - c.windowDrop;
        const float corners[2][4][2] = {{{-hw, hh}, {hw, hh}, {hw, -hh}, {-hw, -hh}},
                                        {{-hw - fr, hh + fr}, {hw + fr, hh + fr}, {hw + fr, -hh - fr}, {-hw - fr, -hh - fr}}};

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
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,           D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE,
                                                 D3DRS_CULLMODE,          D3DRS_ALPHATESTENABLE, D3DRS_COLORWRITEENABLE,
                                                 D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE,  D3DRS_LIGHTING};
        DWORD oldRs[sizeof(kRs) / sizeof(kRs[0])];
        for (int i = 0; i < (int)(sizeof(kRs) / sizeof(kRs[0])); ++i)
            device->GetRenderState(kRs[i], &oldRs[i]);
        static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP,
                                                       D3DTSS_ALPHAARG1};
        DWORD oldTs[4];
        for (int i = 0; i < 4; ++i)
            device->GetTextureStageState(0, kTs[i], &oldTs[i]);

        device->SetRenderTarget(0, eyeTarget);
        device->SetDepthStencilSurface(nullptr);
        device->SetTexture(0, nullptr);
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(kFvf);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

        const float half = width * 0.5f;
        for (int eye = 0; eye < 2; ++eye)
        {
            float tan[4];
            VrEyeTangents(eye, tan);
            const float x0 = eye ? half : 0.0f, x1 = eye ? (float)width : half;
            RECT r = {(LONG)x0, 0, (LONG)x1, (LONG)height};
            device->SetScissorRect(&r);
            float q[2][4][2];
            bool ok = true;
            for (int ring = 0; ring < 2 && ok; ++ring)
                for (int k = 0; k < 4 && ok; ++k)
                {
                    const float room[3] = {corners[ring][k][0], cy + corners[ring][k][1], -dist};
                    ok = Project(eye, room, tan, half, (float)height, &q[ring][k][0], &q[ring][k][1]);
                }
            // The eye's half, well beyond its edges (the scissor keeps the other eye's half untouched).
            const float m = (float)width;
            const float outer[4][2] = {{x0 - m, -m}, {x1 + m, -m}, {x1 + m, height + m}, {x0 - m, height + m}};
            V v[10];
            if (!ok)
            {
                // A corner behind the eye (looking away from the window): all dark.
                const V full[4] = {{outer[0][0], outer[0][1], 0, 1, kDark}, {outer[1][0], outer[1][1], 0, 1, kDark},
                                   {outer[3][0], outer[3][1], 0, 1, kDark}, {outer[2][0], outer[2][1], 0, 1, kDark}};
                device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, full, sizeof(V));
                continue;
            }
            Band(v, outer, q[1], kDark);
            device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 8, v, sizeof(V));
            if (fr > 0.0f)
            {
                Band(v, q[1], q[0], kFrame);
                device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 8, v, sizeof(V));
            }
        }

        for (int i = 0; i < 4; ++i)
            device->SetTextureStageState(0, kTs[i], oldTs[i]);
        for (int i = 0; i < (int)(sizeof(kRs) / sizeof(kRs[0])); ++i)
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
        DCVR_LOG_FIRST(1, "window view: drawn (%.2f x %.2f m at %.2f m, frame %.2f m)", hw * 2.0f, hh * 2.0f, dist, fr);
    }
}
