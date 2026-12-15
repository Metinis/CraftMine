// Water waves (simulated by the waves_* shaders): height, slope x, slope z per layer.
// Define WAVES_BINDING before the include.
layout(set = 0, binding = WAVES_BINDING) uniform sampler2DArray waves; // linear, repeats

vec3 waveNormal(vec2 slope) { return normalize(vec3(-slope.x, 1.0f, -slope.y)); }

// A wave only tilts the normal. Rays that a tilted wave sends below the surface would bounce
// off the next wave: flip them up.
vec3 waterReflectionDir(vec3 viewDir, vec3 waveN) {
    vec3 dir = reflect(viewDir, waveN);
    dir.y = max(abs(dir.y), 0.02f);
    return normalize(dir);
}
