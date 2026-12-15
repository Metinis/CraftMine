// GLSL version of resources/metal/Lights.h. Define LIGHTS_BINDING before the include.
//
// Light from emissive blocks (glowstone, lava, jack-o'-lanterns). Every emitter is a box with a
// mask of glowing faces. LightGrid (built by BlockLights.cpp) lists the emitters in reach of each
// cell of 8x8x8 blocks. Units: 1 = full daylight on a surface, linear.
layout(std430, set = 0, binding = LIGHTS_BINDING) readonly buffer LightBlock { uint lightWords[]; };

// Number of lights in reach of `p`; `first` = word with the index of the first one.
uint lightCell(vec3 p, out uint first) {
    vec3 origin = uintBitsToFloat(uvec3(lightWords[0], lightWords[1], lightWords[2]));
    ivec3 size = ivec3(lightWords[4], lightWords[5], lightWords[6]);
    ivec3 cell = ivec3(floor((p - origin) / BLOCK_LIGHT_CELL));
    first = 0u;
    if (lightWords[7] == 0u || any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, size))) return 0u;
    uint word = lightWords[9] / 4u + 2u * uint(cell.x + size.x * (cell.y + size.y * cell.z));
    first = lightWords[10] / 4u + lightWords[word];
    return lightWords[word + 1u];
}

BlockLight cellLight(uint first, uint i) {
    uint word = lightWords[8] / 4u + 8u * lightWords[first + i];
    BlockLight light;
    light.position = uintBitsToFloat(uvec4(lightWords[word], lightWords[word + 1u], lightWords[word + 2u], lightWords[word + 3u]));
    light.radiance = uintBitsToFloat(uvec4(lightWords[word + 4u], lightWords[word + 5u], lightWords[word + 6u], lightWords[word + 7u]));
    return light;
}

// Sign of the glowing face that `p` can see along each axis, 0 = none. Mask: +x -x +y -y +z -z.
vec3 facingFaces(BlockLight light, vec3 p) {
    uint mask = uint(light.position.w);
    vec3 v = p - light.position.xyz;
    vec3 faces = vec3(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        if (v[axis] > 0.501f && (mask & (1u << (axis * 2))) != 0u) faces[axis] = 1.0f;
        if (v[axis] < -0.501f && (mask & (2u << (axis * 2))) != 0u) faces[axis] = -1.0f;
    }
    return faces;
}

// Fades to zero at BLOCK_LIGHT_RANGE.
float lightWindow(float distanceSquared) {
    float x = distanceSquared / (BLOCK_LIGHT_RANGE * BLOCK_LIGHT_RANGE);
    float w = saturate(1.0f - x * x);
    return w * w;
}

// Approximate unshadowed light reaching a surface, as a fraction of the emitter's radiance.
// Never zero where the exact value isn't.
float lightEstimate(BlockLight light, vec3 p, vec3 n) {
    vec3 v = light.position.xyz - p;
    float d2 = max(dot(v, v), 1e-6f);
    float d = sqrt(d2);
    vec3 dir = v / d;
    float area = dot(abs(facingFaces(light, p)), abs(dir));
    float slack = 0.87f / d; // half the diagonal of the block
    return area * saturate((dot(n, dir) + slack) / (1.0f + slack)) * lightWindow(d2) / (PI * max(d2, 0.3f));
}

struct LightSample {
    vec3 light;    // irradiance / pi, without the shadow
    vec3 dir;
    float distance;
};

// Picks one emitter with a probability close to its share of the light (resampled importance
// sampling over up to `candidates` of them) and a random point on one of its faces.
LightSample sampleBlockLight(vec3 p, vec3 n, uint candidates) {
    LightSample result;
    result.light = vec3(0.0f);
    result.dir = n;
    result.distance = 0.0f;
    uint first;
    uint count = lightCell(p, first);
    if (count == 0u) return result;

    bool everyOne = count <= candidates;
    uint tries = everyOne ? count : candidates;
    float candidateWeight = everyOne ? 1.0f : float(count) / float(candidates);
    BlockLight chosen;
    chosen.position = vec4(0.0f);
    chosen.radiance = vec4(0.0f);
    float chosenWeight = 0.0f, sum = 0.0f;
    for (uint i = 0u; i < tries; ++i) {
        uint index = everyOne ? i : min(uint(rngNext() * float(count)), count - 1u);
        BlockLight light = cellLight(first, index);
        float weight = lightEstimate(light, p, n) * luminance(light.radiance.rgb);
        if (weight <= 0.0f) continue;
        sum += weight * candidateWeight;
        if (rngNext() * sum < weight * candidateWeight) {
            chosen = light;
            chosenWeight = weight;
        }
    }
    if (chosenWeight <= 0.0f) return result;

    vec3 faces = facingFaces(chosen, p);
    float faceCount = dot(abs(faces), vec3(1.0f));
    float pick = rngNext() * faceCount;
    int axis = 0;
    for (int a = 0; a < 3; ++a) {
        if (faces[a] == 0.0f) continue;
        axis = a;
        if (pick < 1.0f) break;
        pick -= 1.0f;
    }
    vec2 spot = rngNext2();
    vec3 point = vec3(spot, rngNext()) - 0.5f;
    point[axis] = faces[axis] * 0.5f;
    vec3 v = chosen.position.xyz + point - p;
    float d2 = max(dot(v, v), 1e-4f);
    result.distance = sqrt(d2);
    result.dir = v / result.distance;
    float cosSurface = dot(n, result.dir);
    float cosLight = -result.dir[axis] * faces[axis];
    if (cosSurface <= 0.0f || cosLight <= 0.0f) return result;
    vec3 center = chosen.position.xyz - p;
    result.light = chosen.radiance.rgb * (cosSurface * cosLight * faceCount * lightWindow(dot(center, center)) /
                                          (PI * max(d2, 0.05f)) * (sum / chosenWeight));
    return result;
}

// Noise free approximation without shadows, for surfaces where a ray per pixel isn't worth it.
vec3 blockLightUnshadowed(vec3 p, vec3 n) {
    uint first;
    uint count = lightCell(p, first);
    uint used = min(count, 16u);
    vec3 sum = vec3(0.0f);
    for (uint i = 0u; i < used; ++i) {
        BlockLight light = cellLight(first, i * count / used);
        sum += light.radiance.rgb * lightEstimate(light, p, n);
    }
    return used > 0u ? sum * (float(count) / float(used)) : sum;
}
