#include "comfort.h"
#include "vr_session.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>

namespace dcvr
{
    namespace
    {
        volatile float g_motion = 0.0f;  // scene thread -> draw thread
        float g_shown = 0.0f;            // eased amount actually drawn
        DWORD g_lastTick = 0;

        struct V
        {
            float x, y, z, rhw;
            DWORD c;
        };
        const DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
        const int kSegments = 48;

        // A ring from radius r0 (alpha a0) to r1 (alpha a1) round (cx, cy), as a
        // triangle strip.
        void Ring(V* v, float cx, float cy, float r0, float r1, DWORD a0, DWORD a1)
        {
            for (int i = 0; i <= kSegments; ++i)
            {
                const float t = i * 6.2831853f / kSegments;
                const float s = sinf(t), c = cosf(t);
                v[i * 2] = {cx + c * r0, cy + s * r0, 0.0f, 1.0f, a0 << 24};
                v[i * 2 + 1] = {cx + c * r1, cy + s * r1, 0.0f, 1.0f, a1 << 24};
            }
        }
    }

    void ComfortSetMotion(float amount)
    {
        g_motion = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    }

    void ComfortDrawVignette(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        const Config& c = g_config;
        if (c.vignetteMode <= 0 || c.vignetteStrength <= 0.0f || !eyeTarget)
            return;
        // Ease in fast, out slower.
        const DWORD now = GetTickCount();
        float dt = g_lastTick ? (now - g_lastTick) / 1000.0f : 0.0f;
        if (dt > 0.2f)
            dt = 0.2f;
        g_lastTick = now;
        const float want = c.vignetteMode >= 2 ? 1.0f : g_motion;
        const float rate = want > g_shown ? 8.0f : 3.0f;
        g_shown += (want - g_shown) * (1.0f - expf(-rate * dt));
        if (g_shown < 0.01f)
            return;
        const float amount = g_shown * (c.vignetteStrength > 1.0f ? 1.0f : c.vignetteStrength);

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
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,        D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE,
                                                 D3DRS_SRCBLEND,       D3DRS_DESTBLEND,    D3DRS_BLENDOP,
                                                 D3DRS_CULLMODE,       D3DRS_ALPHATESTENABLE, D3DRS_COLORWRITEENABLE,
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
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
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
        // The clear centre shrinks as the amount grows; past the soft edge the view
        // is dark. Step 71: the old radii put the dark part outside what the lenses
        // show (about 0.8 of an eye's half-width round the lens centre), so it was
        // never seen; the alpha also follows sqrt(amount) so strength 0.6 is visible.
        // Step 72: stronger (the user found 100% too weak): smaller clear centre,
        // fully dark sooner.
        const float e = half * 0.5f;  // one eye's half-width
        const float inner = e * (0.75f - 0.6f * amount);
        const float soft = e * 0.25f;
        const float a = sqrtf(amount) * 1.4f;
        const DWORD dark = (DWORD)((a > 1.0f ? 1.0f : a) * 255.0f);
        static V v[2][(kSegments + 1) * 2];
        for (int eye = 0; eye < 2; ++eye)
        {
            // Lens centre: where the view axis lands in this eye's half.
            float tan[4] = {};
            VrEyeTangents(eye, tan);
            const float cx = (tan[1] != tan[0] ? (-tan[0]) / (tan[1] - tan[0]) : 0.5f) * half + (eye ? half : 0.0f);
            const float cy = (tan[3] != tan[2] ? (-tan[2]) / (tan[3] - tan[2]) : 0.5f) * height;
            RECT r = {eye ? (LONG)half : 0, 0, eye ? (LONG)width : (LONG)half, (LONG)height};
            device->SetScissorRect(&r);
            Ring(v[0], cx, cy, inner, inner + soft, 0, dark);
            device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kSegments * 2, v[0], sizeof(V));
            Ring(v[1], cx, cy, inner + soft, half * 4.0f, dark, dark);
            device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kSegments * 2, v[1], sizeof(V));
        }

        // Restore.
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
        DCVR_LOG_FIRST(1, "comfort: vignette drawn (strength %.2f, mode %d)", c.vignetteStrength, c.vignetteMode);
    }
}
