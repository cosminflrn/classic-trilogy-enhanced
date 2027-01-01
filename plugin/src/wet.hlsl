// Wet roads (option "real"): in the rain the ground mirrors what stands on it: lamps, signs, headlights, cars, the sky. Drawn by crt.cpp under the HUD, after the
// soft shade and before the light, from the game's picture and its depth buffer. Compiled by CI (fxc, ps_3_0) into wet_ps.h, spread_ps.h, gleam_ps.h.
// 1. wet, half the size: on ground that looks up, the way a ray takes after it bounces; followed through the depth buffer until it meets something (or the sky).
//    The ground isn't a mirror: the ray is tipped a little, differently in every 4 x 4 pixels, mostly towards and away from the eye, which draws lights out.
// 2. spread, across, down, and down again with wider steps: those 16 ways mixed, never over an edge in depth.
// 3. gleam: added to the picture. Grass, earth and sand mirror nothing: what the ground is made of comes from the game (play.inl, WetGround).

sampler2D Depth : register(s0);   // wet, gleam: the depth buffer; spread: the last step (rgb: the mirrored light, linear; a: distance, below 0 where no ground is)
sampler2D Pic : register(s1);     // wet, gleam: the picture
sampler2D Half : register(s2);    // gleam: the mirrored light
sampler2D Ground : register(s3);  // wet: how much the ground mirrors, 96 x 96 fields of 2 m, over and over
float4 Size : register(c0);       // xy: one pixel of the depth buffer (wet), of Half (gleam); zw: how many pixels (wet), the way (spread)
float4 Eye : register(c1);        // x, y: half the view's width and height at 1 m (x below 0: the game counts the other way); z, w: distance = w / (depth - z)
float4 Set : register(c2);        // x: how wet (0..1), y: strength, z: gone by this distance
float4 Up : register(c3);         // xyz: up, as the camera sees it
float4 East : register(c4);       // from what the camera sees to the world: x
float4 North : register(c5);      // ... y

float Far(float d) { return d >= 0.99999 ? 100000 : Eye.w / min(d - Eye.z, -0.000001); }
float Deep(float2 uv) { return Far(tex2Dlod(Depth, float4(uv, 0, 0)).r); }
float3 At(float2 uv) { uv = (floor(uv * Size.zw) + 0.5) * Size.xy; float z = Deep(uv); return float3((uv.x * 2 - 1) * Eye.x * z, (1 - uv.y * 2) * Eye.y * z, z); }
float2 On(float3 p) { return float2(p.x / (Eye.x * p.z), -p.y / (Eye.y * p.z)) * 0.5 + 0.5; }
float3 Lin(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(abs(c + 0.055) / 1.055, 2.4); }

