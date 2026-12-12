#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// The instance table, once materials are uploaded.
void Renderer::ReportInstanceTable() {
    // FOREVERVIEWER_INSTANCE_TABLE=PATH: every scene instance, one line each:
    // index, mesh, material, layer, lod, vehicle, world box (min, max),
    // block, object, material source, shader, visible, background branch
    // (1 High, 2 Low) and its visibility, vertices, triangles, casts shadows,
    // material mode and the material's samplers (name=bitmap path).
    if (const char *tablePath = std::getenv("FOREVERVIEWER_INSTANCE_TABLE")) {
        if (std::FILE *table = std::fopen(tablePath, "w")) {
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                const auto &instance = scene_->instances[index];
                const auto *material = instance.materialIndex < scene_->materials.size()
                        ? &scene_->materials[instance.materialIndex] : nullptr;
                glm::vec3 lo(0.0f), hi(0.0f);
                if (instance.meshIndex < scene_->meshes.size()) {
                    const auto &mesh = scene_->meshes[instance.meshIndex];
                    const auto &t = instance.worldTransform;
                    lo = glm::vec3(std::numeric_limits<float>::max());
                    hi = -lo;
                    for (int corner = 0; corner < 8; ++corner) {
                        const float x = corner & 1 ? mesh.boundsMax.x : mesh.boundsMin.x;
                        const float y = corner & 2 ? mesh.boundsMax.y : mesh.boundsMin.y;
                        const float z = corner & 4 ? mesh.boundsMax.z : mesh.boundsMin.z;
                        const glm::vec3 p(t.translation.x + x * t.basisX.x + y * t.basisY.x + z * t.basisZ.x,
                                          t.translation.y + x * t.basisX.y + y * t.basisY.y + z * t.basisZ.y,
                                          t.translation.z + x * t.basisX.z + y * t.basisY.z + z * t.basisZ.z);
                        lo = glm::min(lo, p);
                        hi = glm::max(hi, p);
                    }
                }
                std::size_t vertexCount = 0u, triangleCount = 0u;
                if (instance.meshIndex < scene_->meshes.size()) {
                    vertexCount = scene_->meshes[instance.meshIndex].vertices.size();
                    triangleCount = scene_->meshes[instance.meshIndex].indices.size() / 3u;
                }
                std::string samplers;
                if (material != nullptr) {
                    for (const auto &bitmap : material->bitmaps) {
                        if (!samplers.empty()) samplers += ',';
                        samplers += bitmap.samplerName;
                        const std::string &path = bitmap.imageSourcePath.empty() ? bitmap.sourcePath : bitmap.imageSourcePath;
                        if (!path.empty()) samplers += "=" + path;
                    }
                }
                const int mode = instance.materialIndex < materials_.modes.size()
                        ? materials_.modes[instance.materialIndex] : -1;
                std::fprintf(table, "%zu\t%u\t%u\t%u\t%u\t%d\t%g %g %g %g %g %g\t%s\t%s\t%s\t%s\t%d\t%u\t%d\t%zu\t%zu\t%d\t%d\t%s\n", index,
                             instance.meshIndex, instance.materialIndex, static_cast<unsigned>(instance.renderLayer),
                             instance.lodLevel, instance.dynamicVehicle ? 1 : 0, lo.x, lo.y, lo.z, hi.x, hi.y, hi.z,
                             instance.provenance.blockName.c_str(), instance.provenance.sceneObjectId.c_str(),
                             material ? material->sourcePath.c_str() : "", material ? material->shaderPath.c_str() : "",
                             instance.visible ? 1 : 0, static_cast<unsigned>(instance.backgroundBranch),
                             instance.backgroundBranchVisible ? 1 : 0, vertexCount, triangleCount,
                             instance.castsShadows ? 1 : 0, mode, samplers.c_str());
            }
            std::fclose(table);
            // The animated trees' functions (stderr): "functree INDEX PERIOD PHASE AXIS ANGLES".
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                if (!scene_->instances[index].funcTreeAnimation) continue;
                const auto &f = *scene_->instances[index].funcTreeAnimation;
                std::fprintf(stderr, "functree %zu rotate=%d period=%g phase=%g axis=%g,%g,%g angles=%g,%g\n", index,
                             f.rotate ? 1 : 0, f.period, f.phase, f.axis.x, f.axis.y, f.axis.z, f.angleStart, f.angleEnd);
            }
        }
    }
}

