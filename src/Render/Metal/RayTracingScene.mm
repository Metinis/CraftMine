#include "MetalPrivate.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace gfx {

    // -----------------------------------------------------------------------
    // Mesh upload: raster buffers + BLAS inputs
    // -----------------------------------------------------------------------
    std::shared_ptr<MetalMesh> createMetalMesh(const MeshData& data) {
        auto mesh = std::make_shared<MetalMesh>();
        mesh->mask = data.mask;
        mesh->opaqueTriangles = data.opaqueTriangles;
        mesh->alphaTriangles = data.alphaTriangles;
        std::copy(std::begin(data.faceGroups), std::end(data.faceGroups), std::begin(mesh->faceGroups));
        context().statMeshUploads.fetch_add(1, std::memory_order_relaxed);
        if (data.empty()) {
            return mesh;
        }
        id<MTLDevice> device = context().device;

        std::vector<TrianglePrimitive> prims(data.indices.size() / 3);
        for (size_t t = 0; t < prims.size(); ++t) {
            const ChunkVertex& v0 = data.vertices[data.indices[t * 3 + 0]];
            const ChunkVertex& v1 = data.vertices[data.indices[t * 3 + 1]];
            const ChunkVertex& v2 = data.vertices[data.indices[t * 3 + 2]];
            TrianglePrimitive& p = prims[t];
            p.uv0 = cm_float2(v0.uv[0], v0.uv[1]);
            p.uv1 = cm_float2(v1.uv[0], v1.uv[1]);
            p.uv2 = cm_float2(v2.uv[0], v2.uv[1]);
            p.brightness = static_cast<float>(v0.brightness) / 255.0f;
            p.tile = v0.tile;
            p.normal = glm::vec4(v0.normal[0], v0.normal[1], v0.normal[2], 0.0f) / 127.0f;
        }

        mesh->vertexBuffer = [device newBufferWithBytes:data.vertices.data()
                                                 length:data.vertices.size() * sizeof(ChunkVertex)
                                                options:MTLResourceStorageModeShared];
        mesh->indexBuffer = [device newBufferWithBytes:data.indices.data()
                                                length:data.indices.size() * sizeof(uint32_t)
                                               options:MTLResourceStorageModeShared];
        mesh->primitiveBuffer = [device newBufferWithBytes:prims.data()
                                                    length:prims.size() * sizeof(TrianglePrimitive)
                                                   options:MTLResourceStorageModeShared];
        return mesh;
    }

    static MTLPrimitiveAccelerationStructureDescriptor* blasDescriptor(const MetalMesh& mesh) {
        NSMutableArray* geometries = [NSMutableArray array];
        auto addGeometry = [&](uint32_t firstTriangle, uint32_t count, bool opaque) {
            if (count == 0) return;
            MTLAccelerationStructureTriangleGeometryDescriptor* g = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            g.vertexBuffer = mesh.vertexBuffer;
            g.vertexBufferOffset = 0;
            g.vertexStride = sizeof(ChunkVertex);
            g.vertexFormat = MTLAttributeFormatFloat3;
            g.indexBuffer = mesh.indexBuffer;
            g.indexBufferOffset = static_cast<NSUInteger>(firstTriangle) * 3 * sizeof(uint32_t);
            g.indexType = MTLIndexTypeUInt32;
            g.triangleCount = count;
            g.opaque = opaque;
            // Copied into the BLAS, so alpha tests read their triangle without looking up the instance.
            g.primitiveDataBuffer = mesh.primitiveBuffer;
            g.primitiveDataBufferOffset = static_cast<NSUInteger>(firstTriangle) * sizeof(TrianglePrimitive);
            g.primitiveDataStride = sizeof(TrianglePrimitive);
            g.primitiveDataElementSize = sizeof(TrianglePrimitive);
            [geometries addObject:g];
        };
        // Geometry 0 = opaque triangles (if any), next = alpha tested. Shaders map
        // (geometry, primitive) back to the primitive buffer with opaqueTriangleCount.
        addGeometry(0, mesh.opaqueTriangles, true);
        addGeometry(mesh.opaqueTriangles, mesh.alphaTriangles, false);

        MTLPrimitiveAccelerationStructureDescriptor* desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        desc.geometryDescriptors = geometries;
        desc.usage = MTLAccelerationStructureUsageNone;
        return desc;
    }

    // -----------------------------------------------------------------------
    // Scene
    // -----------------------------------------------------------------------
    RayTracingScene& RayTracingScene::get() {
        static RayTracingScene scene;
        return scene;
    }

    RayTracingScene::RayTracingScene() {
        id<MTLDevice> device = context().device;
        MTLResidencySetDescriptor* desc = [MTLResidencySetDescriptor new];
        desc.label = @"Ray tracing scene";
        NSError* error = nil;
        residencySet = [device newResidencySetWithDescriptor:desc error:&error];
        if (residencySet == nil) {
            std::cerr << "[Metal] Failed to create the residency set: " << error.localizedDescription.UTF8String << std::endl;
            std::exit(1);
        }
        [context().queue addResidencySet:residencySet];
        fence = [device newFence];
        createDummy();
    }

    // A single tiny triangle far below the world so the TLAS is never empty.
    void RayTracingScene::createDummy() {
        std::vector<ChunkVertex> verts(3);
        const float positions[3][3] = {{0, -10000, 0}, {0.01f, -10000, 0}, {0, -10000, 0.01f}};
        for (int i = 0; i < 3; ++i) {
            std::memcpy(verts[i].position, positions[i], sizeof(positions[i]));
            verts[i].normal[0] = 0; verts[i].normal[1] = 127; verts[i].normal[2] = 0;
            verts[i].uv[0] = 0; verts[i].uv[1] = 0;
            verts[i].brightness = 255;
            verts[i].tile = 0;
        }
        MeshData data;
        data.vertices = verts;
        data.indices = {0, 1, 2};
        data.opaqueTriangles = 1;
        dummy = createMetalMesh(data);
        pending.push_back(dummy);
    }

    void RayTracingScene::add(const std::shared_ptr<MetalMesh>& mesh) {
        if (!mesh || mesh->indexBuffer == nil) return;
        std::lock_guard<std::mutex> lock(mutex);
        pending.push_back(mesh);
    }

    void RayTracingScene::remove(const std::shared_ptr<MetalMesh>& mesh) {
        if (!mesh || mesh->indexBuffer == nil) return;
        std::lock_guard<std::mutex> lock(mutex);
        mesh->retired = true;
        auto it = std::find(live.begin(), live.end(), mesh);
        if (it != live.end()) {
            *it = live.back();
            live.pop_back();
            structureChanged = true;
        }
        // Keep the resources alive until every frame that may reference them has finished.
        retired.push_back({context().frameNumber + 1, mesh});
    }

    void RayTracingScene::collectGarbage() {
        const uint64_t completed = context().completedFrame.load();
        const auto done = std::partition(retired.begin(), retired.end(),
                                         [completed](const Retired& r) { return r.frame > completed; });
        if (done == retired.end()) return;
        for (auto it = done; it != retired.end(); ++it) {
            if (!it->mesh->built) continue;
            [residencySet removeAllocation:it->mesh->blas];
            [residencySet removeAllocation:it->mesh->primitiveBuffer];
        }
        retired.erase(done, retired.end());
        [residencySet commit];
    }

    void RayTracingScene::update(id<MTLCommandBuffer> commandBuffer) {
        std::lock_guard<std::mutex> lock(mutex);
        id<MTLDevice> device = context().device;
        collectGarbage();

        // --- Bottom level builds -------------------------------------------------
        std::vector<std::shared_ptr<MetalMesh>> toBuild;
        toBuild.reserve(pending.size());
        for (auto& m : pending) {
            if (!m->retired) toBuild.push_back(m);
        }
        pending.clear();

        if (!toBuild.empty()) {
            std::vector<MTLPrimitiveAccelerationStructureDescriptor*> descriptors;
            std::vector<NSUInteger> scratchOffsets;
            NSUInteger scratchSize = 0;
            for (auto& m : toBuild) {
                MTLPrimitiveAccelerationStructureDescriptor* desc = blasDescriptor(*m);
                const MTLAccelerationStructureSizes sizes = [device accelerationStructureSizesWithDescriptor:desc];
                m->blas = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
                descriptors.push_back(desc);
                scratchOffsets.push_back(scratchSize);
                scratchSize += (sizes.buildScratchBufferSize + 255) & ~static_cast<NSUInteger>(255);
            }
            id<MTLBuffer> scratch = [device newBufferWithLength:std::max<NSUInteger>(scratchSize, 256)
                                                        options:MTLResourceStorageModePrivate];
            id<MTLAccelerationStructureCommandEncoder> enc = [commandBuffer accelerationStructureCommandEncoder];
            for (size_t i = 0; i < toBuild.size(); ++i) {
                [enc buildAccelerationStructure:toBuild[i]->blas
                                     descriptor:descriptors[i]
                                  scratchBuffer:scratch
                            scratchBufferOffset:scratchOffsets[i]];
                toBuild[i]->built = true;
                context().statBlasBuilds.fetch_add(1, std::memory_order_relaxed);
                live.push_back(toBuild[i]);
                [residencySet addAllocation:toBuild[i]->blas];
                [residencySet addAllocation:toBuild[i]->primitiveBuffer];
            }
            [enc updateFence:fence];
            [enc endEncoding];
            [residencySet commit];
            structureChanged = true;
        }

        // --- Top level build (only when the set of meshes changed) ----------------
        if (!structureChanged && currentTlas != nil) {
            return;
        }
        ++sceneGeneration;
        structureChanged = false;

        // Rotate through kFramesInFlight slots: a slot is rewritten only after
        // kFramesInFlight newer builds, by which time no frame in flight uses it.
        tlasSlot = (tlasSlot + 1) % kFramesInFlight;
        const int slot = tlasSlot;
        const NSUInteger instanceCount = live.size();

        const NSUInteger descBytes = instanceCount * sizeof(MTLAccelerationStructureInstanceDescriptor);
        if (instanceDescriptors[slot] == nil || instanceDescriptors[slot].length < descBytes) {
            instanceDescriptors[slot] = [device newBufferWithLength:descBytes * 3 / 2 + 1024 options:MTLResourceStorageModeShared];
        }
        const NSUInteger infoBytes = instanceCount * sizeof(InstanceInfo);
        if (instanceInfos[slot] == nil || instanceInfos[slot].length < infoBytes) {
            instanceInfos[slot] = [device newBufferWithLength:infoBytes * 3 / 2 + 1024 options:MTLResourceStorageModeShared];
        }

        auto* descs = static_cast<MTLAccelerationStructureInstanceDescriptor*>(instanceDescriptors[slot].contents);
        auto* infos = static_cast<InstanceInfo*>(instanceInfos[slot].contents);
        NSMutableArray* blasArray = [NSMutableArray arrayWithCapacity:instanceCount];

        for (NSUInteger i = 0; i < instanceCount; ++i) {
            const MetalMesh& m = *live[i];
            [blasArray addObject:m.blas];

            MTLAccelerationStructureInstanceDescriptor& d = descs[i];
            std::memset(&d, 0, sizeof(d));
            d.transformationMatrix.columns[0] = MTLPackedFloat3Make(1, 0, 0);
            d.transformationMatrix.columns[1] = MTLPackedFloat3Make(0, 1, 0);
            d.transformationMatrix.columns[2] = MTLPackedFloat3Make(0, 0, 1);
            d.transformationMatrix.columns[3] = MTLPackedFloat3Make(0, 0, 0);
            d.options = MTLAccelerationStructureInstanceOptionNone;
            d.mask = m.mask;
            d.intersectionFunctionTableOffset = 0;
            d.accelerationStructureIndex = static_cast<uint32_t>(i);

            infos[i].primitives = m.primitiveBuffer.gpuAddress;
            infos[i].opaqueTriangleCount = m.opaqueTriangles;
            infos[i].pad = 0;
        }

        MTLInstanceAccelerationStructureDescriptor* tlasDesc = [MTLInstanceAccelerationStructureDescriptor descriptor];
        tlasDesc.instancedAccelerationStructures = blasArray;
        tlasDesc.instanceCount = instanceCount;
        tlasDesc.instanceDescriptorBuffer = instanceDescriptors[slot];
        tlasDesc.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeDefault;
        if (@available(macOS 26.0, *)) tlasDesc.usage = MTLAccelerationStructureUsagePreferFastIntersection;

        const MTLAccelerationStructureSizes sizes = [device accelerationStructureSizesWithDescriptor:tlasDesc];
        if (tlasSlots[slot] == nil || tlasSlots[slot].size < sizes.accelerationStructureSize) {
            tlasSlots[slot] = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize * 3 / 2];
        }
        if (tlasScratch[slot] == nil || tlasScratch[slot].length < sizes.buildScratchBufferSize) {
            tlasScratch[slot] = [device newBufferWithLength:std::max<NSUInteger>(sizes.buildScratchBufferSize * 3 / 2, 256)
                                                    options:MTLResourceStorageModePrivate];
        }

        id<MTLAccelerationStructureCommandEncoder> enc = [commandBuffer accelerationStructureCommandEncoder];
        [enc waitForFence:fence];
        [enc buildAccelerationStructure:tlasSlots[slot]
                             descriptor:tlasDesc
                          scratchBuffer:tlasScratch[slot]
                    scratchBufferOffset:0];
        [enc updateFence:fence];
        [enc endEncoding];

        currentTlas = tlasSlots[slot];
        currentInstanceInfo = instanceInfos[slot];
    }
}
