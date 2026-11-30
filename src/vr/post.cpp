#include "post.h"
#include "post_ps.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/watchdog.h"

#include <cmath>

namespace dcvr
{
    namespace
    {
        IDirect3DDevice9* g_device = nullptr;
        IDirect3DTexture9* g_copy = nullptr;  // the eye image, read by the shader
        IDirect3DSurface9* g_copySurface = nullptr;
        IDirect3DPixelShader9* g_ps = nullptr;
        UINT g_w = 0, g_h = 0;
        D3DFORMAT g_format = D3DFMT_UNKNOWN;
        bool g_failed = false;

        struct V
        {
            float x, y, z, rhw;
            float u, v;
        };

        void Fail(const char* what, HRESULT hr)
        {
            g_failed = true;
            Log("post: %s failed (0x%08X); brightness, contrast, gamma and sharpening are off until the game restarts",
                what, (unsigned)hr);
            PostRelease();
        }

        bool Ready(IDirect3DDevice9* device, IDirect3DSurface9* eye)
        {
            D3DSURFACE_DESC d;
            HRESULT hr = eye->GetDesc(&d);
            if (FAILED(hr))
            {
                Fail("reading the eye target", hr);
                return false;
            }
            if (g_copy && (g_device != device || g_w != d.Width || g_h != d.Height || g_format != d.Format))
                PostRelease();
            if (!g_ps)
            {
                hr = device->CreatePixelShader((const DWORD*)kPostPs, &g_ps);
                if (FAILED(hr))
                {
                    g_ps = nullptr;
                    Fail("creating its pixel shader", hr);
                    return false;
                }
            }
            if (!g_copy)
            {
                hr = device->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &g_copy,
                                           nullptr);
                if (FAILED(hr) || FAILED(hr = g_copy->GetSurfaceLevel(0, &g_copySurface)))
                {
                    Fail("creating its copy of the eye", hr);
                    return false;
                }
                g_device = device;
                g_w = d.Width;
                g_h = d.Height;
                g_format = d.Format;
                Log("post: colour pass ready (%ux%u, format %d)", g_w, g_h, (int)g_format);
            }
            return true;
        }
    }

    void PostRelease()
    {
        if (g_copySurface)
            g_copySurface->Release();
        g_copySurface = nullptr;
        if (g_copy)
            g_copy->Release();
        g_copy = nullptr;
        if (g_ps)
            g_ps->Release();
        g_ps = nullptr;
        g_device = nullptr;
    }

    void PostProcessEye(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        const Config& c = g_config;
        const float bright = c.brightness < -0.5f ? -0.5f : (c.brightness > 0.5f ? 0.5f : c.brightness);
        const float contrast = c.contrast < 0.25f ? 0.25f : (c.contrast > 2.0f ? 2.0f : c.contrast);
        const float gamma = c.gamma < 0.3f ? 0.3f : (c.gamma > 3.0f ? 3.0f : c.gamma);
        const float sharpen = c.sharpen < 0.0f ? 0.0f : (c.sharpen > 1.0f ? 1.0f : c.sharpen);
        const bool neutral = fabsf(bright) < 0.005f && fabsf(contrast - 1.0f) < 0.005f && fabsf(gamma - 1.0f) < 0.005f &&
                             sharpen < 0.005f;
        if (!c.postProcess || neutral || g_failed || !device || !eyeTarget || !width || !height)
            return;
        if (!Ready(device, eyeTarget))
            return;
        Activity("copy the eye for the colour pass");
        HRESULT hr = device->StretchRect(eyeTarget, nullptr, g_copySurface, nullptr, D3DTEXF_POINT);
        Activity(nullptr);
        if (FAILED(hr))
        {
            Fail("copying the eye", hr);
            return;
        }

        // Save what is touched.
        IDirect3DSurface9* oldRt = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        IDirect3DBaseTexture9* oldTex = nullptr;
        IDirect3DPixelShader9* oldPs = nullptr;
        IDirect3DVertexShader9* oldVs = nullptr;
        IDirect3DVertexDeclaration9* oldDecl = nullptr;
        DWORD oldFvf = 0;
        D3DVIEWPORT9 oldVp;
        float oldC[2 * 4];
        device->GetRenderTarget(0, &oldRt);
        device->GetDepthStencilSurface(&oldDepth);
        device->GetTexture(0, &oldTex);
        device->GetPixelShader(&oldPs);
        device->GetVertexShader(&oldVs);
        device->GetVertexDeclaration(&oldDecl);
        device->GetFVF(&oldFvf);
        device->GetViewport(&oldVp);
        device->GetPixelShaderConstantF(0, oldC, 2);
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,   D3DRS_ZWRITEENABLE,   D3DRS_ALPHABLENDENABLE,
                                                 D3DRS_CULLMODE,  D3DRS_ALPHATESTENABLE, D3DRS_COLORWRITEENABLE,
                                                 D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE, D3DRS_SRGBWRITEENABLE};
        const int nRs = (int)(sizeof(kRs) / sizeof(kRs[0]));
        DWORD oldRs[sizeof(kRs) / sizeof(kRs[0])];
        for (int i = 0; i < nRs; ++i)
            device->GetRenderState(kRs[i], &oldRs[i]);
        static const D3DSAMPLERSTATETYPE kSs[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER,
                                                  D3DSAMP_ADDRESSU,  D3DSAMP_ADDRESSV,  D3DSAMP_SRGBTEXTURE};
        DWORD oldSs[6];
        for (int i = 0; i < 6; ++i)
            device->GetSamplerState(0, kSs[i], &oldSs[i]);

        device->SetRenderTarget(0, eyeTarget);
        device->SetDepthStencilSurface(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        device->SetPixelShader(g_ps);
        device->SetTexture(0, g_copy);
        for (int i = 0; i < nRs; ++i)
            device->SetRenderState(kRs[i], FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        const float k[8] = {bright, contrast, 1.0f / gamma, sharpen, 1.0f / g_w, 1.0f / g_h, 0.0f, 0.0f};
        device->SetPixelShaderConstantF(0, k, 2);
        D3DVIEWPORT9 vp = {0, 0, g_w, g_h, 0.0f, 1.0f};
        device->SetViewport(&vp);
        // The whole target, texel centres on pixel centres.
        const float x1 = g_w - 0.5f, y1 = g_h - 0.5f;
        const V quad[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {x1, -0.5f, 0, 1, 1, 0}, {-0.5f, y1, 0, 1, 0, 1}, {x1, y1, 0, 1, 1, 1}};
        Activity("colour pass into the eye");
        hr = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
        Activity(nullptr);
        if (FAILED(hr))
            DCVR_LOG_FIRST(3, "post: drawing the colour pass failed (0x%08X)", (unsigned)hr);
        else
            DCVR_LOG_FIRST(1, "post: colour pass drawn (brightness %.2f, contrast %.2f, gamma %.2f, sharpen %.2f)", bright,
                           contrast, gamma, sharpen);

        // Restore.
        for (int i = 0; i < 6; ++i)
            device->SetSamplerState(0, kSs[i], oldSs[i]);
        for (int i = 0; i < nRs; ++i)
            device->SetRenderState(kRs[i], oldRs[i]);
        device->SetPixelShaderConstantF(0, oldC, 2);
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
