// GPU subtitle & GameSub HUD overlay compositor.
// Draws a tight-cropped quad over dstRect with SDR, scRGB, HDR10 PQ linear-light
// background blend, or HDR10 PQ standalone premultiplied UI output (XeSS).
#include "HdrColor.hlsli"

Texture2D<float4> overlayTex : register(t0);
Texture2D<float4> bgTex : register(t1);
SamplerState linearClamp : register(s0);

cbuffer OverlayConstants : register(b0)
{
    float4 dstRect;   // x=left, y=top, z=width, w=height in RT pixels
    float2 rtSize;    // width, height of destination RT
    float2 bgOrigin;  // pixel offset of bgTex origin = floor(dstRect.xy) for mode == 2
    uint mode;        // 0=SDR, 1=scRGB, 2=HDR10 PQ linear blend over bgTex, 3=HDR10 PQ standalone UI
    float hdrOverlayNits; // HDR reference white in nits for sRGB overlays (default 203.0)
    uint2 reserved;
    float4 innerRect; // blur second pass: x, y, width, height of the rectangle that is blurred fully
};

struct VSOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOut vsMain(uint vertex : SV_VertexID)
{
    static const float2 kUv[6] = {
        float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0),
        float2(1.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0),
    };
    const float2 uv = kUv[vertex];
    const float2 px = dstRect.xy + uv * dstRect.zw;
    const float2 ndc = float2((px.x / rtSize.x) * 2.0 - 1.0, 1.0 - (px.y / rtSize.y) * 2.0);
    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    o.uv = uv;
    return o;
}

float3 srgbToLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow(max((c + 0.055) / 1.055, 0.0), 2.4));
}

#ifdef VEYRA_OVERLAY_BLUR
// Average of a short strip just outside one edge of the rectangle: three rows deep, nine samples along the edge.
float3 edgeColor(int2 origin, int2 outward, int2 along, int spread, int2 maxCoord)
{
    float3 sum = 0.0;
    for (int j = 0; j < 3; ++j)
        for (int i = -4; i <= 4; ++i)
            sum += overlayTex.Load(int3(clamp(origin + outward * (1 + 2 * j) + along * (i * spread), int2(0, 0), maxCoord), 0)).rgb;
    return sum / 27.0;
}

// The colour of one side of the rectangle (0 left, 1 right, 2 top, 3 bottom) at the pixel p, smooth along the side: it is sampled at a few FIXED
// places (each averaged over its whole cell) and interpolated between them. Sampled at the pixel's own column, the fine detail of whatever lies
// along the edge (the ornament of a panel, a fence) was pulled into the rectangle as streaks.
float3 edgeSmooth(int2 corner0, int2 corner1, int side, int2 p, int spread, int2 maxCoord)
{
    const bool horizontal = side >= 2;
    const int len = max(horizontal ? corner1.x - corner0.x : corner1.y - corner0.y, 1);
    const int start = horizontal ? corner0.x : corner0.y;
    const int pos = horizontal ? p.x - corner0.x : p.y - corner0.y;
    const int anchors = 12;
    const float cell = float(len) / float(anchors);
    const float t = (float(pos) + 0.5) / cell - 0.5;
    const int k0 = int(floor(t));
    const float f = saturate(t - float(k0));
    const int alongSpread = max(1, int(cell / 8.0)); // nine samples cover a cell and a little more (spread, the radius, is not used along the edge)
    float3 sum = 0.0;
    for (int n = 0; n < 2; ++n) {
        const int k = clamp(k0 + n, 0, anchors - 1);
        const int a = start + int((float(k) + 0.5) * cell);
        int2 origin, outward, along;
        if (side == 0)      { origin = int2(corner0.x, a);     outward = int2(-1, 0); along = int2(0, 1); }
        else if (side == 1) { origin = int2(corner1.x - 1, a); outward = int2(1, 0);  along = int2(0, 1); }
        else if (side == 2) { origin = int2(a, corner0.y);     outward = int2(0, -1); along = int2(1, 0); }
        else                { origin = int2(a, corner1.y - 1); outward = int2(0, 1);  along = int2(1, 0); }
        sum += edgeColor(origin, outward, along, alongSpread, maxCoord) * (n == 0 ? 1.0 - f : f);
    }
    return sum;
}

