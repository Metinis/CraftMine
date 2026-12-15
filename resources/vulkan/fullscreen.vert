#version 460
layout(location = 0) out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    uv = vec2(p.x, 1.0f - p.y);
}
