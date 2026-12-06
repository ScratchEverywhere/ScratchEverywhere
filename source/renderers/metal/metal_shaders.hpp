#pragma once

inline constexpr const char *kMetalSolidShader = R"msl(
#include <metal_stdlib>
using namespace metal;

struct SolidVertex {
    packed_float2 position;
    packed_float4 color;
};

struct SolidOut {
    float4 position [[position]];
    float4 color;
};

vertex SolidOut solid_vertex(uint vid [[vertex_id]],
                             constant SolidVertex *vertices [[buffer(0)]],
                             constant float2 &viewSize [[buffer(1)]]) {
    SolidVertex v = vertices[vid];
    SolidOut out;
    out.position = float4(v.position.x / viewSize.x * 2.0 - 1.0,
                          1.0 - v.position.y / viewSize.y * 2.0,
                          0.0, 1.0);
    out.color = float4(v.color);
    return out;
}

fragment float4 solid_fragment(SolidOut in [[stage_in]]) {
    return in.color;
}
)msl";