// FOREVERVIEWER_INSTANCE_INFO=N: the scene instance N as the scene gives it.
void Renderer::ReportInstanceSource() {
    if (const char *value = RenderDiagnostics::Get().instanceInfo) {
        const std::size_t index = static_cast<std::size_t>(
                std::strtoull(value, nullptr, 10));
        if (index < scene_->instances.size()) {
            const auto &instance = scene_->instances[index];
            const auto *material = instance.materialIndex <
                            scene_->materials.size()
                    ? &scene_->materials[instance.materialIndex] : nullptr;
            std::fprintf(stderr,
                         "viewer instance[%zu] mesh=%u material=%u purpose=%u "
                         "layer=%u lod=%u lodFar=%g visible=%d visibleId=%08x vehicle=%d "
                         "translation=%g,%g,%g "
                         "basis=%g,%g,%g:%g,%g,%g:%g,%g,%g "
                         "block=%s object=%s descriptor=%s "
                         "source=%s model=%s shader=%s\n",
                         index, instance.meshIndex, instance.materialIndex,
                         static_cast<unsigned>(instance.purpose),
                         static_cast<unsigned>(instance.renderLayer),
                         instance.lodLevel, instance.lodFarDistance,
                         instance.visible ? 1 : 0,
                         instance.visibleId,
                         instance.dynamicVehicle ? 1 : 0,
                         instance.worldTransform.translation.x,
                         instance.worldTransform.translation.y,
                         instance.worldTransform.translation.z,
                         instance.worldTransform.basisX.x,
                         instance.worldTransform.basisX.y,
                         instance.worldTransform.basisX.z,
                         instance.worldTransform.basisY.x,
                         instance.worldTransform.basisY.y,
                         instance.worldTransform.basisY.z,
                         instance.worldTransform.basisZ.x,
                         instance.worldTransform.basisZ.y,
                         instance.worldTransform.basisZ.z,
                         instance.provenance.blockName.c_str(),
                         instance.provenance.sceneObjectId.c_str(),
                         instance.provenance.descriptorPath.c_str(),
                         material ? material->sourcePath.c_str() : "",
                         material ? material->modelPath.c_str() : "",
                         material ? material->shaderPath.c_str() : "");
            for (const auto &binding : instance.mipBindings) {
                if (binding.selectorIndex >= scene_->mipSelectors.size()) {
                    std::fprintf(stderr,
                                 "viewer instance[%zu] mip selector=%u level=%u invalid\n",
                                 index, binding.selectorIndex, binding.level);
                    continue;
                }
                const auto &selector =
                        scene_->mipSelectors[binding.selectorIndex];
                std::fprintf(stderr,
                             "viewer instance[%zu] mip selector=%u level=%u bounds=%u "
                             "minimum=%g,%g,%g maximum=%g,%g,%g far=",
                             index, binding.selectorIndex, binding.level,
                             selector.hasBounds ? 1u : 0u,
                             selector.boundsMin.x, selector.boundsMin.y,
                             selector.boundsMin.z, selector.boundsMax.x,
                             selector.boundsMax.y, selector.boundsMax.z);
                for (float distance : selector.levelFarDistances) {
                    std::fprintf(stderr, "%g,", distance);
                }
                std::fputc('\n', stderr);
            }
        }
    }
}

