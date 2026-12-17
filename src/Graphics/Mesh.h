#pragma once
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <vector>

namespace gfx { struct MeshGPU; }

// A chunk mesh, uploaded to the GPU by loadData().
class Mesh {
private:
    std::shared_ptr<gfx::MeshGPU> gpu;

    std::mutex meshMutex;

    bool clearData();

public:
    // Opaque triangles need no alpha test; the others are cutout textures or water.
    enum class Part { Opaque, AlphaTested };

    bool loadedData = false;
    bool deletedData = false;
    bool beingRendered = false;

    // Issues the indexed draw in the render pass that is active.
    // `allFaces`: also the faces that point away from the camera (shadow maps).
    void render(Part part, const glm::vec3& cameraPos, bool allFaces = false);
    bool has(Part part) const;

    // Uploads the geometry; no CPU copy is kept. `transparent` selects the ray tracing instance mask.
    void loadData(const std::vector<glm::vec3>& vertices, const std::vector<glm::vec3>& normals,
                  const std::vector<glm::vec2>& UVs, const std::vector<uint32_t>& indices,
                  const std::vector<float>& brightnessFloats, bool transparent);

    ~Mesh();
};
