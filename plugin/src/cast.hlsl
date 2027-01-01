// Shadows (part of "Realistic graphics"): cars, people, poles and trees keep the sun's or a lamp's light from what is behind them. Drawn by crt.cpp together
// with the soft shade (shade.hlsl), from the game's depth buffer, its sun and its lamps. Compiled by CI (fxc, ps_3_0) into cast_ps.h.
// From every point a ray goes towards the light; where it passes behind something, the point lies in its shadow: dark next to what throws it, softer and
// weaker further away. 16 ways in every 4 x 4 pixels, smoothed by soften in shade.hlsl. That only knows what is on the screen and not how thick it is, so the
// nearest cars and people are boxes too (play.inl, ShadowBoxes): their shadows are whole, from every side.

sampler2D Depth : register(s0);   // the depth buffer
sampler2D Half : register(s1);    // the soft shade so far (r), distance (g)
sampler2D Boxes : register(s2);   // 3 across: the middle, half the width; the right side, half the length; up, half the height (as the camera sees them); one under the other
float4 Size : register(c0);       // xy: one pixel of the depth buffer, zw: how many
float4 Eye : register(c1);        // as in shade.hlsl (x below 0: the game counts the other way)
float4 Set : register(c2);        // z: gone by this distance
float4 Many : register(c3);       // x: how many boxes, y: one over the rows, z: how far their shadow from the sun goes (m)
float4 Light[4] : register(c4);   // as the camera sees them: 0: the sun, xyz: the way to it, w: how dark (0 = none); 1..3: lamps, xyz: where, w: how dark
float4 Reach : register(c8);      // x: how long the sun's shadows get, y..w: how far each lamp shines

float Far(float d) { return d >= 0.99999 ? 100000 : Eye.w / min(d - Eye.z, -0.000001); }
float Deep(float2 uv) { return Far(tex2Dlod(Depth, float4(uv, 0, 0)).r); }
float3 At(float2 uv) { uv = (floor(uv * Size.zw) + 0.5) * Size.xy; float z = Deep(uv); return float3((uv.x * 2 - 1) * Eye.x * z, (1 - uv.y * 2) * Eye.y * z, z); }
float2 On(float3 p) { return float2(p.x / (Eye.x * p.z), -p.y / (Eye.y * p.z)) * 0.5 + 0.5; }

// 0..1: how much of this light is kept away
float Kept(float3 p, float3 n, float3 way, float length_, float start)
{
    float dark = 0, last = 0, bias = 0.02 + 0.0025 * p.z; p += n * bias;
    for (int i = 0; i < 14; i++)
    {
        float t = (i + start) / 14, go = length_ * t * t + 0.03;                 // short steps first: feet and tyres
        float3 q = p + way * go; if (q.z < 0.1) break;
        float2 w = On(q); if (w.x < 0 || w.x > 1 || w.y < 0 || w.y > 1) break;
        float behind = q.z - Deep(w);
        if (behind > bias && behind < 0.45 + (go - last) * 1.2) { float f = go / length_; dark = 1 - f * f; break; }
        last = go;
    }
    return dark;
}
// the same for the boxes: to = how far the light is
float Boxed(float3 p, float3 way, float to, float fades)
{
    float dark = 0;
    for (int i = 0; i < 48; i++)
    {
        if (i >= Many.x) break;
        float y = (i + 0.5) * Many.y; float4 a = tex2Dlod(Boxes, float4(1 / 6.0, y, 0, 0)), b = tex2Dlod(Boxes, float4(0.5, y, 0, 0)), c = tex2Dlod(Boxes, float4(5 / 6.0, y, 0, 0));
        float3 o = p - a.xyz, along = cross(c.xyz, b.xyz), h = float3(a.w, b.w, c.w), q = float3(dot(o, b.xyz), dot(o, along), dot(o, c.xyz)), d = float3(dot(way, b.xyz), dot(way, along), dot(way, c.xyz));
        float3 in_ = abs(q) - h; if (max(in_.x, in_.y) < 0.15 && in_.z < 0.15 && q.z > -h.z) continue;   // on the thing itself: its own sides are the soft shade's and the rays' business
        d = abs(d) < 0.0001 ? 0.0001 : d;
        float3 s = (-q - h * sign(d)) / d, e = (-q + h * sign(d)) / d; float from = max(s.x, max(s.y, s.z)), end = min(e.x, min(e.y, e.z));
        if (from <= 0 || end <= 0 || min(from, end) >= to || end > to + 0.3) continue;        // behind, or a lamp of its own
        // how far inside the outline the ray passes (m), from the corner it comes nearest to: an even edge, wider the further the shadow falls
        float3 g = abs(d); float3 k = float3(g.x * g.y / length(g.xy), g.y * g.z / length(g.yz), g.z * g.x / length(g.zx));
        float in2 = min(min(min(e.x - s.y, e.y - s.x) * k.x, min(e.y - s.z, e.z - s.y) * k.y), min(e.z - s.x, e.x - s.z) * k.z);
        float soft = 0.03 + 0.05 * from, f = saturate(from / fades);
        dark = max(dark, smoothstep(-soft, soft, in2) * (1 - f * f));
    }
    return dark;
}
float4 cast(float2 uv : TEXCOORD0, float2 px : VPOS) : COLOR0
{
    float2 before = tex2Dlod(Half, float4(uv, 0, 0)).rg;
    uv -= 0.5 * Size.xy;                                                          // the middle of a pixel, as in shade.hlsl
    float3 p = At(uv);
    if (p.z > Set.z) return float4(before, 0, 1);
    float3 r = At(uv + float2(Size.x, 0)) - p, l = p - At(uv - float2(Size.x, 0)), u = p - At(uv + float2(0, Size.y)), t = At(uv - float2(0, Size.y)) - p;
    float3 x = abs(r.z) < abs(l.z) ? r : l, y = abs(t.z) < abs(u.z) ? t : u, n = normalize(cross(x, y));
    n = dot(n, p) > 0 ? -n : n;
    float2 c = floor(fmod(px, 4)); float one = c.x * 4 + c.y;
    float start = frac(one * 0.618034 + 0.3); float2 tip = float2(frac(one * 0.754878 + 0.25), frac(one * 0.569840 + 0.6)) - 0.5;   // a light has a size: soft edges
    float keep = 1;
    for (int i = 0; i < 4; i++)
    {
        float how = Light[i].w; if (how <= 0.004) continue;
        float3 way = Light[i].xyz; float far1 = Reach.x, dist = 1000, fades = Many.z;
        if (i > 0) { float shines = i == 1 ? Reach.y : i == 2 ? Reach.z : Reach.w; way -= p; dist = length(way); way /= max(dist, 0.01); float f = saturate(1 - dist / shines); how *= f * (2 - f); far1 = min(4.5, dist * 0.85); fades = dist; }
        float3 side = normalize(cross(way, abs(way.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0))), over = cross(way, side);
        float3 straight = way; way = normalize(way + (side * tip.x + over * tip.y) * (i ? 0.12 : 0.05));
        float falls = saturate(dot(n, way) * 5 - 0.15);                            // a side that looks away from the light has none to lose
        if (how * falls > 0.004) { float dark = Boxed(p + n * 0.02, straight, dist, fades); if (dark < 0.95) dark = max(dark, Kept(p, n, way, far1, start)); keep *= 1 - how * falls * dark; }
    }
    keep = lerp(keep, 1, smoothstep(Set.z * 0.5, Set.z, p.z));
    return float4(before.r * keep, before.g, 0, 1);
}
