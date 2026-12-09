#include "app/viewer/scene/scene_upload.h"

#include "app/viewer/cloud_composition.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/native_scene_texture.h"
#include "app/viewer/native_unit_vectors.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/world_light_binding.h"
#include "app/vk/load_profile.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/installed/installed_pack_session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;



// The scene's meshes into the shared vertex and index buffers.
bool Renderer::UploadSceneMeshes(SceneUpload &upload) {
    geometry_.meshes.resize(scene_->meshes.size());
    const auto nativeUnitVectorMeshes = NativeWorldUnitVectorCompressionMeshes(
            *scene_, upload.systemDisplay.shaderQuality, upload.decorationMood.remappedTime);
    const auto nativePrelightWrappedMeshes = NativeWorldPrelightWrappedMeshes(
            *scene_, upload.systemDisplay.shaderQuality, upload.decorationMood.remappedTime);
    geometry_.meshVertexColorIsPrelight.assign(scene_->meshes.size(), false);
    std::vector<bool> coastRoadMeshes(scene_->meshes.size(), false);
    if (upload.environment == "Coast" && upload.moodName == "Sunset") {
        for (const auto &instance : scene_->instances) {
            if (instance.meshIndex >= coastRoadMeshes.size() ||
                instance.materialIndex >= scene_->materials.size() ||
                instance.provenance.blockName != "CoastRoad") {
                continue;
            }
            const std::string &sourcePath =
                    scene_->materials[instance.materialIndex].sourcePath;
            if (sourcePath ==
                    "Coast\\Media\\Material\\CoastRoad.Material.Gbx") {
                coastRoadMeshes[instance.meshIndex] = true;
            }
        }
    }
    // Every static non-sprite mesh's vertices and indices, which world
    // draws read through two vertex arrays (float and packed colors) so
    // that draws of different meshes join one multi-draw.
    // They go to the GPU mesh by mesh, into buffers sized for every mesh
    // (a copy of all of them would be the load's largest allocation); what
    // no mesh writes is zeros, as a whole copy would hold.
    std::size_t sharedVertexBound = 0u, sharedIndexBound = 0u;
    for (const auto &source : scene_->meshes) {
        sharedVertexBound += source.vertices.size() + 3u;
        sharedIndexBound += source.indices.size();
    }
    std::size_t sharedVertexCount = 0u, sharedIndexCount = 0u, sharedUnitVectorCount = 0u;
    const auto zeros = [&](std::uint32_t buffer, VkDeviceSize offset, VkDeviceSize size) {
        static const std::vector<std::byte> none(1u << 20u);
        for (VkDeviceSize at = 0u; at < size; at += none.size()) {
            gpu_->UpdateBuffer(buffer, offset + at, none.data(), std::min<VkDeviceSize>(none.size(), size - at));
        }
    };
    const auto appendSharedVertices = [&](const std::vector<GpuVertex> &vertices, std::size_t padTo) {
        if (geometry_.sharedVertexBuffer == 0u) {
            geometry_.sharedVertexBuffer = gpu_->CreateBuffer(sharedVertexBound * sizeof(GpuVertex),
                                                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device);
            geometry_.sharedIndexBuffer = gpu_->CreateBuffer(std::max<std::size_t>(sharedIndexBound, 1u) * sizeof(std::uint32_t),
                                                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::MemoryUse::Device);
        }
        const std::size_t padded = (sharedVertexCount + padTo - 1u) / padTo * padTo;
        zeros(geometry_.sharedVertexBuffer, sharedVertexCount * sizeof(GpuVertex), (padded - sharedVertexCount) * sizeof(GpuVertex));
        sharedVertexCount = padded;
        gpu_->UpdateBuffer(geometry_.sharedVertexBuffer, sharedVertexCount * sizeof(GpuVertex), vertices.data(),
                           vertices.size() * sizeof(GpuVertex));
        sharedVertexCount += vertices.size();
    };
    for (std::size_t index = 0u; index < scene_->meshes.size(); ++index) {
        const sandbox::PhysicsSandboxRenderMesh &source = scene_->meshes[index];
        std::vector<GpuVertex> vertices;
        vertices.reserve(source.vertices.size());
        const bool coastRoadPrelight = coastRoadMeshes[index] &&
                source.vertices.size() == 16u &&
                std::fabs(source.boundsMin.x - 4.0f) < 1e-5f &&
                std::fabs(source.boundsMin.y - 0.9f) < 1e-5f &&
                std::fabs(source.boundsMin.z) < 1e-5f &&
                std::fabs(source.boundsMax.x - 12.0f) < 1e-5f &&
                std::fabs(source.boundsMax.y - 0.9f) < 1e-5f &&
                std::fabs(source.boundsMax.z - 16.0f) < 1e-5f;
        geometry_.meshVertexColorIsPrelight[index] = coastRoadPrelight;
        const bool nativeClassicColor = !nativePrelightWrappedMeshes[index] &&
                !coastRoadPrelight && source.vertexColorUpload !=
                        sandbox::PhysicsSandboxVertexColorUpload::Unspecified;
        std::size_t roadCenterCount = 0u;
        std::size_t roadRightCenterCount = 0u;
        std::size_t roadCenterFarCount = 0u;
        for (const sandbox::PhysicsSandboxRenderVertex &vertex : source.vertices) {
            glm::vec4 color{vertex.color.x, vertex.color.y,
                            vertex.color.z, vertex.color.w};
            if (coastRoadPrelight) {
                // Native PrecalcLighting mutates this shared CoastRoad visual
                // once and reuses its packed COLOR0 stream. These are the
                // exact post-GxBGRAColor::Set memory bytes captured
                // for the Sunset visual, including distinct coincident
                // vertices. GxBGRAColor stores B,G,R,A, while the OpenGL
                // vertex attribute below consumes R,G,B,A, so swap the
                // captured red and blue bytes here.
                const bool left = vertex.position.x < 6.0f;
                const bool right = vertex.position.x > 10.0f;
                const bool near = vertex.position.z < 4.0f;
                const bool far = vertex.position.z > 12.0f;
                if (!left && !right && !near && !far) {
                    static constexpr std::array<glm::vec4, 4> centerColors{{
                        {251.0f, 204.0f, 199.0f, 255.0f},
                        {255.0f, 255.0f, 248.0f, 255.0f},
                        {255.0f, 255.0f, 254.0f, 255.0f},
                        {243.0f, 200.0f, 195.0f, 255.0f},
                    }};
                    const std::size_t occurrence = std::min(
                            roadCenterCount++, centerColors.size() - 1u);
                    color = centerColors[occurrence];
                } else if (right && !near && !far) {
                    color = roadRightCenterCount++ == 0u
                            ? glm::vec4{255.0f, 255.0f, 254.0f, 255.0f}
                            : glm::vec4{255.0f};
                } else if (!left && !right && far) {
                    color = roadCenterFarCount++ == 0u
                            ? glm::vec4{255.0f}
                            : glm::vec4{252.0f, 205.0f, 199.0f, 255.0f};
                } else if (right && far) {
                    color = {243.0f, 199.0f, 195.0f, 255.0f};
                } else if (!left && !right && near) {
                    color = {255.0f, 255.0f, 244.0f, 255.0f};
                } else if (left && !near && !far) {
                    color = {255.0f, 255.0f, 254.0f, 255.0f};
                } else {
                    color = {255.0f, 255.0f, 255.0f, 255.0f};
                }
                color /= 255.0f;
            }
            vertices.push_back(MakeGpuVertex(vertex, color, nativeClassicColor,
                    source.vertexColorUpload ==
                            sandbox::PhysicsSandboxVertexColorUpload::ClassicDynamic));
        }
        Mesh &mesh = geometry_.meshes[index];
        if (!source.vertices.empty()) {
            glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
            for (const auto &vertex : source.vertices) {
                for (const auto &p : {vertex.position, vertex.position1}) {
                    low = glm::min(low, glm::vec3(p.x, p.y, p.z));
                    high = glm::max(high, glm::vec3(p.x, p.y, p.z));
                }
            }
            for (int axis = 0; axis < 3; ++axis) {
                mesh.positionCenter[axis] = 0.5f * (low[axis] + high[axis]);
                // Room for the rounding of center +/- half.
                mesh.positionHalf[axis] = 0.5f * (high[axis] - low[axis]) +
                        1.0e-6f * (std::fabs(low[axis]) + std::fabs(high[axis])) + 1.0e-7f;
            }
            mesh.hasPositionBox = std::isfinite(mesh.positionHalf[0] + mesh.positionHalf[1] + mesh.positionHalf[2]);
        }
        // The COLOR0 representation is independent of dynamic update eligibility.
        mesh.packedColor = nativeClassicColor;
        mesh.classicDynamic = nativeClassicColor && !source.sprite &&
                !source.nativeUnitVectorCompressionEligible &&
                source.vertexColorUpload == sandbox::PhysicsSandboxVertexColorUpload::ClassicDynamic &&
                std::none_of(scene_->instances.begin(), scene_->instances.end(), [&](const auto &instance) {
                    return instance.meshIndex == index &&
                            (instance.staticVisionCorpus || instance.vpackerRegisteredObject);
                });
        mesh.vertexBuffer = gpu_->CreateBuffer(vertices.size() * sizeof(GpuVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                               vk::MemoryUse::Device, vertices.data());
        std::vector<std::uint32_t> spriteIndices;
        if (source.sprite && source.spriteRecordStride == 28u &&
            source.indices.size() % 6u == 0u) {
            spriteIndices.reserve(source.indices.size());
            for (std::size_t first = 0u; first < source.indices.size(); first += 6u) {
                const auto triangles = NativeCloudSpriteTriangleIndices(
                        source.indices[first]);
                spriteIndices.insert(spriteIndices.end(), triangles.begin(),
                                     triangles.end());
            }
        }
        mesh.indexBuffer = gpu_->CreateBuffer(source.indices.size() * sizeof(std::uint32_t),
                                              VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::MemoryUse::Device,
                                              spriteIndices.empty() ? source.indices.data() : spriteIndices.data());
        mesh.vertexInput.Clear();
        mesh.vertexInput.Binding(VertexBinding, gpu_->Handle(mesh.vertexBuffer), 0u, sizeof(GpuVertex));
        SetGpuVertexAttributes(mesh.vertexInput, VertexBinding, nativeClassicColor);
        mesh.vertexInput.indexBuffer = gpu_->Handle(mesh.indexBuffer);
        mesh.vertexInput.indexType = VK_INDEX_TYPE_UINT32;
        if (source.sprite && source.vertices.size() % 4u == 0u &&
            NativeOrdinaryWorldSpriteParameters(source.spriteFlags,
                    source.spritePivotPoint.x, source.spritePivotPoint.y) &&
            ((source.spriteFlags & 0x40u) != 0u ||
             std::none_of(source.vertices.begin(), source.vertices.end(),
                    [](const auto &vertex) { return vertex.normal.y != 0.0f; }))) {
            mesh.spritePositionStream = true;
            mesh.spriteColorStream = source.spriteRecordStride == 28u;
            SetSpriteStreamAttributes(mesh.vertexInput, mesh.spriteColorStream);
        }
        mesh.indexCount = static_cast<std::uint32_t>(source.indices.size());
        // A prepared sprite whose quads' four vertices hold one point
        // (center, size and ratio) also goes in the shared vertices, at a
        // multiple of four (see uSpriteExpand).
        if (mesh.spritePositionStream && !vertices.empty() && source.indices.size() % 6u == 0u &&
            sharedVertexCount + vertices.size() + 3u <= std::numeric_limits<std::int32_t>::max()) {
            bool points = true;
            for (std::size_t first = 0u; points && first + 3u < source.vertices.size(); first += 4u) {
                const auto &point = source.vertices[first];
                for (std::size_t corner = 1u; corner < 4u; ++corner) {
                    const auto &vertex = source.vertices[first + corner];
                    points = points && vertex.position.x == point.position.x &&
                            vertex.position.y == point.position.y && vertex.position.z == point.position.z &&
                            vertex.normal.x == point.normal.x && vertex.normal.z == point.normal.z;
                }
            }
            if (points) {
                mesh.spriteShared = true;
                mesh.spriteFirstVertex = static_cast<std::uint32_t>((sharedVertexCount + 3u) / 4u * 4u);
                appendSharedVertices(vertices, 4u);
            }
        }
        if (mesh.spritePositionStream && !mesh.spriteShared && source.spriteRecordStride == 28u) {
            std::vector<GpuVertex> points = vertices;
            for (std::size_t first = 0u; first + 3u < points.size(); first += 4u) {
                for (std::size_t corner = 1u; corner < 4u; ++corner) {
                    GpuVertex &vertex = points[first + corner];
                    std::copy(std::begin(points[first].position), std::end(points[first].position),
                              std::begin(vertex.position));
                    vertex.normal[0] = points[first].normal[0];
                    vertex.normal[2] = points[first].normal[2];
                }
            }
            mesh.spritePointsBuffer = gpu_->CreateBuffer(points.size() * sizeof(GpuVertex),
                                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device,
                                                         points.data());
            mesh.spritePointsInput = mesh.vertexInput;
            mesh.spritePointsInput.buffers[VertexBinding] = gpu_->Handle(mesh.spritePointsBuffer);
        }
        if (!source.sprite && !mesh.classicDynamic && !mesh.spritePositionStream &&
            spriteIndices.empty() && !vertices.empty() &&
            sharedVertexCount + vertices.size() <= std::numeric_limits<std::int32_t>::max()) {
            mesh.shared = true;
            mesh.sharedFirstVertex = static_cast<std::uint32_t>(sharedVertexCount);
            mesh.sharedFirstIndex = static_cast<std::uint32_t>(sharedIndexCount);
            appendSharedVertices(vertices, 1u);
            gpu_->UpdateBuffer(geometry_.sharedIndexBuffer, sharedIndexCount * sizeof(std::uint32_t), source.indices.data(),
                               source.indices.size() * sizeof(std::uint32_t));
            sharedIndexCount += source.indices.size();
        }
        mesh.subVisualVertexCount = source.subVisualVertexCount;
        mesh.subVisualCount = source.subVisualCount;
        mesh.hasTangents = source.hasTangents;
        mesh.hasUv1 = source.hasUv1;
        mesh.hasUv2 = source.hasUv2;
        mesh.sprite = source.sprite;
        if (nativeUnitVectorMeshes[index]) {
            std::vector<GpuNativeUnitVectors> vectors;
            vectors.reserve(source.vertices.size());
            for (const auto &vertex : source.vertices) {
                const auto normal = NativePackUnitVector({vertex.normal.x, vertex.normal.y, vertex.normal.z});
                const auto tangent = NativePackUnitVector({vertex.tangent.x, vertex.tangent.y, vertex.tangent.z});
                const auto binormal = NativePackUnitVector({vertex.binormal.x, vertex.binormal.y, vertex.binormal.z});
                const auto normal1 = NativePackUnitVector({vertex.normal1.x, vertex.normal1.y, vertex.normal1.z});
                if (!normal || !tangent || !binormal || !normal1) { vectors.clear(); break; }
                vectors.push_back({{*normal, *tangent, *binormal, *normal1}, vertex.tangent.w});
            }
            if (!vectors.empty()) {
                if (mesh.shared && CACHED_GETENV("FOREVERVIEWER_NO_NATIVE_VECTOR_VAO") == nullptr &&
                        CACHED_GETENV("FOREVERVIEWER_NO_SHARED_NATIVE_VECTORS") == nullptr) {
                    constexpr std::size_t Stride = sizeof(GpuNativeUnitVectors);
                    if (geometry_.sharedNativeUnitVectorBuffer == 0u) {
                        geometry_.sharedNativeUnitVectorBuffer = gpu_->CreateBuffer(
                                sharedVertexBound * Stride, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device);
                    }
                    zeros(geometry_.sharedNativeUnitVectorBuffer, sharedUnitVectorCount * Stride,
                          (mesh.sharedFirstVertex - sharedUnitVectorCount) * Stride);
                    gpu_->UpdateBuffer(geometry_.sharedNativeUnitVectorBuffer, mesh.sharedFirstVertex * Stride,
                                       vectors.data(), vectors.size() * Stride);
                    sharedUnitVectorCount = mesh.sharedFirstVertex + vectors.size();
                    mesh.sharedNativeVectors = true;
                }
                mesh.nativeUnitVectorBuffer = gpu_->CreateBuffer(vectors.size() * sizeof(vectors[0]),
                                                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                                 vk::MemoryUse::Device, vectors.data());
                if (CACHED_GETENV("FOREVERVIEWER_NO_NATIVE_VECTOR_VAO") == nullptr) {
                    // The compressed streams are immutable: an input of
                    // their own keeps their exact declaration.
                    mesh.nativeUnitVectorInput = mesh.vertexInput;
                    SetUnitVectorAttributes(mesh.nativeUnitVectorInput, gpu_->Handle(mesh.nativeUnitVectorBuffer));
                    mesh.hasNativeUnitVectorInput = true;
                }
            }
        }
    }

    if (sharedVertexCount != 0u) {
        for (const bool packedColor : {false, true}) {
            vk::VertexInputState &input = geometry_.sharedVertexInputs[packedColor];
            input.Clear();
            input.Binding(VertexBinding, gpu_->Handle(geometry_.sharedVertexBuffer), 0u, sizeof(GpuVertex));
            SetGpuVertexAttributes(input, VertexBinding, packedColor);
            input.indexBuffer = gpu_->Handle(geometry_.sharedIndexBuffer);
            input.indexType = VK_INDEX_TYPE_UINT32;
        }
        if (geometry_.sharedNativeUnitVectorBuffer != 0u) {
            // The same packed words and declarations, at each mesh's shared
            // base vertex, let compressed-normal draws use the shared geometry.
            zeros(geometry_.sharedNativeUnitVectorBuffer, sharedUnitVectorCount * sizeof(GpuNativeUnitVectors),
                  (sharedVertexCount - sharedUnitVectorCount) * sizeof(GpuNativeUnitVectors));
            for (const bool packedColor : {false, true}) {
                geometry_.sharedNativeUnitVectorInputs[packedColor] = geometry_.sharedVertexInputs[packedColor];
                SetUnitVectorAttributes(geometry_.sharedNativeUnitVectorInputs[packedColor],
                                        gpu_->Handle(geometry_.sharedNativeUnitVectorBuffer));
            }
        }
        // Batched prepared sprites read the shared vertices through the
        // frame's sorted sprite indices (bound when they draw).
        for (const bool packedColor : {false, true}) {
            geometry_.spriteVertexInputs[packedColor] = geometry_.sharedVertexInputs[packedColor];
            geometry_.spriteVertexInputs[packedColor].indexBuffer = VK_NULL_HANDLE;
        }
    } else {
        for (Mesh &mesh : geometry_.meshes) mesh.shared = mesh.spriteShared = false;
    }
    return true;
}

// The scene's textures' records (each texture is made when a material first
// uses it).
void Renderer::PrepareSceneTextures() {
    textures_.resize(scene_->textures.size());
    for (std::size_t index = 0u; index < scene_->textures.size(); ++index) {
        const sandbox::PhysicsSandboxRenderTexture &source =
                scene_->textures[index];
        if (!SceneTextureUsable(source)) {
            continue;
        }
        Texture &texture = textures_[index];
        // This fallback generates GPU mips rather than uploading the archived
        // chain. Only its unchanged top level has proven image-format metadata.
        if (options_.textureMipSkipCount == 0u || source.width <= 64u || source.height <= 64u) {
            texture.nativeBlendFromOpacityEligible = source.nativeBlendFromOpacityEligible;
        }
        // The texture itself is made when a material first uses it
        // (uploadSceneTexture): most scene textures are never drawn.
    }
}



// The unit box the vehicle's stand-in draws with.
void Renderer::UploadVehicleBox() {
    const std::array<GpuVertex, 8> vehicleVertices{{
            {{-1.0f, -1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f, -1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f,  1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{-1.0f,  1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{-1.0f, -1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f, -1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f,  1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{-1.0f,  1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
    }};
    const std::array<std::uint32_t, 36> vehicleIndices{{
            0, 1, 2, 2, 3, 0, 5, 4, 7, 7, 6, 5,
            4, 0, 3, 3, 7, 4, 1, 5, 6, 6, 2, 1,
            3, 2, 6, 6, 7, 3, 4, 5, 1, 1, 0, 4}};
    geometry_.vehicleVertexBuffer = gpu_->CreateBuffer(sizeof(vehicleVertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                              vk::MemoryUse::Device, vehicleVertices.data());
    geometry_.vehicleIndexBuffer = gpu_->CreateBuffer(sizeof(vehicleIndices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                             vk::MemoryUse::Device, vehicleIndices.data());
    vk::VertexInputState &vehicle = geometry_.vehicleVertexInput;
    vehicle.Clear();
    vehicle.Binding(VertexBinding, gpu_->Handle(geometry_.vehicleVertexBuffer), 0u, sizeof(GpuVertex));
    vehicle.Attribute(0u, VertexBinding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, position));
    vehicle.Attribute(1u, VertexBinding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, normal));
    vehicle.Attribute(2u, VertexBinding, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, color));
    vehicle.Attribute(3u, VertexBinding, VK_FORMAT_R32G32_SFLOAT, offsetof(GpuVertex, uv));
    vehicle.Constant(4u, 1.0f, 0.0f, 0.0f, 1.0f);
    vehicle.Constant(5u, 0.0f, 0.0f, 0.0f, 1.0f);
    vehicle.Constant(6u, 0.0f, 0.0f, 0.0f, 1.0f);
    vehicle.Constant(7u, 0.0f, 0.0f, 0.0f, 1.0f);
    vehicle.indexBuffer = gpu_->Handle(geometry_.vehicleIndexBuffer);
    vehicle.indexType = VK_INDEX_TYPE_UINT32;
}

bool Renderer::UploadScene(
        sandbox::PhysicsSandboxRenderSceneHandle scene,
        const assets::Provider &files,
        const std::string &environment,
        const std::string &vehicleEnvironment,
        const std::string &mood,
        const std::string &mapName,
        const std::string &mapAuthor,
        const std::string &challengeUid,
        const std::string &vehicleSkinPath,
        const std::string &ghostVehicleSkinPath,
        const std::string &avatarPath,
        std::string *error) {
    // A new scene: the resident windows' trial again.
    resident_.choice.decided = false;
    resident_.choice.slower = false;
    resident_.choice.frame = 0u;
    resident_.choice.trialStart = 0u;
    for (auto &samples : resident_.choice.samples) samples.clear();
    if (!scene) {
        if (error != nullptr) {
            *error = "render scene is empty";
        }
        return false;
    }
    // The upload reads a few dozen files from the same installed packs.
    const InstalledPackSession packSession;
    LoadMarks loadMarks("upload");
    SceneUpload upload{scene, files, environment, vehicleEnvironment, mood, mapName, mapAuthor, challengeUid,
                       vehicleSkinPath, ghostVehicleSkinPath, avatarPath, error, loadMarks};
    // Pipelines earlier runs made with the programs built so far are made on
    // the other cores while the scene uploads; FinishPipelinePrewarm makes
    // the rest (FOREVERVIEWER_PIPELINE_PREWARM=0 turns both off).
    std::future<std::size_t> earlyPipelines = StartPipelinePrewarm();
    if (!LoadSceneConfigMoodAndSky(upload)) return false;
    upload.loadMarks.Next("config+mood+sky");
    if (!LoadSceneEnvironmentAndHud(upload)) return false;
    upload.loadMarks.Next("env+hud");
    if (!UploadSceneMeshes(upload)) return false;
    upload.loadMarks.Next("meshes");
    PrepareSceneTextures();
    upload.loadMarks.Next("scene-textures");
    if (!UploadSceneMaterials(upload)) return false;
    upload.loadMarks.Next("materials");
    if (!UploadSceneLightMap(upload)) return false;
    upload.loadMarks.Next("lightmap");
    ReportVertexSearch();
    ReportInstanceUpload();
    ReportInstanceTable();
    ReportStartVisual();

    UploadVehicleBox();
    upload.loadMarks.Next("diagnostics+vehicle");
    ApplyInstalledTextureFiltering();
    upload.loadMarks.Next("texture filtering");
    BuildStaticLightInteractions();
    upload.loadMarks.Next("static light interactions");
    BuildInstanceFrustumBoxes();
    if (!BuildWorldVertexPrelight(upload.files, upload.moodDirectory,
                                  upload.moodImageRemaps, upload.systemDisplay.shaderQuality,
                                  upload.decorationMood.remappedTime, upload.error)) return false;
    upload.loadMarks.Next("vertex prelight");
    BuildPackedDrawGroups();
    upload.loadMarks.Next("packed draws");
    FinishPipelinePrewarm(earlyPipelines);
    upload.loadMarks.Next("pipelines");
    // (The upload's own references go first: `scene` is this call's.)
    upload.configuredScene.reset();
    upload.scene.reset();
    ReleaseSceneTextureFiles();
    gpu_->ReleaseStaging();
    clock_.frameClock.Reset();
    return true;
}

void Renderer::ReleaseSceneTextureFiles() {
    // FOREVERVIEWER_KEEP_SCENE_TEXTURES=1 keeps them. A scene shared with
    // anything (a bake to come, its loader) keeps them too.
    if (CACHED_GETENV("FOREVERVIEWER_KEEP_SCENE_TEXTURES") != nullptr) return;
    if (!scene_ || scene_.use_count() != 1 || pendingLightMapBake_) {
        if (std::getenv("FVW_MEMORY_LOG") != nullptr) {
            std::fprintf(stderr, "scene texture files kept: %ld users%s\n", scene_ ? scene_.use_count() : 0L,
                         pendingLightMapBake_ ? ", a bake to come" : "");
        }
        return;
    }
    auto &textures = const_cast<sandbox::PhysicsSandboxRenderScene &>(*scene_).textures;
    std::size_t released = 0u;
    for (sandbox::PhysicsSandboxRenderTexture &texture : textures) {
        if (texture.encoded) released += texture.encoded->size();
        released += texture.rgbaPixels.capacity();
        texture.encoded.reset();
        std::vector<std::uint8_t>().swap(texture.rgbaPixels);
        for (auto &level : texture.mipLevels) {
            released += level.rgbaPixels.capacity();
            std::vector<std::uint8_t>().swap(level.rgbaPixels);
        }
    }
    if (RenderDiagnostics::Get().diagnostics || std::getenv("FVW_MEMORY_LOG") != nullptr) {
        std::fprintf(stderr, "scene texture files released: %.1f MB\n", static_cast<double>(released) / 1048576.0);
    }
}



}  // namespace foreverviewer