// FOREVERVIEWER_PARTICLE_DIAGNOSTICS: the vehicle particle models and emitters.
void Renderer::ReportVehicleParticleModels() {
    if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        for (const auto &leaves : scene_->leaves) {
            std::fprintf(stderr, "leaves %s material=%u count=%u cap=%u life=%g radius=%g emitters=%zu\n",
                         leaves.managerPath.c_str(), leaves.materialIndex, leaves.leafCount, leaves.emitterCapacity,
                         leaves.lifetimeMs, leaves.radius, leaves.emitters.size());
            for (std::size_t i = 0; i < leaves.emitters.size(); ++i)
                std::fprintf(stderr, "leaves emitter %zu pos %g %g %g radii %g %g %g\n", i, leaves.emitters[i].position.x,
                             leaves.emitters[i].position.y, leaves.emitters[i].position.z, leaves.emitters[i].radii.x,
                             leaves.emitters[i].radii.y, leaves.emitters[i].radii.z);
        }
        for (std::size_t modelIndex = 0u;
             modelIndex < scene_->vehicleParticleModels.size();
             ++modelIndex) {
            const auto &model = scene_->vehicleParticleModels[modelIndex];
            std::fprintf(stderr, "particle render model[%zu]=%s types=%zu\n",
                         modelIndex, model.sourcePath.c_str(),
                         model.particleTypes.size());
            for (std::size_t typeIndex = 0u;
                 typeIndex < model.particleTypes.size(); ++typeIndex) {
                const auto &type = model.particleTypes[typeIndex];
                std::fprintf(
                        stderr,
                        "particle render type[%zu] material=%s shader=%s index=%u "
                        "kind=%u pos=%u emit=%u rate=%g distance=%g "
                        "lineScale=%g radial=%u count=%u life=%g+-%g "
                        "size=%g+-%g aspect=%g emitterSize=%g "
                        "useEmitterScale=%u speed=%g+-%g weight=%g+-%g "
                        "friction=%g+-%g "
                        "angles=%g+-%g,%g+-%g,%g+-%g "
                        "splashMomentum=%g..%g\n",
                        typeIndex, type.materialPath.c_str(),
                        type.shaderPath.c_str(), type.materialIndex,
                        type.renderKind,
                        type.positionKind, type.emissionMode,
                        type.emissionRate, type.emissionDistance,
                        type.lineSpeedScale,
                        type.trailRadialSegmentCount,
                        type.maximumParticleCount, type.lifetimeMean,
                        type.lifetimeSpread, type.sizeMean,
                        type.sizeSpread, type.sizeAspectRatio,
                        type.sizeEmissionZoneScale,
                        type.sizeUsesEmitterScale ? 1u : 0u,
                        type.speedMean, type.speedSpread,
                        type.weightMean, type.weightSpread,
                        type.frictionMean, type.frictionSpread,
                        type.angleValues[0], type.angleValues[1],
                        type.angleValues[2], type.angleValues[3],
                        type.angleValues[4], type.angleValues[5],
                        type.splashMomentumMinimum,
                        type.splashMomentumMaximum);
                if (type.materialIndex < scene_->materials.size()) {
                    const auto &material = scene_->materials[
                            type.materialIndex];
                    std::fprintf(
                            stderr,
                            "particle material apply=%08x,%08x flags=%08x "
                            "transparent=%u additive=%u source=%s model=%s "
                            "shader=%s\n",
                            material.shaderApplyField,
                            material.shaderApplyField2,
                            material.shaderFlags,
                            material.transparent ? 1u : 0u,
                            material.additive ? 1u : 0u,
                            material.sourcePath.c_str(),
                            material.modelPath.c_str(),
                            material.shaderPath.c_str());
                }
                std::fprintf(
                        stderr,
                        "particle envelopes alpha=%g,%g,%g,%g@%g,%g:%g,%g "
                        "size=%g,%g,%g,%g@%g,%g:%g,%g\n",
                        type.alphaEnvelope.values[0],
                        type.alphaEnvelope.values[1],
                        type.alphaEnvelope.values[2],
                        type.alphaEnvelope.values[3],
                        type.alphaEnvelope.values[4],
                        type.alphaEnvelope.values[5],
                        type.alphaEnvelope.values[6],
                        type.alphaEnvelope.values[7],
                        type.sizeEnvelopeX.values[0],
                        type.sizeEnvelopeX.values[1],
                        type.sizeEnvelopeX.values[2],
                        type.sizeEnvelopeX.values[3],
                        type.sizeEnvelopeX.values[4],
                        type.sizeEnvelopeX.values[5],
                        type.sizeEnvelopeX.values[6],
                        type.sizeEnvelopeX.values[7]);
            }
        }
    }
}

