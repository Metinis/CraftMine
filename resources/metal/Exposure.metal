#include "Common.h"

// ---------------------------------------------------------------------------
// Auto exposure (eye adaptation) for the path tracer. One threadgroup measures the
// center-weighted average luminance of the HDR image and adapts the exposure. The average is taken
// in gamma space, where equal steps look equally large: bright areas count more than in a log
// average, so dark shade doesn't push sunlit surfaces into white.
// exposure[0] = last measured average luminance (linear), exposure[1] = current exposure.
// ---------------------------------------------------------------------------
constant uint kExposureThreads = 256;
constant uint kExposureGrid = 64;      // 64 x 64 sample points
constant float kExposureKey = 0.21f;   // average luminance to aim for
constant float kMeterGamma = 2.2f;
constant float kMaxMeteredLuminance = 4.0f; // the sun and noisy pixels don't darken the image
constant float kMinExposure = 0.6f;    // keeps a daytime sky bright when it fills the view
constant float kMaxExposure = 3.0f;

kernel void exposure_update(uint tid [[thread_index_in_threadgroup]],
                            constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                            device float* exposure [[buffer(0)]],
                            texture2d<float> hdr [[texture(0)]],
                            texture2d<float, access::write> exposureTexture [[texture(1)]])
{
    threadgroup float valueSum[kExposureThreads];
    threadgroup float weightSum[kExposureThreads];

    const float2 size = float2(hdr.get_width(), hdr.get_height());
    float sumValue = 0.0f;
    float sumWeight = 0.0f;
    for (uint i = tid; i < kExposureGrid * kExposureGrid; i += kExposureThreads) {
        const float2 uv = (float2(i % kExposureGrid, i / kExposureGrid) + 0.5f) / float(kExposureGrid);
        const float3 c = hdr.read(uint2(uv * size)).rgb;
        const float luminance = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
        const float2 d = uv - 0.5f;
        const float w = exp(-dot(d, d) * 6.0f); // center weighted
        sumValue += pow(clamp(luminance, 0.0f, kMaxMeteredLuminance), 1.0f / kMeterGamma) * w;
        sumWeight += w;
    }
    valueSum[tid] = sumValue;
    weightSum[tid] = sumWeight;
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint stride = kExposureThreads / 2; stride > 0; stride >>= 1) {
        if (tid < stride) {
            valueSum[tid] += valueSum[tid + stride];
            weightSum[tid] += weightSum[tid + stride];
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    if (tid == 0) {
        const float average = pow(valueSum[0] / max(weightSum[0], 1e-4f), kMeterGamma);
        const float target = clamp(kExposureKey / max(average, 1e-4f), kMinExposure, kMaxExposure);
        float current = exposure[1];
        if (frame.resetExposure != 0 || !(current > 0.0f)) {
            current = target;
        } else {
            // Adapt faster when the scene gets darker (exposure rises) than when it brightens.
            const float tau = target > current ? 0.6f : 1.2f;
            current = mix(current, target, 1.0f - exp(-frame.deltaTime / tau));
        }
        exposure[0] = average;
        exposure[1] = current;
        exposureTexture.write(float4(current, 0.0f, 0.0f, 0.0f), uint2(0, 0));
    }
}
