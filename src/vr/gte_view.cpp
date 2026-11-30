#include "gte_view.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <cstring>

namespace dcvr
{
    namespace
    {
        // GOG English DINO.exe (FINDINGS.md sections 5 and 6).
        const uintptr_t kH = 0x686ED8;
        const uintptr_t kOfx = 0x686ED0;
        const uintptr_t kOfy = 0x686ED4;
        const uintptr_t kScaleX = 0x66C530;
        const uintptr_t kScaleY = 0x66C534;
        const uintptr_t kDrawOffset = 0x686FC8;

        const float kNearZ = 8.0f;

        template <typename T> T Read(uintptr_t addr)
        {
            T v;
            memcpy(&v, (const void*)addr, sizeof(T));
            return v;
        }

        GteView g_last;
        int g_hOverride = 0;
        int g_hOriginal = 0;
    }

    void GteSetHOverride(int h)
    {
        if (!g_game.knownBuild)
            return;
        int* hp = (int*)kH;
        if (h > 0)
        {
            if (!g_hOverride)
                g_hOriginal = *hp;
            g_hOverride = h;
            *hp = h;
            Log("gte: H override %d (game's %d): %.2fx wider tangent", h, g_hOriginal,
                g_hOriginal > 0 ? (float)g_hOriginal / h : 0.0f);
        }
        else if (g_hOverride)
        {
            g_hOverride = 0;
            if (g_hOriginal > 0)
                *hp = g_hOriginal;
            Log("gte: H override off (back to %d)", g_hOriginal);
        }
    }

    void GteApplyHOverride()
    {
        if (!g_hOverride || !g_game.knownBuild)
            return;
        int* hp = (int*)kH;
        if (*hp != g_hOverride)
        {
            g_hOriginal = *hp;
            *hp = g_hOverride;
        }
    }

    GteView GteRead(unsigned rtWidth, unsigned rtHeight)
    {
        GteView v;
        if (g_game.knownBuild)
        {
            v.h = Read<int>(kH);
            v.ofx = Read<int>(kOfx);
            v.ofy = Read<int>(kOfy);
            v.scaleX = Read<float>(kScaleX);
            v.scaleY = Read<float>(kScaleY);
            v.drawOffset = Read<float>(kDrawOffset);
            v.live = v.h > 0 && v.scaleX > 0 && v.scaleY > 0;
        }
        if (!v.live && rtWidth && rtHeight)
        {
            v.h = 320;
            v.ofx = 160;
            v.ofy = 120;
            v.scaleX = rtWidth / 320.0f;
            v.scaleY = rtHeight / 240.0f;
            v.drawOffset = 0.0f;
        }
        v.valid = v.h > 0 && v.scaleX > 0 && v.scaleY > 0;
        return v;
    }

    void GteLogIfChanged(const GteView& v, unsigned frame)
    {
        if (v.h == g_last.h && v.ofx == g_last.ofx && v.ofy == g_last.ofy &&
            v.scaleX == g_last.scaleX && v.scaleY == g_last.scaleY &&
            v.drawOffset == g_last.drawOffset && v.live == g_last.live)
            return;
        g_last = v;
        DCVR_LOG_FIRST(300, "gte frame %u: H=%d OFX=%d OFY=%d scale=%.3f,%.3f drawOffset=%.3f (%s)",
                       frame, v.h, v.ofx, v.ofy, v.scaleX, v.scaleY, v.drawOffset,
                       v.live ? "live" : (v.valid ? "fallback 320x240" : "invalid"));
    }

    void Unproject(const GteView& v, float sx, float sy, float rhw, float out[3])
    {
        float px = (sx - v.drawOffset) / v.scaleX;
        float py = (sy - v.drawOffset) / v.scaleY;
        float z = kRhwNumerator / rhw;
        out[0] = (px - v.ofx) * z / v.h;
        out[1] = (py - v.ofy) * z / v.h;
        out[2] = z;
    }

    bool Project(const GteView& v, const float p[3], float* sx, float* sy, float* rhw)
    {
        if (p[2] < kNearZ)
            return false;
        float px = v.ofx + v.h * p[0] / p[2];
        float py = v.ofy + v.h * p[1] / p[2];
        *sx = px * v.scaleX + v.drawOffset;
        *sy = py * v.scaleY + v.drawOffset;
        *rhw = kRhwNumerator / p[2];
        return true;
    }
}
