#version 460
#extension GL_GOOGLE_include_directive : require
// The nearest water surface, for the compute shaders that trace rays from it:
// r = distance to the camera (0 = none), g = face id.
#include "common.glsl"
layout(location = 0) in vec3 worldPos;
layout(location = 1) in vec3 normal;
layout(location = 0) out vec2 surface;

void main() { surface = vec2(max(length(worldPos - frame.cameraPos.xyz), 1e-4f), faceId(normal)); }
