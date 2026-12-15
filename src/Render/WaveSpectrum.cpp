#include "WaveSpectrum.h"

#include <cmath>
#include <random>

#include <glm/gtc/constants.hpp>

namespace {
    // Look of the water (1 block = 1 meter).
    constexpr float kWaveHeight = 0.04f;                          // RMS height in blocks
    constexpr float kWavePeakLength = 8.0f;                       // length of the strongest waves in blocks
    const glm::vec2 kWindDirection = glm::normalize(glm::vec2(1.0f, 0.6f));
    constexpr float kWaveLayerSplit = 4.0f;                       // rad/block: longer waves go in the large layer
}

namespace WaveSpectrum {
    std::vector<std::vector<glm::vec2>> start() {
        constexpr int N = WAVE_SIZE;

        // Phillips spectrum with random phases, scaled to the wanted wave height.
        std::mt19937 rng(1337);
        std::normal_distribution<float> gauss;
        std::vector<std::vector<glm::vec2>> h0(WAVE_LAYERS);
        double variance = 0.0;
        for (int layer = 0; layer < WAVE_LAYERS; ++layer) {
            h0[layer].assign(N * N, glm::vec2(0.0f));
            const float dk = 2.0f * glm::pi<float>() / patchSize(layer);
            for (int y = 0; y < N; ++y) {
                for (int x = 0; x < N; ++x) {
                    // FFT order. The Nyquist row and column have no mirror image and stay 0.
                    if (x == N / 2 || y == N / 2) continue;
                    const glm::vec2 k = dk * glm::vec2(x < N / 2 ? x : x - N, y < N / 2 ? y : y - N);
                    const float length = glm::length(k);
                    if (length == 0.0f || (length < kWaveLayerSplit) != (layer == 0)) continue;
                    const float k2 = length * length;
                    // exp(-a/k^2)/k^4 peaks at k^2 = a/2.
                    const float peak = 2.0f * glm::pi<float>() / kWavePeakLength;
                    float p = std::exp(-2.0f * peak * peak / k2) / (k2 * k2);
                    const float alongWind = glm::dot(k / length, kWindDirection);
                    p *= 0.2f + 0.8f * alongWind * alongWind;
                    if (alongWind < 0.0f) p *= 0.1f;         // few waves run against the wind
                    p *= std::exp(-k2 * 0.02f * 0.02f);      // fade out the smallest ripples
                    h0[layer][y * N + x] = glm::vec2(gauss(rng), gauss(rng)) * std::sqrt(p) * dk;
                    variance += 2.0 * glm::dot(h0[layer][y * N + x], h0[layer][y * N + x]);
                }
            }
        }
        const float scale = kWaveHeight / static_cast<float>(std::sqrt(variance));
        for (std::vector<glm::vec2>& layer : h0) {
            for (glm::vec2& h : layer) h *= scale;
        }
        return h0;
    }

    WaveParams params(const int layer, const double time) {
        WaveParams p{};
        p.patchSize = patchSize(layer);
        p.time = static_cast<float>(std::fmod(time, static_cast<double>(WAVE_PERIOD)));
        p.layer = static_cast<uint32_t>(layer);
        return p;
    }
}
