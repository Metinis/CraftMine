#include "Mesh.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "Render/Materials.h"
#include "Render/Backend.h"

bool Mesh::clearData()
{
    loadedData = false;
    if (!gpu) {
        return false;
    }
    gfx::backend().removeMesh(gpu);
    gpu.reset();
    deletedData = true;
    return true;
}

bool Mesh::has(const Part part) const
{
    return loadedData && gpu && (part == Part::Opaque ? gpu->opaqueTriangles : gpu->alphaTriangles) > 0;
}

void Mesh::render(const Part part, const glm::vec3& cameraPos, const bool allFaces)
{
    std::lock_guard<std::mutex> lock(meshMutex);
    if (!loadedData || !gpu) {
        return;
    }
    auto draw = [&](const uint32_t firstTriangle, const uint32_t triangles) {
        if (triangles > 0) gfx::backend().drawMesh(*gpu, firstTriangle, triangles);
    };

    if (part == Part::AlphaTested) {
        draw(gpu->opaqueTriangles, gpu->alphaTriangles);
        return;
    }
    if (allFaces) {
        draw(0, gpu->opaqueTriangles);
        return;
    }

    // Draw the face directions the camera can see, merging neighbouring groups.
    uint32_t first = 0, pending = 0;
    for (int i = 0; i < gfx::kFaceGroups; ++i) {
        const auto& group = gpu->faceGroups[i];
        bool visible = true;
        if (i < 6) {
            const float position = cameraPos[i / 2];
            visible = i % 2 == 0 ? position > group.limit : position < group.limit;
        }
        if (visible) {
            pending += group.triangles;
        } else {
            draw(first, pending);
            first += pending + group.triangles;
            pending = 0;
        }
    }
    draw(first, pending);
}

void Mesh::loadData(const std::vector<glm::vec3>& vertices, const std::vector<glm::vec3>& normals,
                    const std::vector<glm::vec2>& UVs, const std::vector<uint32_t>& sourceIndices,
                    const std::vector<float>& brightnessFloats, const bool transparent)
{
    std::lock_guard<std::mutex> lock(meshMutex);
    if (loadedData) {
        clearData();
    }

    // Chunk meshes are quads: 4 vertices and 6 indices (0,1,2,2,3,0) per face. If the index
    // list doesn't match the vertex data (it must never reference missing vertices), rebuild it.
    std::vector<uint32_t> rebuilt;
    const bool mismatch = vertices.size() % 4 == 0 && sourceIndices.size() != vertices.size() / 4 * 6;
    if (mismatch) {
        std::cout << "[Mesh] index/vertex mismatch (" << sourceIndices.size() << " indices, " << vertices.size()
                  << " vertices), rebuilding quad indices" << std::endl;
        rebuilt.resize(vertices.size() / 4 * 6);
        for (uint32_t q = 0; q < vertices.size() / 4; ++q) {
            const uint32_t b = q * 4;
            uint32_t* out = &rebuilt[q * 6];
            out[0] = b; out[1] = b + 1; out[2] = b + 2; out[3] = b + 2; out[4] = b + 3; out[5] = b;
        }
    }

    const std::vector<uint32_t>& indices = mismatch ? rebuilt : sourceIndices;

    std::vector<ChunkVertex> interleaved(vertices.size());
    for (size_t i = 0; i < vertices.size(); ++i) {
        ChunkVertex& v = interleaved[i];
        v.position[0] = vertices[i].x; v.position[1] = vertices[i].y; v.position[2] = vertices[i].z;
        const glm::vec3 n = i < normals.size() ? glm::normalize(normals[i]) : glm::vec3(0.0f, 1.0f, 0.0f);
        for (int axis = 0; axis < 3; ++axis) v.normal[axis] = static_cast<int8_t>(std::lround(n[axis] * 127.0f));
        const glm::vec2 uv = i < UVs.size() ? UVs[i] : glm::vec2(0.0f);
        v.uv[0] = uv.x; v.uv[1] = uv.y;
        const float brightness = i < brightnessFloats.size() ? brightnessFloats[i] : 1.0f;
        v.brightness = static_cast<uint8_t>(std::lround(std::clamp(brightness, 0.0f, 1.0f) * 255.0f));
    }
    // A corner UV can sit on the tile's right edge (and map to the next tile), so classify
    // each face by its UV centroid.
    for (size_t i = 0; i < interleaved.size(); ++i) {
        const size_t quad = i & ~static_cast<size_t>(3);
        const size_t count = std::min<size_t>(4, interleaved.size() - quad);
        float u = 0.0f;
        for (size_t j = 0; j < count; ++j) u += interleaved[quad + j].uv[0];
        const int tile = Materials::tileFromUV(u / static_cast<float>(count));
        interleaved[i].tile = static_cast<uint32_t>(tile);
        // Lava glows equally on all sides.
        if (transparent && (Materials::flags(tile) & MAT_EMISSIVE) != 0) interleaved[i].brightness = 255;
    }

    gpu = gfx::backend().createMesh(gfx::MeshData::build(std::move(interleaved), indices, transparent));

    loadedData = true;
}

Mesh::~Mesh()
{
    std::lock_guard<std::mutex> lock(meshMutex);
    clearData();
}
