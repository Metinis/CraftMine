#pragma once
#include <vector>
#include <glm/glm.hpp>

#include "ShaderTypes.h"

// FFT water waves, tiled over the world by both render modes (see the waves_* shaders).
namespace WaveSpectrum {
    constexpr float patchSize(const int layer) { return layer == 0 ? WAVE_PATCH_LARGE : WAVE_PATCH_SMALL; }

    // The waves at time 0: WAVE_SIZE^2 complex amplitudes in FFT order for each layer.
    std::vector<std::vector<glm::vec2>> start();

    WaveParams params(int layer, double time);
}
