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

inline constexpr const char *kMetalPenShader = R"msl(
#include <metal_stdlib>
using namespace metal;

struct PenLine {
    packed_float2 a;
    packed_float2 b;
    float radius;
    packed_float4 color;
};

struct PenOut {
    float4 position [[position]];
    float2 a [[flat]];
    float2 b [[flat]];
    float radius [[flat]];
    float4 color [[flat]];
};

vertex PenOut pen_vertex(uint vid [[vertex_id]],
                         uint iid [[instance_id]],
                         constant PenLine *lines [[buffer(0)]],
                         constant float2 &viewSize [[buffer(1)]]) {
    PenLine l = lines[iid];
    float2 a = float2(l.a), b = float2(l.b);
    float len = length(b - a);
    float2 along = len > 1e-3 ? (b - a) / len : float2(1.0, 0.0);
    float2 across = float2(-along.y, along.x);
    float reach = l.radius + 1.0;

    float2 p = (vid & 1) ? b + along * reach : a - along * reach;
    p += across * ((vid & 2) ? reach : -reach);

    PenOut out;
    out.position = float4(p.x / viewSize.x * 2.0 - 1.0,
                          1.0 - p.y / viewSize.y * 2.0,
                          0.0, 1.0);
    out.a = a;
    out.b = b;
    out.radius = l.radius;
    out.color = float4(l.color);
    return out;
}

fragment float4 pen_fragment(PenOut in [[stage_in]]) {
    float2 ab = in.b - in.a, ap = in.position.xy - in.a;
    float h = clamp(dot(ap, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    float cover = clamp(in.radius + 0.5 - length(ap - ab * h), 0.0, 1.0);
    if (cover <= 0.0) discard_fragment();
    return float4(in.color.rgb, in.color.a * cover);
}
)msl";

inline constexpr const char *kMetalSpriteShader = R"msl(
#include <metal_stdlib>
using namespace metal;

struct SpriteVertex {
    packed_float2 position;
    packed_float2 uv;
};

struct SpriteParams {
    float opacity;
    float brightness;
    float color;
    float fisheye;
    float whirl;
    float pixelate;
    float mosaic;
    float premult;
    float2 texSize;
};

struct SpriteOut {
    float4 position [[position]];
    float2 uv;
};

constant float kEpsilon = 1e-3;
constant float2 kCenter = float2(0.5, 0.5);

vertex SpriteOut sprite_vertex(uint vid [[vertex_id]],
                               constant SpriteVertex *vertices [[buffer(0)]],
                               constant float2 &viewSize [[buffer(1)]]) {
    SpriteVertex v = vertices[vid];
    SpriteOut out;
    out.position = float4(v.position.x / viewSize.x * 2.0 - 1.0,
                          1.0 - v.position.y / viewSize.y * 2.0,
                          0.0, 1.0);
    out.uv = float2(v.uv);
    return out;
}

float3 rgb2hsv(float3 c) {
    float4 K = float4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    float4 p = mix(float4(c.bg, K.wz), float4(c.gb, K.xy), step(c.b, c.g));
    float4 q = mix(float4(p.xyw, c.r), float4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return float3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

float3 hsv2rgb(float3 c) {
    float4 K = float4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    float3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

fragment float4 sprite_fragment(SpriteOut in [[stage_in]],
                                texture2d<float> tex [[texture(0)]],
                                sampler smp [[sampler(0)]],
                                constant SpriteParams &u [[buffer(0)]]) {
    float2 uv = in.uv;

    if (abs(u.mosaic) > 0.001) {
        float tiles = clamp(round((abs(u.mosaic) + 10.0) / 10.0 + kEpsilon), 1.0, 512.0);
        uv = fract(tiles * uv);
    }

    if (abs(u.pixelate) > 0.001) {
        float pixelateAmount = abs(u.pixelate) / 10.0;
        float2 pixelTexelSize = u.texSize / max(pixelateAmount, kEpsilon);
        uv = (floor(uv * pixelTexelSize) + kCenter) / pixelTexelSize;
    }

    float2 centered = uv - kCenter;

    if (abs(u.whirl) > 0.001) {
        float whirlRad = u.whirl * 3.14159265 / 180.0;
        float kRadius = 0.5;
        float dist = length(centered);
        float whirlFactor = max(1.0 - (dist / kRadius), 0.0);
        float whirlActual = whirlRad * whirlFactor * whirlFactor;
        float s = sin(whirlActual);
        float cosA = cos(whirlActual);
        centered = float2(cosA * centered.x - s * centered.y,
                          s * centered.x + cosA * centered.y);
    }

    if (abs(u.fisheye) > 0.001) {
        float fisheyeAmount = max(0.0, (u.fisheye + 100.0) / 100.0);
        float2 vec = centered / 0.5;
        float vecLength = length(vec);
        if (vecLength > 0.0001) {
            float r = pow(min(vecLength, 1.0), fisheyeAmount) * max(1.0, vecLength);
            float2 unit = vec / vecLength;
            centered = r * unit * 0.5;
        }
    }

    uv = centered + kCenter;

    const float2 uvDx = dfdx(uv);
    const float2 uvDy = dfdy(uv);

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        discard_fragment();
    }

    float4 color = tex.sample(smp, uv, gradient2d(uvDx, uvDy));
    if (color.a < 0.001) {
        discard_fragment();
    }
    if (u.premult > 0.5) color.rgb = clamp(color.rgb / color.a, 0.0, 1.0);

    if (abs(u.color) > 0.001) {
        float3 hsv = rgb2hsv(color.rgb);

        const float minLightness = 0.11 / 2.0;
        const float minSaturation = 0.09;
        if (hsv.z < minLightness) hsv = float3(0.0, 1.0, minLightness);
        else if (hsv.y < minSaturation) hsv = float3(0.0, minSaturation, hsv.z);

        hsv.x = fract(hsv.x + u.color / 200.0);
        color.rgb = hsv2rgb(hsv);
    }

    if (abs(u.brightness) > 0.001) {
        float brightnessAmount = clamp(u.brightness, -100.0, 100.0) / 100.0;
        color.rgb = clamp(color.rgb + float3(brightnessAmount), 0.0, 1.0);
    }

    color.a *= u.opacity;

    return color;
}
)msl";

inline constexpr const char *kMetalTextShader = R"msl(
#include <metal_stdlib>
using namespace metal;

struct TextVertex {
    packed_float2 position;
    packed_float2 uv;
};

struct TextOut {
    float4 position [[position]];
    float2 uv;
};

vertex TextOut text_vertex(uint vid [[vertex_id]],
                           constant TextVertex *vertices [[buffer(0)]],
                           constant float2 &viewSize [[buffer(1)]]) {
    TextVertex v = vertices[vid];
    TextOut out;
    out.position = float4(v.position.x / viewSize.x * 2.0 - 1.0,
                          1.0 - v.position.y / viewSize.y * 2.0,
                          0.0, 1.0);
    out.uv = float2(v.uv);
    return out;
}

fragment float4 text_fragment(TextOut in [[stage_in]],
                              texture2d<float> atlas [[texture(0)]],
                              sampler smp [[sampler(0)]],
                              constant float4 &color [[buffer(0)]]) {
    float alpha = atlas.sample(smp, in.uv).r;
    return float4(color.rgb, color.a * alpha);
}
)msl";