float4 wet(float2 uv : TEXCOORD0, float2 px : VPOS) : COLOR0
{
    uv -= 0.5 * Size.xy;                                                // the middle of a pixel, as in shade.hlsl
    float3 p = At(uv); float4 none = float4(0, 0, 0, -min(p.z, 1000));   // below 0: no ground
    if (p.z > Set.z) return none;
    float3 r = At(uv + float2(Size.x, 0)) - p, l = p - At(uv - float2(Size.x, 0)), u = p - At(uv + float2(0, Size.y)), t = At(uv - float2(0, Size.y)) - p;
    float3 x = abs(r.z) < abs(l.z) ? r : l, y = abs(t.z) < abs(u.z) ? t : u, n = normalize(cross(x, y));
    n = dot(n, p) > 0 ? -n : n;
    float flat_ = smoothstep(0.93, 0.985, dot(n, Up.xyz));              // the ground, a gentle hill; not a wall, a car's nose, a shoulder
    if (flat_ > 0) flat_ *= tex2Dlod(Ground, float4(float2(dot(p, East.xyz) + East.w, dot(p, North.xyz) + North.w) / 192, 0, 0)).r;
    if (flat_ <= 0.01) return none;
    float3 eye = normalize(p), side = normalize(cross(Up.xyz, eye)), along = cross(side, Up.xyz);
    float2 c = floor(fmod(px, 4)); float one = c.x * 4 + c.y, far1 = frac(one * 0.618034 + 0.5), far2 = frac(one * 0.754878 + 0.25);
    float3 m = normalize(Up.xyz + along * (far1 - 0.5) * 0.11 + side * (far2 - 0.5) * 0.022);
    float3 way = reflect(eye, m);
    float look = 1 - saturate(dot(-eye, m)), mirror = 0.03 + 0.97 * look * look * look * look * look;
    // the ray in steps that grow; met when it has gone behind something that isn't far in front of it
    float go = 0.12 + 0.1 * frac(one * 0.37), last = 0; float2 hit = 0; float met = 0;
    for (int i = 0; i < 26; i++)
    {
        float3 q = p + way * go; if (q.z < 0.05) break;
        float2 w = On(q); if (w.x < 0 || w.x > 1 || w.y < 0 || w.y > 1) break;
        float behind = q.z - Deep(w);
        if (behind > 0 && behind < 0.25 + (go - last) * 1.3)
        {
            float a = last, b = go;
            for (int k = 0; k < 4; k++) { float h = (a + b) * 0.5; float3 v = p + way * h; if (v.z > Deep(On(v))) b = h; else a = h; }
            hit = On(p + way * b); met = 1; break;
        }
        last = go; go = go * 1.24 + 0.05; hit = w; met = i > 20 && behind < 0 ? 0.6 : 0;       // nothing in the way: what's behind it, far away
    }
    float2 edge = saturate(min(hit, 1 - hit) * float2(16, 12)); met *= edge.x * edge.y;        // towards the picture's edge nothing is known
    float3 light = min(Lin(tex2Dlod(Pic, float4(hit, 0, 0)).rgb), 1);
    return float4(light * met * mirror * flat_ * (1 - smoothstep(Set.z * 0.5, Set.z, p.z)), p.z);
}

float4 spread(float2 uv : TEXCOORD0) : COLOR0
{
    float4 here = tex2Dlod(Depth, float4(uv, 0, 0)); if (here.a <= 0) return here;
    float3 sum = here.rgb; float all = 1, k = 1 / here.a;
    float a = 1 / tex2Dlod(Depth, float4(uv + Size.zw, 0, 0)).a - k, b = k - 1 / tex2Dlod(Depth, float4(uv - Size.zw, 0, 0)).a, slope = abs(a) < abs(b) ? a : b;   // as in shade.hlsl
    for (int i = -3; i <= 3; i++)
    {
        if (i == 0) continue;
        float4 s = tex2Dlod(Depth, float4(uv + Size.zw * i, 0, 0));
        float w = (1 - abs(i) * 0.25) * saturate(1 - abs(1 / s.a - k - slope * i) * here.a * here.a / (0.05 + 0.015 * here.a));
        sum += s.rgb * w; all += w;
    }
    return float4(sum / all, here.a);
}

float4 gleam(float2 uv : TEXCOORD0) : COLOR0          // blended: one, one minus this
{
    float z = Deep(uv); float2 f = frac(uv / Size.xy - 0.5), q = uv - f * Size.xy; float3 sum = 0; float all = 0;
    for (int i = 0; i < 4; i++)
    {
        float2 o = float2(i % 2, i / 2); float4 s = tex2Dlod(Half, float4(q + o * Size.xy, 0, 0));
        float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * (0.001 + saturate(1 - abs(s.a - z) / (0.1 + 0.05 * z))) + 0.00001;
        sum += s.rgb * w; all += w;
    }
    float3 c = tex2Dlod(Pic, float4(uv, 0, 0)).rgb; float top = max(c.r, max(c.g, c.b)) + 0.02;
    float grass = saturate((c.g - max(c.r, c.b)) / top * 3 - 0.3) * (1 - saturate(c.b / (c.g + 0.01) * 2.5 - 1));   // green without blue: grass; a green lamp's light on the road has both
    sum = sum / all * Set.x * Set.y * (1 - 0.85 * grass);
    return float4(pow(max(sum, 0), 0.4545), 1);
}
