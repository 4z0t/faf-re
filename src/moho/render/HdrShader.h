#pragma once

// Engine addition, not in the shipped binary.
//
// HLSL for `ren_Hdr` (HdrRenderer): the pass that maps the first world view's floating-point frame into the head.
// The game's shaders work on display (gamma-encoded) values, so the pass decodes with a 2.2 power, applies the
// exposure and the tone curve on linear light, and encodes again. Alpha is the glow amount the bloom reads and the
// water mask; it is passed through, clamped to 0..1 as the 8-bit head would have stored it.
//
// Curves (Params.y):
// 0: clamp, the picture the 8-bit head gives (exposure still applies).
// 1: the ACES filmic fit (Krzysztof Narkowicz, "ACES Filmic Tone Mapping Curve", 2016), per channel. It changes
//    mid tones too, so the interface drawn inside the world view (selection brackets, range rings) shifts colour.
// 2 (the default): roll-off: linear light below the knee (Params.w) is kept as it is, and what lies above it is
//    compressed smoothly towards white, so the map's mid tones are unchanged and only highlights gain range.
// Params.z = 1 is a measuring view: white where any channel of the frame is above 1, black elsewhere.

namespace moho
{
  inline constexpr char kHdrShaderSource[] = R"hlsl(
cbuffer HdrConstants : register(b0)
{
    float4 Params; // exposure, curve, debug view, roll-off knee (linear)
};

Texture2D<float4> Scene : register(t4);
SamplerState Linear : register(s0);

float4 HdrVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 AcesFit(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float3 RollOff(float3 x, float knee)
{
    const float span = max(1.0 - knee, 1.0e-3);
    const float3 over = max(x - knee, 0.0);
    return min(x, knee) + span * (1.0 - exp(-over / span));
}

float4 HdrPS(float4 position : SV_Position) : SV_Target
{
    const float4 frame = Scene.Load(int3(int2(position.xy), 0));
    // max() also turns a NaN from any pass into 0, as the 8-bit head would have stored it.
    const float3 display = max(frame.rgb, 0.0);
    const float alpha = saturate(frame.a);

    if (Params.z > 0.5) {
        const float peak = max(display.r, max(display.g, display.b));
        return float4((peak > 1.0 ? 1.0 : 0.0).xxx, alpha);
    }

    const float3 light = pow(display, 2.2) * Params.x;
    float3 mapped;
    if (Params.y < 0.5) {
        mapped = saturate(light);
    } else if (Params.y < 1.5) {
        mapped = AcesFit(light * 1.1); // 1.1: land views keep about the 8-bit picture's mean brightness
    } else {
        mapped = saturate(RollOff(light, Params.w));
    }
    return float4(pow(mapped, 1.0 / 2.2), alpha);
}
)hlsl";
} // namespace moho
