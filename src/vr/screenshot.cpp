#include "screenshot.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/capture.h"

#include <windows.h>
#include <cstdio>
#include <vector>

namespace dcvr
{
    namespace
    {
        volatile unsigned g_captureFrame = 0;
        volatile int g_left = 0;       // shots still to take
        int g_skip = 0;                // eye frames to skip before the next shot
        int g_index = 0;
        IDirect3DSurface9* g_sys = nullptr;
        unsigned g_sysW = 0, g_sysH = 0;

        bool WriteBmpHalf(const char* path, const uint8_t* src, int pitch, unsigned w, unsigned h)
        {
            const unsigned ow = w / 2, oh = h / 2;
            const unsigned rowBytes = (ow * 3 + 3) & ~3u;
            FILE* f = fopen(path, "wb");
            if (!f)
                return false;
            BITMAPFILEHEADER fh = {};
            BITMAPINFOHEADER ih = {};
            fh.bfType = 0x4D42;
            fh.bfOffBits = sizeof(fh) + sizeof(ih);
            fh.bfSize = fh.bfOffBits + rowBytes * oh;
            ih.biSize = sizeof(ih);
            ih.biWidth = (LONG)ow;
            ih.biHeight = (LONG)oh;  // bottom-up
            ih.biPlanes = 1;
            ih.biBitCount = 24;
            ih.biCompression = BI_RGB;
            fwrite(&fh, sizeof(fh), 1, f);
            fwrite(&ih, sizeof(ih), 1, f);
            std::vector<uint8_t> row(rowBytes, 0);
            for (unsigned y = 0; y < oh; ++y)
            {
                const unsigned sy = (oh - 1 - y) * 2;
                const uint8_t* r0 = src + sy * pitch;
                const uint8_t* r1 = r0 + pitch;
                for (unsigned x = 0; x < ow; ++x)
                {
                    const uint8_t* a = r0 + x * 8;
                    const uint8_t* b = r1 + x * 8;
                    for (int ch = 0; ch < 3; ++ch)  // BGRA -> BGR, 2x2 average
                        row[x * 3 + ch] = (uint8_t)((a[ch] + a[4 + ch] + b[ch] + b[4 + ch] + 2) / 4);
                }
                fwrite(row.data(), 1, rowBytes, f);
            }
            fclose(f);
            return true;
        }
    }

    void ScreenshotBurstStart(unsigned captureFrame)
    {
        if (g_config.captureShots <= 0)
            return;
        g_captureFrame = captureFrame;
        g_index = 0;
        g_skip = 0;
        g_left = g_config.captureShots;
    }

    void ScreenshotOnEyeFrame(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        if (g_left <= 0 || !eyeTarget || !width || !height)
            return;
        if (g_skip > 0)
        {
            --g_skip;
            return;
        }
        g_skip = g_config.captureShotEvery > 1 ? g_config.captureShotEvery - 1 : 0;
        --g_left;
        if (!g_sys || g_sysW != width || g_sysH != height)
        {
            ScreenshotRelease();
            if (FAILED(device->CreateOffscreenPlainSurface(width, height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &g_sys,
                                                           nullptr)))
            {
                g_sys = nullptr;
                g_left = 0;
                Log("capture: no system-memory surface for screenshots; burst cancelled");
                return;
            }
            g_sysW = width;
            g_sysH = height;
        }
        const HRESULT hr = device->GetRenderTargetData(eyeTarget, g_sys);
        if (FAILED(hr))
        {
            g_left = 0;
            Log("capture: screenshot read-back failed (0x%08lX); burst cancelled", hr);
            return;
        }
        D3DLOCKED_RECT lr;
        if (FAILED(g_sys->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
            return;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\dcvr_capture_%u_shot%d.bmp", g_dllDir, g_captureFrame, g_index++);
        const bool ok = WriteBmpHalf(path, (const uint8_t*)lr.pBits, lr.Pitch, width, height);
        CaptureLine("=== screenshot shot%d taken here (the eye frame drawn above)", g_index - 1);
        g_sys->UnlockRect();
        Log("capture: screenshot %s%s", path, ok ? "" : " could not be written");
        if (g_left <= 0)
            ScreenshotRelease();  // ~57 MB of system memory, only while a burst runs
    }

    void ScreenshotBurstCancel()
    {
        g_left = 0;
        ScreenshotRelease();
    }

    bool ScreenshotBurstActive()
    {
        return g_left > 0;
    }

    void ScreenshotRelease()
    {
        if (g_sys)
            g_sys->Release();
        g_sys = nullptr;
        g_sysW = g_sysH = 0;
    }
}