// FOREVERVIEWER_DIAGNOSTICS: whether the scene has a native sky material, and its instances.
void Renderer::ReportSky() {
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "native sky material=%d\n",
                     mood_.hasNativeSkyMaterial ? 1 : 0);
        for (const auto &instance : scene_->instances) {
            if (instance.materialIndex >= materials_.modes.size() ||
                (materials_.modes[instance.materialIndex] != 9 &&
                 materials_.modes[instance.materialIndex] != 43) ||
                instance.meshIndex >= scene_->meshes.size()) {
                continue;
            }
            const auto &skyMesh = scene_->meshes[instance.meshIndex];
            glm::vec3 minimum(std::numeric_limits<float>::max());
            glm::vec3 maximum(std::numeric_limits<float>::lowest());
            glm::vec2 uv0Minimum(std::numeric_limits<float>::max());
            glm::vec2 uv0Maximum(std::numeric_limits<float>::lowest());
            glm::vec2 uv1Minimum(std::numeric_limits<float>::max());
            glm::vec2 uv1Maximum(std::numeric_limits<float>::lowest());
            for (const auto &vertex : skyMesh.vertices) {
                minimum = glm::min(minimum, glm::vec3(
                        vertex.position.x, vertex.position.y,
                        vertex.position.z));
                maximum = glm::max(maximum, glm::vec3(
                        vertex.position.x, vertex.position.y,
                        vertex.position.z));
                uv0Minimum = glm::min(uv0Minimum, glm::vec2(
                        vertex.uv0.x, vertex.uv0.y));
                uv0Maximum = glm::max(uv0Maximum, glm::vec2(
                        vertex.uv0.x, vertex.uv0.y));
                uv1Minimum = glm::min(uv1Minimum, glm::vec2(
                        vertex.uv1.x, vertex.uv1.y));
                uv1Maximum = glm::max(uv1Maximum, glm::vec2(
                        vertex.uv1.x, vertex.uv1.y));
            }
            std::fprintf(stderr,
                         "native sky instance mesh=%u bounds="
                         "%g,%g,%g..%g,%g,%g translation=%g,%g,%g "
                         "basisY=%g,%g,%g uv0=%g,%g..%g,%g "
                         "uv1=%g,%g..%g,%g has=%d,%d\n",
                         instance.meshIndex, minimum.x, minimum.y, minimum.z,
                         maximum.x, maximum.y, maximum.z,
                         instance.worldTransform.translation.x,
                         instance.worldTransform.translation.y,
                         instance.worldTransform.translation.z,
                         instance.worldTransform.basisY.x,
                         instance.worldTransform.basisY.y,
                         instance.worldTransform.basisY.z,
                         uv0Minimum.x, uv0Minimum.y,
                         uv0Maximum.x, uv0Maximum.y,
                         uv1Minimum.x, uv1Minimum.y,
                         uv1Maximum.x, uv1Maximum.y,
                         skyMesh.hasUv0 ? 1 : 0,
                         skyMesh.hasUv1 ? 1 : 0);
        }
    }
}

