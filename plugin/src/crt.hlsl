// CRT screen: CRT-Lottes ("PUBLIC DOMAIN CRT STYLED SCAN-LINE SHADER" by Timothy Lottes), as in Matsilagi's ReShade port
// that the launcher used before (RSRetroArch @ 73dc21f), with the same settings. Compiled by CI (fxc, ps_3_0) into
// crt_ps.h; drawn by crt.cpp over the finished frame, right before it is shown.

sampler2D Frame : register(s0);   // the finished frame, linear filtering, clamped
float4 Grid : register(c0);       // xy: the CRT's cells (columns = screen width, scanlines = half the height, at least 480)
                                  // zw: the screen in pixels
float4 Tone : register(c1);       // x: CRT: brightBoost; bright: the picture's gain after the grade (the CRT's old boost, see crt.cpp)
                                  // y: the brightness curve's exponent (1 = none), z: contrast S-curve (0 = none, 1 = smoothstep),
                                  // w: vibrance (0 = none)
float4 More : register(c2);       // x: black level (0 = as it is)

// The settings the launcher's ReShade preset used (the rest are the shader's defaults)
#define hardScan      -8.0
#define hardPix       -3.0
#define maskDark       0.7
#define maskLight      1.3
#define hardBloomPix  -1.5
#define hardBloomScan -2.0
#define bloomAmt       0.15
// No curve (owner, 2026-12-17: only the look of the pixels, the picture stays flat, no dark or odd corners)
// shape 2.0: exp2(scale * pow(abs(x), 2)) = exp2(scale * x * x)
// shadowMask 2 (aperture grille), scaleInLinearGamma 1, doBloom on

float3 ToLinear(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(abs(c + 0.055) / 1.055, 2.4); }
float3 ToSrgb(float3 c) { return c < 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 0.41666) - 0.055; }

float3 Fetch(float2 pos, float2 off)
{
    pos = (floor(pos * Grid.xy + off) + 0.5) / Grid.xy;
    float inside = max(abs(pos.x - 0.5), abs(pos.y - 0.5)) > 0.5 ? 0.0 : 1.0;
    return inside * ToLinear(Tone.x * tex2D(Frame, pos).rgb);
}

float2 Dist(float2 pos) { pos = pos * Grid.xy; return -((pos - floor(pos)) - 0.5); }

float Gaus(float pos, float scale) { return exp2(scale * pos * pos); }

float3 Horz3(float2 pos, float off)
{
    float3 b = Fetch(pos, float2(-1.0, off)), c = Fetch(pos, float2(0.0, off)), d = Fetch(pos, float2(1.0, off));
    float dst = Dist(pos).x;
    float wb = Gaus(dst - 1.0, hardPix), wc = Gaus(dst, hardPix), wd = Gaus(dst + 1.0, hardPix);
    return (b * wb + c * wc + d * wd) / (wb + wc + wd);
}

float3 Horz5(float2 pos, float off)
{
    float3 a = Fetch(pos, float2(-2.0, off)), b = Fetch(pos, float2(-1.0, off)), c = Fetch(pos, float2(0.0, off));
    float3 d = Fetch(pos, float2(1.0, off)), e = Fetch(pos, float2(2.0, off));
    float dst = Dist(pos).x;
    float wa = Gaus(dst - 2.0, hardPix), wb = Gaus(dst - 1.0, hardPix), wc = Gaus(dst, hardPix);
    float wd = Gaus(dst + 1.0, hardPix), we = Gaus(dst + 2.0, hardPix);
    return (a * wa + b * wb + c * wc + d * wd + e * we) / (wa + wb + wc + wd + we);
}

float3 Horz7(float2 pos, float off)
{
    float3 a = Fetch(pos, float2(-3.0, off)), b = Fetch(pos, float2(-2.0, off)), c = Fetch(pos, float2(-1.0, off));
    float3 d = Fetch(pos, float2(0.0, off)), e = Fetch(pos, float2(1.0, off)), f = Fetch(pos, float2(2.0, off));
    float3 g = Fetch(pos, float2(3.0, off));
    float dst = Dist(pos).x;
    float wa = Gaus(dst - 3.0, hardBloomPix), wb = Gaus(dst - 2.0, hardBloomPix), wc = Gaus(dst - 1.0, hardBloomPix);
    float wd = Gaus(dst, hardBloomPix), we = Gaus(dst + 1.0, hardBloomPix), wf = Gaus(dst + 2.0, hardBloomPix);
    float wg = Gaus(dst + 3.0, hardBloomPix);
    return (a * wa + b * wb + c * wc + d * wd + e * we + f * wf + g * wg) / (wa + wb + wc + wd + we + wf + wg);
}

float Scan(float2 pos, float off) { return Gaus(Dist(pos).y + off, hardScan); }
float BloomScan(float2 pos, float off) { return Gaus(Dist(pos).y + off, hardBloomScan); }

float3 Tri(float2 pos)
{
    return Horz3(pos, -1.0) * Scan(pos, -1.0) + Horz5(pos, 0.0) * Scan(pos, 0.0) + Horz3(pos, 1.0) * Scan(pos, 1.0);
}

float3 Bloom(float2 pos)
{
    return Horz5(pos, -2.0) * BloomScan(pos, -2.0) + Horz7(pos, -1.0) * BloomScan(pos, -1.0) + Horz7(pos, 0.0) * BloomScan(pos, 0.0)
         + Horz7(pos, 1.0) * BloomScan(pos, 1.0) + Horz5(pos, 2.0) * BloomScan(pos, 2.0);
}

// Aperture grille: one screen column each of red, green, blue
float3 Mask(float2 pos)
{
    float x = frac(pos.x / 3.0);
    return x < 0.333 ? float3(maskLight, maskDark, maskDark) : x < 0.666 ? float3(maskDark, maskLight, maskDark) : float3(maskDark, maskDark, maskLight);
}

// Black level, the brightness curve, contrast and colour (owner, 2026-12-18: washed out; vibrant but not oversaturated, natural
// contrast, everything visible at night)
float3 Grade(float3 c)
{
    c = saturate((c - More.x) / (1.0 - More.x));
    c = pow(c, Tone.y);
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    // the S-curve fades out in the darkest part, so night scenes keep what they show
    c = lerp(c, c * c * (3.0 - 2.0 * c), Tone.z * smoothstep(0.0, 0.3, luma));
    // vibrance: greyish colours get more, colours already strong hardly any
    float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    return saturate(lerp(luma.xxx, c, 1.0 + Tone.w * (1.0 - sat)));
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float3 color = Tri(uv);
    color += Bloom(uv) * bloomAmt;
    color *= Mask(floor(uv * Grid.zw) + 0.5);
    return float4(Grade(ToSrgb(color)), 1.0);
}

// The game's picture before the HUD is drawn over it: black level, brightness, contrast and colour
float4 bright(float2 uv : TEXCOORD0) : COLOR0
{
    return float4(saturate(Grade(tex2D(Frame, uv).rgb) * Tone.x), 1.0);
}
