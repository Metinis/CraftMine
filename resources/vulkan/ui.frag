#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D image;
#ifdef TEXT
layout(push_constant) uniform Push { vec4 color; };
void main() { outColor = vec4(color.rgb, color.a * textureLod(image, uv, 0.0f).a); }
#else
void main() { outColor = textureLod(image, uv, 0.0f); }
#endif
