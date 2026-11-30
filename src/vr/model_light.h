#pragma once
// Shading for the replacement models (step 107, VR menu Graphics > Model lighting): one made-up light
// from above, a little toward the viewer and to the right, plus an even fill: shaped, as a lamp overhead
// would. Mode 0 keeps step 90's flat look (brighter facing up). Per vertex, on the CPU.
// Step 142: the menu's Off, Flat, Soft, Sharp are modes 3, 0, 1, 2. Off leaves the texture as it is
// (1.0). A body pack made for them (shading = ao, step 141) is lit in Soft and Sharp with the game's own
// lights for each bone (GameShade below, body_model.cpp); others take the made-up light here.

#include <cmath>

namespace dcvr
{
    // n: the normal in the view (x right, y down, z forward; any length); down: the world's down in
    // the view; light: the pack's brightness; mode: 0 flat, 1 soft, 2 strong. Out: 0..1.
    inline float ModelShade(const float n[3], const float down[3], float light, int mode)
    {
        if (mode == 3)
            return 1.0f;
        float nn[3] = {n[0], n[1], n[2]};
        const float l = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
        if (l > 1e-6f)
            for (int a = 0; a < 3; ++a)
                nn[a] /= l;
        const float up = -(nn[0] * down[0] + nn[1] * down[1] + nn[2] * down[2]);
        float shade;
        if (mode != 1 && mode != 2)
            shade = light * (0.75f + 0.25f * up);
        else
        {
            // Toward the light: up, back toward the viewer (-z) and right.
            float L[3] = {-down[0] * 0.8f + 0.35f, -down[1] * 0.8f, -down[2] * 0.8f - 0.45f};
            const float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
            const float ndl = (nn[0] * L[0] + nn[1] * L[1] + nn[2] * L[2]) / (ll > 1e-6f ? ll : 1.0f);
            // Wrapped, so the far side falls to the fill and not to black.
            const float wrap = mode == 1 ? 0.45f : 0.2f;
            float diffuse = (ndl + wrap) / (1.0f + wrap);
            diffuse = diffuse < 0.0f ? 0.0f : diffuse;
            shade = mode == 1 ? light * (0.5f + 0.62f * diffuse) : light * (0.3f + 0.92f * diffuse);
        }
        return shade < 0.0f ? 0.0f : (shade > 1.0f ? 1.0f : shade);
    }

    // The game's lights on one part (step 136 log, step 141): the PS1 GTE's model. L: the light matrix,
    // a row per light pointing toward it, in the view (row 0 a steady directional light, row 1 the
    // nearest room lamp, fainter with distance; 0 when none); C: the colour matrix, a row per colour
    // channel, a column per light; amb: the ambient (back) colour. All 4096 = 1.0, and 1.0 leaves the
    // texture as it is. n: the unit normal in the view. wrap (step 142, Soft): each light reaches round
    // past the side facing it, (d + wrap |L|) / (1 + wrap): the same where it faces the light, the far
    // side lifted, the edge between soft; 0 is the game's own (Sharp). Out: r, g, b (unclamped; the PS1
    // allows ~2).
    inline void GameShade(const float L[3][3], const float C[3][3], const float amb[3], const float n[3],
                          float wrap, float out[3])
    {
        float ir[3];
        for (int k = 0; k < 3; ++k)
        {
            float d = L[k][0] * n[0] + L[k][1] * n[1] + L[k][2] * n[2];
            if (wrap > 0.0f)
                d = (d + wrap * sqrtf(L[k][0] * L[k][0] + L[k][1] * L[k][1] + L[k][2] * L[k][2])) / (1.0f + wrap);
            ir[k] = d > 0.0f ? d : 0.0f;
        }
        for (int c = 0; c < 3; ++c)
            out[c] = amb[c] + C[c][0] * ir[0] + C[c][1] * ir[1] + C[c][2] * ir[2];
    }
}