// FOREVERVIEWER_SHADER_COVERAGE: the materials and instances per material mode and program.
void Renderer::ReportShaderCoverage() {
    if (CACHED_GETENV("FOREVERVIEWER_SHADER_COVERAGE") != nullptr) {
        std::array<std::size_t, 64u> modeMaterials{};
        std::array<std::size_t, 64u> modeInstances{};
        std::unordered_map<std::string, std::size_t> pixelPrograms;
        std::unordered_map<std::string, std::size_t> firstProgramMaterial;
        std::vector<std::size_t> firstMaterialInstance(
                scene_->materials.size(), scene_->instances.size());
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (!instance.visible ||
                instance.materialIndex >= scene_->materials.size() ||
                !HasRaceColorMaterialDefinition(
                        scene_->materials[instance.materialIndex]) ||
                IsRaceColorHiddenMaterial(
                        scene_->materials[instance.materialIndex])) {
                continue;
            }
            const std::size_t materialIndex = instance.materialIndex;
            if (materialIndex < firstMaterialInstance.size()) {
                firstMaterialInstance[materialIndex] = std::min(
                        firstMaterialInstance[materialIndex], instanceIndex);
            }
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            const int mode = materials_.modes[materialIndex];
            if (mode >= 0 && static_cast<std::size_t>(mode) <
                                     modeMaterials.size()) {
                ++modeMaterials[static_cast<std::size_t>(mode)];
            }
            for (const auto &pass :
                 scene_->materials[materialIndex].shaderPasses) {
                ++pixelPrograms[pass.pixelProgram.sourcePath];
                firstProgramMaterial.emplace(
                        pass.pixelProgram.sourcePath, materialIndex);
            }
        }
        for (const auto &instance : scene_->instances) {
            if (!instance.visible ||
                instance.materialIndex >= materials_.modes.size() ||
                !HasRaceColorMaterialDefinition(
                        scene_->materials[instance.materialIndex]) ||
                IsRaceColorHiddenMaterial(
                        scene_->materials[instance.materialIndex])) {
                continue;
            }
            const int mode = materials_.modes[instance.materialIndex];
            if (mode >= 0 && static_cast<std::size_t>(mode) <
                                     modeInstances.size()) {
                ++modeInstances[static_cast<std::size_t>(mode)];
            }
        }
        for (std::size_t mode = 0u; mode < modeMaterials.size(); ++mode) {
            std::fprintf(stderr,
                         "shader coverage mode=%zu materials=%zu instances=%zu\n",
                         mode, modeMaterials[mode], modeInstances[mode]);
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            if (materials_.modes[materialIndex] != 0 ||
                firstMaterialInstance[materialIndex] ==
                        scene_->instances.size()) {
                continue;
            }
            const auto &material = scene_->materials[materialIndex];
            std::fprintf(stderr,
                         "shader coverage generic material=%zu instance=%zu "
                         "source=%s shader=%s bitmaps=",
                         materialIndex,
                         firstMaterialInstance[materialIndex],
                         material.sourcePath.c_str(),
                         material.shaderPath.c_str());
            for (const auto &bitmap : material.bitmaps) {
                std::fprintf(stderr, "%s:%s(op=%u),",
                             bitmap.samplerName.c_str(),
                             bitmap.sourcePath.c_str(),
                             bitmap.archivedTextureOperation);
            }
            std::fprintf(stderr,
                         " apply=%08x,%08x,%08x genericFlags=%08x generic=",
                         material.shaderApplyField,
                         material.shaderApplyField2,
                         material.shaderTextureOperationConstant,
                         material.genericMaterialFlags);
            for (const float value : material.genericMaterialValues) {
                std::fprintf(stderr, "%g,", value);
            }
            std::fputc('\n', stderr);
        }
        std::vector<std::pair<std::string, std::size_t>> orderedPrograms(
                pixelPrograms.begin(), pixelPrograms.end());
        std::sort(orderedPrograms.begin(), orderedPrograms.end(),
                  [](const auto &lhs, const auto &rhs) {
                      return lhs.second > rhs.second;
                  });
        for (const auto &[path, count] : orderedPrograms) {
            const std::size_t materialIndex = firstProgramMaterial[path];
            const auto &material = scene_->materials[materialIndex];
            std::fprintf(stderr,
                         "shader coverage pixel=%s materials=%zu firstMaterial=%zu "
                         "mode=%d firstInstance=%zu source=%s bitmaps=",
                         path.empty() ? "<none>" : path.c_str(), count,
                         materialIndex, materials_.modes[materialIndex],
                         firstMaterialInstance[materialIndex],
                         material.sourcePath.c_str());
            for (const auto &bitmap : material.bitmaps) {
                std::fprintf(stderr, "%s:%s,", bitmap.samplerName.c_str(),
                             bitmap.sourcePath.c_str());
            }
            std::fputc('\n', stderr);
        }
    }
}

// FOREVERVIEWER_VERTEX_SEARCH=x,y,z[,tolerance]: the meshes with a vertex there.
void Renderer::ReportVertexSearch() {
    if (const char *value = CACHED_GETENV("FOREVERVIEWER_VERTEX_SEARCH")) {
        glm::vec3 target{};
        float tolerance = 0.001f;
        const int count = std::sscanf(value, "%f,%f,%f,%f", &target.x,
                                      &target.y, &target.z, &tolerance);
        if (count >= 3) {
            std::size_t matches = 0u;
            for (std::size_t instanceIndex = 0u;
                 instanceIndex < scene_->instances.size(); ++instanceIndex) {
                const auto &instance = scene_->instances[instanceIndex];
                if (instance.meshIndex >= scene_->meshes.size()) {
                    continue;
                }
                const auto &mesh = scene_->meshes[instance.meshIndex];
                const glm::mat4 model = ToMatrix(instance.worldTransform);
                for (std::size_t vertexIndex = 0u;
                     vertexIndex < mesh.vertices.size(); ++vertexIndex) {
                    const auto &vertex = mesh.vertices[vertexIndex];
                    const glm::vec3 world = glm::vec3(
                            model * glm::vec4(vertex.position.x,
                                              vertex.position.y,
                                              vertex.position.z, 1.0f));
                    if (glm::distance(world, target) > tolerance) {
                        continue;
                    }
                    std::fprintf(
                            stderr,
                            "viewer vertex match instance=%zu mesh=%u "
                            "material=%u vertex=%zu block=%s descriptor=%s "
                            "local=%g,%g,%g world=%g,%g,%g "
                            "normal=%g,%g,%g color=%g,%g,%g,%g "
                            "uv0=%g,%g uv1=%g,%g "
                            "uv2=%g,%g\n",
                            instanceIndex, instance.meshIndex,
                            instance.materialIndex, vertexIndex,
                            instance.provenance.blockName.c_str(),
                            instance.provenance.descriptorPath.c_str(),
                            vertex.position.x, vertex.position.y,
                            vertex.position.z, world.x, world.y, world.z,
                            vertex.normal.x, vertex.normal.y, vertex.normal.z,
                            vertex.color.x, vertex.color.y, vertex.color.z,
                            vertex.color.w,
                            vertex.uv0.x, vertex.uv0.y, vertex.uv1.x,
                            vertex.uv1.y, vertex.uv2.x, vertex.uv2.y);
                    ++matches;
                }
            }
            std::fprintf(stderr,
                         "viewer vertex search target=%g,%g,%g "
                         "tolerance=%g matches=%zu\n",
                         target.x, target.y, target.z, tolerance, matches);
        }
    }
}

