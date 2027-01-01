// Realistic light (option "real"): what a camera makes of the game's picture, drawn by crt.cpp under the HUD. Compiled by CI (fxc, ps_3_0) into light_*.h.
// 1. down: the picture gets smaller step by step, the first step keeps only what gives light (lamps, signs, headlights, the sun, a bright sky).
// 2. up: the steps are added together again, each one softer: a small bright core and a wide faint glow, as in a lens.
// 3. mean: the picture's average colour, followed slowly (1 pixel, blended into the last one).
// 4. light: the glow added in linear light; the brightest spots go towards white and never clip; a little more depth between neighbouring parts; a grain of less than one step against bands in dark skies.

sampler2D Pic : register(s0);     // the step before (linear filtering, clamped)
sampler2D Low : register(s1);     // up: the smaller step; light: the glow
sampler2D Wide : register(s2);    // light: a small, blurred picture (brightness of the surroundings)
sampler2D Mean : register(s3);
float4 Size : register(c0);       // xy: one pixel of Pic, zw: of Low
float4 Set : register(c1);        // down: x: 1 = the first step. up: x: how much of the wider steps. light: x: glow, y: depth, w: 0..1, changes every picture

// exact, also near black: the usual short formula makes the darkest parts half as bright
float3 Lin(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(abs(c + 0.055) / 1.055, 2.4); }
float3 Srgb(float3 c) { c = max(c, 0); return c < 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 0.416666667) - 0.055; }
float Lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float Top(float3 c) { return max(c.r, max(c.g, c.b)); }

float4 Take(float2 uv)            // a = how much it counts: one wet sparkle mustn't flash (rain)
{
    float3 c = tex2Dlod(Pic, float4(uv, 0, 0)).rgb;
    if (Set.x < 0.5) return float4(c, 1);
    c = Lin(c);
    float w = smoothstep(0.30, 1.0, lerp(Lum(c), Top(c), 0.5));   // a bright wall of one colour is a wall, not a lamp
    return float4(c * w * (1 + 2 * w), 1 / (1 + 3 * w));
}
float4 down(float2 uv : TEXCOORD0) : COLOR0
{
    float2 p = Size.xy; float4 sum = 0;
    // the middle four count half, the outer nine the rest: no shimmering when a light moves
    static const float3 at[13] = { float3(0,0,.125), float3(-1,-1,.125), float3(1,-1,.125), float3(-1,1,.125), float3(1,1,.125), float3(-2,0,.0625), float3(2,0,.0625), float3(0,-2,.0625), float3(0,2,.0625),
        float3(-2,-2,.03125), float3(2,-2,.03125), float3(-2,2,.03125), float3(2,2,.03125) };
    for (int i = 0; i < 13; i++) { float4 s = Take(uv + at[i].xy * p); float w = at[i].z * s.a; sum += float4(s.rgb * w, w); }
    return float4(sum.rgb / sum.a, 1);
}
float3 Soft(sampler2D s, float2 uv, float2 p)
{
    float3 c = tex2Dlod(s, float4(uv, 0, 0)).rgb * 4;
    c += (tex2Dlod(s, float4(uv + float2(-p.x, 0), 0, 0)).rgb + tex2Dlod(s, float4(uv + float2(p.x, 0), 0, 0)).rgb + tex2Dlod(s, float4(uv + float2(0, -p.y), 0, 0)).rgb + tex2Dlod(s, float4(uv + float2(0, p.y), 0, 0)).rgb) * 2;
    c += tex2Dlod(s, float4(uv - p, 0, 0)).rgb + tex2Dlod(s, float4(uv + p, 0, 0)).rgb + tex2Dlod(s, float4(uv + float2(p.x, -p.y), 0, 0)).rgb + tex2Dlod(s, float4(uv + float2(-p.x, p.y), 0, 0)).rgb;
    return c / 16;
}
float4 up(float2 uv : TEXCOORD0) : COLOR0 { return float4(lerp(tex2Dlod(Pic, float4(uv, 0, 0)).rgb, Soft(Low, uv, Size.zw), Set.x), 1); }

// the picture itself, small and blurred (linear), for the brightness around a point and for the average colour
float4 small(float2 uv : TEXCOORD0) : COLOR0
{
    float3 c = 0; for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) c += Lin(tex2Dlod(Pic, float4(uv + (float2(x, y) - 1.5) * 2 * Size.xy, 0, 0)).rgb);
    return float4(c / 16, 1);
}
float4 mean(float2 uv : TEXCOORD0) : COLOR0
{
    float3 c = 0; for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) c += min(tex2Dlod(Pic, float4((float2(x, y) + 0.5) / 8, 0, 0)).rgb, 0.5);
    return float4(c / 64, Set.x);
}

float4 light(float2 uv : TEXCOORD0, float2 at : VPOS) : COLOR0
{
    float3 c = Lin(tex2Dlod(Pic, float4(uv, 0, 0)).rgb);
    // depth: a little darker than its surroundings becomes a little darker still, and the other way round
    float here = Lum(c) + 0.004, around = Lum(Soft(Wide, uv, Size.zw)) + 0.004;
    float more = clamp(pow(abs(here / around), Set.y), 0.85, 1.25);
    c *= more < 1 ? lerp(1, more, saturate(here * 12 - 0.1)) : more;                         // never the dark parts: at night everything stays visible
    float3 m = tex2Dlod(Mean, float4(0.5, 0.5, 0, 0)).rgb;
    c += tex2Dlod(Low, float4(uv, 0, 0)).rgb * Set.x * lerp(1, 0.2, smoothstep(0.03, 0.14, Lum(m)));   // lamps at night; by day the eye is used to the light
    // the brightest: towards white, and a shoulder instead of a cut
    float top = Top(c); c = lerp(c, top.xxx, 0.55 * smoothstep(0.55, 1.8, top));
    c = c < 0.75 ? c : 0.75 + 0.25 * (1 - exp((0.75 - c) * 4));
    float n = frac(52.9829189 * frac(dot(at + Set.w * float2(47, 17) * 8, float2(0.06711056, 0.00583715))));
    return float4(saturate(Srgb(c) + (n - 0.5) * (1.2 / 255)), 1);
}
