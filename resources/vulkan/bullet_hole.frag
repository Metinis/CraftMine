#version 460
layout(location = 0) in vec2 local;
layout(location = 1) flat in float opacity;
layout(location = 0) out vec4 outColor;

void main() {
    float r = length(local);
    float hole = 1.0f - smoothstep(0.38f, 0.48f, r);         // the dark middle
    float rim = (1.0f - smoothstep(0.48f, 1.0f, r)) * 0.45f; // scorched around it
    float alpha = max(hole * 0.92f, rim) * opacity;
    if (alpha < 0.01f) discard;
    outColor = vec4(0.04f, 0.035f, 0.03f, alpha);
}