// FOREVERVIEWER_INSTANCE_INFO=N: the scene instance N as uploaded.
void Renderer::ReportInstanceUpload() {
    if (const char *value = RenderDiagnostics::Get().instanceInfo) {
        const std::size_t instanceIndex = static_cast<std::size_t>(
                std::strtoull(value, nullptr, 10));
        if (instanceIndex < scene_->instances.size()) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.meshIndex < scene_->meshes.size()) {
                const auto &mesh = scene_->meshes[instance.meshIndex];
                sandbox::PhysicsSandboxVector2 uvMin{
                        std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max()};
                sandbox::PhysicsSandboxVector2 uvMax{
                        std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest()};
                sandbox::PhysicsSandboxVector2 uv1Min = uvMin;
                sandbox::PhysicsSandboxVector2 uv1Max = uvMax;
                sandbox::PhysicsSandboxVector2 uv2Min = uvMin;
                sandbox::PhysicsSandboxVector2 uv2Max = uvMax;
                for (const auto &vertex : mesh.vertices) {
                    uvMin.x = std::min(uvMin.x, vertex.uv0.x);
                    uvMin.y = std::min(uvMin.y, vertex.uv0.y);
                    uvMax.x = std::max(uvMax.x, vertex.uv0.x);
                    uvMax.y = std::max(uvMax.y, vertex.uv0.y);
                    uv1Min.x = std::min(uv1Min.x, vertex.uv1.x);
                    uv1Min.y = std::min(uv1Min.y, vertex.uv1.y);
                    uv1Max.x = std::max(uv1Max.x, vertex.uv1.x);
                    uv1Max.y = std::max(uv1Max.y, vertex.uv1.y);
                    uv2Min.x = std::min(uv2Min.x, vertex.uv2.x);
                    uv2Min.y = std::min(uv2Min.y, vertex.uv2.y);
                    uv2Max.x = std::max(uv2Max.x, vertex.uv2.x);
                    uv2Max.y = std::max(uv2Max.y, vertex.uv2.y);
                }
                const auto &mapping = preLightMappings_[instanceIndex];
                std::fprintf(stderr,
                             "viewer instance[%zu] vertices=%zu indices=%zu "
                             "uv=%g,%g..%g,%g uv1=%g,%g..%g,%g "
                             "uv2=%g,%g..%g,%g mapping=%g,%g,%g,%g\n",
                             instanceIndex, mesh.vertices.size(),
                             mesh.indices.size(), uvMin.x, uvMin.y, uvMax.x,
                             uvMax.y, uv1Min.x, uv1Min.y, uv1Max.x, uv1Max.y,
                             uv2Min.x, uv2Min.y, uv2Max.x, uv2Max.y,
                             mapping[0], mapping[1], mapping[2], mapping[3]);
                for (std::size_t vertexIndex = 0u;
                     vertexIndex < mesh.vertices.size(); ++vertexIndex) {
                    const auto &vertex = mesh.vertices[vertexIndex];
                    std::fprintf(stderr,
                                 "viewer instance[%zu] vertex[%zu] "
                                 "p=%g,%g,%g n=%g,%g,%g uv0=%g,%g uv1=%g,%g "
                                 "uv2=%g,%g t=%g,%g,%g,%g b=%g,%g,%g\n",
                                 instanceIndex, vertexIndex,
                                 vertex.position.x, vertex.position.y,
                                 vertex.position.z, vertex.normal.x,
                                 vertex.normal.y, vertex.normal.z,
                                 vertex.uv0.x, vertex.uv0.y,
                                 vertex.uv1.x, vertex.uv1.y,
                                 vertex.uv2.x, vertex.uv2.y,
                                 vertex.tangent.x, vertex.tangent.y,
                                 vertex.tangent.z, vertex.tangent.w,
                                 vertex.binormal.x, vertex.binormal.y,
                                 vertex.binormal.z);
                }
                for (std::size_t index = 0u; index < mesh.indices.size();
                     index += 3u) {
                    std::fprintf(stderr,
                                 "viewer instance[%zu] triangle[%zu] "
                                 "indices=%u,%u,%u\n",
                                 instanceIndex, index / 3u,
                                 mesh.indices[index], mesh.indices[index + 1u],
                                 mesh.indices[index + 2u]);
                }
            }
        }
    }
}

