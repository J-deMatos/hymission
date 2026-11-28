#pragma once

namespace hymission::smoke {

// offscreen_animation = "smoke". Input is a premultiplied, transparent layer
// holding one native draw of a window, in framebuffer orientation (the vertex
// shader is the full-screen strip of stage_edge_shader.hpp). The two affine
// axes map framebuffer pixels to untransformed monitor pixels, and the inverse
// axes map back. All geometry is in monitor pixels; uRect is the window's
// current preview rect.
//
// uProgress 0 leaves the layer unchanged; 1 leaves nothing. In between, spots
// of the window dissolve in noise order (the upper ones a little earlier),
// grey into smoke, break into streaks and drift up and sideways, while a soft
// haze billows up from the window and clears again.
inline constexpr char fragmentShader[] = R"(#version 300 es
precision highp float;
uniform sampler2D uTexture;
uniform sampler2D uMirror;
uniform bool uHasMirror;
uniform vec2 uSize;
uniform vec3 uAxisX;
uniform vec3 uAxisY;
uniform vec3 uInvX;
uniform vec3 uInvY;
uniform vec4 uRect;
uniform vec4 uSample;
uniform vec4 uSampleFB;
uniform float uProgress;
uniform float uSeed;
uniform float uRise;
uniform float uTurbulence;
uniform float uDensity;
uniform float uGrain;
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 mirrorColor;

// Share of the animation one spot of the window takes to turn to smoke.
const float EDGE = 0.3;
const vec3 SMOKE = vec3(0.80, 0.81, 0.84);

vec2 monitorPoint(vec2 p) {
    return vec2(dot(uAxisX, vec3(p, 1.0)), dot(uAxisY, vec3(p, 1.0)));
}
vec2 framebufferPoint(vec2 m) {
    return vec2(dot(uInvX, vec3(m, 1.0)), dot(uInvY, vec3(m, 1.0)));
}
bool inside(vec2 p, vec4 b) {
    return all(greaterThanEqual(p, b.xy)) && all(lessThan(p, b.xy + b.zw));
}

// Value noise and 4-octave fractal noise, roughly in [0, 1].
float hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}
float fbm(vec2 p) {
    float value = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 4; ++i) {
        value += amplitude * noise(p);
        p = mat2(1.6, 1.2, -1.2, 1.6) * p + vec2(11.7, 5.3);
        amplitude *= 0.5;
    }
    return value / 0.9375;
}

// Window-local position in window heights: x in [0, w/h], y in [0, 1] downwards.
vec2 local(vec2 m) {
    return (m - uRect.xy) / uRect.w;
}

// 0 while this spot of the window is intact, 1 once it has turned to smoke.
float dissolved(vec2 q) {
    // Fractal noise clusters around 0.5; stretch it so the order spans the animation.
    float n = clamp((fbm(q * (4.0 / uGrain) + uSeed) - 0.5) * 2.4 + 0.5, 0.0, 1.0);
    float order = mix(n, clamp(q.y, 0.0, 1.0), 0.3);
    return clamp((uProgress - order * (1.0 - EDGE)) / EDGE, 0.0, 1.0);
}

// The layer at monitor point m; nothing outside the freshly cleared sample area.
vec4 layerAt(sampler2D layer, vec2 m) {
    if (!inside(m, uSample))
        return vec4(0.0);
    // Clamp to the centres of interior texels: bilinear filtering could
    // otherwise fetch a stale texel just outside the cleared rectangle.
    vec2 p = clamp(framebufferPoint(m), uSampleFB.xy + vec2(0.5), uSampleFB.xy + uSampleFB.zw - vec2(0.5));
    return texture(layer, p / uSize);
}

void main() {
    vec2 m = monitorPoint(gl_FragCoord.xy);
    float t = uProgress;
    vec2 q = local(m);

    // A dissolving spot travels up by uRise window heights and is swirled
    // sideways by a slowly changing flow field, accelerating as it dissolves.
    // Find the source spot that has moved to this pixel by iterating the inverse.
    vec2 flow = q * (1.5 / uGrain) + vec2(uSeed * 0.37, t * 0.8);
    vec2 swirl = vec2(fbm(flow), fbm(flow + vec2(5.2, 1.3))) - 0.5;
    vec2 travel = vec2(swirl.x * 1.2 * uTurbulence, -uRise - swirl.y * 0.6 * uTurbulence) * uRect.w;
    vec2 source = m;
    float k = 0.0;
    for (int i = 0; i < 3; ++i) {
        k = dissolved(local(source));
        source = m - travel * k * k;
    }
    k = dissolved(local(source));

    vec4 color = layerAt(uTexture, source);
    vec4 mirror = uHasMirror ? layerAt(uMirror, source) : color;

    // Dissolving material greys into smoke, breaks into rising streaks and thins out.
    float grey = smoothstep(0.0, 0.6, k) * 0.8;
    float streak = smoothstep(0.35, 0.75, fbm(vec2(q.x * 9.0, q.y * 3.0 + t * 2.5) / uGrain + uSeed));
    float keep = (1.0 - smoothstep(0.15, 1.0, k)) * mix(1.0, streak, smoothstep(0.0, 0.6, k));
    color.rgb = mix(color.rgb, SMOKE * color.a, grey);
    mirror.rgb = mix(mirror.rgb, SMOKE * mirror.a, grey);
    color *= keep;
    mirror *= keep;

    // Haze: a soft grey cloud billowing up from the window, densest mid-way.
    float across = smoothstep(-0.2, 0.15, q.x) * smoothstep(-0.2, 0.15, uRect.z / uRect.w - q.x);
    float top = -(uRise * t + 0.15);
    float along = smoothstep(top, top + 0.35, q.y) * (1.0 - smoothstep(0.75, 1.1, q.y));
    float cloud = smoothstep(0.4, 0.85, fbm(q * (2.2 / uGrain) + vec2(uSeed + 3.1, t * 1.6)));
    float haze = clamp(uDensity, 0.0, 1.0) * 0.55 * cloud * across * along * sin(3.14159265 * t);

    fragColor = vec4(SMOKE * haze, haze) + color * (1.0 - haze);
    mirrorColor = uHasMirror ? vec4(SMOKE * haze, haze) + mirror * (1.0 - haze) : fragColor;
}
)";

} // namespace hymission::smoke
