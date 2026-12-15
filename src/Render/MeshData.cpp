#include "MeshData.h"

#include <algorithm>
#include <cstdlib>

#include "Materials.h"

namespace gfx {
    MeshData MeshData::build(std::vector<ChunkVertex> vertices, const std::vector<uint32_t>& indices, const bool transparent) {
        MeshData mesh;
        mesh.mask = transparent ? RT_MASK_TRANSPARENT : RT_MASK_SOLID;
        constexpr int kAlpha = kFaceGroups;
        std::vector<uint32_t> groupIndices[kAlpha + 1];
        bool waterOnly = true;

        for (size_t t = 0; t < indices.size() / 3; ++t) {
            const uint32_t i0 = indices[t * 3 + 0];
            const uint32_t i1 = indices[t * 3 + 1];
            const uint32_t i2 = indices[t * 3 + 2];
            if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) continue;
            const ChunkVertex& v0 = vertices[i0];

            const uint32_t flags = Materials::flags(static_cast<int>(v0.tile));
            if ((flags & MAT_WATER) == 0) waterOnly = false;

            int group = kAlpha;
            if ((flags & (MAT_CUTOUT | MAT_WATER)) == 0) {
                group = kFaceGroups - 1; // not axis aligned: always drawn
                for (int axis = 0; axis < 3; ++axis) {
                    if (std::abs(static_cast<int>(v0.normal[axis])) != 127) continue;
                    const bool positive = v0.normal[axis] > 0;
                    group = axis * 2 + (positive ? 0 : 1);
                    const float plane = v0.position[axis];
                    FaceGroup& g = mesh.faceGroups[group];
                    g.limit = groupIndices[group].empty() ? plane
                            : positive ? std::min(g.limit, plane) : std::max(g.limit, plane);
                }
            }
            groupIndices[group].insert(groupIndices[group].end(), {i0, i1, i2});
        }

        mesh.indices.reserve(indices.size());
        for (int group = 0; group <= kAlpha; ++group) {
            mesh.indices.insert(mesh.indices.end(), groupIndices[group].begin(), groupIndices[group].end());
            const auto triangles = static_cast<uint32_t>(groupIndices[group].size() / 3);
            if (group < kAlpha) {
                mesh.faceGroups[group].triangles = triangles;
                mesh.opaqueTriangles += triangles;
            } else {
                mesh.alphaTriangles = triangles;
            }
        }
        // Rays that ignore water use RT_MASK_SOLID, which lets the hardware skip water-only meshes.
        // Lava shares a mesh with water and must stay visible to them.
        if (transparent && !waterOnly) mesh.mask = RT_MASK_ALL;
        mesh.vertices = std::move(vertices);
        return mesh;
    }
}