// FOREVERVIEWER_DIAGNOSTICS: the main start line's instances (StadiumRoadMainStartLine).
void Renderer::ReportStartVisual() {
    if (RenderDiagnostics::Get().diagnostics) {
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.provenance.blockName !=
                        "StadiumRoadMainStartLine" ||
                instance.meshIndex >= scene_->meshes.size() ||
                instance.materialIndex >= scene_->materials.size()) {
                continue;
            }
            const auto &mesh = scene_->meshes[instance.meshIndex];
            const auto &material = scene_->materials[instance.materialIndex];
            std::fprintf(stderr,
                         "start visual instance=%zu mesh=%u material=%u "
                         "vertices=%zu indices=%zu transparent=%d additive=%d "
                         "prelightGen=%d visible=%d\n",
                         instanceIndex, instance.meshIndex,
                         instance.materialIndex, mesh.vertices.size(),
                         mesh.indices.size(), material.transparent ? 1 : 0,
                         material.additive ? 1 : 0,
                         instance.materialIndex < materials_.hasPreLightGen.size() &&
                                 materials_.hasPreLightGen[instance.materialIndex]
                                 ? 1 : 0,
                         instance.visible ? 1 : 0);
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            if (materialIndex >= 128u && materialIndex <= 142u) {
                std::fprintf(stderr,
                             "viewer material[%zu] gpu color=%d normal=%d specular=%d lighting=%d fresnel=%d reflection=%d\n",
                             materialIndex,
                             materials_.textureIndices[materialIndex],
                             materials_.normalTextureIndices[materialIndex],
                             materials_.specularTextureIndices[materialIndex],
                             materials_.lightingTextureIndices[materialIndex],
                             materials_.fresnelTextureIndices[materialIndex],
                             materials_.reflectionTextureIndices[materialIndex]);
            }
        }
    }
}

// FOREVERVIEWER_DIAGNOSTICS: how many instances (and visible ones) use each material.
void Renderer::ReportMaterialUse() {
    if (RenderDiagnostics::Get().diagnostics) {
        std::vector<std::size_t> materialUseCounts(scene_->materials.size());
        std::vector<std::size_t> visibleMaterialUseCounts(
                scene_->materials.size());
        std::vector<std::size_t> firstMaterialInstances(
                scene_->materials.size(), scene_->instances.size());
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.materialIndex >= scene_->materials.size()) continue;
            ++materialUseCounts[instance.materialIndex];
            if (instance.visible) {
                ++visibleMaterialUseCounts[instance.materialIndex];
            }
            firstMaterialInstances[instance.materialIndex] = std::min(
                    firstMaterialInstances[instance.materialIndex],
                    instanceIndex);
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            const auto &material = scene_->materials[materialIndex];
            if (materialUseCounts[materialIndex] == 0u ||
                !material.sourcePath.empty() || !material.modelPath.empty() ||
                !material.shaderPath.empty() || material.hasGenericMaterial) {
                continue;
            }
            const std::size_t first = firstMaterialInstances[materialIndex];
            const auto &instance = scene_->instances[first];
            std::fprintf(stderr,
                         "viewer unresolved material[%zu] instances=%zu "
                         "visible=%zu first=%zu block=%s object=%s "
                         "descriptor=%s\n",
                         materialIndex, materialUseCounts[materialIndex],
                         visibleMaterialUseCounts[materialIndex], first,
                         instance.provenance.blockName.c_str(),
                         instance.provenance.sceneObjectId.c_str(),
                         instance.provenance.descriptorPath.c_str());
        }
    }
}

