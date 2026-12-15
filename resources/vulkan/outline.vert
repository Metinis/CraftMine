#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec3 position;
void main() { gl_Position = frame.viewProj * vec4(position, 1.0f); }
