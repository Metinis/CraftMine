#version 460
// UI images and text: positions in clip space.
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texturePos;
layout(location = 0) out vec2 uv;
void main() {
    gl_Position = vec4(position, 0.0f, 1.0f);
    uv = texturePos;
}
