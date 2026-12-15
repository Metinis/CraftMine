#include "Common.h"

// ---------------------------------------------------------------------------
// FFT water waves. The surface is a sum of WAVE_SIZE^2 travelling waves per layer:
//   height(x, t) = sum over k of h(k, t) * exp(i k.x)
// evaluated with an inverse FFT. Real fields are packed in pairs into complex ones:
//   xy = height + i * slopeX,   zw = slopeZ
// Frequencies use FFT order: index i is wave number i, or i - WAVE_SIZE in the upper half.
// ---------------------------------------------------------------------------
inline float2 cmul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }

// Advances the start spectrum h0 (built once on the CPU) to the current time.
kernel void waves_spectrum(uint2 gid [[thread_position_in_grid]],
                           constant WaveParams& params [[buffer(0)]],
                           device const float2* h0 [[buffer(1)]],
                           device float4* spectrum [[buffer(2)]])
{
    const int2 m = select(int2(gid), int2(gid) - WAVE_SIZE, gid >= uint2(WAVE_SIZE / 2));
    const float2 k = 2.0f * M_PI_F * float2(m) / params.patchSize;

    // Deep water: long waves travel faster. Every wave makes a whole number of cycles in
    // WAVE_PERIOD seconds, so only the fraction of a cycle matters and the phase stays precise.
    const float cycles = round(sqrt(9.81f * length(k)) * WAVE_PERIOD / (2.0f * M_PI_F));
    const float phase = 2.0f * M_PI_F * fract(cycles * (params.time / WAVE_PERIOD));
    const float2 rotation = float2(precise::cos(phase), precise::sin(phase));

    const uint2 mirrored = (WAVE_SIZE - gid) % WAVE_SIZE; // index of -k
    const float2 a = h0[gid.y * WAVE_SIZE + gid.x];
    const float2 b = h0[mirrored.y * WAVE_SIZE + mirrored.x];
    // Minus: waves travel along +k. The conjugate term makes the result real.
    const float2 h = cmul(a, float2(rotation.x, -rotation.y)) + cmul(float2(b.x, -b.y), rotation);

    // slope = i k h, so height + i * slopeX = h - kx h.
    spectrum[gid.y * WAVE_SIZE + gid.x] = float4(h * (1.0f - k.x), float2(-h.y, h.x) * k.y);
}

// 256 point inverse FFT of one line in threadgroup memory: 4 radix-4 Stockham passes,
// 64 threads with one butterfly each per pass. The result ends up in `a`.
constant uint kWaveThreads = WAVE_SIZE / 4;

inline float4 twiddle(float4 v, float angle) {
    const float2 w = float2(precise::cos(angle), precise::sin(angle));
    return float4(cmul(v.xy, w), cmul(v.zw, w));
}

inline void inverseFFT(threadgroup float4* a, threadgroup float4* b, uint j) {
    threadgroup float4* source = a;
    threadgroup float4* target = b;
    for (uint span = 1; span < WAVE_SIZE; span *= 4) {
        const uint offset = j % span;
        const float angle = 2.0f * M_PI_F * float(offset) / float(span * 4);
        const float4 v0 = source[j];
        const float4 v1 = twiddle(source[j + kWaveThreads], angle);
        const float4 v2 = twiddle(source[j + kWaveThreads * 2], angle * 2.0f);
        const float4 v3 = twiddle(source[j + kWaveThreads * 3], angle * 3.0f);

        const float4 s02 = v0 + v2, d02 = v0 - v2, s13 = v1 + v3, d13 = v1 - v3;
        const float4 id13 = float4(-d13.y, d13.x, -d13.w, d13.z); // i * d13
        const uint out = (j - offset) * 4 + offset;
        target[out] = s02 + s13;
        target[out + span] = d02 + id13;
        target[out + span * 2] = s02 - s13;
        target[out + span * 3] = d02 - id13;

        threadgroup_barrier(mem_flags::mem_threadgroup);
        threadgroup float4* swap = source;
        source = target;
        target = swap;
    }
}

kernel void waves_fft_rows(uint row [[threadgroup_position_in_grid]],
                           uint tid [[thread_index_in_threadgroup]],
                           device float4* data [[buffer(2)]])
{
    threadgroup float4 a[WAVE_SIZE];
    threadgroup float4 b[WAVE_SIZE];
    for (uint i = tid; i < WAVE_SIZE; i += kWaveThreads) a[i] = data[row * WAVE_SIZE + i];
    threadgroup_barrier(mem_flags::mem_threadgroup);
    inverseFFT(a, b, tid);
    for (uint i = tid; i < WAVE_SIZE; i += kWaveThreads) data[row * WAVE_SIZE + i] = a[i];
}

kernel void waves_fft_columns(uint column [[threadgroup_position_in_grid]],
                              uint tid [[thread_index_in_threadgroup]],
                              constant WaveParams& params [[buffer(0)]],
                              device const float4* data [[buffer(2)]],
                              texture2d_array<float, access::write> waves [[texture(0)]])
{
    threadgroup float4 a[WAVE_SIZE];
    threadgroup float4 b[WAVE_SIZE];
    for (uint i = tid; i < WAVE_SIZE; i += kWaveThreads) a[i] = data[i * WAVE_SIZE + column];
    threadgroup_barrier(mem_flags::mem_threadgroup);
    inverseFFT(a, b, tid);
    for (uint i = tid; i < WAVE_SIZE; i += kWaveThreads) {
        waves.write(float4(a[i].xyz, 0.0f), uint2(column, i), params.layer); // height, slope x, slope z
    }
}
