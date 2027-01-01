// Soft shade (option "real"): less light reaches the ground under a car, a corner, the foot of a wall. Drawn by crt.cpp under the HUD, before the light
// (light.hlsl), from the game's own depth buffer. Compiled by CI (fxc, ps_3_0) into shade_ps.h, soften_ps.h, dim_ps.h.
// 1. shade, half the size: where a point lies in the world, which way its surface looks, and how much of the half sphere over it is filled within
//    Reach metres (18 looks around in a spiral, turned differently from pixel to pixel).
// 2. soften, across and then down: the turning smoothed out, never over an edge in depth.
// 3. dim: onto the picture; lamps, signs and the sky keep their light.

sampler2D Depth : register(s0);   // shade: the depth buffer; soften: the last step (r shade, g distance); dim: the picture
sampler2D Half : register(s1);    // dim: the shade
sampler2D Full : register(s2);    // dim: the depth buffer
float4 Size : register(c0);       // xy: one pixel of the depth buffer (shade), of the shade (soften, dim); zw: how many pixels (shade), the way (soften)
float4 Eye : register(c1);        // x, y: half the view's width and height at 1 m; z, w: distance = w / (depth - z)
float4 Set : register(c2);        // x: reach in metres, y: strength, z: gone by this distance, w: the screen's height in pixels (shade), of the shade (dim)

float Far(float d) { return d >= 0.99999 ? 100000 : Eye.w / min(d - Eye.z, -0.000001); }
float3 At(float2 uv) { uv = (floor(uv * Size.zw) + 0.5) * Size.xy; float z = Far(tex2Dlod(Depth, float4(uv, 0, 0)).r); return float3((uv.x * 2 - 1) * Eye.x * z, (1 - uv.y * 2) * Eye.y * z, z); }

float4 shade(float2 uv : TEXCOORD0, float2 px : VPOS) : COLOR0
{
    uv -= 0.5 * Size.xy;                                      // the middle of a pixel: a half-size one lies on the corner of four, and rounding took any of them
    float3 p = At(uv);
    if (p.z > Set.z) return float4(1, min(p.z, 1000), 0, 1);
    // the surface, from whichever neighbour lies on it
    float3 r = At(uv + float2(Size.x, 0)) - p, l = p - At(uv - float2(Size.x, 0)), u = p - At(uv + float2(0, Size.y)), t = At(uv - float2(0, Size.y)) - p;
    float3 x = abs(r.z) < abs(l.z) ? r : l, y = abs(t.z) < abs(u.z) ? t : u;
    float3 n = normalize(cross(x, y)); n = dot(n, p) > 0 ? -n : n;
    float reach = Set.x, across = clamp(reach / (2 * Eye.y * p.z), 4 / Set.w, 0.16);             // the reach on the screen, as a part of its height
    float2 c = floor(fmod(px, 4)); float one = c.x * 4 + c.y, turn = one * 0.39269908, sum = 0;   // 16 ways in every 4 x 4 pixels; any four in a row look evenly around
    float2 shape = float2(Eye.y / Eye.x, 1);
    for (int i = 0; i < 18; i++)
    {
        float far_ = (i + 0.5 + frac(one * 0.618034)) / 19; float2 way; sincos(turn + i * 2.3999632, way.y, way.x);
        float3 v = At(uv + way * shape * across * far_) - p;
        float d = dot(v, v), up = dot(v, n) - (0.012 + 0.002 * p.z), near_ = saturate(1 - d / (reach * reach * (i % 2 ? 4 : 1)));   // every other look sees twice as far: under a car
        sum += near_ * near_ * max(up, 0) / (sqrt(d) + 0.05);
    }
    float dark = saturate(sum / 18 * 3.8) * (1 - smoothstep(Set.z * 0.5, Set.z, p.z));
    return float4(1 - dark, p.z, 0, 1);
}

float4 soften(float2 uv : TEXCOORD0) : COLOR0
{
    float2 here = tex2Dlod(Depth, float4(uv, 0, 0)).rg; float sum = here.r, all = 1, k = 1 / here.g;
    // on a flat surface one over the distance grows evenly across the screen: what lies on it counts, however steeply it's seen.
    // (1, 3/4, 1/2, 1/4: takes out exactly what repeats every 4 pixels)
    float a = 1 / tex2Dlod(Depth, float4(uv + Size.zw, 0, 0)).g - k, b = k - 1 / tex2Dlod(Depth, float4(uv - Size.zw, 0, 0)).g, slope = abs(a) < abs(b) ? a : b;
    for (int i = -3; i <= 3; i++)
    {
        if (i == 0) continue;
        float2 s = tex2Dlod(Depth, float4(uv + Size.zw * i, 0, 0)).rg;
        float w = (1 - abs(i) * 0.25) * saturate(1 - abs(1 / s.g - k - slope * i) * here.g * here.g / (0.05 + 0.015 * here.g));
        sum += s.r * w; all += w;
    }
    return float4(sum / all, here.g, 0, 1);
}

float4 dim(float2 uv : TEXCOORD0) : COLOR0
{
    float4 c = tex2Dlod(Depth, float4(uv, 0, 0)); float z = Far(tex2Dlod(Full, float4(uv, 0, 0)).r);
    // the four of the half-size picture around this pixel, only those as far away as it is
    float2 f = frac(uv / Size.xy - 0.5), q = uv - f * Size.xy; float sum = 0, all = 0;
    for (int i = 0; i < 4; i++)
    {
        float2 o = float2(i % 2, i / 2); float2 s = tex2Dlod(Half, float4(q + o * Size.xy, 0, 0)).rg;
        float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * (0.001 + saturate(1 - abs(s.g - z) / (0.1 + 0.05 * z))) + 0.00001;
        sum += s.r * w; all += w;
    }
    float light = max(c.r, max(c.g, c.b)), a = lerp(1, sum / all, Set.y * (1 - smoothstep(0.85, 1.0, light)));
    return float4(c.rgb * pow(max(a, 0.05), 0.6), c.a);
}
