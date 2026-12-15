#version 460
#extension GL_GOOGLE_include_directive : require
// Water. The nearest surface has traced shadows and reflections; surfaces behind it (HIDDEN)
// are only tinted.
#define SKY_BINDING 2
#define LIGHTS_BINDING 3
#define WAVES_BINDING 1
#include "common.glsl"
#include "lights.glsl"
#include "waves.glsl"
layout(location = 0) in vec3 worldPos;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texturePos;
layout(location = 3) in float brightness;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 4) uniform sampler2DArray atlas;
layout(set = 0, binding = 5) uniform sampler2D blockLight;  // nearest
layout(set = 0, binding = 6) uniform sampler2D gDistance;
layout(set = 0, binding = 7) uniform sampler2D waterShadow;
layout(set = 0, binding = 8) uniform sampler2D reflections;

// Reflection for a full resolution pixel: bilinear, ignoring texels of other surfaces.
vec4 upsampleReflection(vec2 uv, float distanceFromCamera) {
    vec2 size = vec2(textureSize(reflections, 0));
    vec2 p = uv * size - 0.5f;
    vec2 base = floor(p), f = p - base;
    float tolerance = 0.03f * distanceFromCamera + 0.1f;
    vec4 sum = vec4(0.0f);
    for (int i = 0; i < 4; ++i) {
        vec2 o = vec2(i & 1, i >> 1);
        vec4 c = texelFetch(reflections, ivec2(clamp(base + o, vec2(0.0f), size - 1.0f)), 0);
        if (c.a <= 0.0f) continue;
        vec2 w = mix(1.0f - f, f, o);
        sum += vec4(c.rgb, 1.0f) * ((w.x * w.y + 1e-3f) * exp(-abs(c.a - distanceFromCamera) / tolerance));
    }
    return sum.a > 1e-5f ? vec4(sum.rgb / sum.a, 1.0f) : vec4(0.0f);
}

void main() {
    vec4 tex = texture(atlas, vec3(texturePos, float(frame.terrainLayer)));
    tex.a = min(tex.a * 1.4f, 1.0f);
    vec2 screenPos = gl_FragCoord.xy / vec2(frame.width, frame.height);
#ifndef HIDDEN
    // Sampled before any branch: the mip level comes from screen space derivatives.
    vec2 slope = texture(waves, vec3(worldPos.xz / WAVE_PATCH_LARGE, 0.0f), 1.5f).yz +
                 texture(waves, vec3(worldPos.xz / WAVE_PATCH_SMALL, 1.0f), 1.5f).yz;
#endif
    vec3 toFrag = worldPos - frame.cameraPos.xyz;
    float distanceFromCamera = length(toFrag);
    vec3 viewDir = toFrag / max(distanceFromCamera, 1e-4f);
    vec3 n = normalize(normal);
#ifdef HIDDEN
    // The depth buffer holds the nearest water here, so solid geometry is tested by distance.
    float solid = texelFetch(gDistance, ivec2(gl_FragCoord.xy), 0).r;
    if (solid > 0.0f && distanceFromCamera > solid) discard;
    float lit = 1.0f;
#else
    float lit = texelFetch(waterShadow, ivec2(gl_FragCoord.xy), 0).r;
#endif
    vec3 fogColor = skyColor(viewDir);
    if (distanceFromCamera >= frame.fogEnd) {
        outColor = vec4(fogColor, tex.a);
        return;
    }
    // Ambient light as on the surface seen through the water.
    vec3 ambient = frame.ambientLight.rgb * skyAmbient(textureLod(blockLight, screenPos, 0.0f).a);
    vec3 color = combineLight(ambient + lit * directLight(n), blockLightUnshadowed(worldPos, n)) * tex.rgb * brightness;

#ifndef HIDDEN
    if (n.y > 0.5f) {
        vec3 waveN = waveNormal(slope);
        // Crests facing the sun are brighter.
        color *= max(1.0f + 1.5f * (dot(waveN, frame.lightDir.xyz) - frame.lightDir.y), 0.0f);

        vec3 reflDir = waterReflectionDir(viewDir, waveN);
        vec4 traced = upsampleReflection(screenPos, distanceFromCamera);
        // Slivers of water that the half resolution pass missed just reflect the sky.
        vec3 reflection = traced.a > 0.0f ? traced.rgb : skyColor(reflDir);
        float cosTheta = clamp(-dot(viewDir, waveN), 0.0f, 1.0f);
        float fresnel = 0.02f + 0.98f * pow(1.0f - cosTheta, 5.0f);
        float k = clamp(0.1f + 0.6f * fresnel, 0.0f, 0.6f);
        color = mix(color, reflection, k);
        tex.a = max(tex.a, k);

        float glint = 0.8f * lit * pow(saturate(dot(reflDir, frame.lightDir.xyz)), 400.0f);
        color += glint * vec3(1.0f, 0.95f, 0.8f) * frame.directLight.rgb;
        tex.a = max(tex.a, saturate(glint * frame.directLight.r));
    }
#endif
    outColor = vec4(mix(color, fogColor, fogFactor(distanceFromCamera)), tex.a);
}
