#pragma once

#include <cstdint>
#include <vector>

#include "ShaderTypes.h"

namespace gfx {
    // Opaque triangles are grouped by face direction (+x -x +y -y +z -z, other), so directions
    // that face away from the camera can be skipped. `limit` is the plane coordinate of the
    // group's most visible face: the camera must be beyond it to see any of them.
    static constexpr int kFaceGroups = 7;
    struct FaceGroup { uint32_t triangles = 0; float limit = 0.0f; };

    // A chunk mesh on the GPU, extended by the backends.
    struct MeshGPU {
        virtual ~MeshGPU() = default;
        uint32_t opaqueTriangles = 0; // come first, the alpha tested ones follow
        uint32_t alphaTriangles = 0;
        FaceGroup faceGroups[kFaceGroups];
    };

    // A chunk mesh ready for upload.
    struct MeshData {
        std::vector<ChunkVertex> vertices;
        std::vector<uint32_t> indices; // opaque triangles by face group, then alpha tested ones
        uint32_t opaqueTriangles = 0;
        uint32_t alphaTriangles = 0;
        FaceGroup faceGroups[kFaceGroups];
        uint32_t mask = RT_MASK_SOLID; // ray tracing instance mask
        bool rayTraced = true;         // false: only drawn (distant terrain), not in the ray tracing scene

        // Splits triangles into opaque (grouped by face direction) and alpha tested ones (cutout
        // textures, water).
        static MeshData build(std::vector<ChunkVertex> vertices, const std::vector<uint32_t>& indices, bool transparent);

        bool empty() const { return indices.empty(); }
    };
}