// Separable Gaussian over overlayTex (a copy of the picture under the overlay), one direction per pass:
// mode 4 = horizontal (opaque), 5 = vertical, 6 = smudge (both faded out toward the edge of the rectangle: alpha for a blend). reserved.x = radius in pixels (float bits). bgOrigin: where overlayTex's
// first pixel is on this render target. 
float4 psMain(VSOut input) : SV_Target
{
    uint w = 0, h = 0;
    overlayTex.GetDimensions(w, h);
    const int2 maxCoord = int2(max(int(w) - 1, 0), max(int(h) - 1, 0));
    const int2 base = int2(floor(input.pos.xy - bgOrigin));
    const float radius = max(asfloat(reserved.x), 0.5);
    float3 filled = 0.0;
    if (mode == 6u) {
        // Smudge: the rectangle (innerRect, on the render target) is filled with the colours around it, pulled in from the four
        // sides and weighted by how near the side is; whatever is under it is not used.
        const int2 corner0 = int2(floor(innerRect.xy - bgOrigin + 0.5));
        const int2 corner1 = int2(floor(innerRect.xy + innerRect.zw - bgOrigin + 0.5));
        const int2 p = clamp(base, corner0, corner1 - 1);
        const int spread = max(1, int(radius * 0.25));
        const float3 left = edgeSmooth(corner0, corner1, 0, p, spread, maxCoord);
        const float3 right = edgeSmooth(corner0, corner1, 1, p, spread, maxCoord);
        const float3 top = edgeSmooth(corner0, corner1, 2, p, spread, maxCoord);
        const float3 bottom = edgeSmooth(corner0, corner1, 3, p, spread, maxCoord);
        const float wl = 1.0 / pow(float(p.x - corner0.x) + 1.0, 2.0), wr = 1.0 / pow(float(corner1.x - p.x), 2.0);
        const float wt = 1.0 / pow(float(p.y - corner0.y) + 1.0, 2.0), wb = 1.0 / pow(float(corner1.y - p.y), 2.0);
        filled = (left * wl + right * wr + top * wt + bottom * wb) / (wl + wr + wt + wb);
    }
    const int stride = max(1, int(ceil(radius / 16.0)));
    const int taps = (mode == 6u) ? -1 : int(ceil(radius / float(stride)));
    const float sigma = max(radius * 0.5, 0.5);
    const int2 axis = (mode == 5u) ? int2(0, 1) : int2(1, 0);
    float4 sum = 0.0;
    float total = 0.0;
    for (int k = -taps; k <= taps; ++k) {
        const float d = float(k * stride);
        const float weight = exp(-(d * d) / (2.0 * sigma * sigma));
        sum += overlayTex.Load(int3(clamp(base + axis * (k * stride), int2(0, 0), maxCoord), 0)) * weight;
        total += weight;
    }
    float alpha = 1.0;
    if (mode >= 5u) {
        // second pass: fully blurred inside innerRect, fading out over the feather (reserved.y pixels) outside it
        const float feather = max(asfloat(reserved.y), 0.5);
        const float2 halfSize = innerRect.zw * 0.5;
        const float2 outside = max(abs(input.pos.xy - (innerRect.xy + halfSize)) - halfSize, 0.0);
        alpha = 1.0 - smoothstep(0.0, feather, length(outside));
    }
    return float4(mode == 6u ? filled : (sum / max(total, 1e-6)).rgb, alpha);
}
#else
float4 psMain(VSOut input) : SV_Target
{
    const float4 over = overlayTex.Sample(linearClamp, input.uv);
    if (over.a <= 1e-5) discard;

    if (mode == 0u) {
        return saturate(over);
    }

    const float3 srgb = saturate(over.rgb / over.a);
    const float nits = hdrOverlayNits > 0.0 ? hdrOverlayNits : 203.0;
    const float3 hudLin = srgbToLinear(srgb) * (nits / 80.0);

    if (mode == 1u) {
        return float4(hudLin * over.a, over.a);
    }

    if (mode == 2u) {
        uint bgW = 0, bgH = 0;
        bgTex.GetDimensions(bgW, bgH);
        const int2 maxCoord = int2(max(int(bgW) - 1, 0), max(int(bgH) - 1, 0));
        const int2 bgCoord = clamp(int2(floor(input.pos.xy - bgOrigin)), int2(0, 0), maxCoord);
        const float3 bgPq = bgTex.Load(int3(bgCoord, 0)).rgb;
        const float3 bgLin = HdrDecodePq(bgPq);
        return float4(HdrEncodePq(lerp(bgLin, hudLin, over.a)), 1.0);
    }

    // mode == 3u: HDR10 PQ standalone premultiplied UI for XeSS exclusionUiTarget_
    return float4(HdrEncodePq(hudLin) * over.a, over.a);
}
#endif
