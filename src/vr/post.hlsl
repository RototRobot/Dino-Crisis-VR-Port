// The eye image's colour pass (step 107; post.cpp). Built by tools\gen_post_shader.bat into
// post_ps.h (fxc, ps_2_0): the mod compiles nothing at run time.
//
// c0: brightness (added, -0.5..0.5), contrast (x, about the middle), 1 / gamma, sharpening (0..1)
// c1: one texel (1 / width, 1 / height)

sampler2D eye : register(s0);
float4 p : register(c0);
float4 texel : register(c1);

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 s = tex2D(eye, uv);
    float3 c = s.rgb;
    if (p.w > 0.0)
    {
        // Unsharp mask on the four neighbours, held within their range so edges get no halos.
        float3 l = tex2D(eye, uv - float2(texel.x, 0)).rgb, r = tex2D(eye, uv + float2(texel.x, 0)).rgb;
        float3 u = tex2D(eye, uv - float2(0, texel.y)).rgb, d = tex2D(eye, uv + float2(0, texel.y)).rgb;
        float3 lo = min(c, min(min(l, r), min(u, d))), hi = max(c, max(max(l, r), max(u, d)));
        c = clamp(c + (c - (l + r + u + d) * 0.25) * (p.w * 2.0), lo, hi);
    }
    c = pow(saturate(c), p.z);
    c = (c - 0.5) * p.y + 0.5 + p.x;
    return float4(saturate(c), s.a);
}
