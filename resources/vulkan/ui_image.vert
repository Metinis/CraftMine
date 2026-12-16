#version 460
// UI images: positions in clip space, x multiplied for the HUD's aspect correction
// (gfx::setUIAspectCorrection). Text uses ui.vert.
layout(push_constant) uniform Push { float scaleX; };
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texturePos;
layout(location = 0) out vec2 uv;
void main() {
    gl_Position = vec4(position.x * scaleX, position.y, 0.0f, 1.0f);
    uv = texturePos;
}