// FOREVERVIEWER_MIP_DIAGNOSTICS: the scene's mip selectors and their bindings.
// The launcher exposes fixed Z-clip in stadium blocks. A block is 32 m;
// mode 0 is Fixed, mode 1 is Auto, and mode 2 disables adaptive clipping.
void Renderer::ReportMipSelectors() {
    if (CACHED_GETENV("FOREVERVIEWER_MIP_DIAGNOSTICS") != nullptr) {
        std::array<std::size_t, 8u> levelCounts{};
        std::size_t larger = 0u;
        std::size_t missingBounds = 0u;
        std::size_t boundVehicleInstances = 0u;
        for (const auto &selector : scene_->mipSelectors) {
            const std::size_t count = selector.levelFarDistances.size();
            if (count < levelCounts.size()) {
                ++levelCounts[count];
            } else {
                ++larger;
            }
            if (!selector.hasBounds) {
                ++missingBounds;
            }
        }
        for (const auto &instance : scene_->instances) {
            if (instance.dynamicVehicle && !instance.mipBindings.empty()) {
                ++boundVehicleInstances;
            }
        }
        std::fprintf(stderr,
                     "viewer mip selectors=%zu levels="
                     "0:%zu,1:%zu,2:%zu,3:%zu,4:%zu,5:%zu,6:%zu,7:%zu,8+:%zu "
                     "missingBounds=%zu vehicleInstances=%zu scaleZ=%g\n",
                     scene_->mipSelectors.size(), levelCounts[0],
                     levelCounts[1], levelCounts[2], levelCounts[3],
                     levelCounts[4], levelCounts[5], levelCounts[6],
                     levelCounts[7], larger, missingBounds,
                     boundVehicleInstances, options_.treeMipScaleZ);
    }
}

// FOREVERVIEWER_DIAGNOSTICS: the vehicle's visual bounds.
void Renderer::ReportVehicleBounds() {
    if (vehicle_.hasVehicleVisual &&
        RenderDiagnostics::Get().diagnostics) {
        glm::vec3 boundsMin(std::numeric_limits<float>::max());
        glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
        std::size_t instanceCount = 0u;
        for (const auto &instance : scene_->instances) {
            if (!instance.dynamicVehicle ||
                instance.meshIndex >= scene_->meshes.size()) {
                continue;
            }
            const auto &mesh = scene_->meshes[instance.meshIndex];
            const glm::mat4 transform = ToMatrix(instance.worldTransform);
            for (const auto &vertex : mesh.vertices) {
                const glm::vec3 position = glm::vec3(
                        transform * glm::vec4(vertex.position.x,
                                              vertex.position.y,
                                              vertex.position.z, 1.0f));
                boundsMin = glm::min(boundsMin, position);
                boundsMax = glm::max(boundsMax, position);
            }
            if (instance.vehicleVisualTarget !=
                    sandbox::PhysicsSandboxVehicleVisualTarget::None) {
                std::fprintf(
                        stderr,
                        "vehicle visual instance=%zu lod=%u target=%u wheel=%u "
                        "translation=%g,%g,%g meshBounds=%g,%g,%g:%g,%g,%g id=%s\n",
                        instanceCount, instance.lodLevel,
                        static_cast<unsigned>(instance.vehicleVisualTarget),
                        instance.vehicleWheelIndex,
                        instance.worldTransform.translation.x,
                        instance.worldTransform.translation.y,
                        instance.worldTransform.translation.z,
                        mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z,
                        mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z,
                        instance.provenance.sceneObjectId.c_str());
            }
            ++instanceCount;
        }
        std::fprintf(stderr,
                     "vehicle visual bounds instances=%zu min=%g,%g,%g "
                     "max=%g,%g,%g\n",
                     instanceCount, boundsMin.x, boundsMin.y, boundsMin.z,
                     boundsMax.x, boundsMax.y, boundsMax.z);
    }
}

}  // namespace foreverviewer
