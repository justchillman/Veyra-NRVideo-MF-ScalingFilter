// Spatial debanding in SDR code values. Input/output remain linear BT.709.
Texture2D<float4> sourceTex : register(t0);
RWTexture2D<float4> outputTex : register(u0);
cbuffer Params : register(b0) { uint width; uint height; float strength; uint unused1; };

float3 encodeSrgb(float3 c) {
    c = max(c, 0.0);
    return select(c <= 0.0031308, 12.92 * c, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}
float3 decodeSrgb(float3 c) {
    c = max(c, 0.0);
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}
float3 sampleLinear(int2 p) {
    p = clamp(p, int2(0, 0), int2(width - 1, height - 1));
    return sourceTex.Load(int3(p, 0)).rgb;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= width || id.y >= height) return;
    const int2 p = int2(id.xy);
    const float4 original = sourceTex.Load(int3(p, 0));
    if (strength <= 0.0) { outputTex[id.xy] = original; return; }
    // Do not clip extended-range values produced by colour conversion/grading.
    if (any(original.rgb < 0.0) || any(original.rgb > 1.0)) {
        outputTex[id.xy] = original;
        return;
    }
    const float3 center = encodeSrgb(original.rgb);
    const int2 offsets[4] = {int2(4, 0), int2(-4, 0), int2(0, 4), int2(0, -4)};
    float3 sum = center;
    float weight = 1.0;
    [unroll] for (int i = 0; i < 4; ++i) {
        // Check every intervening pixel, not just the distant endpoint: a
        // one-pixel HUD line can lie between two similarly coloured regions.
        float maxDelta = 0.0;
        bool valid = true;
        float3 v = center;
        [unroll] for (int step = 1; step <= 4; ++step) {
            float3 linearValue = sampleLinear(p + offsets[i] * step / 4);
            if (any(linearValue < 0.0) || any(linearValue > 1.0)) valid = false;
            float3 code = encodeSrgb(linearValue);
            float3 delta = abs(code - center);
            maxDelta = max(maxDelta, max(max(delta.r, delta.g), delta.b));
            v = code;
        }
        float w = valid ? 1.0 - smoothstep(2.0 / 255.0, 6.0 / 255.0, maxDelta) : 0.0;
        sum += v * w;
        weight += w;
    }
    // Static, zero-centred dither avoids temporal shimmer.
    uint h = id.x * 1973u + id.y * 9277u + 26699u;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    float noise = (float(h & 65535u) / 65535.0 - 0.5) / 255.0;
    float gate = saturate((weight - 1.0) / 4.0);
    float3 filtered = saturate(sum / weight + noise * gate);
    float3 result = saturate(center + (filtered - center) * clamp(strength, 0.0, 2.0));
    outputTex[id.xy] = float4(decodeSrgb(result), original.a);
}
