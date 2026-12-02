#include <forevervalidator/experimental/physics_sandbox.h>

#include "app/viewer/cloud_composition.h"
#include "app/viewer/world_light_binding.h"
#include "engine/core/binary32_math.h"
#include "engine/game/fixed_advertising.h"
#include "engine/game/game_ctn_block_info.h"
#include "engine/game/game_ctn_block.h"
#include "engine/rendering/native_shadow_factor.h"
#include "engine/rendering/plug_light.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"
#include "engine/rendering/plug_visual.h"
#include "engine/scene/static_scene_model.h"
#include "engine/scene/replay_scene_composite_asset.h"
#include "engine/scene/replay_static_scene_corpuses.h"
#include "engine/scene/replay_scene_placements.h"
#include "engine/scene/scene_mobil.h"
#include "format/archive/hms_item_archive_state.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_archive_ids.h"
#include "format/compression/lzo1x.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/block_info_catalog/replay_collection_zone_sources.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_geometry_decoder.h"
#include "format/static_solid/static_solid_archive_reference.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_light_gbx_decoder.h"
#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/static_solid/static_solid_archive_control_model.h"
#include "format/static_solid/static_solid_archive_definitions.h"
#include "format/static_solid/static_solid_archive_graph.h"
#include "format/static_solid/static_solid_surface_assembler.h"
#include "format/static_solid/static_solid_tree_storage.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_solid_archive_scene_payloads.h"
#include "format/static_solid/static_solid_descriptor_dependency_queue.h"
#include "format/static_solid/static_solid_archive_hms_chunk_ids.h"
#include "format/static_solid/static_solid_archive_visual_surface_chunk_ids.h"
#include "format/static_solid/static_solid_archive_visual_provider_state.h"
#include "scene/replay_scene_surface_resolution.h"
#include "scene/replay_challenge_construction.h"
#include "simulation/replay/replay_map_scene.h"
#include "simulation/runtime/replay_simulation_session.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

class ReplayCollectionWaterChunkTestAccess {
public:
    static bool Parse(CGameCtnReplayCollectionZoneSources &sources,
                      const std::vector<std::uint8_t> &bytes,
                      std::size_t byteCount) {
        return sources.ParseWaterDefinitionChunks(
                bytes.data(), static_cast<u32>(byteCount), 0u, 0u, 0u) != 0;
    }
};

class StaticSolidArchiveLoadSessionTestAccess {
public:
    static bool AddDecodedDescriptor(
            StaticSolidArchiveLoadSession &archive,
            const char *path,
            const std::vector<std::uint8_t> &bytes) {
        StaticSolidArchivePayload payload{};
        payload.descriptorClassId = TMNF_CLASS_CPlugSolid;
        payload.sourceByteCount = static_cast<u32>(bytes.size());
        payload.payloadUncompressedSize = static_cast<u32>(bytes.size());
        payload.decodedStatus = 1u;
        if (!payload.descriptorRef.SetSamePath(path)) {
            return false;
        }
        try {
            payload.decodedBytes.assign(bytes.begin(), bytes.end());
        } catch (const std::bad_alloc &) {
            return false;
        }
        return archive.AddPayloadAsset(payload) != 0;
    }

    static bool AddDecoratorDependency(
            StaticSolidArchiveLoadSession &archive,
            u32 payloadIndex,
            const char *path) {
        CGameCtnReplayStaticSolidDecoratorTreeDeclaration declaration;
        declaration.Reset(
                CGameCtnReplayStaticSolidArchiveNodeIdentity::
                        FromIndexAndArchiveIndex(payloadIndex, 1u),
                0u);
        return declaration.SetExternalDescriptorPaths(path, path) &&
               archive.archiveGraph.AddDecoratorTree(declaration);
    }
};

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

bool NearlyEqual(float lhs, float rhs);

bool TestArchiveSpriteBoundsSurviveRefresh() {
    StaticSolidArchiveLoadSession archive;
    StaticSolidDecodedPayloads payloads(archive);
    CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition definition;
    // Cloudy12's authored box is also the box in native CloudsPC2 constants.
    const GmBoxAligned bounds{{-1922.07422f, 819.726074f, -2573.75610f},
                              {8008.37598f, 2788.91650f, 7377.50977f}};
    definition.BeginGeometry(
            CGameCtnReplayStaticSolidArchiveNodeIdentity::Invalid(),
            0u, 0u, bounds);
    definition.MarkSprite();
    StaticSolidArchiveVisual visual;
    visual.ConfigureGeometry(StaticSolidDecodedVisualGeometry::FromArchiveDefinition(
            definition, payloads));
    const auto matches = [&]() {
        return std::memcmp(&visual.BoundingBox(), &bounds, sizeof(bounds)) == 0;
    };
    bool okay = Check(matches(), "sprite installation discarded its authored box");
    std::vector<GxVertex> centers(2);
    centers[0].position = {-7919.23f, 42.03f, -7940.04f};
    centers[1].position = {4075.08f, 1597.42f, 2792.53f};
    visual.SetOwnedGeometry(centers, {});
    visual.ComputeBoundingBox(0xffffffffu, 0xffffffffu);
    okay &= Check(matches(), "sprite refresh discarded its authored box");
    definition.BeginGeometry(
            CGameCtnReplayStaticSolidArchiveNodeIdentity::Invalid(),
            0u, 0u, bounds);
    visual.ConfigureGeometry(StaticSolidDecodedVisualGeometry::FromArchiveDefinition(
            definition, payloads));
    visual.SetOwnedGeometry(centers, {});
    visual.ComputeBoundingBox(0u, 0u);
    okay &= Check(!matches(), "ordinary geometry retained stale sprite bounds");
    okay &= Check(NearlyEqual(visual.BoundingBox().halfExtents.y,
                              (1597.42f - 42.03f) * 0.5f),
                  "ordinary geometry did not refresh bounds from its vertices");
    return okay;
}

bool TestStaticSolidFidSiblingShaderIdentity() {
    const auto exerciseOrder = [](bool firstIncludes) {
        StaticSolidArchiveReferenceCatalog references;
        const StaticSolidAssetReference first = references.RegisterMobilSource(
                "Model", "Media\\Solid\\Shared.Solid.Gbx",
                "Media\\Solid\\Shared.Solid.Gbx", true, firstIncludes);
        const StaticSolidAssetReference second = references.RegisterMobilSource(
                "Model", "Media\\Solid\\Shared.Solid.Gbx",
                "Media\\Solid\\Shared.Solid.Gbx", true, !firstIncludes);
        const StaticSolidAssetReference repeated = references.RegisterMobilSource(
                "Model", "Media\\Solid\\Shared.Solid.Gbx",
                "Media\\Solid\\Shared.Solid.Gbx", true, firstIncludes);
        return first.IsSpecified() && second.IsSpecified() &&
               repeated.IsSpecified() && first.Source() != second.Source() &&
               first.Source() == repeated.Source() &&
               references.IncludeSiblingShaders(first) == firstIncludes &&
               references.IncludeSiblingShaders(second) != firstIncludes;
    };
    return Check(exerciseOrder(false) && exerciseOrder(true),
                 "static-solid FID identity leaked across load order");
}

bool TestExternalStaticModelLateFidContextReplay() {
    const auto exerciseOrder = [](bool firstIncludes) {
        CGameCtnReplayArchiveStaticModelCollection models;
        const std::array<float, 12u> identity{
                1.0f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f};
        StaticSceneArchiveModelRecord child;
        StaticSceneArchiveModelRecord grandchild;
        if (!child.ConfigureFromSceneObject(
                    identity.data(), UINT32_MAX, "Child",
                    "Child.Solid.Gbx", nullptr) ||
            !models.AppendDecodedSceneObject(
                    child, "Parent.Solid.Gbx", firstIncludes) ||
            !grandchild.ConfigureFromSceneObject(
                    identity.data(), UINT32_MAX, "Grandchild",
                    "Grandchild.Solid.Gbx", nullptr) ||
            !models.AppendDecodedSceneObject(
                    grandchild, "Child.Solid.Gbx", firstIncludes)) {
            return false;
        }

        bool prematureOpposite = false;
        if (!models.ForEachRecord(
                    [&](const StaticSceneArchiveModelRecord &record) {
                if (record.source.includeSiblingShaders != firstIncludes) {
                    prematureOpposite = true;
                }
                return 1;
            }) || prematureOpposite ||
            !models.PublishDecodedSceneObjectsForParent(
                    "Parent.Solid.Gbx", !firstIncludes)) {
            return false;
        }

        bool childContexts[2]{false, false};
        bool grandchildContexts[2]{false, false};
        return models.ForEachRecord(
                [&](const StaticSceneArchiveModelRecord &record) {
            const u32 context = record.source.includeSiblingShaders ? 1u : 0u;
            if (record.source.selectedDescriptorPath == "Child.Solid.Gbx") {
                childContexts[context] = true;
            } else if (record.source.selectedDescriptorPath ==
                       "Grandchild.Solid.Gbx") {
                grandchildContexts[context] = true;
            }
            return 1;
        }) && childContexts[0] && childContexts[1] &&
               grandchildContexts[0] && grandchildContexts[1] &&
               models.Count() == 4u;
    };
    return Check(exerciseOrder(false) && exerciseOrder(true),
                 "late external FID context did not replay retained templates");
}

bool TestCachedExternalFidContextReplay() {
    const auto appendU32 = [](std::vector<std::uint8_t> *bytes, u32 value) {
        for (u32 shift = 0u; shift < 32u; shift += 8u) {
            bytes->push_back(static_cast<std::uint8_t>(value >> shift));
        }
    };
    const auto appendString = [&](std::vector<std::uint8_t> *bytes,
                                  const char *value) {
        const std::size_t length = std::strlen(value);
        appendU32(bytes, static_cast<u32>(length));
        bytes->insert(bytes->end(), value, value + length);
    };
    const auto header = [&](u32 nodeCount, bool externalChild) {
        std::vector<std::uint8_t> bytes{
                'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
        appendU32(&bytes, TMNF_CLASS_CPlugSolid);
        appendU32(&bytes, 0u);
        appendU32(&bytes, nodeCount);
        appendU32(&bytes, externalChild ? 1u : 0u);
        if (externalChild) {
            appendU32(&bytes, 0u);
            appendU32(&bytes, 1u);
            appendString(&bytes, "Custom");
            appendU32(&bytes, 0u);
            appendU32(&bytes, 0u);
            appendString(&bytes, "Child.Solid.Gbx");
            appendU32(&bytes, 2u);
            appendU32(&bytes, 1u);
            appendU32(&bytes, 1u);
        }
        return bytes;
    };

    CPlugFilePack pack;
    pack.folders.push_back({UINT32_MAX, "Custom\\"});
    CPlugFileFidContainer_SFileDesc childFile;
    childFile.folderIndex = 0u;
    childFile.name = "Child.Solid.Gbx";
    pack.files.push_back(childFile);

    StaticSolidArchiveLoadSession archive;
    CGameCtnReplayArchiveStaticModelCollection models;
    if (!archive.InstallPackSource(pack) ||
        !StaticSolidArchiveLoadSessionTestAccess::AddDecodedDescriptor(
                archive, "Parent.Solid.Gbx", header(2u, true)) ||
        !StaticSolidArchiveLoadSessionTestAccess::AddDecodedDescriptor(
                archive, "Custom\\Child.Solid.Gbx", header(1u, false)) ||
        !StaticSolidArchiveLoadSessionTestAccess::AddDecodedDescriptor(
                archive, "Unrelated.Solid.Gbx", header(1u, false)) ||
        !StaticSolidArchiveLoadSessionTestAccess::AddDecoratorDependency(
                archive, 1u, "Required.Solid.Gbx") ||
        !StaticSolidArchiveLoadSessionTestAccess::AddDecoratorDependency(
                archive, 2u, "Unrelated.Required.Solid.Gbx")) {
        return Check(false, "cached external FID fixture could not be built");
    }

    const std::array<float, 12u> identity{
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f};
    StaticSceneArchiveModelRecord child;
    StaticSceneArchiveModelRecord grandchild;
    if (!child.ConfigureFromSceneObject(
                identity.data(), UINT32_MAX, "Child",
                "Custom\\Child.Solid.Gbx", nullptr) ||
        !models.AppendDecodedSceneObject(
                child, "Parent.Solid.Gbx", false) ||
        !grandchild.ConfigureFromSceneObject(
                identity.data(), UINT32_MAX, "Grandchild",
                "Grandchild.Solid.Gbx", nullptr) ||
        !models.AppendDecodedSceneObject(
                grandchild, "Custom\\Child.Solid.Gbx", false)) {
        return Check(false, "cached external FID templates could not be built");
    }

    StaticSolidArchiveCatalog inventory;
    CGameCtnReplayStaticSolidDescriptorDependencyQueue queue;
    u32 selectedMissing = 0u;
    if (!queue.RequireDescriptor("Parent.Solid.Gbx", false) ||
        !queue.DecodeReachablePayloadGraph(
                &inventory, &archive, &models, &selectedMissing) ||
        selectedMissing != 1u ||
        !queue.RequireDescriptor("Parent.Solid.Gbx", true) ||
        !queue.DecodeReachablePayloadGraph(
                &inventory, &archive, &models, &selectedMissing)) {
        return Check(false, "cached external FID replay failed");
    }

    bool childTrue = false;
    bool grandchildTrue = false;
    const bool walked = models.ForEachRecord(
            [&](const StaticSceneArchiveModelRecord &record) {
        childTrue |= record.source.includeSiblingShaders &&
                     record.source.selectedDescriptorPath ==
                             "Custom\\Child.Solid.Gbx";
        grandchildTrue |= record.source.includeSiblingShaders &&
                          record.source.selectedDescriptorPath ==
                                  "Grandchild.Solid.Gbx";
        return 1;
    });
    return Check(walked && models.Count() == 4u &&
                         childTrue && grandchildTrue &&
                         selectedMissing == 2u,
                 "cached external FID lost transitive context or decorator dependency");
}

bool TestStaticSolidFidDependencyPriorityUpgrade() {
    const auto missingCount = [](bool optionalContext,
                                 bool requiredContext) -> u32 {
        StaticSolidArchiveCatalog inventory;
        StaticSolidArchiveLoadSession archive;
        CGameCtnReplayArchiveStaticModelCollection models;
        CGameCtnReplayStaticSolidDescriptorDependencyQueue queue;
        u32 selectedMissing = 0u;
        if (!queue.RequestOptionalDescriptor(
                    "Missing.Solid.Gbx", optionalContext) ||
            !queue.DecodeReachablePayloadGraph(
                    &inventory, &archive, &models, &selectedMissing) ||
            selectedMissing != 0u ||
            !queue.RequireDescriptor(
                    "Missing.Solid.Gbx", requiredContext) ||
            !queue.DecodeReachablePayloadGraph(
                    &inventory, &archive, &models, &selectedMissing)) {
            return UINT32_MAX;
        }
        return selectedMissing;
    };
    return Check(missingCount(false, false) == 1u &&
                         missingCount(true, true) == 1u &&
                         missingCount(false, true) == 1u,
                 "late required FID dependency lost its priority or context");
}

bool TestCloudLightOccTargetSize() {
    forevervalidator::config::SystemConfigDisplay display;
    display.textureQuality = 0u;
    const bool low = display.CloudLightOccTargetSize() == 64u;
    display.textureQuality = 1u;
    const bool mediumLow = display.CloudLightOccTargetSize() == 64u;
    display.textureQuality = 2u;
    const bool mediumHigh = display.CloudLightOccTargetSize() == 128u;
    display.textureQuality = 3u;
    const bool high = display.CloudLightOccTargetSize() == 256u;
    return Check(low && mediumLow && mediumHigh && high,
                 "cloud LightOcc target no longer follows texture quality");
}

bool TestHemiSpecTargetSize() {
    forevervalidator::config::SystemConfigDisplay display;
    const std::uint32_t expected[] = {32u, 64u, 128u, 256u};
    for (std::uint32_t quality = 0u; quality < 4u; ++quality) {
        display.textureQuality = quality;
        if (!Check(display.HemiSpecTargetSize() == expected[quality],
                   "HemiSpec target no longer follows texture quality")) {
            return false;
        }
    }
    display.textureQuality = std::numeric_limits<std::uint32_t>::max();
    return Check(display.HemiSpecTargetSize() == 256u,
                 "invalid HemiSpec quality was not bounded");
}

bool TestNativeCloudLightOccComposition() {
    const auto color = foreverviewer::NativeCloudLightOccComposite(
            {0.2f, 0.4f, 0.6f}, {0.25f, 0.5f, 0.75f},
            {1.0f, 0.8f, 0.4f});
    return Check(NearlyEqual(color[0], 0.4f) &&
                         NearlyEqual(color[1], 0.6f) &&
                         NearlyEqual(color[2], 0.45f),
                 "cloud LightOcc lost its per-channel native blend");
}

bool TestNativeCloudLightOccCopyUv() {
    constexpr float TexelCenter = 0.5f / 256.0f;
    constexpr auto lowerLeft =
            foreverviewer::NativeCloudLightOccCopyUv(
                    {TexelCenter, TexelCenter});
    constexpr auto upperRight =
            foreverviewer::NativeCloudLightOccCopyUv(
                    {1.0f - TexelCenter, 1.0f - TexelCenter});
    return Check(NearlyEqual(lowerLeft[0], TexelCenter) &&
                         NearlyEqual(lowerLeft[1], 1.0f - TexelCenter) &&
                         NearlyEqual(upperRight[0], 1.0f - TexelCenter) &&
                         NearlyEqual(upperRight[1], TexelCenter),
                 "cloud LightOcc copy shifted native texel centers");
}

bool TestNativeCloudLightOccTextureBias() {
    constexpr auto bias = foreverviewer::NativeCloudLightOccTextureBias();
    const auto project = [&](float x, float y, float w) {
        return std::array<float, 2>{
                (bias[0] * x + bias[2] * w) / w,
                (bias[1] * y + bias[3] * w) / w};
    };
    const auto topLeft = project(-2.0f, -2.0f, 2.0f);
    const auto bottomRight = project(2.0f, 2.0f, 2.0f);
    // Native A01 CloudsPC2 event 2345 exports this projective TEXCOORD1.
    // Undo its D3D bias to exercise the viewer's complete clip-to-UV mapping.
    constexpr float NativeX = 7207.525390625f;
    constexpr float NativeY = 11878.0f;
    constexpr float NativeW = 39705.453125f;
    const auto captured = project(2.0f * NativeX - NativeW,
                                  2.0f * NativeY - NativeW, NativeW);
    const auto scaled = project(4.0f * NativeX - 2.0f * NativeW,
                                4.0f * NativeY - 2.0f * NativeW,
                                2.0f * NativeW);
    return Check(NearlyEqual(topLeft[0], 0.0f) &&
                         NearlyEqual(topLeft[1], 1.0f) &&
                         NearlyEqual(bottomRight[0], 1.0f) &&
                         NearlyEqual(bottomRight[1], 0.0f) &&
                         NearlyEqual(captured[0], NativeX / NativeW) &&
                         NearlyEqual(captured[1], 1.0f - NativeY / NativeW) &&
                         NearlyEqual(scaled[0], captured[0]) &&
                         NearlyEqual(scaled[1], captured[1]),
                 "cloud LightOcc consumer sampled the opposite target row");
}

bool TestNativeCloudAtlasSampler() {
    constexpr auto producer = foreverviewer::NativeCloudAtlasSampler(
            foreverviewer::NativeCloudAtlasPass::LightOccProducer);
    constexpr auto consumer = foreverviewer::NativeCloudAtlasSampler(
            foreverviewer::NativeCloudAtlasPass::CloudsPc2Consumer);
    return Check(producer.clampU && producer.clampV &&
                         producer.linearMinification &&
                         producer.linearMagnification &&
                         producer.linearMipInterpolation &&
                         NearlyEqual(producer.maximumAnisotropy, 1.0f) &&
                         NearlyEqual(producer.minimumLod, 0.0f) &&
                         NearlyEqual(producer.maximumLod, 15.996f) &&
                         producer.clampU == consumer.clampU &&
                         producer.clampV == consumer.clampV &&
                         producer.linearMinification ==
                                 consumer.linearMinification &&
                         producer.linearMagnification ==
                                 consumer.linearMagnification &&
                         producer.linearMipInterpolation ==
                                 consumer.linearMipInterpolation &&
                         NearlyEqual(producer.maximumAnisotropy,
                                     consumer.maximumAnisotropy) &&
                         NearlyEqual(producer.minimumLod,
                                     consumer.minimumLod) &&
                         NearlyEqual(producer.maximumLod,
                                     consumer.maximumLod),
                 "cloud producer and consumer samplers diverged");
}

bool TestNativeCloudSpriteTriangleIndices() {
    // Captured producer draws 1014/1058 and consumer draws 2745/2747/2849
    // all use native row-major corners with index pattern 0,1,2,1,3,2.
    constexpr std::array<std::uint32_t, 4u> NativeCorner{0u, 1u, 3u, 2u};
    constexpr std::array<std::uint32_t, 6u> NativeTriangles{
            0u, 1u, 2u, 1u, 3u, 2u};
    for (std::uint32_t base : {0u, 4u, 148u, 65536u}) {
        const auto triangles =
                foreverviewer::NativeCloudSpriteTriangleIndices(base);
        for (std::size_t index = 0u; index < triangles.size(); ++index) {
            const auto corner = triangles[index] - base;
            if (!Check(corner < NativeCorner.size() &&
                                NativeCorner[corner] == NativeTriangles[index],
                        "cloud producer/consumer triangle diagonal differs from native")) {
                return false;
            }
        }
    }
    return true;
}

bool TestNativeCloudWeatherTime() {
    return Check(
            NearlyEqual(foreverviewer::NativeCloudWeatherTime(-1.0f),
                        1.6f) &&
                    NearlyEqual(foreverviewer::NativeCloudWeatherTime(-3.0f),
                                0.0f) &&
                    NearlyEqual(
                            foreverviewer::NativeCloudWeatherTime(0.0f),
                            2.6f) &&
                    NearlyEqual(
                            foreverviewer::NativeCloudWeatherTime(8.73f),
                            11.33f),
            "cloud motion lost the native prestart weather-clock age");
}

bool TestNativeCloudBoundsPlaneVisibility() {
    return Check(
            foreverviewer::NativeCloudBoundsOutsidePlane(
                    {-1.0f, -2.0f, -3.0f, -4.0f,
                     -5.0f, -6.0f, -7.0f, -8.0f}) &&
                    !foreverviewer::NativeCloudBoundsOutsidePlane(
                            {-1.0f, -2.0f, -3.0f, 0.0f,
                             -5.0f, -6.0f, -7.0f, -8.0f}),
            "cloud solid vision stopped testing its center AABB as a unit");
}

bool TestNativeCloudLightOccArchiveParameters() {
    const auto captured =
            foreverviewer::NativeCloudLightOccArchiveParameters(30.0f,
                                                                 0.044f);
    const auto authored =
            foreverviewer::NativeCloudLightOccArchiveParameters(60.0f,
                                                                 0.3f);
    const auto defaults =
            foreverviewer::NativeCloudLightOccArchiveParameters(
                    std::nullopt, std::nullopt);
    return Check(
            NearlyEqual(captured.projectionExtentDegrees, 30.0f) &&
                    NearlyEqual(captured.underBlend, 0.044f) &&
                    std::fabs(
                            foreverviewer::NativeCloudLightOccCotHalfFov(
                                    captured.projectionExtentDegrees) -
                            3.7320508f) < 1.0e-6f &&
                    NearlyEqual(
                            foreverviewer::NativeCloudLightOccSourceAlpha(
                                    0.5f, captured.underBlend, 0.8f),
                            0.0176f) &&
                    std::fabs(
                            foreverviewer::NativeCloudLightOccCotHalfFov(
                                    authored.projectionExtentDegrees) -
                            1.7320508f) < 1.0e-6f &&
                    NearlyEqual(
                            foreverviewer::NativeCloudLightOccSourceAlpha(
                                    0.5f, authored.underBlend, 0.8f),
                            0.12f) &&
                    NearlyEqual(defaults.projectionExtentDegrees, 30.0f) &&
                    NearlyEqual(defaults.underBlend, 0.3f),
            "cloud LightOcc ignored decoded archive parameters");
}

bool TestNativeCloudLightOccProjectionAgreement() {
    const auto authored =
            foreverviewer::NativeCloudLightOccMatchedProjectionScales(60.0f);
    return Check(std::fabs(authored.producer - 1.7320508f) < 1.0e-6f &&
                         authored.producer == authored.consumer,
                 "cloud LightOcc producer and consumer projections diverged");
}

bool TestNativeCloudLightOccFadeBounds() {
    const auto mapping = foreverviewer::NativeCloudLightOccFadeBounds(
            {-9374.7705f, -2526.167f, -7960.5635f},
            {8657.0195f, 5314.953f, 7886.3779f});
    return Check(
            std::fabs(mapping.inverseExtent[0] - 5.5457611e-5f) < 1.0e-11f &&
                    std::fabs(mapping.inverseExtent[1] - 1.2753280e-4f) <
                            1.0e-10f &&
                    std::fabs(mapping.inverseExtent[2] - 6.3103664e-5f) <
                            1.0e-11f &&
                    std::fabs(mapping.offset[0] - 0.51990235f) < 1.0e-7f &&
                    std::fabs(mapping.offset[1] - 0.32216918f) < 1.0e-7f &&
                    std::fabs(mapping.offset[2] - 0.50234067f) < 1.0e-7f,
            "cloud LightOcc fade no longer matches captured cF4/cF5");
}

bool TestNativeCloudLightOccFrustum() {
    constexpr float Tangent15Degrees = 0.2679491924f;
    const bool retained = foreverviewer::NativeCloudLightOccFrustumIntersects(
            12292.2f, 26592.1f, -3765.3f, 967.8f,
            35975.8f, 46259.8f, Tangent15Degrees);
    const bool rejected = !foreverviewer::NativeCloudLightOccFrustumIntersects(
            30000.0f, 42000.0f, -6000.0f, 6000.0f,
            50000.0f, 62000.0f, Tangent15Degrees);
    return Check(retained && rejected,
                 "cloud visibility no longer follows native frustum tests");
}

bool TestNativeVehicleSpotShadowFactor() {
    for (std::uint32_t quality = 0u; quality <= 6u; ++quality) {
        if (!Check(NativeWorldShadowMapsEnabled(quality) ==
                           (quality >= 3u && quality <= 5u),
                   "world shadow maps did not use the native High quality threshold")) {
            return false;
        }
    }
    if (!Check(NativeLightIsShadowGenerator(4u) &&
                       NativeLightIsShadowGenerator(0x7du) &&
                       !NativeLightIsShadowGenerator(0x79u) &&
                       !NativeLightIsShadowGenerator(~4u),
               "positional shadow eligibility ignored the native light flag")) {
        return false;
    }
    NativeShadowLightSample light;
    light.position = {490.827f, 32.0865f, 398.18f};
    light.direction = {-0.486945f, -0.227016f, -0.843414f};
    light.color = {0.639215708f, 0.960784376f, 0.988235354f};
    light.shadowColor = {1.0f, 1.0f, 1.0f};
    light.radius = 24.0f;
    light.innerCosine = 0.707107f;
    light.outerCosine = 0.34202f;
    light.spot = true;
    // Bay Sunset's sun: sampled color (1, 0.494, 0.267), the base scene's
    // ShadowIntensity 0.6 and the mood's 0.5 give the game's 178.5/255.
    const GmVec3 sun = ComputeNativeDirectionalShadowFactor(
            {1.0f, 0.494118f, 0.266667f}, 0.6f, {1.0f, 1.0f, 1.0f}, 0.5f);
    if (!Check(std::fabs(sun.x * 255.0f - 178.5f) < 0.01f && sun.x == sun.y && sun.y == sun.z,
               "directional vehicle shadow did not reproduce the Bay sun's factor")) {
        return false;
    }
    // Coast Sunset's mood shadow strength.
    const GmVec3 factor = ComputeNativePositionalShadowFactor(
            light, {488.045563f, 30.2462273f, 392.089783f}, 0.49f);
    return Check(
            std::fabs(factor.x - 0.556294322f) < 0.00001f &&
                    std::fabs(factor.y - 0.556294322f) < 0.00001f &&
                    std::fabs(factor.z - 0.556294322f) < 0.00001f,
            "vehicle spot shadow did not reproduce the live native factor");
}

bool TestNativeVisualMipSelection() {
    bool okay = Check(
            SelectPlugTreeVisualMipLevel({64.0f, 4096.0f}, 63.0f) == 0u &&
                    SelectPlugTreeVisualMipLevel(
                            {64.0f, 4096.0f}, 64.0f) == 0u &&
                    SelectPlugTreeVisualMipLevel(
                            {64.0f, 4096.0f}, 64.001f) == 1u,
            "two-level visual mip did not use the native FarZ boundary");
    okay &= Check(
            SelectPlugTreeVisualMipLevel(
                    {10.0f, 20.0f, 1000.0f}, 10.0f) == 0u &&
                    SelectPlugTreeVisualMipLevel(
                            {10.0f, 20.0f, 1000.0f}, 10.001f) == 1u &&
                    SelectPlugTreeVisualMipLevel(
                            {10.0f, 20.0f, 1000.0f}, 20.001f) == 2u,
            "three-level visual mip did not reproduce native distribution");
    okay &= Check(
            SelectPlugTreeVisualMipLevel(
                    {10.0f, 20.0f, 30.0f, 1000.0f}, 23.0f) == 2u &&
                    SelectPlugTreeVisualMipLevel(
                            {10.0f, 20.0f, 30.0f, 1000.0f}, 22.0f) == 1u &&
                    SelectPlugTreeVisualMipLevel(
                            {10.0f, 20.0f, 30.0f, 1000.0f},
                            std::nextafter(22.0f, 23.0f)) == 2u &&
                    SelectPlugTreeVisualMipLevel(
                            {10.0f, 20.0f, 30.0f, 1000.0f},
                            5.75f, 2.0f, 2.0f) == 2u,
            "visual mip lookup did not preserve native nearest-even indexing");
    okay &= Check(
            SelectPlugTreeVisualMipLevel({64.0f, 4096.0f}, 40.0f, 2.0f) ==
                    1u,
            "visual mip did not apply CPlugTreeVisualMip::s_ScaleZ");
    okay &= Check(
            SelectPlugTreeVisualMipLevel(
                    {96.0f, 4096.0f}, 100.0f, 1.0f, 0.76732698f) == 0u &&
                    SelectPlugTreeVisualMipLevel(
                            {96.0f, 4096.0f}, 126.0f, 1.0f,
                            0.76732698f) == 1u &&
                    SelectPlugTreeVisualMipLevel(
                            {96.0f, 4096.0f}, 100.0f, 1.0f, 1.0f) == 1u &&
                    SelectPlugTreeVisualMipLevel(
                            {96.0f, 4096.0f}, 100.0f, 2.0f,
                            0.76732698f) == 1u,
            "visual mip did not scale depth by the perspective frustum height");
    return okay;
}

bool TestNativePackedVisualMipDepth() {
    bool alphaOkay = Check(
            PlugTreeVisualMipAlpha(-10.0f, 40.0f) == 1.0f &&
                    PlugTreeVisualMipAlpha(0.0f, 40.0f) == 1.0f &&
                    PlugTreeVisualMipAlpha(10.0f, 40.0f) == 0.75f &&
                    PlugTreeVisualMipAlpha(40.0f, 40.0f) == 0.0f &&
                    PlugTreeVisualMipAlpha(80.0f, 40.0f) == 0.0f &&
                    std::isnan(PlugTreeVisualMipAlpha(0.0f, 0.0f)) &&
                    std::isnan(PlugTreeVisualMipAlpha(
                            std::numeric_limits<float>::quiet_NaN(), 40.0f)),
            "native GbxTransTreeMip did not saturate scaled depth/first FarZ");
    const auto fromBits = [](std::uint32_t bits) {
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    const std::uint32_t alphaFixtures[][3] = {
            {0x417b1997u, 0x42200000u, 0x3f1b8f5du},
            {0x417944f0u, 0x41a00000u, 0x3e625698u},
            {0x438bab6bu, 0x42800000u, 0x00000000u},
            {0xc1034499u, 0x42200000u, 0x3f800000u},
    };
    for (const auto &fixture : alphaFixtures) {
        alphaOkay &= Check(Binary32::HaveSameEncoding(
                                  PlugTreeVisualMipAlpha(
                                          fromBits(fixture[0]), fromBits(fixture[1])),
                                  fromBits(fixture[2])),
                          "GbxTransTreeMip differs from captured TMUF constant bits");
    }
    const GmVec3 center{fromBits(0x4440d9a3u), fromBits(0x43274eb2u),
                        fromBits(0x43a80000u)};
    const GmVec3 half{fromBits(0x406a0340u), fromBits(0x40e9d643u),
                      fromBits(0x4168716eu)};
    bool okay = alphaOkay && Check(
            Binary32::HaveSameEncoding(
                    PackedPlugTreeVisualMipMinimumDepth(center, half, {}),
                    -fromBits(0x41855807u)),
            "packed visual mip radius did not match native AddTreeMip bits");
    struct Fixture {
        std::uint32_t plane[4];
        std::uint32_t frustumHalfHeight;
        std::uint32_t projectedDepth;
        std::uint32_t level;
    };
    // Isolated TMUF hooks: AddTreeMip / CellAreAllMipLow /
    // SetQualityFromMinZ, including the live RACE perspective frustum.
    const Fixture fixtures[] = {
            {{0x3f78a413u, 0x3e7363f1u, 0x3c56e2f3u, 0xc4711c4au},
             0x3f13cd3au, 0x42b241c3u, 1u},
            {{0x3f77ebb4u, 0x3e6fb6d4u, 0x3daf3feeu, 0xc4605cf4u},
             0x3f13cd3au, 0x4217fbfcu, 0u},
            {{0x3f7bf370u, 0x3e356799u, 0x00000000u, 0xc4643fa0u},
             0x3f446f8cu, 0x42a4f4c9u, 1u},
    };
    for (const Fixture &fixture : fixtures) {
        const GmVec4 plane{
                fromBits(fixture.plane[0]), fromBits(fixture.plane[1]),
                fromBits(fixture.plane[2]), fromBits(fixture.plane[3])};
        const float minimumDepth = PackedPlugTreeVisualMipMinimumDepth(
                center, half, plane);
        const float frustumHalfHeight = fromBits(fixture.frustumHalfHeight);
        okay &= Check(
                Binary32::HaveSameEncoding(
                        minimumDepth * frustumHalfHeight,
                        fromBits(fixture.projectedDepth)) &&
                        SelectPlugTreeVisualMipLevel(
                                {40.0f, fromBits(0x7f7fffffu)}, minimumDepth,
                                1.0f, frustumHalfHeight) == fixture.level,
                "packed visual mip depth/level did not match native hook");
    }
    const float sphereDepth = PackedPlugTreeVisualMipMinimumDepth(
            {0.0f, 0.0f, 100.0f}, {60.0f, 0.0f, 1.0f},
            {0.0f, 0.0f, -1.0f, 0.2f});
    okay &= Check(
            SelectPlugTreeVisualMipLevel({64.0f, 4096.0f}, sphereDepth) == 0u &&
                    SelectPlugTreeVisualMipLevel(
                            {64.0f, 4096.0f}, 99.0f) == 1u,
            "packed visual mip used view-box support instead of its sphere");
    return okay;
}

bool TestNativeVisualTangentGeneration() {
    CPlugVisualIndexedTriangles visual;
    visual.positions = {{0.0f, 0.0f, 0.0f},
                        {2.0f, 0.0f, 0.0f},
                        {0.0f, 3.0f, 0.0f}};
    visual.normals = {{0.0f, 0.0f, 1.0f},
                      {0.0f, 0.0f, 1.0f},
                      {0.0f, 0.0f, 1.0f}};
    visual.indices = {0u, 1u, 2u};
    GxTexCoordSet uv = GxTexCoordSet::Create(
            GxTexCoordDimension::Two, 3u);
    uv.SetCoordinate(0u, {0.0f, 0.0f, 0.0f, 0.0f});
    uv.SetCoordinate(1u, {1.0f, 0.0f, 0.0f, 0.0f});
    uv.SetCoordinate(2u, {0.0f, 1.0f, 0.0f, 0.0f});
    visual.AddTexCoordSet(uv);

    const bool generated = visual.ComputeTangents(0u, 0, 1, 1) != 0;
    return Check(
            generated && visual.tangents.size() == 3u &&
                    visual.binormals.size() == 3u &&
                    NearlyEqual(visual.tangents[0].x, 1.0f) &&
                    NearlyEqual(visual.tangents[0].y, 0.0f) &&
                    NearlyEqual(visual.tangents[0].z, 0.0f) &&
                    NearlyEqual(visual.binormals[0].x, 0.0f) &&
                    NearlyEqual(visual.binormals[0].y, 1.0f) &&
                    NearlyEqual(visual.binormals[0].z, 0.0f),
            "native visual tangent basis was not reconstructed from UVs");
}

class TestBlockInfoAssetRegistry : public BlockInfoAssetRegistry {
public:
    static BlockInfoAssetHandle Handle(u32 index) {
        return HandleForStorageIndex(index);
    }
};

class TestStaticSolidAssetRegistry : public StaticSolidAssetSourceRegistry {
public:
    static StaticSolidAssetSourceHandle Handle(u32 index) {
        return HandleForStorageIndex(index);
    }
};

StaticSolidAssetReference TestStaticSolidReference(u32 index) {
    StaticSolidAssetReference reference = StaticSolidAssetReference::Request(
            TestStaticSolidAssetRegistry::Handle(index));
    reference.Resolve(std::make_shared<StaticSolidAsset>());
    return reference;
}

bool TestEmitterLeavesMainVisualPlacement() {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3u);
    vertices[0].position = {-1.0f, 0.0f, -1.0f};
    vertices[1].position = {1.0f, 0.0f, -1.0f};
    vertices[2].position = {0.0f, 0.0f, 1.0f};
    visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->SetVisibleId(0x1000u);
    auto material = MakeMwNod<CPlugMaterial>();
    MaterialRenderDefinition definition;
    definition.SetShaderVisibleId(0x1000u);
    material->SetReplayRenderDefinition(std::move(definition));
    auto tree = std::make_unique<CPlugTree>();
    tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
    tree->SetMaterialPreserveShader(material.Get());
    auto solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(tree), 0);

    auto asset = std::make_shared<StaticSolidAsset>();
    asset->SetPrototype(StaticSolidMaterialVariant::BlockMobil, solid.Get());
    StaticSolidAssetReference reference = StaticSolidAssetReference::Request(
            TestStaticSolidAssetRegistry::Handle(100u));
    reference.Resolve(asset);

    struct Classification {
        bool publicScene = false;
        bool dedicatedCollision = false;
        bool mainAsset = false;
    };
    const auto classify = [&](bool motionChangesLocations,
                              bool collisionUsesInitialTransform) {
        CMwNodRef<CGameCtnBlockInfo> blockInfo =
                MakeMwNod<CGameCtnBlockInfo>();
        blockInfo->ConfigurePlacement(
                EBlockType::Classic, false, BlockPlacementSource::Primary);
        CMwNodRef<CSceneMobil> mobil = MakeMwNod<CSceneMobil>();
        mobil->SetStaticSolidAsset(reference);
        mobil->SetReplayMotionChangesLocations(motionChangesLocations);
        mobil->SetReplayCollisionUsesInitialTransform(
                collisionUsesInitialTransform);
        mobil->SetInitialItemProperties(CHmsItem::Properties{});
        CGameCtnBlock block(
                blockInfo.Get(), {0u, 0u, 0u}, ECardinalDir::North, 0u, 0,
                1, nullptr);
        block.SetMobilAndHelper(mobil.Get(), nullptr, nullptr);
        GmIso4 location;
        location.SetIdentity();
        ReplaySceneBlockPlacement placement(block, location, 0u, true);
        return Classification{
                placement.HasPublicSceneRepresentation(),
                placement.HasDedicatedCollisionRepresentation(),
                placement.MainAssetPlacement().has_value()};
    };

    const Classification emitter = classify(true, true);
    const Classification skeleton = classify(true, false);
    const Classification still = classify(false, false);
    bool okay = Check(
            emitter.publicScene && emitter.dedicatedCollision &&
                    emitter.mainAsset,
            "pure emitter-leaves mobil lost its static main visual") &&
            Check(
                    skeleton.publicScene && !skeleton.dedicatedCollision &&
                            skeleton.mainAsset,
                    "skeleton motion entered the emitter-only collision path") &&
            Check(
                    still.publicScene && !still.dedicatedCollision &&
                            still.mainAsset,
                    "motionless mobil lost its static main visual");

    CMwNodRef<CGameCtnBlockInfo> blockInfo = MakeMwNod<CGameCtnBlockInfo>();
    blockInfo->ConfigurePlacement(
            EBlockType::Classic, false, BlockPlacementSource::Primary);
    CMwNodRef<CSceneMobil> mobil = MakeMwNod<CSceneMobil>();
    mobil->SetStaticSolidAsset(reference);
    mobil->SetReplayMotionChangesLocations(true);
    mobil->SetReplayCollisionUsesInitialTransform(true);
    CHmsItem::Properties archived;
    archived.shadowCasterGroupMask = 9u;
    archived.shadowTexCastedCount = 0u;
    archived.shadowTexCastedEnabled = false;
    mobil->SetInitialItemProperties(archived);
    CGameCtnBlock block(
            blockInfo.Get(), {0u, 0u, 0u}, ECardinalDir::North, 0u, 0, 1,
            nullptr);
    block.SetMobilAndHelper(mobil.Get(), nullptr, nullptr);
    ReplaySceneBlockPlacements placements;
    placements.AppendBlockMobil(block, true);
    StaticSceneModelCollection models;
    okay &= Check(
            AppendBlockPlacementModels(placements, models) &&
                    models.Models().size() == 1u,
            "emitter main visual duplicated its dedicated collision model");
    if (models.Models().size() != 1u) {
        return false;
    }
    const StaticSceneModel &model = models.Models().front();
    okay &= Check(
            model.Purpose() ==
                            StaticScenePurpose::DedicatedInitialCollision &&
                    model.HasRenderRepresentationOverride() &&
                    model.RenderPurpose() == StaticScenePurpose::PlacedBlock &&
                    model.ItemProperties().has_value() &&
                    model.ItemProperties()->shadowCasterGroupMask == 9u &&
                    model.RenderItemProperties().has_value() &&
                    model.RenderItemProperties()->shadowCasterGroupMask == 2u &&
                    model.RenderItemProperties()->shadowTexCastedCount == 1u &&
                    model.RenderItemProperties()->shadowTexCastedEnabled,
            "emitter visual and dedicated collision roles were not retained");

    ReplayStaticCorpusCollection staticCorpuses;
    ReplayDedicatedCollisionCorpusCollection dedicatedCorpuses;
    okay &= Check(
            staticCorpuses.BuildFromModels(
                    models,
                    ReplayStaticCorpusModelSelection::
                            ExcludeDedicatedInitialCollision) &&
                    dedicatedCorpuses.BuildFromModels(models) &&
                    staticCorpuses.Count() == 0u &&
                    dedicatedCorpuses.Count() == 1u,
            "emitter main visual duplicated collision corpuses");

    ReplaySimulationSession session(
            forevervalidator::SimulationBackend::Reference);
    okay &= Check(
            session.InstallStaticScene(models),
            "emitter main visual fixture could not be installed");
    const auto scene = session.StaticRenderScene();
    okay &= Check(
            scene != nullptr && scene->instances.size() == 1u &&
                    scene->instances[0].visible &&
                    scene->instances[0].purpose ==
                            forevervalidator::experimental::
                                    PhysicsSandboxScenePurpose::PlacedBlock,
            "emitter main visual remained a hidden collision-only instance");
    StaticSceneModel collisionOnly(
            model.Prototype(), model.WorldIso(),
            StaticScenePurpose::DedicatedInitialCollision);
    collisionOnly.SetItemProperties(archived);
    okay &= Check(
            !collisionOnly.HasRenderRepresentationOverride() &&
                    collisionOnly.RenderPurpose() == collisionOnly.Purpose() &&
                    collisionOnly.RenderItemProperties()->shadowCasterGroupMask ==
                            archived.shadowCasterGroupMask,
            "unoverridden model did not retain its original render role");
    StaticSceneModelCollection collisionOnlyModels;
    okay &= Check(
            collisionOnlyModels.Add(std::move(collisionOnly)) &&
                    session.InstallStaticScene(collisionOnlyModels),
            "collision-only negative fixture could not be installed");
    const auto hiddenScene = session.StaticRenderScene();
    okay &= Check(
            hiddenScene != nullptr && hiddenScene->instances.size() == 1u &&
                    !hiddenScene->instances[0].visible &&
                    hiddenScene->instances[0].purpose ==
                            forevervalidator::experimental::
                                    PhysicsSandboxScenePurpose::DedicatedInitialCollision,
            "render override blanket-enabled dedicated collision models");
    return okay;
}

bool TestRetiredSceneInstallationKeepsOriginalGeometry() {
    const auto makeMobil = [](float x, u32 source) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3u);
        vertices[0].position = {x, 0.0f, 0.0f};
        vertices[1].position = {x + 1.0f, 0.0f, 0.0f};
        vertices[2].position = {x, 1.0f, 0.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
        auto shader = MakeMwNod<CPlugShaderApply>();
        shader->SetVisibleId(0x1000u);
        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        auto asset = std::make_shared<StaticSolidAsset>();
        asset->SetPrototype(StaticSolidMaterialVariant::BlockMobil, solid.Get());
        auto reference = StaticSolidAssetReference::Request(
                TestStaticSolidAssetRegistry::Handle(source));
        reference.Resolve(asset);
        auto mobil = MakeMwNod<CSceneMobil>();
        mobil->SetStaticSolidAsset(reference);
        CHmsItem::Properties properties;
        properties.active = true;
        properties.visionStatic = true;
        mobil->SetInitialItemProperties(properties);
        return mobil;
    };
    auto info = MakeMwNod<CGameCtnBlockInfo>();
    info->ConfigurePlacement(EBlockType::Classic, false, BlockPlacementSource::Primary);
    auto originalMobil = makeMobil(2.0f, 101u);
    auto replacementMobil = makeMobil(6.0f, 102u);
    auto helper = MakeMwNod<CSceneMobil>();
    auto original = std::make_unique<CGameCtnBlock>(
            info.Get(), GmNat3{0u, 0u, 0u}, ECardinalDir::North, 0u, 0, 1, nullptr);
    original->SetMobilAndHelper(originalMobil.Get(), helper.Get(), nullptr);
    CGameCtnBlock replacement(info.Get(), {0u, 0u, 0u}, ECardinalDir::North,
                              0u, 0, 1, nullptr);
    replacement.SetMobilAndHelper(replacementMobil.Get(), nullptr, nullptr);
    ReplaySceneBlockPlacements placements;
    placements.AppendBlockMobil(*original, true);
    placements.AppendBlockMobil(replacement, true);
    placements.RemoveMobilFromScene(*originalMobil);
    bool okay = Check(!placements.ReferencesBlock(original.get()),
                      "render history retained a retired logical block owner");
    original.reset();
    // Native removal drains the helper after its main has retired the active
    // placement. Its event must still be recorded against the frozen generation.
    placements.RemoveMobilFromScene(*helper);
    const auto &history = placements.InstallationStream();
    okay &= Check(history.size() == 2u && !history[0].IsActive() &&
                          history[0].Lifetime(originalMobil.Get()).removed == 2u &&
                          history[0].Lifetime(helper.Get()).removed == 3u &&
                          history[1].Lifetime(replacementMobil.Get()).added == 1u,
                  "deferred add/remove order or late helper removal was lost");
    StaticSceneModelCollection models;
    okay &= Check(AppendBlockPlacementModels(placements, models) &&
                          models.Models().size() == 1u &&
                          models.RetiredRenderModels().size() == 1u,
                  "retired render model leaked into active physics models");
    if (!okay) return false;
    ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
    if (!Check(session.InstallStaticScene(models), "history fixture failed to install")) return false;
    const auto scene = session.StaticRenderScene();
    if (!Check(scene && scene->instances.size() == 1u && scene->vpackerObjects.size() == 1u &&
                       scene->vpackerHistory.size() == 2u,
               "retired geometry became a live render/packer instance")) return false;
    const auto &retired = scene->vpackerHistory[1];
    okay &= Check(retired.added == 1u && retired.removed == 3u &&
                          retired.sourceInstanceIndices.empty() &&
                          retired.object.sourceInstanceIndex == UINT32_MAX &&
                          scene->meshes[retired.meshIndex].vertices[0].position.x == 2.0f &&
                          scene->meshes[scene->instances[0].meshIndex].vertices[0].position.x == 6.0f,
                  "retired geometry was reconstructed from its replacement");
    models.Clear();
    placements.Clear();
    return Check(models.RetiredRenderModels().empty() &&
                         placements.InstallationStream().empty(),
                 "scene clear retained an earlier map's history") && okay;
}

bool TestRetiredSolidRemovalOrderSpansLightMapBlocks() {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3u);
    vertices[0].position = {-1.0f, 0.0f, -1.0f};
    vertices[1].position = {1.0f, 0.0f, -1.0f};
    vertices[2].position = {0.0f, 0.0f, 1.0f};
    visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->SetVisibleId(0x1000u);
    const auto leaf = [&]() {
        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        return tree;
    };
    auto root = std::make_unique<CPlugTree>();
    for (u32 i = 0u; i < 2u; ++i) {
        auto mip = std::make_unique<CPlugTreeVisualMip>();
        mip->AddOwnedLevel(leaf(), 64.0f);
        mip->AddOwnedLevel(leaf(), 4096.0f);
        mip->AddOwnedChild(leaf());
        mip->UpdateBoundingBox(0u);
        root->AddOwnedChild(std::move(mip));
    }
    auto physical = MakeMwNod<CPlugSolid>();
    physical->SetOwnedTree(leaf(), 0);
    auto prototype = StaticSolidPrototype::Compose(
            std::move(root), StaticSolidPrototype(physical.Get()), 2u, {1u, 1u});
    GmIso4 identity;
    identity.SetIdentity();
    StaticSceneModel model(prototype, identity, StaticScenePurpose::Clip);
    CHmsItem::Properties properties;
    properties.active = properties.visionStatic = true;
    model.SetItemProperties(properties);
    model.SetLifetime({0u, 1u});
    StaticSceneModelCollection models;
    if (!models.AddRetiredRenderModel(std::move(model))) return false;
    ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
    if (!session.InstallStaticScene(models)) return false;
    const auto scene = session.StaticRenderScene();
    if (!Check(scene && scene->vpackerHistory.size() == 6u && scene->instances.empty(),
               "retired MIP fixture did not preserve its six registrations")) return false;
    std::vector<const forevervalidator::experimental::PhysicsSandboxVpackerRegistration *> order;
    for (const auto &record : scene->vpackerHistory) order.push_back(&record);
    std::sort(order.begin(), order.end(), [](const auto *a, const auto *b) {
        return a->removalOrder < b->removalOrder;
    });
    bool okay = Check(order[0]->object.mipRecord && order[1]->object.mipRecord,
                      "RemoveSolid interleaved ordinary removals with later MIP records");
    for (std::size_t i = 2u; i < order.size(); ++i) {
        okay &= Check(!order[i]->object.mipRecord && (i == 2u ||
                              order[i - 1u]->object.treeTraversalIndex < order[i]->object.treeTraversalIndex),
                      "RemoveSolid used registration order instead of iterator preorder");
    }
    return okay;
}

bool TestRenderScenePreservesLightRegistrationHistory() {
    const auto model = [](float x, bool isStatic) {
        auto root = std::make_unique<CPlugTree>();
        CPlugLightDefinition light;
        light.type = CPlugLightType::Ball;
        light.flags = 1u;
        light.radius = 4.0f;
        for (u32 i = 0u; i < 2u; ++i) {
            auto child = std::make_unique<CPlugTree>();
            child->SetLightDefinition(light);
            root->AddOwnedChild(std::move(child));
        }
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(root), 0);
        GmIso4 transform;
        transform.SetIdentity();
        transform.translation.x = x;
        StaticSceneModel result(StaticSolidPrototype(solid.Get()), transform, StaticScenePurpose::Clip);
        CHmsItem::Properties properties;
        properties.active = true;
        properties.visionStatic = isStatic;
        result.SetItemProperties(properties);
        return result;
    };
    auto active = model(6.0f, true);
    auto retired = model(2.0f, true);
    auto moving = model(10.0f, false);
    active.SetLifetime({1u, std::nullopt});
    retired.SetLifetime({0u, 2u});
    StaticSceneModelCollection models;
    if (!models.Add(std::move(active)) || !models.Add(std::move(moving)) ||
        !models.AddRetiredRenderModel(std::move(retired))) return false;
    ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
    if (!session.InstallStaticScene(models)) return false;
    const auto scene = session.StaticRenderScene();
    if (!Check(scene && scene->hasVpackerLightHistory && scene->lights.size() == 4u &&
                       scene->vpackerLightHistory.size() == 4u,
               "light history included moving lights or lost retired static lights")) return false;
    for (std::size_t i = 0u; i < 4u; ++i) {
        const auto &registration = scene->vpackerLightHistory[i];
        const bool retiredLight = i >= 2u;
        if (!Check(registration.light.position.x == (retiredLight ? 2.0f : 6.0f) &&
                           registration.added == (retiredLight ? 1u : 2u) &&
                           registration.removed == (retiredLight ? std::optional<std::uint64_t>(3u) : std::nullopt) &&
                           registration.sourceLightIndex == (retiredLight ? UINT32_MAX : i) &&
                           registration.corpusOrder != 0u,
                   "retired light retained a live index or lost its original transform/lifetime")) return false;
    }
    return true;
}

bool TestNativeLightTreeBounds() {
    StaticSolidTreeStorage storage;
    CGameCtnReplayStaticSolidArchiveNode node;
    node.Install(
            CGameCtnReplayStaticSolidArchiveNodeIdentity::
                    FromIndexAndArchiveIndex(0u, 0u),
            TMNF_CLASS_CPlugTreeLight);
    if (!Check(storage.Allocate(1u) && storage.ConstructTree(0u, node),
               "light tree archive construction failed")) {
        return false;
    }
    CPlugTree *light = storage.TreeAt(0u);
    bool okay = Check(dynamic_cast<CPlugTreeLight *>(light) != nullptr &&
                              !light->IsVisible(),
                      "light archive lost its native type or constructor flags");
    auto visual = MakeMwNod<CPlugVisual>();
    const GmBoxAligned provider{{100.0f, 200.0f, 300.0f},
                               {4.0f, 5.0f, 6.0f}};
    visual->SetBoundingBox(provider);
    light->SetVisual(visual.Get(), nullptr, nullptr, 0);
    GmIso4 pose;
    pose.SetIdentity();
    pose.translation = {1.25f, -4.5f, 6.75f};
    light->SetLocation(pose);
    light->SetUseLocation(1);
    const GmBoxAligned expected{pose.translation, {-1.0f, -1.0f, -1.0f}};
    for (int flags : {0, 1}) {
        okay &= Check(light->UpdateBoundingBox(flags) == 1 &&
                              std::memcmp(&light->Box(), &expected,
                                          sizeof expected) == 0,
                      "light refresh used visual bounds or skipped its location");
    }
    CPlugLightDefinition definition;
    light->SetLightDefinition(definition);
    std::unique_ptr<CPlugTree> duplicate(light->DuplicateThis());
    std::unique_ptr<CPlugTree> recursive(light->DuplicateRecursive());
    std::unique_ptr<CPlugTree> instance(light->CreateModelInstance());
    for (const auto *clone : {duplicate.get(), recursive.get(), instance.get()}) {
        okay &= Check(dynamic_cast<const CPlugTreeLight *>(clone) != nullptr &&
                              clone->LightDefinition() != nullptr,
                      "light clone lost its native type or definition");
    }
    CPlugTree ordinary;
    ordinary.SetVisual(visual.Get(), nullptr, nullptr, 0);
    ordinary.SetLightDefinition(definition);
    okay &= Check(ordinary.UpdateBoundingBox(0) == 1 &&
                          std::memcmp(&ordinary.Box(), &provider,
                                      sizeof provider) == 0,
                  "light payload incorrectly changed the base tree's bound rule");
    return okay;
}

bool TestNativeLightTreeOptimization() {
    CPlugTreeLight light;
    CPlugLightDefinition definition;
    definition.type = CPlugLightType::Ball;
    definition.radius = 7.0f;
    light.SetLightDefinition(definition);
    light.SetShadowCaster(0);
    GmIso4 local;
    local.SetIdentity();
    local.translation = {1.0f, 2.0f, 3.0f};
    light.SetLocation(local);
    light.SetUseLocation(1);
    const GmBoxAligned stored{{20.0f, 30.0f, 40.0f}, {-1.0f, -1.0f, -1.0f}};
    light.SetTreeBounds(stored);
    auto child = std::make_unique<CPlugTree>();
    auto surface = MakeMwNod<CPlugSurface>();
    child->SetSurface(surface.Get());
    light.AddOwnedChild(std::move(child));

    bool okay = true;
    for (bool copyProperties : {false, true}) {
        PlugTreeOptimizationBatch batch;
        CFastBuffer<SPlugTreeOptimGroup *> groups;
        SPlugTreeOptimTravel travel(batch);
        travel.iso.SetIdentity();
        travel.iso.translation = {3.0f, 4.0f, 5.0f};
        SPlugTreeOptimCriteria criteria;
        criteria.copyGroupProperties = copyProperties;
        criteria.mergedVertexLimit = 0u;
        criteria.boxExtentLimit = 0.0f;
        light.GetOptimizedGroups(groups, criteria, travel);
        if (!Check(groups.size() == 1u,
                   "light optimization dropped the light or traversed its children")) {
            return false;
        }
        auto &group = *groups[0];
        const auto *transform = group.FirstTransform();
        GmIso4 expected;
        expected.SetIdentity();
        expected.translation = {4.0f, 6.0f, 8.0f};
        okay &= Check(group.kind == SPlugTreeOptimGroup::Kind::SingleTree &&
                              group.TransformCount() == 1u && transform != nullptr &&
                              transform->tree == &light && transform->hasIso &&
                              std::memcmp(&transform->iso, &expected, sizeof expected) == 0 &&
                              std::memcmp(&group.box, &stored, sizeof stored) == 0 &&
                              !group.properties.visible && !group.properties.castsShadows,
                      "light group lost its stored bounds, properties, or travel transform");
    }

    CPlugTree root;
    root.AddOwnedChild(std::unique_ptr<CPlugTree>(light.DuplicateRecursive()));
    root.AddOwnedChild(std::make_unique<CPlugTreeLight>());
    CPlugTree *generated = nullptr;
    root.GenerateOptimizedTree(generated, SPlugTreeOptimCriteria{});
    std::unique_ptr<CPlugTree> optimized(generated);
    if (!Check(optimized && optimized->GetChildCount() == 2u,
               "optimization merged or discarded separate light nodes")) {
        return false;
    }
    const auto *first = optimized->GetChild(0u);
    const auto *second = optimized->GetChild(1u);
    okay &= Check(dynamic_cast<const CPlugTreeLight *>(first) != nullptr &&
                          dynamic_cast<const CPlugTreeLight *>(second) != nullptr &&
                          first->GetChildCount() == 0u && second->GetChildCount() == 0u &&
                          first->LightDefinition() != nullptr &&
                          first->LightDefinition()->radius == definition.radius &&
                          second->LightDefinition() == nullptr &&
                          first->UsesLocation() &&
                          std::memcmp(&first->LocalIso(), &local, sizeof local) == 0,
                  "optimized light clone lost native type, payload, or single-node semantics");
    CPlugTree ordinary;
    ordinary.SetLightDefinition(definition);
    PlugTreeOptimizationBatch batch;
    CFastBuffer<SPlugTreeOptimGroup *> groups;
    SPlugTreeOptimTravel travel(batch);
    travel.iso.SetIdentity();
    ordinary.GetOptimizedGroups(groups, SPlugTreeOptimCriteria{}, travel);
    okay &= Check(groups.empty(),
                  "light payload incorrectly selected light-specific optimization");
    return okay;
}

bool TestNativeClipMobilOrder() {
    // Unchanged TMUF CreateMobilForClip + ReplaceByLastAt output, all 16 masks.
    constexpr std::array<u32, 16> compositeOrder{
        0x0u, 0x1u, 0x2u, 0x12u, 0x3u, 0x13u, 0x23u, 0x123u,
        0x4u, 0x14u, 0x24u, 0x124u, 0x34u, 0x134u, 0x234u, 0x1234u};
    constexpr std::array<u32, 16> separateOrder{
        0x0u, 0x1u, 0x2u, 0x12u, 0x3u, 0x13u, 0x23u, 0x132u,
        0x4u, 0x14u, 0x24u, 0x142u, 0x34u, 0x143u, 0x243u, 0x1423u};
    std::array<CMwNodRef<CSceneMobil>, 4> allSources;
    for (u32 side = 0u; side < allSources.size(); ++side) {
        allSources[side] = MakeMwNod<CSceneMobil>();
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::make_unique<CPlugTree>(), 0);
        auto asset = std::make_shared<StaticSolidAsset>();
        asset->SetPrototype(StaticSolidMaterialVariant::Base, solid.Get());
        auto reference = TestStaticSolidReference(side);
        reference.Resolve(std::move(asset));
        allSources[side]->SetStaticSolidAsset(reference);
    }
    bool okay = true;
    GmIso4 location;
    location.SetIdentity();
    const auto order = [&](const std::vector<ReplaySceneAssetPlacement> &assets) {
        u32 result = 0u;
        for (const auto &asset : assets) {
            for (u32 side = 0u; side < allSources.size(); ++side) {
                if (asset.Asset() == allSources[side]->StaticSolidAsset().Asset()) {
                    result = (result << 4u) | (side + 1u);
                }
            }
        }
        return result;
    };
    for (const bool separate : {false, true}) {
        for (u32 mask = 0u; mask < 16u; ++mask) {
            std::array<CMwNodRef<CSceneMobil>, 4> sources;
            for (u32 side = 0u; side < sources.size(); ++side) {
                if ((mask & (1u << side)) != 0u) sources[side] = allSources[side];
            }
            CGameCtnBlock block;
            auto clipInfo = MakeMwNod<CGameCtnBlockInfo>();
            clipInfo->ConfigurePlacement(EBlockType::Clip, false, BlockPlacementSource::Primary);
            block.SetBlockInfo(clipInfo.Get());
            block.SetMobilAndHelper(allSources[0].Get(), allSources[1].Get(), nullptr);
            block.SetClipSourceMobils(sources, separate);
            block.SetClipHelperSourceMobils(sources);
            ReplaySceneBlockPlacements placements;
            placements.AppendBlockMobil(block, true);
            ReplaySceneBlockPlacement placement(block, location);
            CGameCtnBlock copy(&block);
            ReplaySceneBlockPlacement copiedPlacement(copy, location);
            block.SetClipSourceMobils({});
            okay &= Check(
                    order(placement.ClipAssetPlacements()) ==
                            (separate ? separateOrder[mask] : compositeOrder[mask]) &&
                    order(copiedPlacement.ClipAssetPlacements()) ==
                            order(placement.ClipAssetPlacements()) &&
                    order(placement.ClipHelperAssetPlacements()) == compositeOrder[mask] &&
                    copy.ClipUsesSeparateMobils() == separate &&
                    placement.ClipUsesSeparateMobils() == separate &&
                    copiedPlacement.ClipUsesSeparateMobils() == separate &&
                    !block.ClipUsesSeparateMobils(),
                    "clip main/submobil traversal differs from native removal order");
            if (mask != 0u) {
                StaticSceneModelCollection models;
                okay &= Check(AppendBlockPlacementModels(placements, models) && models.Models().size() == 2u,
                        "clip corpus-layout transport fixture did not build");
                if (models.Models().size() == 2u) {
                    okay &= Check(models.Models()[0].RenderCorpusesUseChildSolids() == separate &&
                                    !models.Models()[1].RenderCorpusesUseChildSolids(),
                            "primary/helper water corpus layout lost its captured light-map gate");
                }
            }
        }
    }
    return okay;
}

bool TestRecursiveBlockShadowPreparation() {
    CMwNodRef<CGameCtnBlockInfo> blockInfo =
            MakeMwNod<CGameCtnBlockInfo>();
    blockInfo->ConfigurePlacement(
            EBlockType::Classic, false, BlockPlacementSource::Primary);

    CMwNodRef<CSceneMobil> main = MakeMwNod<CSceneMobil>();
    CMwNodRef<CSceneMobil> helper = MakeMwNod<CSceneMobil>();
    CMwNodRef<CSceneMobil> helperSource = MakeMwNod<CSceneMobil>();
    CMwNodRef<CSceneMobil> clipSource = MakeMwNod<CSceneMobil>();
    CMwNodRef<CSceneMobil> clipHelperSource = MakeMwNod<CSceneMobil>();
    CMwNodRef<CSceneMobil> trigger = MakeMwNod<CSceneMobil>();
    helperSource->SetStaticSolidAsset(TestStaticSolidReference(0u));
    clipSource->SetStaticSolidAsset(TestStaticSolidReference(1u));
    clipHelperSource->SetStaticSolidAsset(TestStaticSolidReference(2u));

    CHmsItem::Properties archived;
    archived.shadowCasterGroupMask = 9u;
    archived.shadowTexCastedCount = 0u;
    archived.shadowTexCastedEnabled = false;
    archived.occluderForLightMap = true;
    main->SetInitialItemProperties(archived);
    helper->SetInitialItemProperties(archived);
    helperSource->SetInitialItemProperties(archived);
    clipSource->SetInitialItemProperties(archived);
    clipHelperSource->SetInitialItemProperties(archived);
    trigger->SetInitialItemProperties(archived);
    blockInfo->SetFamilyHelperMobilSource(false, helperSource.Get());

    CGameCtnBlock block(
            blockInfo.Get(), {0u, 0u, 0u}, ECardinalDir::North, 0u, 0, 1,
            nullptr);
    block.SetMobilAndHelper(main.Get(), helper.Get(), nullptr);
    block.SetTriggerMobil(trigger.Get());
    std::array<CMwNodRef<CSceneMobil>, 4u> clipSources{};
    clipSources[0] = clipSource;
    block.SetClipSourceMobils(clipSources);
    clipSources[0] = clipHelperSource;
    block.SetClipHelperSourceMobils(clipSources);

    GmIso4 location;
    location.SetIdentity();
    ReplaySceneBlockPlacement enabled(block, location, 0u, true);
    const auto helperAssets = enabled.HelperAssetPlacements();
    const auto clipAssets = enabled.ClipAssetPlacements();
    const auto clipHelperAssets = enabled.ClipHelperAssetPlacements();
    const auto helperProperties = enabled.HelperProperties();
    const auto clipProperties = enabled.ClipProperties();
    const auto clipHelperProperties = enabled.ClipHelperProperties();
    const auto triggerProperties = enabled.CheckpointTriggerProperties();
    const auto prepared = [](const CHmsItem::Properties &properties) {
        return properties.shadowCasterGroupMask == 2u &&
                properties.shadowTexCastedCount == 1u &&
                properties.shadowTexCastedEnabled &&
                properties.occluderForLightMap;
    };
    const auto unprepared = [](const CHmsItem::Properties &properties) {
        return properties.shadowCasterGroupMask == 9u &&
                properties.shadowTexCastedCount == 0u &&
                !properties.shadowTexCastedEnabled &&
                properties.occluderForLightMap;
    };
    bool okay = Check(
            helperAssets.size() == 1u &&
                    helperAssets[0].ItemProperties().has_value() &&
                    unprepared(*helperAssets[0].ItemProperties()),
            "separate helper source received recursive shadow preparation");
    okay &= Check(
            clipAssets.size() == 1u &&
                    clipAssets[0].ItemProperties().has_value() &&
                    prepared(*clipAssets[0].ItemProperties()),
            "recursive block shadow preparation skipped clip mobils");
    okay &= Check(
            clipHelperAssets.size() == 1u &&
                    clipHelperAssets[0].ItemProperties().has_value() &&
                    unprepared(*clipHelperAssets[0].ItemProperties()),
            "separate clip helper source received recursive shadow preparation");
    okay &= Check(
            unprepared(helperProperties) && prepared(clipProperties) &&
                    unprepared(clipHelperProperties) &&
                    clipProperties.collisionGroup ==
                            CHmsItem::ECollisionGroup_Static &&
                    clipProperties.visionStatic,
            "primary and helper composite shadow preparation was conflated");
    okay &= Check(
            clipHelperProperties.collisionGroup ==
                    CHmsItem::ECollisionGroup_None &&
                    !clipHelperProperties.collisionStatic &&
                    !clipHelperProperties.visionStatic,
            "clip helpers inherited the primary clip's collision/vision group");
    okay &= Check(
            prepared(triggerProperties),
            "recursive block shadow preparation skipped checkpoint mobils");

    ReplaySceneBlockPlacement disabled(block, location, 1u, false);
    const auto disabledClip = disabled.ClipAssetPlacements();
    okay &= Check(unprepared(disabled.HelperProperties()) &&
                          unprepared(disabled.ClipHelperProperties()),
                  "collection shadow option changed separate helper properties");
    CMwNodRef<CSceneMobil> runtimeHelper = MakeMwNod<CSceneMobil>();
    CHmsItem::Properties runtime = runtimeHelper->HmsItem()->GetProperties();
    runtime.shadowCasterGroupMask = 4u;
    runtime.shadowTexCastedCount = 3u;
    runtime.shadowTexCastedEnabled = false;
    runtimeHelper->HmsItem()->SetProperties(runtime);
    block.SetMobilAndHelper(main.Get(), runtimeHelper.Get(), nullptr);
    ReplaySceneBlockPlacement runtimePlacement(block, location, 2u, true);
    const auto runtimeProperties = runtimePlacement.HelperProperties();
    okay &= Check(runtimeProperties.shadowCasterGroupMask == 4u &&
                          runtimeProperties.shadowTexCastedCount == 3u &&
                          !runtimeProperties.shadowTexCastedEnabled,
                  "unarchived helper lost its runtime shadow properties");
    return Check(
                   disabledClip.size() == 1u &&
                           disabledClip[0].ItemProperties().has_value() &&
                           disabledClip[0].ItemProperties()
                                           ->shadowTexCastedCount == 0u &&
                           disabledClip[0].ItemProperties()
                                   ->shadowTexCastedEnabled,
                   "disabled recursive preparation lost native enabled bit") &&
            okay;
}

class JunctionResolverRepository final : public CatalogAssetRepository {
public:
    JunctionResolverRepository(
            BlockInfoAssetHandle sourceAsset,
            CGameCtnBlockInfoClip &sourceClip)
            : sourceAsset_(sourceAsset), sourceClip_(&sourceClip) {}

    const BlockInfoCatalog *Catalog() override { return nullptr; }

    CGameCtnBlockInfo *BlockInfo(BlockInfoAssetHandle asset) override {
        return asset == sourceAsset_ ? sourceClip_.Get() : nullptr;
    }

    CSceneMobil *Mobil(
            BlockInfoAssetHandle,
            bool,
            u32) override {
        return nullptr;
    }

    std::optional<std::string> FirstGroundSurface(
            BlockInfoAssetHandle) override {
        return std::nullopt;
    }

    std::optional<CatalogCollectionDefinition> Collection(
            std::string_view) override {
        return std::nullopt;
    }

    std::optional<CatalogDecorationSizeDefinition> DecorationSize(
            const CGameCtnReplayMapInput &) override {
        return std::nullopt;
    }

    bool HasSurfaceReplacement(
            std::string_view,
            std::string_view,
            std::string_view) override {
        return false;
    }

private:
    BlockInfoAssetHandle sourceAsset_;
    CMwNodRef<CGameCtnBlockInfoClip> sourceClip_;
};

void AppendFloat(std::vector<std::uint8_t> *bytes, float value) {
    const std::size_t offset = bytes->size();
    bytes->resize(offset + sizeof(value));
    std::memcpy(bytes->data() + offset, &value, sizeof(value));
}

void AppendU32(std::vector<std::uint8_t> *bytes, std::uint32_t value) {
    bytes->push_back(static_cast<std::uint8_t>(value));
    bytes->push_back(static_cast<std::uint8_t>(value >> 8u));
    bytes->push_back(static_cast<std::uint8_t>(value >> 16u));
    bytes->push_back(static_cast<std::uint8_t>(value >> 24u));
}

void AppendU16(std::vector<std::uint8_t> *bytes, std::uint16_t value) {
    bytes->push_back(static_cast<std::uint8_t>(value));
    bytes->push_back(static_cast<std::uint8_t>(value >> 8u));
}

bool NearlyEqual(float lhs, float rhs) {
    return std::fabs(lhs - rhs) < 0.0001f;
}

bool TestArchiveSpriteRecordDecoding() {
    const auto bits = [](float value) {
        std::uint32_t result = 0u;
        std::memcpy(&result, &value, sizeof(result));
        return result;
    };
    const auto decode = [&](u32 serializedFlags,
                            u32 stride,
                            const std::vector<std::uint8_t> &bytes,
                            GxVertex *vertex,
                            StaticSolidArchiveSpriteDefinition *metadata,
                            u32 *installedStride) {
        StaticSolidArchiveLoadSession archive;
        if (!StaticSolidArchiveLoadSessionTestAccess::AddDecodedDescriptor(
                    archive, "sprite-record", bytes)) {
            return false;
        }
        CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition definition;
        definition.BeginGeometry(
                CGameCtnReplayStaticSolidArchiveNodeIdentity::
                        FromPayloadAndArchiveIndex(
                                StaticSolidArchiveId::FromIndex(0u), 1u),
                serializedFlags, 1u, {});
        definition.MarkSprite();
        definition.BindSpriteParameters(
                0xc1u, {0.0f, 1.0f, 0.0f}, {0.25f, -0.5f});
        definition.BindSpriteAtlasGrid(4u, 8u);
        definition.BindVertexRecords(
                CGameCtnReplayStaticSolidArchivePayloadSlice::FromRecords(
                        0u, 1u, stride));
        StaticSolidDecodedPayloads payloads(archive);
        StaticSolidDecodedVisualGeometry geometry =
                StaticSolidDecodedVisualGeometry::FromArchiveDefinition(
                        definition, payloads);
        if (!geometry.CopyVerticesToGx(vertex)) {
            return false;
        }
        *metadata = geometry.SpriteDefinition();
        StaticSolidArchiveVisual visual;
        visual.ConfigureGeometry(std::move(geometry));
        *installedStride = visual.SpriteRecordStride();
        return visual.IsSprite() &&
               visual.SpriteDefinition().flags == metadata->flags &&
               visual.SpriteDefinition().atlasGridU == metadata->atlasGridU &&
               visual.SpriteDefinition().atlasGridV == metadata->atlasGridV;
    };

    constexpr std::uint32_t selectorOrRotation = 0x12345678u;
    std::vector<std::uint8_t> record24;
    for (float value : {1.0f, 2.0f, 3.0f, 12.0f}) {
        AppendFloat(&record24, value);
    }
    AppendU32(&record24, selectorOrRotation);
    AppendFloat(&record24, 0.75f);
    GxVertex vertex24{};
    StaticSolidArchiveSpriteDefinition metadata24;
    u32 installedStride24 = 0u;
    bool okay = Check(
            decode(0x3b0u, 24u, record24, &vertex24, &metadata24,
                   &installedStride24),
            "native 24-byte sprite record was rejected");
    okay &= Check(
            vertex24.position.x == 1.0f &&
                    vertex24.position.y == 2.0f &&
                    vertex24.position.z == 3.0f &&
                    vertex24.normal.x == 12.0f &&
                    bits(vertex24.normal.y) == selectorOrRotation &&
                    vertex24.normal.z == 0.75f &&
                    vertex24.color[0] == 1.0f &&
                    vertex24.color[1] == 1.0f &&
                    vertex24.color[2] == 1.0f &&
                    vertex24.color[3] == 1.0f && installedStride24 == 24u,
            "24-byte sprite aux fields or native white color were changed");
    okay &= Check(
            metadata24.flags == 0xc1u &&
                    metadata24.globalDirection.x == 0.0f &&
                    metadata24.globalDirection.y == 1.0f &&
                    metadata24.globalDirection.z == 0.0f &&
                    metadata24.pivotPoint.x == 0.25f &&
                    metadata24.pivotPoint.y == -0.5f &&
                    metadata24.atlasGridU == 4u &&
                    metadata24.atlasGridV == 8u,
            "sprite metadata did not survive geometry installation");

    std::vector<std::uint8_t> record28 = record24;
    AppendU32(&record28, 0x80402010u);
    GxVertex vertex28{};
    StaticSolidArchiveSpriteDefinition metadata28;
    u32 installedStride28 = 0u;
    okay &= Check(
            decode(0x3f0u, 28u, record28, &vertex28, &metadata28,
                   &installedStride28),
            "native 28-byte sprite record was rejected");
    const float byteScale = 1.0f / 255.0f;
    okay &= Check(
            bits(vertex28.normal.y) == selectorOrRotation &&
                    vertex28.color[0] == static_cast<float>(64.0 * byteScale) &&
                    vertex28.color[1] == static_cast<float>(32.0 * byteScale) &&
                    vertex28.color[2] == static_cast<float>(16.0 * byteScale) &&
                    vertex28.color[3] == static_cast<float>(128.0 * byteScale) &&
                    installedStride28 == 28u,
            "28-byte sprite selector or packed BGRA color was changed");

    GxVertex rejected{};
    StaticSolidArchiveSpriteDefinition ignored;
    u32 ignoredStride = 0u;
    okay &= Check(
            !decode(0x3f0u, 24u, record24, &rejected, &ignored,
                    &ignoredStride) &&
                    !decode(0x3b0u, 28u, record28, &rejected, &ignored,
                            &ignoredStride),
            "unproven sprite serialized-layout pair was accepted");
    return okay;
}

bool TestArchiveSpriteParametersAndAtlasGrid() {
    const auto makeState = []() {
        StaticSolidArchiveVisualState state;
        state.StartGeometry(
                CGameCtnReplayStaticSolidVisualGeometryDefinition::
                        FromArchiveHeader(
                                StaticSolidArchiveId::Invalid(), 1u,
                                0x3f0u, 1u, {}));
        return state;
    };
    const auto parse = [](const std::vector<std::uint8_t> &bytes,
                          std::size_t byteCount,
                          u32 chunkId,
                          StaticSolidArchiveVisualState *state) {
        struct UnusedNodeRefs
                : CGameCtnReplayStaticSolidArchiveNodeRefReader {
            int ReadNodeRef(ArchiveNodeReference *) override {
                return 0;
            }
        } nodeRefs;
        CGameCtnReplayStaticSolidArchiveCMwIdState cmwIds;
        StaticSolidArchivePayload payload{};
        payload.payloadUncompressedSize = static_cast<u32>(byteCount);
        CGameCtnReplayStaticSolidArchiveByteStream stream;
        if (!stream.OpenDecodedPayload(
                    &payload, bytes.data(), static_cast<u32>(byteCount))) {
            return false;
        }
        CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
        context.byteStream = &stream;
        context.cmwIdState = &cmwIds;
        context.nodeRefs = &nodeRefs;
        context.visualProviderState = state;
        return CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                       context, TMNF_CLASS_CPlugVisualSprite, chunkId) != 0;
    };

    std::vector<std::uint8_t> parameters;
    AppendU32(&parameters, 0xc1u);
    for (float value : {0.25f, 0.5f, -0.75f, 2.0f, -3.0f}) {
        AppendFloat(&parameters, value);
    }
    bool okay = true;
    for (std::size_t byteCount = 0u; byteCount < parameters.size();
         ++byteCount) {
        StaticSolidArchiveVisualState state = makeState();
        okay &= Check(
                !parse(parameters, byteCount,
                       ArchiveChunkIdValue(
                               CPlugVisualSpriteArchiveChunkId::SpriteParameters),
                       &state) &&
                        state.ActiveGeometry()
                                .ArchiveDefinition()
                                .SpriteDefinition()
                                .flags == 0u,
                "truncated sprite parameters were partially retained");
    }
    StaticSolidArchiveVisualState state = makeState();
    okay &= Check(
            parse(parameters, parameters.size(),
                  ArchiveChunkIdValue(
                          CPlugVisualSpriteArchiveChunkId::SpriteParameters),
                  &state),
            "complete sprite parameters were rejected");
    const auto &decodedParameters =
            state.ActiveGeometry().ArchiveDefinition().SpriteDefinition();
    okay &= Check(
            decodedParameters.flags == 0xc1u &&
                    decodedParameters.globalDirection.x == 0.25f &&
                    decodedParameters.globalDirection.y == 0.5f &&
                    decodedParameters.globalDirection.z == -0.75f &&
                    decodedParameters.pivotPoint.x == 2.0f &&
                    decodedParameters.pivotPoint.y == -3.0f,
            "sprite parameter fields were reordered or discarded");

    std::vector<std::uint8_t> atlasGrid;
    AppendU16(&atlasGrid, 0u);
    AppendU16(&atlasGrid, 4u);
    for (std::size_t byteCount = 0u; byteCount < atlasGrid.size();
         ++byteCount) {
        StaticSolidArchiveVisualState truncatedState = makeState();
        okay &= Check(
                !parse(atlasGrid, byteCount,
                       ArchiveChunkIdValue(
                               CPlugVisualSpriteArchiveChunkId::AtlasGrid),
                       &truncatedState) &&
                        truncatedState.ActiveGeometry()
                                        .ArchiveDefinition()
                                        .SpriteDefinition()
                                        .atlasGridU == 1u &&
                        truncatedState.ActiveGeometry()
                                        .ArchiveDefinition()
                                        .SpriteDefinition()
                                        .atlasGridV == 1u,
                "truncated sprite atlas grid was partially retained");
    }
    okay &= Check(
            parse(atlasGrid, atlasGrid.size(),
                  ArchiveChunkIdValue(CPlugVisualSpriteArchiveChunkId::AtlasGrid),
                  &state),
            "complete sprite atlas grid was rejected");
    const auto &decodedGrid =
            state.ActiveGeometry().ArchiveDefinition().SpriteDefinition();
    okay &= Check(decodedGrid.atlasGridU == 1u &&
                          decodedGrid.atlasGridV == 4u,
                  "sprite atlas grid did not apply native <=1 clamp");
    return okay;
}

bool TestArchiveVisualSplitCount() {
    struct UnusedNodeRefs : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        int ReadNodeRef(ArchiveNodeReference *) override { return 0; }
    } nodeRefs;
    std::vector<std::uint8_t> bytes;
    AppendU32(&bytes, 2u);
    for (u32 value : {0x12345678u, 0x87654321u,
                      0xbf800000u, 0x40000000u, 0x80000000u,
                      0x40400000u, 0x40800000u, 0x40a00000u,
                      7u, 11u, 0x3f800000u, 0xc0000000u, 0u,
                      0x40c00000u, 0x40e00000u, 0x41000000u}) {
        AppendU32(&bytes, value);
    }
    for (std::size_t size = 0u; size <= bytes.size(); ++size) {
        StaticSolidArchiveVisualState state;
        state.StartGeometry(CGameCtnReplayStaticSolidVisualGeometryDefinition::
                FromArchiveHeader(StaticSolidArchiveId::FromIndex(0u), 1u, 0u, 0u, {}));
        CGameCtnReplayStaticSolidArchiveCMwIdState ids;
        StaticSolidArchivePayload payload{};
        payload.payloadUncompressedSize = static_cast<u32>(size);
        CGameCtnReplayStaticSolidArchiveByteStream stream;
        if (!stream.OpenDecodedPayload(&payload, bytes.data(), static_cast<u32>(size)))
            continue;
        CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
        context.byteStream = &stream;
        context.cmwIdState = &ids;
        context.nodeRefs = &nodeRefs;
        context.visualProviderState = &state;
        const bool parsed = CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                context, TMNF_CLASS_CPlugVisualIndexedTriangles,
                ArchiveChunkIdValue(CPlugVisualArchiveChunkId::Record32Array)) != 0;
        const bool complete = size == bytes.size();
        if (!Check(parsed == complete && state.ActiveGeometry().ArchiveDefinition().SplitCount() ==
                    (complete ? 2u : 0u), "visual split count was lost or published from a truncated chunk"))
            return false;
        if (complete) {
            StaticSolidArchiveLoadSession archive;
            if (!StaticSolidArchiveLoadSessionTestAccess::AddDecodedDescriptor(
                        archive, "visual-splits", bytes)) return false;
            StaticSolidDecodedPayloads payloads(archive);
            StaticSolidArchiveVisual visual;
            visual.ConfigureGeometry(StaticSolidDecodedVisualGeometry::FromArchiveDefinition(
                    state.ActiveGeometry().ArchiveDefinition(), payloads));
            if (!Check(visual.SplitCount() == 2u, "visual split count did not reach the loaded visual"))
                return false;
            const auto &splits = visual.Splits();
            if (!Check(splits.size() == 2u &&
                       splits[0].indexStart == 0x12345678u &&
                       splits[0].vertexStart == 0x87654321u &&
                       splits[0].bounds.center.x == -1.0f &&
                       splits[0].bounds.center.y == 2.0f &&
                       std::signbit(splits[0].bounds.center.z) &&
                       splits[0].bounds.halfExtents.x == 3.0f &&
                       splits[0].bounds.halfExtents.y == 4.0f &&
                       splits[0].bounds.halfExtents.z == 5.0f &&
                       splits[1].indexStart == 7u && splits[1].vertexStart == 11u &&
                       splits[1].bounds.center.x == 1.0f &&
                       splits[1].bounds.center.y == -2.0f &&
                       !std::signbit(splits[1].bounds.center.z) &&
                       splits[1].bounds.halfExtents.x == 6.0f &&
                       splits[1].bounds.halfExtents.y == 7.0f &&
                       splits[1].bounds.halfExtents.z == 8.0f,
                       "visual split endpoints/bounds were reordered, narrowed or normalized")) return false;
            auto clone = visual.CloneVisual();
            if (!Check(visual.NativeFaceCullDisabled() && clone->NativeFaceCullDisabled() &&
                       clone->NativeSplitCount() == 2u && clone->NativeSplits().size() == 2u &&
                       std::memcmp(clone->NativeSplits().data(), splits.data(),
                                   2u * sizeof(CPlugVisual::SSplit)) == 0,
                       "archive duplication lost split records or absent face-cull provenance")) return false;
            clone->SetNativeSplits(0u, {});
            if (!Check(visual.SplitCount() == 2u && visual.Splits().size() == 2u,
                       "changing a clone's split metadata mutated the archive visual")) return false;
        }
    }
    return true;
}

bool TestCollectionPrelightArchiveRange() {
    constexpr std::array<float, 2> defaults{0.0f, 1.0f};
    CGameCtnReplayCollectionZoneSources sources;
    bool okay = Check(sources.ShadowMode() == 0u &&
                              sources.ShadowReceiverMode() == 0u &&
                              sources.PrelightMode() == 0u &&
                              sources.PrelightRange() == defaults &&
                              CatalogCollectionDefinition{}.shadowMode == 0u &&
                              CatalogCollectionDefinition{}.shadowReceiverMode == 0u &&
                              CatalogCollectionDefinition{}.prelightMode == 0u &&
                              CatalogCollectionDefinition{}.prelightRange == defaults,
                      "collection prelight defaults differ from native construction");
    std::vector<std::uint8_t> bytes;
    AppendU32(&bytes, CMwNodArchiveFacadeSentinel);
    okay &= Check(ReplayCollectionWaterChunkTestAccess::Parse(
                          sources, bytes, bytes.size()) &&
                          sources.PrelightRange() == defaults,
                  "collection without a prelight chunk lost default endpoints");
    struct ChunkFixture {
        u32 chunk;
        u32 prelightMode;
    };
    for (const ChunkFixture fixture : {
                 ChunkFixture{0x03033015u, 1u},
                 ChunkFixture{0x03033016u, 1u},
                 ChunkFixture{0x0303301bu, 7u},
                 ChunkFixture{0x03033024u, 0xf0000003u}}) {
        for (const std::array<float, 2> range : {
                     std::array<float, 2>{0.15f, 0.85f},
                     std::array<float, 2>{1.25f, -0.25f}}) {
            bytes.clear();
            AppendU32(&bytes, fixture.chunk);
            AppendU32(&bytes, 2u);
            if (fixture.chunk == 0x03033015u) {
                AppendU32(&bytes, 1u);
                AppendFloat(&bytes, 42.5f);
            } else {
                AppendU32(&bytes, fixture.chunk == 0x03033024u ? 7u : 1u);
                AppendU32(&bytes, 1u);
                AppendFloat(&bytes, 42.5f);
            }
            AppendU32(&bytes, fixture.prelightMode);
            AppendFloat(&bytes, range[0]);
            AppendFloat(&bytes, range[1]);
            AppendU32(&bytes, CMwNodArchiveFacadeSentinel);
            sources.Clear();
            okay &= Check(ReplayCollectionWaterChunkTestAccess::Parse(
                                  sources, bytes, bytes.size()) &&
                                  sources.PrelightRange() == range &&
                                  sources.ShadowMode() == 2u &&
                                  sources.ShadowReceiverMode() ==
                                          (fixture.chunk == 0x03033015u ? 0u :
                                           fixture.chunk == 0x03033024u ? 7u : 1u) &&
                                  sources.PrelightMode() == fixture.prelightMode,
                          "collection prelight archive fields were lost, normalized, or confused");
            CGameCtnReplayCollectionZoneSources copy;
            okay &= Check(copy.CopyFrom(sources) && copy.ShadowMode() == 2u &&
                                  copy.ShadowReceiverMode() == sources.ShadowReceiverMode() &&
                                  copy.PrelightMode() == fixture.prelightMode &&
                                  copy.PrelightRange() == range,
                          "collection source copy discarded prelight values");
            copy.Clear();
            okay &= Check(copy.ShadowMode() == 0u &&
                                  copy.ShadowReceiverMode() == 0u &&
                                  copy.PrelightMode() == 0u &&
                                  copy.PrelightRange() == defaults,
                          "cleared collection retained shadow/prelight values");
            for (std::size_t size = 0u; size < bytes.size(); ++size) {
                CGameCtnReplayCollectionZoneSources truncated;
                okay &= Check(!ReplayCollectionWaterChunkTestAccess::Parse(
                                      truncated, bytes, size) &&
                                      truncated.ShadowMode() == 0u &&
                                      truncated.ShadowReceiverMode() == 0u &&
                                      truncated.PrelightMode() == 0u &&
                                      truncated.PrelightRange() == defaults,
                              "truncated prelight archive committed partial fields");
            }
        }
    }
    for (const ChunkFixture invalid : {
                 ChunkFixture{0x03033015u, 2u},
                 ChunkFixture{0x03033016u, 2u}}) {
        bytes.clear();
        AppendU32(&bytes, invalid.chunk);
        AppendU32(&bytes, 2u);
        bytes.resize(bytes.size() +
                             (invalid.chunk == 0x03033015u ? 8u : 12u),
                     0u);
        AppendU32(&bytes, invalid.prelightMode);
        AppendFloat(&bytes, 0.15f);
        AppendFloat(&bytes, 0.85f);
        AppendU32(&bytes, CMwNodArchiveFacadeSentinel);
        CGameCtnReplayCollectionZoneSources invalidSources;
        okay &= Check(!ReplayCollectionWaterChunkTestAccess::Parse(
                              invalidSources, bytes, bytes.size()),
                      "collection accepted an out-of-domain prelight mode");
    }
    return okay;
}

bool TestCollectionPrelightSceneTransport() {
    constexpr std::array<float, 2> defaults{0.0f, 1.0f};
    const ReplayMapScene emptyMap;
    bool okay = Check(emptyMap.CollectionPrelightMode() == 0u &&
                              emptyMap.CollectionShadowReceiverMode() == 0u &&
                              emptyMap.CollectionPrelightRange() == defaults &&
                              CGameCtnChallenge{}.CollectionPrelightMode() == 0u &&
                              CGameCtnChallenge{}.CollectionShadowReceiverMode() == 0u &&
                              CGameCtnChallenge{}.CollectionPrelightRange() == defaults &&
                              forevervalidator::experimental::PhysicsSandboxRenderScene{}
                                              .collectionPrelightMode == 0u &&
                              forevervalidator::experimental::PhysicsSandboxRenderScene{}
                                              .collectionShadowReceiverMode == 0u &&
                              forevervalidator::experimental::PhysicsSandboxRenderScene{}
                                              .collectionPrelightRange == defaults,
                      "unconfigured scene prelight values are not native defaults");
    ReplaySimulationSession emptySession(
            forevervalidator::SimulationBackend::Reference);
    okay &= Check(emptySession.InstallStaticScene({}) &&
                          emptySession.StaticRenderScene()->collectionPrelightMode == 0u &&
                          emptySession.StaticRenderScene()->collectionShadowReceiverMode == 0u &&
                          emptySession.StaticRenderScene()->collectionPrelightRange == defaults,
                  "static scene without challenge lost native shadow/prelight defaults");
    for (const std::array<float, 2> range : {
                 std::array<float, 2>{0.15f, 0.85f},
                 std::array<float, 2>{1.25f, -0.25f}}) {
        auto challenge = std::make_unique<CGameCtnChallenge>();
        challenge->SetCollectionPrelightMode(3u);
        challenge->SetCollectionShadowReceiverMode(0xf0000002u);
        challenge->SetCollectionPrelightRange(range);
        CGameCtnChallengeConstruction construction;
        construction.SetChallenge(std::move(challenge));
        construction.SetPreparedBlockPlacements({});
        ReplaySimulationSession session(
                forevervalidator::SimulationBackend::Reference);
        if (!Check(session.PreloadChallenge(construction) &&
                           session.InstallStaticScene({}),
                   "prelight transport fixture could not install its challenge")) {
            return false;
        }
        const auto scene = session.StaticRenderScene();
        okay &= Check(scene && scene->collectionPrelightMode == 3u &&
                              scene->collectionShadowReceiverMode == 0xf0000002u &&
                              scene->collectionPrelightRange == range,
                      "challenge prelight values were lost or normalized in render scene");
    }
    return okay;
}

bool TestDirectionalShadowFarPointTransport() {
    using NodeGraph = CGameCtnReplayStaticSolidArchiveNodeGraph;
    const auto sceneLight = ArchiveNodeReference::FromIndex(1u);
    const auto directional = ArchiveNodeReference::FromIndex(2u);
    NodeGraph graph;
    if (!graph.EnsureNodeCapacity(2u)) return false;
    graph.MarkInlineNode(sceneLight, TMNF_CLASS_CSceneLight);
    graph.MarkInlineNode(directional, TMNF_CLASS_GxLightDirectional);
    NodeGraph::CHmsLightArchiveDefinition light;
    light.kind = 1u;
    light.gxLight = directional;
    if (!graph.RememberCHmsLight(sceneLight, light)) return false;
    const auto *defaults = graph.GxLightDirectionalForSceneLight(sceneLight);
    bool okay = Check(defaults != nullptr && !defaults->shadowFarPointEnabled &&
                              defaults->shadowFarPoint == std::array<float, 3>{},
                      "directional shadow far-point defaults changed");
    for (const u32 chunk : {0x04007001u, 0x04007002u}) {
        for (const u32 enabled : {0u, 1u, 0xffffffffu}) {
            std::vector<std::uint8_t> bytes;
            AppendU32(&bytes, enabled);
            for (float value : {1.25f, -32.0f, 17.5f}) AppendFloat(&bytes, value);
            if (chunk == 0x04007002u) bytes.resize(24u, 0u);
            const auto decode = [&](std::size_t size) {
                StaticSolidArchivePayload payload{};
                payload.payloadUncompressedSize = size;
                CGameCtnReplayStaticSolidArchiveByteStream stream;
                stream.OpenDecodedPayload(&payload, bytes.data(), size);
                CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
                context.byteStream = &stream;
                context.archiveNodeGraph = &graph;
                context.currentArchiveNode = directional;
                return CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                        context, TMNF_CLASS_GxLightDirectional, chunk) &&
                        stream.Offset() == size;
            };
            okay &= Check(decode(bytes.size()), "directional far-point chunk did not decode");
            const auto *decoded = graph.GxLightDirectionalForSceneLight(sceneLight);
            okay &= Check(decoded != nullptr && decoded->shadowFarPointEnabled == (enabled != 0u) &&
                                  decoded->shadowFarPoint == std::array<float, 3>{1.25f, -32.0f, 17.5f},
                          "directional far-point chunk lost native fields");
            okay &= Check(!decode(bytes.size() - 1u), "truncated directional chunk was accepted");
        }
    }
    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        explicit NodeReader(CGameCtnReplayStaticSolidArchiveByteStream &value) : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *out) override {
            u32 value = 0u;
            if (!stream.ReadU32(&value)) return 0;
            if (out != nullptr) *out = ArchiveNodeReference::FromIndex(value);
            return 1;
        }
    };
    std::vector<std::uint8_t> bytes;
    for (u32 value : {0u, 1u, sceneLight.Index(), 1u, 0u}) AppendU32(&bytes, value);
    bytes.resize(bytes.size() + 48u, 0u);
    StaticSolidArchivePayload payload{};
    payload.payloadUncompressedSize = bytes.size();
    CGameCtnReplayStaticSolidArchiveByteStream stream;
    stream.OpenDecodedPayload(&payload, bytes.data(), bytes.size());
    NodeReader refs(stream);
    CGameCtnReplayArchiveStaticModelCollection archiveModels;
    CSceneArchivePayloadContext context{};
    context.archiveNodeGraph = &graph;
    context.archiveModels = &archiveModels;
    context.nodeRefs = &refs;
    CSceneObjectBufferArchivePayload buffer(context);
    okay &= Check(buffer.Read(&stream, 0, 1) && archiveModels.DirectionalLight().has_value() &&
                          archiveModels.DirectionalLight()->shadowFarPointEnabled,
                  "attached directional light was not published");
    if (!archiveModels.DirectionalLight()) return false;
    const auto published = *archiveModels.DirectionalLight();
    archiveModels.SetDirectionalLight({});
    stream.OpenDecodedPayload(&payload, bytes.data(), bytes.size());
    okay &= Check(buffer.Read(&stream, 0, 1) && archiveModels.DirectionalLight() &&
                          !archiveModels.DirectionalLight()->shadowFarPointEnabled,
                  "later directional light replaced an attached disabled far point");
    archiveModels.SetDirectionalLight(published);
    StaticSolidArchiveLoadSession archive;
    const auto mark = archive.MarkDecodedArchiveTail(&archiveModels);
    archiveModels.SetDirectionalLight({});
    okay &= Check(archive.RestoreDecodedArchiveTail(mark, &archiveModels) &&
                          archiveModels.DirectionalLight()->shadowFarPoint == published.shadowFarPoint,
                  "archive rollback lost directional-light ownership");
    StaticSceneModelCollection models;
    models.SetDirectionalLight(published);
    ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
    okay &= Check(session.InstallStaticScene(std::move(models)) && session.StaticRenderScene() &&
                          session.StaticRenderScene()->directionalLight &&
                          session.StaticRenderScene()->directionalLight->shadowFarPointEnabled &&
                          session.StaticRenderScene()->directionalLight->shadowFarPoint == published.shadowFarPoint,
                  "render scene lost authored directional far-point metadata");
    archiveModels.Free();
    okay &= Check(!archiveModels.DirectionalLight(), "archive reset retained directional light");
    graph.MarkInlineNode(directional, TMNF_CLASS_GxLightDirectional);
    defaults = graph.GxLightDirectionalForSceneLight(sceneLight);
    okay &= Check(defaults && !defaults->shadowFarPointEnabled,
                  "reused inline node retained a directional far point");
    okay &= Check(graph.RememberGxLightDirectional(directional, published) &&
                          graph.MarkExternalNode(directional, 1u, 0u, "light.gbx") &&
                          !graph.FindNode(directional)->GxLightDirectional(),
                  "reused external node retained a directional far point");
    return okay;
}

bool TestActiveDecorationAmbientTransport() {
    using NodeGraph = CGameCtnReplayStaticSolidArchiveNodeGraph;
    const auto sceneLightA = ArchiveNodeReference::FromIndex(1u);
    const auto sceneLightB = ArchiveNodeReference::FromIndex(2u);
    const auto ambientA = ArchiveNodeReference::FromIndex(10u);
    const auto ambientB = ArchiveNodeReference::FromIndex(11u);
    NodeGraph graph;
    if (!Check(graph.EnsureNodeCapacity(11u),
               "ambient graph fixture allocation failed")) {
        return false;
    }
    graph.MarkInlineNode(sceneLightA, TMNF_CLASS_CSceneLight);
    graph.MarkInlineNode(sceneLightB, TMNF_CLASS_CSceneLight);
    graph.MarkInlineNode(ambientA, TMNF_CLASS_GxLightAmbient);
    graph.MarkInlineNode(ambientB, TMNF_CLASS_GxLightAmbient);

    NodeGraph::CHmsLightArchiveDefinition lightA;
    lightA.gxLight = ambientA;
    NodeGraph::CHmsLightArchiveDefinition lightB;
    lightB.gxLight = ambientB;
    if (!Check(graph.RememberCHmsLight(sceneLightA, lightA) &&
                       graph.RememberCHmsLight(sceneLightB, lightB),
               "typed CHmsLight fixture could not be installed")) {
        return false;
    }
    const auto *defaults = graph.GxLightAmbientForSceneLight(sceneLightA);
    bool okay = Check(defaults != nullptr && defaults->heightMin == 0.0f &&
                              defaults->heightMax == 500.0f &&
                              defaults->intensityRgb ==
                                      std::array<float, 3>{1.0f, 1.0f, 1.0f},
                      "GxLightAmbient constructor state was not preserved");

    std::vector<std::uint8_t> lightStateBytes;
    AppendFloat(&lightStateBytes, 0.25f);
    AppendFloat(&lightStateBytes, 0.5f);
    AppendFloat(&lightStateBytes, 0.75f);
    AppendU32(&lightStateBytes, 0x40u);
    AppendFloat(&lightStateBytes, 2.0f);
    lightStateBytes.resize(lightStateBytes.size() + 32u, 0u);
    StaticSolidArchivePayload lightStatePayload{};
    lightStatePayload.payloadUncompressedSize = lightStateBytes.size();
    CGameCtnReplayStaticSolidArchiveByteStream lightStateStream;
    lightStateStream.OpenDecodedPayload(
            &lightStatePayload, lightStateBytes.data(), lightStateBytes.size());
    CGameCtnReplayStaticSolidArchiveChunkDispatchContext lightStateContext{};
    lightStateContext.byteStream = &lightStateStream;
    lightStateContext.archiveNodeGraph = &graph;
    lightStateContext.currentArchiveNode = ambientB;
    okay &= Check(
            CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                    lightStateContext, TMNF_CLASS_GxLightAmbient,
                    ArchiveChunkIdValue(GxLightArchiveChunkId::FullLightState)) &&
                    lightStateStream.Offset() == lightStateBytes.size(),
            "GxLight full state intensity RGB did not decode");

    std::vector<std::uint8_t> boundsBytes;
    AppendFloat(&boundsBytes, -125.0f);
    AppendFloat(&boundsBytes, 875.0f);
    StaticSolidArchivePayload boundsPayload{};
    boundsPayload.payloadUncompressedSize = boundsBytes.size();
    CGameCtnReplayStaticSolidArchiveByteStream boundsStream;
    boundsStream.OpenDecodedPayload(
            &boundsPayload, boundsBytes.data(), boundsBytes.size());
    CGameCtnReplayStaticSolidArchiveChunkDispatchContext boundsContext{};
    boundsContext.byteStream = &boundsStream;
    boundsContext.archiveNodeGraph = &graph;
    boundsContext.currentArchiveNode = ambientB;
    okay &= Check(
            CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                    boundsContext, TMNF_CLASS_GxLightAmbient,
                    TMNF_CLASS_GxLightAmbient) &&
                    boundsStream.Offset() == boundsBytes.size(),
            "GxLightAmbient custom bounds did not decode as typed fields");

    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        explicit NodeReader(CGameCtnReplayStaticSolidArchiveByteStream &value)
                : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *out) override {
            u32 value = 0u;
            if (!stream.ReadU32(&value)) return 0;
            if (out != nullptr) *out = ArchiveNodeReference::FromIndex(value);
            return 1;
        }
    };

    std::vector<std::uint8_t> lightBytes;
    AppendU32(&lightBytes, 1u);
    AppendU32(&lightBytes, ambientB.Index());
    AppendU32(&lightBytes, 20u);
    AppendU32(&lightBytes, 21u);
    StaticSolidArchivePayload lightPayload{};
    lightPayload.payloadUncompressedSize = lightBytes.size();
    CGameCtnReplayStaticSolidArchiveByteStream lightStream;
    lightStream.OpenDecodedPayload(
            &lightPayload, lightBytes.data(), lightBytes.size());
    NodeReader lightRefs(lightStream);
    CGameCtnReplayStaticSolidArchiveChunkDispatchContext lightContext{};
    lightContext.byteStream = &lightStream;
    lightContext.archiveNodeGraph = &graph;
    lightContext.currentArchiveNode = sceneLightB;
    lightContext.nodeRefs = &lightRefs;
    okay &= Check(
            CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                    lightContext, TMNF_CLASS_CHmsLight,
                    ArchiveChunkIdValue(CHmsLightArchiveChunkId::Gradient)) &&
                    lightStream.Offset() == lightBytes.size(),
            "CHmsLight ambient cube/gradient references were not retained");
    const NodeGraph::CHmsLightArchiveDefinition *decodedLight = nullptr;
    const auto *custom = graph.GxLightAmbientForSceneLight(
            sceneLightB, &decodedLight);
    okay &= Check(custom != nullptr && custom->heightMin == -125.0f &&
                          custom->heightMax == 875.0f &&
                          custom->intensityRgb ==
                                  std::array<float, 3>{0.5f, 1.0f, 1.5f} &&
                          decodedLight != nullptr &&
                          decodedLight->cubeBitmap.Index() == 20u &&
                          decodedLight->gradientBitmap.Index() == 21u,
                  "typed ambient graph lost bounds or bitmap ownership");

    std::vector<std::uint8_t> attachmentBytes;
    AppendU32(&attachmentBytes, 0u);
    AppendU32(&attachmentBytes, 2u);
    AppendU32(&attachmentBytes, sceneLightA.Index());
    AppendU32(&attachmentBytes, sceneLightB.Index());
    AppendU32(&attachmentBytes, 2u);
    for (const u32 sectorRef : {sceneLightB.Index(), sceneLightA.Index()}) {
        AppendU32(&attachmentBytes, sectorRef);
        attachmentBytes.resize(attachmentBytes.size() + 48u, 0u);
    }
    StaticSolidArchivePayload attachmentPayload{};
    attachmentPayload.payloadUncompressedSize = attachmentBytes.size();
    CGameCtnReplayStaticSolidArchiveByteStream attachmentStream;
    attachmentStream.OpenDecodedPayload(
            &attachmentPayload, attachmentBytes.data(), attachmentBytes.size());
    NodeReader attachmentRefs(attachmentStream);
    CGameCtnReplayArchiveStaticModelCollection archiveModels;
    CSceneArchivePayloadContext sceneContext{};
    sceneContext.archiveNodeGraph = &graph;
    sceneContext.archiveModels = &archiveModels;
    sceneContext.nodeRefs = &attachmentRefs;
    CSceneObjectBufferArchivePayload objectBuffer(sceneContext);
    okay &= Check(objectBuffer.Read(&attachmentStream, 0, 1) &&
                          attachmentStream.Offset() == attachmentBytes.size() &&
                          archiveModels.Ambient().has_value() &&
                          archiveModels.Ambient()->heightMin == -125.0f &&
                          archiveModels.Ambient()->heightMax == 875.0f &&
                          archiveModels.Ambient()->intensityRgb ==
                                  std::array<float, 3>{0.5f, 1.0f, 1.5f},
                  "last attached ambient did not win independently of sector refs");

    StaticSceneAmbient published = *archiveModels.Ambient();
    published.cubeBitmapPath = "Media\\Cube.Texture.Gbx";
    published.cubeImagePath = "Media\\Cube.dds";
    published.gradientBitmapPath = "Media\\Gradient.Texture.Gbx";
    published.gradientImagePath = "Media\\Gradient.tga";
    StaticSceneModelCollection models;
    models.SetAmbient(published);
    ReplaySimulationSession session(
            forevervalidator::SimulationBackend::Reference);
    okay &= Check(session.InstallStaticScene(std::move(models)) &&
                          session.StaticRenderScene()->ambient.has_value() &&
                          session.StaticRenderScene()->ambient->heightMin == -125.0f &&
                          session.StaticRenderScene()->ambient->heightMax == 875.0f &&
                          session.StaticRenderScene()->ambient->intensityRgb ==
                                  published.intensityRgb &&
                          session.StaticRenderScene()->ambient->cubeBitmapPath ==
                                  published.cubeBitmapPath &&
                          session.StaticRenderScene()->ambient->cubeImagePath ==
                                  published.cubeImagePath &&
                          session.StaticRenderScene()->ambient->gradientBitmapPath ==
                                  published.gradientBitmapPath &&
                          session.StaticRenderScene()->ambient->gradientImagePath ==
                                  published.gradientImagePath,
                  "active decoration ambient metadata was not published intact");

    StaticSolidArchiveLoadSession archive;
    archiveModels.SetAmbient(published);
    const StaticSolidArchiveRollback mark =
            archive.MarkDecodedArchiveTail(&archiveModels);
    StaticSceneAmbient replacement;
    replacement.heightMin = 42.0f;
    archiveModels.SetAmbient(replacement);
    okay &= Check(archive.RestoreDecodedArchiveTail(mark, &archiveModels) &&
                          archiveModels.Ambient().has_value() &&
                          archiveModels.Ambient()->heightMin == -125.0f,
                  "archive rollback did not restore ambient ownership");
    return okay;
}

bool TestGameSkinImageAliases() {
    std::vector<std::uint8_t> gbx{
            'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
    const auto string = [&](const std::string &value) {
        AppendU32(&gbx, static_cast<std::uint32_t>(value.size()));
        gbx.insert(gbx.end(), value.begin(), value.end());
    };
    AppendU32(&gbx, TMNF_CLASS_CGameSkin);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 3u);
    AppendU32(&gbx, 2u);
    AppendU32(&gbx, 0u);
    for (const char *folder : {"Techno2", "Media", "Texture", "Image"}) {
        AppendU32(&gbx, 1u);
        string(folder);
    }
    AppendU32(&gbx, 0u);
    for (std::uint32_t node = 1u; node <= 2u; ++node) {
        AppendU32(&gbx, 0u);
        string(node == 1u ? "GrassFresnel.tga" : "CloudFunctions");
        AppendU32(&gbx, node);
        AppendU32(&gbx, node == 1u ? 1u : 0u);
        AppendU32(&gbx, 4u);
    }
    AppendU32(&gbx, 0x03031003u);
    string("");
    string("");
    AppendU32(&gbx, 0x03031004u);
    const auto versionOffset = gbx.size();
    gbx.push_back(4u);
    string("");
    string("");
    string("");
    gbx.push_back(4u);
    for (std::uint32_t rule = 0u; rule < 4u; ++rule) {
        const std::uint32_t node = (rule & 1u) + 1u;
        const std::uint32_t audience = rule == 0u
                ? TMNF_CLASS_CPlugFileImg
                : rule == 1u ? TMNF_CLASS_CPlugMaterial
                             : TMNF_CLASS_CFuncShaderLayerUV;
        AppendU32(&gbx, audience);
        string(rule == 0u ? "Grass"
                          : rule < 2u ? "NotAnImage" : "Clouds");
        AppendU32(&gbx, 1u);
        AppendU32(&gbx, node);
        AppendU32(&gbx, 0u);
    }
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 0xfacade01u);
    std::vector<GameSkinImageRemap> aliases;
    bool okay = Check(DecodeGameSkinImageRemaps(gbx.data(), gbx.size(), &aliases) &&
                              aliases.size() == 1u &&
                              aliases[0].sourcePath ==
                                      "Techno2\\Media\\Texture\\Image\\GrassFresnel.tga" &&
                              aliases[0].replacementPrefix == "Grass",
                      "GameSkin image alias was lost or mixed with material remaps");
    std::vector<GameSkinRemapRule> functionRemaps;
    okay &= Check(
            DecodeGameSkinRemaps(
                    gbx.data(), gbx.size(),
                    TMNF_CLASS_CFuncShaderLayerUV,
                    "Rally\\Media\\Moods\\Day\\", &functionRemaps) &&
                    functionRemaps.size() == 2u &&
                    functionRemaps[0].audienceClassId ==
                            TMNF_CLASS_CFuncShaderLayerUV &&
                    functionRemaps[0].sourceKind ==
                            GameSkinRemapSourceKind::Fid &&
                    functionRemaps[0].sourcePath ==
                            "Techno2\\Media\\Texture\\Image\\GrassFresnel.tga" &&
                    functionRemaps[0].replacementFolder ==
                            "Rally\\Media\\Moods\\Day\\" &&
                    functionRemaps[0].replacementPrefix == "Clouds" &&
                    functionRemaps[1].sourceKind ==
                            GameSkinRemapSourceKind::FidsFolder &&
                    functionRemaps[1].sourcePath ==
                            "Techno2\\Media\\Texture\\Image\\CloudFunctions" &&
                    functionRemaps[1].replacementFolder ==
                            "Rally\\Media\\Moods\\Day\\" &&
                    functionRemaps[1].replacementPrefix == "Clouds",
            "GameSkin function remaps lost audience, FID kind, or path semantics");
    okay &= Check(!DecodeGameSkinImageRemaps(gbx.data(), gbx.size() - 20u, &aliases) &&
                           aliases.size() == 1u,
                   "truncated GameSkin remaps were accepted or replaced valid aliases");
    okay &= Check(
            !DecodeGameSkinRemaps(
                    gbx.data(), gbx.size() - 20u,
                    TMNF_CLASS_CFuncShaderLayerUV,
                    "ReplacementMustNotWin", &functionRemaps) &&
                    functionRemaps.size() == 2u &&
                    functionRemaps[0].replacementFolder ==
                            "Rally\\Media\\Moods\\Day\\",
            "failed generic GameSkin decode replaced the last valid rules");

    CPlugFilePack destinationPack;
    destinationPack.files = {
            {0xffffffffu,
             "Rally\\Media\\Moods\\Day\\Clouds.FuncShader.Gbx",
             0u, 0u, 0u, TMNF_CLASS_CFuncShaders},
            {0xffffffffu,
             "RALLY\\Media\\Moods\\Day\\Clouds.FuncShader.Gbx",
             0u, 0u, 0u, TMNF_CLASS_CFuncShaderLayerUV},
            {0xffffffffu,
             "Rally\\Media\\Moods\\Day\\Functions\\Sub\\Wind.FuncShader.Gbx",
             0u, 0u, 0u, TMNF_CLASS_CFuncShaderLayerUV},
    };
    const std::vector<GameSkinRemapRule> resolutionRules{
            {TMNF_CLASS_CFuncShaderLayerUV,
             GameSkinRemapSourceKind::FidsFolder,
             "TECHNO\\Func\\", "Rally\\Media\\Moods\\Day\\",
             "Functions"},
            {TMNF_CLASS_CFuncShaderLayerUV,
             GameSkinRemapSourceKind::Fid,
             "Techno\\\\Func\\FuncShader\\DefaultClouds.FuncShader.Gbx",
             "rally\\media\\moods\\day\\", "Clouds"},
    };
    const auto exactFunction = ResolveGameSkinRemapPath(
            destinationPack,
            "techno\\func\\FuncShader\\DEFAULTCLOUDS.FuncShader.Gbx",
            resolutionRules);
    okay &= Check(
            exactFunction && *exactFunction ==
                    "RALLY\\Media\\Moods\\Day\\Clouds.FuncShader.Gbx",
            "GameSkin exact FID precedence, basename lookup, or class filtering changed");
    const auto folderFunction = ResolveGameSkinRemapPath(
            destinationPack,
            "Techno\\Func\\Sub\\Wind.FuncShader.Gbx",
            resolutionRules);
    okay &= Check(
            folderFunction && *folderFunction ==
                    "Rally\\Media\\Moods\\Day\\Functions\\Sub\\Wind.FuncShader.Gbx",
            "GameSkin folder remap did not preserve the relative complete-extension stem");
    std::vector<GameSkinRemapRule> emptyPrefixRules{
            {TMNF_CLASS_CFuncShaderLayerUV,
             GameSkinRemapSourceKind::Fid,
             "Techno\\Func\\FuncShader\\DefaultClouds.FuncShader.Gbx",
             "Rally\\Media\\Moods\\Day\\", ""},
            resolutionRules[1],
    };
    okay &= Check(
            ResolveGameSkinRemapPath(
                    destinationPack,
                    "Techno\\Func\\FuncShader\\DefaultClouds.FuncShader.Gbx",
                    emptyPrefixRules) == exactFunction &&
            !ResolveGameSkinRemapPath(
                    destinationPack,
                    "Techno/Func/FuncShader/DefaultClouds.FuncShader.Gbx",
                    resolutionRules) &&
            !ResolveGameSkinRemapPath(
                    destinationPack,
                    "Techno\\Functions\\Sub\\Wind.FuncShader.Gbx",
                    resolutionRules),
            "GameSkin resolver changed empty-prefix or native backslash-boundary semantics");
    gbx[versionOffset] = 5u;
    okay &= Check(!DecodeGameSkinImageRemaps(gbx.data(), gbx.size(), &aliases),
                   "unknown GameSkin version was accepted");
    destinationPack.files = {
            {0xffffffffu, "Stadium\\Media\\Moods\\Night\\Light2Sided.tga", 0u, 0u, 0u, TMNF_CLASS_CFuncShaders},
            {0xffffffffu, "Stadium\\Media\\Moods\\Night\\Light2Sided.TGA", 0u, 0u, 0u, TMNF_CLASS_CPlugFileTga},
            {0xffffffffu, "Stadium\\Media\\Moods\\Night\\Ambient.dds", 0u, 0u, 0u, TMNF_CLASS_CPlugFileDds},
    };
    const std::vector<GameSkinRemapRule> imageRules{
            {TMNF_CLASS_CPlugFileImg, GameSkinRemapSourceKind::Fid,
             "Techno2\\Media\\Texture\\Image\\LightDblSidedSunny.tga", "Stadium\\Media\\Moods\\Night\\", "Light2Sided"},
            {TMNF_CLASS_CPlugFileImg, GameSkinRemapSourceKind::Fid,
             "Techno\\Media\\Texture\\Image\\DefaultAmbientCube.dds", "Stadium\\Media\\Moods\\Night\\", "Ambient"},
    };
    for (unsigned i = 0; i < imageRules.size(); ++i) {
        const auto selected = ResolveGameSkinRemapPath(destinationPack, imageRules[i].sourcePath, imageRules);
        okay &= Check(selected && *selected == destinationPack.files[i + 1u].name,
                "GameSkin image audience lost the native DDS/TGA class ancestry");
    }
    return okay;
}

bool TestCollectorSkinImageBindings() {
    const auto archive = [](std::uint8_t version, bool single) {
        std::vector<std::uint8_t> skin{version};
        const auto string = [&](const std::string &value) {
            AppendU32(&skin, static_cast<std::uint32_t>(value.size()));
            skin.insert(skin.end(), value.begin(), value.end());
        };
        string("Environment\\Paint\\");
        if (version != 0u) {
            string("");
            string("");
        }
        skin.push_back(single ? 1u : 3u);
        for (std::uint32_t index = 0u; index < (single ? 1u : 3u); ++index) {
            AppendU32(&skin, index == 1u ? TMNF_CLASS_CPlugMaterial
                                         : TMNF_CLASS_CPlugFileImg);
            string(index == 0u ? "Image" : "Normal");
            string(index == 0u ? "Environment\\Media\\Image\\Fabric.dds"
                               : "Environment\\Media\\Image\\Other.dds");
            if (version >= 2u) AppendU32(&skin, index == 2u ? 1u : 0u);
        }
        if (version >= 4u) string("");
        std::vector<std::uint8_t> gbx{
                'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
        AppendU32(&gbx, TMNF_CLASS_CGameCtnBlockInfo);
        AppendU32(&gbx, static_cast<std::uint32_t>(12u + skin.size()));
        AppendU32(&gbx, 1u);
        AppendU32(&gbx, TMNF_CLASS_CGameSkin);
        AppendU32(&gbx, static_cast<std::uint32_t>(skin.size()) | 0x80000000u);
        gbx.insert(gbx.end(), skin.begin(), skin.end());
        return gbx;
    };
    bool okay = true;
    for (std::uint8_t version = 0u; version <= 4u; ++version) {
        const auto gbx = archive(version, true);
        std::vector<GameSkinImageRemap> remaps;
        okay &= Check(DecodeCollectorSkinImageRemaps(
                              gbx.data(), gbx.size(), &remaps) &&
                              remaps.size() == 1u &&
                              remaps[0].sourcePath ==
                                      "Environment\\Media\\Image\\Fabric.dds" &&
                              remaps[0].replacementPrefix == "*Image",
                      "collector GameSkin header or single-image prefix was lost");
        for (std::size_t size = 0u; size < gbx.size(); ++size) {
            okay &= Check(!DecodeCollectorSkinImageRemaps(
                                  gbx.data(), size, &remaps) && remaps.size() == 1u,
                          "truncated collector skin replaced valid bindings");
        }
    }
    auto gbx = archive(4u, false);
    std::vector<GameSkinImageRemap> remaps;
    okay &= Check(DecodeCollectorSkinImageRemaps(gbx.data(), gbx.size(), &remaps) &&
                          remaps.size() == 1u &&
                          remaps[0].replacementPrefix == "Image",
                  "collector image binding mixed material/alternate-pack remaps");
    gbx[29u] = 5u;
    okay &= Check(!DecodeCollectorSkinImageRemaps(gbx.data(), gbx.size(), &remaps) &&
                          remaps.size() == 1u,
                  "unknown collector skin version was accepted");
    gbx.resize(17u);
    for (std::size_t index = 13u; index < 17u; ++index) gbx[index] = 0u;
    okay &= Check(DecodeCollectorSkinImageRemaps(gbx.data(), gbx.size(), &remaps) &&
                          remaps.empty(),
                  "unskinned collector did not keep an empty binding set");
    return okay;
}

bool TestDecorationMoodDirectionalLighting() {
    std::vector<std::uint8_t> body;
    const auto bodyString = [&](const std::string &value) {
        AppendU32(&body, static_cast<std::uint32_t>(value.size()));
        body.insert(body.end(), value.begin(), value.end());
    };
    AppendU32(&body, 0x0303a000u);
    AppendFloat(&body, 50.0f);
    AppendFloat(&body, 0.0f);
    AppendFloat(&body, 0.0f);
    AppendU32(&body, 36000000u);
    AppendU32(&body, 79200000u);
    AppendU32(&body, 0x0303a001u);
    AppendFloat(&body, 0.75f);
    AppendU32(&body, 1u);
    bodyString("Rally\\Media\\Moods\\Day\\");
    AppendU32(&body, 0xfacade01u);
    std::vector<std::uint8_t> gbx{
            'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
    const auto gbxString = [&](const std::string &value) {
        AppendU32(&gbx, static_cast<std::uint32_t>(value.size()));
        gbx.insert(gbx.end(), value.begin(), value.end());
    };
    AppendU32(&gbx, 0x0303a000u);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 2u);
    AppendU32(&gbx, 1u);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 0u);
    gbxString("RallyDay.GameSkin.Gbx");
    AppendU32(&gbx, 1u);
    AppendU32(&gbx, 1u);
    AppendU32(&gbx, 0xffffffffu);
    gbx.insert(gbx.end(), body.begin(), body.end());

    DecorationMoodLighting sunset;
    bool okay = Check(
            DecodeDecorationMoodLightingGbx(
                    gbx.data(), gbx.size(), &sunset) &&
                    NearlyEqual(sunset.solarInclinationDegrees, 50.0f) &&
                    NearlyEqual(sunset.remappedTime, 0.75f),
            "decoration mood lighting GBX did not decode");
    DecorationMoodSkinRemap skinRemap;
    okay &= Check(
            DecodeDecorationMoodSkinRemapGbx(
                    gbx.data(), gbx.size(), &skinRemap) &&
                    skinRemap.skinReference.IsValid() &&
                    skinRemap.skinReference.Index() == 1u &&
                    skinRemap.replacementFolder ==
                            "Rally\\Media\\Moods\\Day\\",
            "decoration mood lost its exact GameSkin ref or replacement folder");
    okay &= Check(
            !DecodeDecorationMoodSkinRemapGbx(
                    gbx.data(), gbx.size() - 5u, &skinRemap) &&
                    skinRemap.skinReference.Index() == 1u &&
                    skinRemap.replacementFolder ==
                            "Rally\\Media\\Moods\\Day\\",
            "truncated mood skin binding replaced the last valid result");
    DecorationMoodDirectionalState state;
    okay &= Check(
            ComputeDecorationMoodDirectionalState(sunset, &state),
            "decoration mood directional state was rejected");
    okay &= Check(
            NearlyEqual(state.direction[0], 0.9914449f) &&
                    NearlyEqual(state.direction[1], 0.08390055f) &&
                    NearlyEqual(state.direction[2], -0.09998878f) &&
                    NearlyEqual(state.imageSampleU, 0.75f),
            "Stadium sunset did not reproduce the native directional state");
    okay &= Check(
            DecorationMoodDirectionalLightCastsShadows(
                    {0.8f, 0.6f, 0.4f}, {0.0f, 0.0f, 0.0f}) &&
                    !DecorationMoodDirectionalLightCastsShadows(
                            {0.0f, 0.0f, 0.0f}, {0.2f, 0.3f, 0.4f}) &&
                    !DecorationMoodDirectionalLightCastsShadows(
                            {0.5f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f}) &&
                    !DecorationMoodDirectionalLightCastsShadows(
                            {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}) &&
                    DecorationMoodDirectionalLightCastsShadows(
                            {0.5f, 0.5f, 0.5f}, {0.75f, 0.0f, 0.0f}),
            "weather shadow generator did not follow the dominant light and moon tie rule");
    return okay;
}

bool TestDecorationWeatherFog() {
    std::vector<std::uint8_t> body;
    AppendU32(&body, 0x0503400eu);
    for (float value : {0.0f, 0.0f, 0.0f, 0.0f, 4000.0f, 1.0f}) {
        AppendFloat(&body, value);
    }
    AppendU32(&body, 0x0fu);
    for (float value : {0.7764706f, 0.8031373f, 0.8156863f,
                        100.0f, 4000.0f, 1.0f}) {
        AppendFloat(&body, value);
    }
    AppendU32(&body, 0x0fu);
    std::vector<std::uint8_t> gbx{
            'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
    AppendU32(&gbx, 0x08053000u);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 1u);
    AppendU32(&gbx, 0u);
    gbx.insert(gbx.end(), body.begin(), body.end());

    DecorationWeatherFogCycle cycle;
    DecorationWeatherFog sunset;
    bool okay = Check(
            DecodeDecorationWeatherFogGbx(
                    gbx.data(), gbx.size(), &cycle) &&
            ComputeDecorationWeatherFog(cycle, 0.75f, &sunset),
            "weather fog GBX did not decode");
    okay &= Check(
            NearlyEqual(sunset.color[0], 0.7764706f) &&
                    NearlyEqual(sunset.color[1], 0.8031373f) &&
                    NearlyEqual(sunset.color[2], 0.8156863f) &&
                    NearlyEqual(sunset.start, 100.0f) &&
                    NearlyEqual(sunset.end, 4000.0f) &&
                    NearlyEqual(sunset.density, 1.0f) &&
                    sunset.flags == 0x0fu,
            "Sunset did not select the native day weather fog endpoint");
    DecorationWeatherFog dawn;
    okay &= Check(
            ComputeDecorationWeatherFog(cycle, 0.375f, &dawn) &&
                    NearlyEqual(dawn.color[0], 0.3882353f) &&
                    NearlyEqual(dawn.start, 50.0f),
            "weather fog transition did not reproduce the native blend");
    return okay;
}

bool TestWaterDisplayConfigDecoding() {
    using Bytes = std::vector<std::uint8_t>;
    const auto chunk = [](Bytes &target, std::uint32_t id, const Bytes &payload) {
        AppendU32(&target, id);
        AppendU32(&target, 0x534b4950u);
        AppendU32(&target, static_cast<std::uint32_t>(payload.size()));
        target.insert(target.end(), payload.begin(), payload.end());
    };
    const auto words = [](std::initializer_list<std::uint32_t> values) {
        Bytes bytes;
        for (auto value : values) AppendU32(&bytes, value);
        return bytes;
    };
    for (std::uint32_t geometry : {0u, 1u, 2u}) {
        for (std::uint32_t stadium : {0u, 1u, 2u}) {
            for (std::uint32_t reflection : {0u, 1u}) {
                Bytes display = words({0u});
                chunk(display, 0x0b013001u, words({1280, 960, 0, 0, 0, 0, 0, 0}));
                chunk(display, 0x0b013009u, words({geometry, 0, 1, 0}));
                chunk(display, 0x0b013010u, words({0x3f800000u}));
                chunk(display, 0x0b01301du, words({0}));
                chunk(display, 0x0b013019u, words({0}));
                chunk(display, 0x0b01301bu, words({0}));
                chunk(display, 0x0b01301eu, words({reflection}));
                chunk(display, 0x0b013021u, words({stadium}));
                chunk(display, 0x0b013022u, words({0, 0, 0, 3, 3, 3, 0}));
                AppendU32(&display, 0xfacade01u);
                Bytes body;
                const auto advertisingMode = geometry * 2u + reflection;
                chunk(body, 0x0b00502bu, words({advertisingMode, stadium, 0u}));
                chunk(body, 0x0b005020u, display);
                chunk(body, 0x0b005034u, words({0, 0, 0, 0, 0, 0, 0}));
                AppendU32(&body, 0xfacade01u);
                Bytes compressed(body.size() + body.size() / 16u + 67u);
                std::size_t size = compressed.size();
                Lzo1xDictionary dictionary;
                dictionary.Reset();
                if (!Check(lzo1x_1_compress(body.data(), body.size(),
                            compressed.data(), &size, dictionary) == LZO_E_OK,
                           "water config fixture compression failed")) return false;
                compressed.resize(size);
                Bytes gbx{'G', 'B', 'X', 6, 0, 'B', 'U', 'C', 'R'};
                for (auto value : {0x0b005000u, 0u, 1u, 0u,
                                   static_cast<std::uint32_t>(body.size()),
                                   static_cast<std::uint32_t>(size)})
                    AppendU32(&gbx, value);
                gbx.insert(gbx.end(), compressed.begin(), compressed.end());
                forevervalidator::config::SystemConfigDisplay decoded;
                std::string error;
                const bool okay = forevervalidator::config::DecodeSystemConfigDisplayGbx(
                        gbx.data(), gbx.size(), &decoded, &error);
                if (stadium == 2u) {
                    if (!Check(!okay, "invalid stadium water bool accepted")) return false;
                } else if (!Check(okay && decoded.advertisingMode == advertisingMode &&
                                      decoded.advertisingDisabled == (stadium != 0u) &&
                                      decoded.AdvertisingEnabled() ==
                                              (advertisingMode == 2u ||
                                               (advertisingMode == 1u && stadium == 0u)) &&
                                      decoded.waterGeometry == (geometry != 0u) &&
                                      decoded.stadiumWaterGeometry == (stadium != 0u) &&
                                      decoded.treeAlwaysHighQuality == (reflection != 0u) &&
                                      decoded.WaterGeometryEnabled(true) ==
                                              (geometry != 0u && stadium != 0u),
                                  "native water settings decoded from wrong fields")) {
                    std::cerr << error << '\n';
                    return false;
                }
            }
        }
    }
    return true;
}

bool TestCompressedFrustumLightDecoding() {
    std::vector<std::uint8_t> body;
    AppendU32(&body, 0x0901d002u);
    AppendU32(&body, 1u);
    AppendU32(&body, 0x0400a000u);
    AppendU32(&body, 0x04001009u);
    for (float value : {1.0f, 1.0f, 1.0f}) AppendFloat(&body, value);
    AppendU32(&body, 0x49u);
    for (float value : {0.75f, 0.5f, 1.0f, 1.0f, 1.0f, 0.125f,
                        1.0f, 1.0f, 1.0f}) {
        AppendFloat(&body, value);
    }
    AppendU32(&body, 0x04003004u);
    AppendFloat(&body, 5.0f);
    AppendFloat(&body, 0.0f);
    AppendU32(&body, 0x04002006u);
    AppendU32(&body, 0x128u);
    for (float value : {2.0f, 2.0f, 2.0f, 8.0f, 3.5f, 10.0f,
                        0.25f, 0.1f, 0.2f, 0.3f}) {
        AppendFloat(&body, value);
    }
    AppendU32(&body, 0x0400a006u);
    AppendU32(&body, 1u);
    for (float value : {0.0f, 0.0f, 0.125f, 2.0f, 3.0f, 0.625f}) {
        AppendFloat(&body, value);
    }
    AppendU32(&body, 0x0000d890u);
    AppendU32(&body, 0xfacade01u);
    for (unsigned index = 0u; index < 3u; ++index)
        AppendU32(&body, 0xffffffffu);
    AppendU32(&body, 0x0cu);
    AppendU32(&body, 0xfacade01u);

    std::vector<std::uint8_t> compressed(
            body.size() + body.size() / 16u + 64u + 3u);
    std::size_t compressedSize = compressed.size();
    Lzo1xDictionary dictionary;
    dictionary.Reset();
    if (!Check(lzo1x_1_compress(
                       body.data(), body.size(), compressed.data(),
                       &compressedSize, dictionary) == LZO_E_OK,
               "synthetic light body compression failed")) {
        return false;
    }
    compressed.resize(compressedSize);

    std::vector<std::uint8_t> gbx{
            'G', 'B', 'X', 6u, 0u, 'B', 'U', 'C', 'R'};
    AppendU32(&gbx, 0x0901d000u);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, 2u);
    AppendU32(&gbx, 0u);
    AppendU32(&gbx, static_cast<std::uint32_t>(body.size()));
    AppendU32(&gbx, static_cast<std::uint32_t>(compressed.size()));
    gbx.insert(gbx.end(), compressed.begin(), compressed.end());

    CPlugLightDefinition light;
    bool okay = Check(
            DecodeStaticSolidLightGbx(
                    gbx.data(), gbx.size(), "VehicleShadow.Light.Gbx",
                    "VehicleShadow.Light.Gbx", &light),
            "compressed frustum light GBX did not decode");
    okay &= Check(
            light.type == CPlugLightType::Frustum &&
                    light.plugFlags == 0x0cu &&
                    light.frustumOrthographic &&
                    NearlyEqual(light.intensity, 0.75f) &&
                    NearlyEqual(light.diffuseMultiplier, 0.5f) &&
                    NearlyEqual(light.shadowIntensity, 1.0f) &&
                    NearlyEqual(light.shadowColor.x, 1.0f) &&
                    NearlyEqual(light.shadowColor.y, 1.0f) &&
                    NearlyEqual(light.shadowColor.z, 1.0f) &&
                    NearlyEqual(light.flareIntensity, 0.125f) &&
                    NearlyEqual(light.imageRadius, 3.5f) &&
                    light.attenuationFlags == 0x128u &&
                    NearlyEqual(light.attenuationLinear, 10.0f) &&
                    NearlyEqual(light.attenuationQuadratic, 0.25f) &&
                    NearlyEqual(light.ambientColor.x, 0.1f) &&
                    NearlyEqual(light.ambientColor.y, 0.2f) &&
                    NearlyEqual(light.ambientColor.z, 0.3f) &&
                    NearlyEqual(light.frustumCenter.z, 0.125f) &&
                    NearlyEqual(light.frustumHalfExtents.x, 2.0f) &&
                    NearlyEqual(light.frustumHalfExtents.y, 3.0f) &&
                    NearlyEqual(light.frustumHalfExtents.z, 0.625f) &&
                    light.frustumFlags == 0x0000d890u,
            "compressed frustum light geometry was not preserved");
    const auto uncompressed = [](const std::vector<std::uint8_t> &payload) {
        std::vector<std::uint8_t> result{
                'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
        // One external resource at index 3; inline indices 1 and 2 are free.
        for (auto value : {0x0901d000u, 0u, 5u, 1u, 0u, 0u,
                           4u, 7u, 3u, 1u}) AppendU32(&result, value);
        result.insert(result.end(), payload.begin(), payload.end());
        return result;
    };
    for (std::uint32_t version : {0u, 1u, 2u}) {
        for (std::uint32_t node : {1u, 2u}) {
            for (std::uint32_t flags : {0u, 1u, 2u, 3u, 8u, 9u, 12u,
                                        0x0901d002u, 0xfacade01u}) {
                std::vector<std::uint8_t> payload;
                AppendU32(&payload, 0x0901d000u + version);
                AppendU32(&payload, node);
                payload.insert(payload.end(), body.begin() + 8u,
                               body.end() - 20u);
                // External, null and already-read references have no body.
                AppendU32(&payload, 3u);
                AppendU32(&payload, 0xffffffffu);
                AppendU32(&payload, node);
                if (version != 0u) AppendU32(&payload, flags);
                AppendU32(&payload, 0xfacade01u);
                const auto archive = uncompressed(payload);
                CPlugLightDefinition decoded;
                const auto expected = version == 0u ? 1u
                        : version == 1u ? flags & ~2u : flags;
                okay &= Check(DecodeStaticSolidLightGbx(archive.data(),
                                      archive.size(), nullptr, nullptr, &decoded) &&
                                      decoded.plugFlags == expected,
                              "light flags confused node IDs, payload words or legacy flags");
            }
        }
    }
    // Missing references, flags or sentinels must not silently invent a
    // NightOnly value from a nearby chunk or the embedded node index.
    for (std::size_t size = 0u; size < body.size(); ++size) {
        const auto archive = uncompressed({body.begin(), body.begin() + size});
        CPlugLightDefinition decoded;
        okay &= Check(!DecodeStaticSolidLightGbx(archive.data(), archive.size(),
                                               nullptr, nullptr, &decoded),
                      "truncated light archive was accepted");
    }
    for (bool shared : {false, true}) {
        std::vector<std::uint8_t> archive{
                'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
        for (auto value : {0x0901d000u, 0u, 4u, 2u, 0u, 0u})
            AppendU32(&archive, value);
        std::uint32_t node = 2u;
        // Deliberately misleading names and reversed external-table order.
        for (const std::string name : {"Advertisement.Texture.gbx", "Projector.Texture.gbx"}) {
            AppendU32(&archive, 0u);
            AppendU32(&archive, static_cast<std::uint32_t>(name.size()));
            archive.insert(archive.end(), name.begin(), name.end());
            AppendU32(&archive, node++);
            AppendU32(&archive, 1u);
            AppendU32(&archive, 0u);
        }
        archive.insert(archive.end(), body.begin(), body.end() - 20u);
        for (auto value : {2u, 3u, shared ? 3u : 2u, 0x0cu, 0xfacade01u})
            AppendU32(&archive, value);
        CPlugLightDefinition decoded;
        okay &= Check(DecodeStaticSolidLightGbx(archive.data(), archive.size(),
                              "Light\\Example.Light.Gbx", nullptr, &decoded) &&
                              decoded.flareBitmapPath == "Light\\Projector.Texture.gbx" &&
                              decoded.projectorBitmapPath == (shared
                                      ? "Light\\Projector.Texture.gbx"
                                      : "Light\\Advertisement.Texture.gbx"),
                      "light bitmap roles were inferred from names instead of native node slots");
    }
    return okay;
}

bool TestUvDecoding() {
    std::vector<std::uint8_t> uv2Bytes;
    for (float value : {0.25f, 0.75f, -1.0f, 2.0f}) {
        AppendFloat(&uv2Bytes, value);
    }
    GxTexCoordSet uv2;
    bool okay = Check(
            DecodeStaticSolidTexCoordStream(
                    uv2Bytes.data(), 2u, 2u, 8u, &uv2),
            "2D UV stream was rejected");
    const GxTexCoord4 first = uv2.Coordinate4At(0u);
    const GxTexCoord4 second = uv2.Coordinate4At(1u);
    okay &= Check(
            uv2.Dimension() == GxTexCoordDimension::Two &&
                    uv2.Count() == 2u &&
                    NearlyEqual(first.u, 0.25f) &&
                    NearlyEqual(first.v, 0.75f) &&
                    NearlyEqual(second.u, -1.0f) &&
                    NearlyEqual(second.v, 2.0f),
            "2D UV values were not preserved");

    std::vector<std::uint8_t> uv3Bytes;
    for (float value : {-2.5f, 0.125f, 7.75f}) {
        AppendFloat(&uv3Bytes, value);
    }
    GxTexCoordSet uv3;
    okay &= Check(
            DecodeStaticSolidTexCoordStream(
                    uv3Bytes.data(), 1u, 3u, 12u, &uv3),
            "3D UV stream was rejected");
    const GxTexCoord4 threeDimensional = uv3.Coordinate4At(0u);
    okay &= Check(
            uv3.Dimension() == GxTexCoordDimension::Three &&
                    uv3.Count() == 1u &&
                    NearlyEqual(threeDimensional.u, -2.5f) &&
                    NearlyEqual(threeDimensional.v, 0.125f) &&
                    NearlyEqual(threeDimensional.w, 7.75f) &&
                    NearlyEqual(threeDimensional.q, 1.0f),
            "3D UV values were not preserved");

    std::vector<std::uint8_t> uv4Bytes;
    for (float value : {1.0f, 2.0f, 3.0f, 4.0f}) {
        AppendFloat(&uv4Bytes, value);
    }
    GxTexCoordSet uv4;
    okay &= Check(
            DecodeStaticSolidTexCoordStream(
                    uv4Bytes.data(), 1u, 4u, 16u, &uv4),
            "4D UV stream was rejected");
    const GxTexCoord4 expanded = uv4.Coordinate4At(0u);
    okay &= Check(
            uv4.Dimension() == GxTexCoordDimension::Four &&
                    NearlyEqual(expanded.u, 1.0f) &&
                    NearlyEqual(expanded.v, 2.0f) &&
                    NearlyEqual(expanded.w, 3.0f) &&
                    NearlyEqual(expanded.q, 4.0f),
            "4D UV values were not preserved");
    okay &= Check(
            !DecodeStaticSolidTexCoordStream(
                    uv2Bytes.data(), 2u, 2u, 12u, &uv2),
            "invalid UV stride was accepted");
    return okay;
}

bool TestTransformComposition() {
    GmIso4 parent;
    parent.SetIdentity();
    parent.SetTranslation({10.0f, 20.0f, 30.0f});
    GmIso4 local;
    local.SetIdentity();
    local.SetTranslation({1.0f, 2.0f, 3.0f});

    CPlugTree tree;
    tree.SetUseLocation(1);
    tree.SetLocation(local);
    GmIso4 world;
    tree.ComposeCollisionIso(parent, world);
    return Check(
            NearlyEqual(world.translation.x, 11.0f) &&
                    NearlyEqual(world.translation.y, 22.0f) &&
                    NearlyEqual(world.translation.z, 33.0f),
            "tree local transform was not composed with its parent");
}

bool TestProvenanceAndImmutableScene() {
    GmIso4 identity;
    identity.SetIdentity();
    StaticSceneModel model(
            StaticSolidPrototype{},
            identity,
            StaticScenePurpose::SubMobil);
    StaticSceneProvenance provenance;
    provenance.blockName = "StadiumRoadMain";
    provenance.collection = "Stadium";
    provenance.descriptorPath = "GameData/StadiumRoad.Block.Gbx";
    provenance.sceneObjectId = "mobil-3";
    provenance.placementIdentity = 42u;
    provenance.blockInstanceId = 7u;
    provenance.variant = 2u;
    provenance.componentIndex = 3u;
    provenance.authored = true;
    model.SetProvenance(provenance);

    StaticSceneModelCollection models;
    bool okay = Check(models.Add(std::move(model)),
                      "scene model could not be stored");
    const StaticSceneModel &stored = models.Models().front();
    okay &= Check(
            stored.Purpose() == StaticScenePurpose::SubMobil &&
                    stored.Provenance().blockName == "StadiumRoadMain" &&
                    stored.Provenance().placementIdentity == 42u &&
                    stored.Provenance().blockInstanceId == 7u &&
                    stored.Provenance().variant == 2u &&
                    stored.Provenance().componentIndex == 3u &&
                    stored.Provenance().authored,
            "authored provenance changed after scene-model storage");

    using Scene =
            forevervalidator::experimental::PhysicsSandboxRenderScene;
    using Handle =
            forevervalidator::experimental::
                    PhysicsSandboxRenderSceneHandle;
    static_assert(std::is_same_v<Handle, std::shared_ptr<const Scene>>);
    const Handle scene = std::make_shared<const Scene>();
    okay &= Check(scene->meshes.empty() && scene->instances.empty(),
                  "immutable render-scene handle was not readable");
    return okay;
}

bool TestGenericBackgroundLayerClassification() {
    using forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using forevervalidator::experimental::PhysicsSandboxRenderLayer;
    using forevervalidator::experimental::PhysicsSandboxRenderMesh;
    using forevervalidator::experimental::PhysicsSandboxRenderScene;
    using forevervalidator::experimental::PhysicsSandboxScenePurpose;

    const auto mesh = [](forevervalidator::Vector3 minimum,
                         forevervalidator::Vector3 maximum) {
        PhysicsSandboxRenderMesh result;
        result.boundsMin = minimum;
        result.boundsMax = maximum;
        return result;
    };
    PhysicsSandboxRenderScene scene;
    scene.materials.emplace_back();
    scene.materials.emplace_back();
    scene.materials.back().sourcePath =
            "Bay/Media/Material/BayWarpSeaGround.Material.Gbx";
    scene.materials.emplace_back();
    scene.materials.back().sourcePath =
            "Stadium/Media/Material/StadiumWarpSpotsGlow.Material.Gbx";
    scene.materials.emplace_back();
    scene.materials.back().sourcePath =
            "Bay\\Media\\Material\\BayWarpSea.Material.Gbx";
    scene.meshes.push_back(mesh(
            {-10.0f, 0.0f, -10.0f}, {10.0f, 10.0f, 10.0f}));
    scene.meshes.push_back(mesh(
            {-100.0f, -100.0f, -100.0f}, {100.0f, 0.0f, 100.0f}));
    scene.meshes.push_back(mesh(
            {-100.0f, 0.0f, -100.0f}, {100.0f, 100.0f, 100.0f}));
    scene.meshes.push_back(mesh(
            {-20.0f, -5.0f, -20.0f}, {20.0f, 20.0f, 20.0f}));

    PhysicsSandboxRenderInstance foreground;
    foreground.meshIndex = 0u;
    foreground.purpose = PhysicsSandboxScenePurpose::PlacedBlock;
    scene.instances.push_back(foreground);

    PhysicsSandboxRenderInstance lowerBackground;
    lowerBackground.meshIndex = 1u;
    lowerBackground.purpose = PhysicsSandboxScenePurpose::Environment;
    lowerBackground.provenance.descriptorPath = "Shared/Backdrop";
    scene.instances.push_back(lowerBackground);
    PhysicsSandboxRenderInstance upperBackground = lowerBackground;
    upperBackground.meshIndex = 2u;
    scene.instances.push_back(upperBackground);

    PhysicsSandboxRenderInstance nearbyEnvironment;
    nearbyEnvironment.meshIndex = 3u;
    nearbyEnvironment.purpose = PhysicsSandboxScenePurpose::Environment;
    nearbyEnvironment.provenance.descriptorPath = "Shared/Scenery";
    scene.instances.push_back(nearbyEnvironment);

    PhysicsSandboxRenderInstance warpEnvironment = nearbyEnvironment;
    warpEnvironment.materialIndex = 1u;
    scene.instances.push_back(warpEnvironment);
    PhysicsSandboxRenderInstance stadiumWarpEnvironment = nearbyEnvironment;
    stadiumWarpEnvironment.materialIndex = 2u;
    scene.instances.push_back(stadiumWarpEnvironment);
    warpEnvironment.materialIndex = 3u;
    scene.instances.push_back(warpEnvironment);
    PhysicsSandboxRenderInstance authoredBackground = nearbyEnvironment;
    authoredBackground.renderLayer = PhysicsSandboxRenderLayer::Background;
    authoredBackground.castsShadows = false;
    scene.instances.push_back(authoredBackground);

    ClassifyPhysicsSandboxRenderLayers(scene);
    bool okay = true;
    for (std::size_t index = 0u; index < 7u; ++index) {
        okay &= Check(scene.instances[index].renderLayer ==
                              PhysicsSandboxRenderLayer::World &&
                              scene.instances[index].castsShadows,
                      "material name or enclosing bounds changed the authored corpus category");
    }
    return Check(scene.instances[7].renderLayer ==
                         PhysicsSandboxRenderLayer::Background &&
                         !scene.instances[7].castsShadows,
                 "authored background category was lost") && okay;
}

bool TestVisibleIdArchiveRoundTrip() {
    HmsItemArchiveWords archived;
    archived.physics = 0x19880000u;
    archived.rendering = 0xfff00002u;
    archived.visibility = 0x1339u;
    const CHmsItem::Properties properties =
            DecodeHmsItemArchiveState(archived);
    const HmsItemArchiveWords encoded =
            EncodeHmsItemArchiveState(properties);
    return Check(
            properties.visibleId == archived.visibility &&
                    properties.lightEmitter &&
                    encoded.visibility == archived.visibility,
            "HMS item visible categories were not preserved");
}

bool TestLightFromMapMaterialRetention() {
    MaterialRenderLightFromMapDefinition lightFromMap;
    lightFromMap.minimumAtlasGrid = 2u;
    lightFromMap.maximumAtlasGrid = 16u;
    lightFromMap.objectYRange = {0.0f, 10.0f};
    lightFromMap.rgbRange = {0.0f, 1.0f};
    lightFromMap.ambientDiffuseRange = {-0.5f, 0.5f};
    lightFromMap.dynamicRange = {-0.12f, 0.724f};

    MaterialRenderBitmapDefinition bitmap;
    bitmap.samplerName = "LightFromMap";
    bitmap.renderClassId = TMNF_CLASS_CPlugBitmapRenderLightFromMap;
    bitmap.lightFromMap = lightFromMap;

    MaterialRenderDefinition definition;
    definition.SetShaderRenderDeviceWord(0u);
    definition.SetShaderVisibleId(0x1001u);
    definition.AppendBitmap(std::move(bitmap));

    CPlugMaterial material;
    material.SetReplayRenderDefinition(definition);
    const MaterialRenderDefinition &retained =
            material.ReplayRenderDefinition();
    if (!Check(retained.Bitmaps().size() == 1u,
               "LightFromMap bitmap erased its material definition")) {
        return false;
    }
    const auto &retainedLightFromMap = retained.Bitmaps()[0].lightFromMap;
    return Check(
            material.GetSupportedShader() != nullptr &&
                    retained.ShaderVisibleId() == 0x1001u &&
                    retained.Bitmaps()[0].renderClassId ==
                            TMNF_CLASS_CPlugBitmapRenderLightFromMap &&
                    retainedLightFromMap.has_value() &&
                    retainedLightFromMap->minimumAtlasGrid == 2u &&
                    retainedLightFromMap->maximumAtlasGrid == 16u &&
                    NearlyEqual(retainedLightFromMap->objectYRange[0], 0.0f) &&
                    NearlyEqual(retainedLightFromMap->objectYRange[1], 10.0f) &&
                    NearlyEqual(retainedLightFromMap->ambientDiffuseRange[0],
                                -0.5f) &&
                    NearlyEqual(retainedLightFromMap->dynamicRange[1], 0.724f),
            "LightFromMap factory or exact archive parameters were lost");
}

bool TestLightOccMaterialRetention() {
    MaterialRenderLightOccDefinition lightOcc;
    lightOcc.projectionExtent = 30.0f;
    lightOcc.underBlend = 0.3f;
    lightOcc.sourceBitmapPlainPath =
            "Clouds/Media/Texture/CloudsMask.Texture.gbx";

    MaterialRenderBitmapDefinition bitmap;
    bitmap.samplerName = "Occlusion";
    bitmap.renderClassId = TMNF_CLASS_CPlugBitmapRenderLightOcc;
    bitmap.lightOcc = lightOcc;

    MaterialRenderDefinition definition;
    definition.AppendBitmap(std::move(bitmap));
    CPlugMaterial material;
    material.SetReplayRenderDefinition(definition);

    const auto &retained = material.ReplayRenderDefinition().Bitmaps();
    return Check(
            retained.size() == 1u && retained[0].lightOcc.has_value() &&
                    retained[0].renderClassId ==
                            TMNF_CLASS_CPlugBitmapRenderLightOcc &&
                    NearlyEqual(retained[0].lightOcc->projectionExtent,
                                30.0f) &&
                    NearlyEqual(retained[0].lightOcc->underBlend, 0.3f) &&
                    retained[0].lightOcc->sourceBitmapPlainPath ==
                            "Clouds/Media/Texture/CloudsMask.Texture.gbx",
            "LightOcc factory or exact archive parameters were lost");
}

bool TestClipJunctionSourceResolution() {
    const BlockInfoAssetHandle sourceAsset =
            TestBlockInfoAssetRegistry::Handle(7u);
    CMwNodRef<CGameCtnBlockInfoClip> unresolved =
            MakeMwNod<CGameCtnBlockInfoClip>();
    CMwNodRef<CGameCtnBlockInfoClip> resolved =
            MakeMwNod<CGameCtnBlockInfoClip>();
    unresolved->SetSourceAsset(sourceAsset);
    resolved->SetSourceAsset(sourceAsset);
    resolved->ResetMobilVariants(CGameCtnBlockInfo::GroundMobilFamily, 1u);
    resolved->AddMobil(
            CGameCtnBlockInfo::GroundMobilFamily,
            0u,
            new CSceneMobil());

    CGameCtnBlockInfo owner;
    auto unit = std::make_unique<CGameCtnBlockUnitInfo>();
    unit->InitializeUnitFields({0u, 0u, 0u}, 0u, 0u, &owner);
    unit->SetJunction(ECardinalDir::West, unresolved.Get());
    CGameCtnBlockUnitInfo *installedUnit = unit.get();
    owner.AddBlockUnitInfo(true, std::move(unit));

    JunctionResolverRepository repository(sourceAsset, *resolved);
    ReplaySceneAssetResolver resolver;
    resolver.assets = &repository;
    resolver.ResolveJunctionSources(owner);

    CGameCtnBlockInfoClip *junction =
            installedUnit->JunctionAt(ECardinalDir::West);
    return Check(
            junction == resolved.Get() &&
                    junction->GetMobil(
                            CGameCtnBlockInfo::GroundMobilFamily,
                            0u,
                            0u) != nullptr,
            "deferred clip junction kept its empty placeholder");
}

bool TestControlArchiveFeedbackParents() {
    using ClassInfo = CGameCtnReplayStaticSolidArchiveClassInfo;
    return Check(
            ClassInfo::FeedbackClassId(TMNF_CLASS_CControlFrame) ==
                            TMNF_CLASS_CControlContainer &&
                    ClassInfo::FeedbackClassId(TMNF_CLASS_CControlEntry) ==
                            TMNF_CLASS_CControlBase &&
                    ClassInfo::FeedbackClassId(TMNF_CLASS_CControlLabel) ==
                            TMNF_CLASS_CControlBase &&
                    ClassInfo::FeedbackClassId(TMNF_CLASS_CControlQuad) ==
                            TMNF_CLASS_CControlBase &&
                    ClassInfo::FeedbackClassId(TMNF_CLASS_CControlStyle) ==
                            TMNF_CLASS_CPlug &&
                    ClassInfo::FeedbackClassId(
                            TMNF_CLASS_CControlStyleSheet) ==
                            TMNF_CLASS_CPlug &&
                    ClassInfo::FeedbackClassId(TMNF_CLASS_CFuncEnum) ==
                            TMNF_CLASS_CFunc &&
                    ClassInfo::FeedbackClassId(TMNF_CLASS_CPlugFontBitmap) ==
                            TMNF_CLASS_CPlugFont,
            "control archive feedback parents diverged from CMwNod::Archive");
}

bool TestSceneFxArchiveFeedback() {
    using ClassInfo = CGameCtnReplayStaticSolidArchiveClassInfo;
    return Check(
            ClassInfo::FeedbackClassId(TMNF_CLASS_CSceneFxNod) ==
                            TMNF_CLASS_CMwNod &&
                    ClassInfo::IsKnownNodeClass(TMNF_CLASS_CSceneFxNod) &&
                    ClassInfo::ChunkInfo(TMNF_CLASS_CSceneFxNod,
                                         0x0a03a000u) == 3u &&
                    ClassInfo::ChunkInfo(TMNF_CLASS_CSceneFxNod,
                                         0x0a03a001u) == 3u &&
                    ClassInfo::ChunkInfo(TMNF_CLASS_CSceneFxNod,
                                         0x0a03a002u) == 0u,
            "SceneFx graph feedback parent or native chunk flags changed");
}

bool TestSceneFxArchiveChunkTraversal() {
    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        std::vector<u32> values;

        explicit NodeReader(
                CGameCtnReplayStaticSolidArchiveByteStream &value)
                : stream(value) {}

        int ReadNodeRef(ArchiveNodeReference *out) override {
            u32 value = 0u;
            if (!stream.ReadU32(&value)) return 0;
            values.push_back(value);
            if (out != nullptr) {
                *out = ArchiveNodeReference::FromIndex(value);
            }
            return 1;
        }
    };
    const auto parse = [](const std::vector<std::uint8_t> &bytes,
                          std::size_t byteCount, u32 chunkId,
                          std::vector<u32> *refs, std::size_t *offset) {
        StaticSolidArchivePayload payload{};
        payload.payloadUncompressedSize = static_cast<u32>(byteCount);
        CGameCtnReplayStaticSolidArchiveByteStream stream;
        if (!stream.OpenDecodedPayload(
                    &payload, bytes.data(), static_cast<u32>(byteCount))) {
            return false;
        }
        NodeReader nodeRefs(stream);
        CGameCtnReplayStaticSolidArchiveCMwIdState cmwIds;
        CGameCtnReplayStaticSolidArchiveNodeGraph graph;
        CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
        context.byteStream = &stream;
        context.cmwIdState = &cmwIds;
        context.archiveNodeGraph = &graph;
        context.nodeRefs = &nodeRefs;
        const bool decoded =
                CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                        context, TMNF_CLASS_CSceneFxNod, chunkId) != 0;
        if (refs != nullptr) *refs = nodeRefs.values;
        if (offset != nullptr) *offset = stream.Offset();
        return decoded;
    };

    std::vector<std::uint8_t> effect;
    AppendU32(&effect, 0x12345678u);
    std::vector<u32> refs;
    std::size_t offset = 0u;
    bool okay = Check(
            parse(effect, effect.size(), 0x0a03a000u, &refs, &offset) &&
                    refs == std::vector<u32>({0x12345678u}) &&
                    offset == effect.size(),
            "CSceneFxNod effect chunk did not traverse its node reference");
    for (std::size_t size = 0u; size < effect.size(); ++size) {
        okay &= Check(!parse(effect, size, 0x0a03a000u, nullptr, nullptr),
                      "truncated CSceneFxNod effect reference was accepted");
    }

    std::vector<std::uint8_t> inputs;
    AppendU32(&inputs, 0x89abcdefu);  // native deprecated/reserved word
    AppendU32(&inputs, 3u);
    AppendU32(&inputs, 17u);
    AppendU32(&inputs, 5u);
    AppendU32(&inputs, 29u);
    AppendU32(&inputs, 2u);  // selected input
    okay &= Check(
            parse(inputs, inputs.size(), 0x0a03a001u, &refs, &offset) &&
                    refs == std::vector<u32>({17u, 5u, 29u}) &&
                    offset == inputs.size(),
            "CSceneFxNod input chunk changed reserved-word, reference-order, "
            "or selected-input traversal");
    for (std::size_t size = 0u; size < inputs.size(); ++size) {
        okay &= Check(!parse(inputs, size, 0x0a03a001u, nullptr, nullptr),
                      "truncated CSceneFxNod input buffer was accepted");
    }

    std::vector<std::uint8_t> excessive;
    AppendU32(&excessive, 10u);
    AppendU32(&excessive, 0x100001u);
    okay &= Check(
            !parse(excessive, excessive.size(), 0x0a03a001u, &refs,
                   &offset) &&
                    refs.empty() && offset == excessive.size(),
            "CSceneFxNod accepted an excessive input-reference count");
    return okay;
}

bool TestControlArchiveModelRetention() {
    StaticSolidArchiveControlModel model;
    const StaticSolidArchiveControlNodeKey root{
            StaticSolidArchiveId::FromIndex(2u),
            ArchiveNodeReference::FromIndex(7u)};
    const StaticSolidArchiveControlNodeKey quad{
            StaticSolidArchiveId::FromIndex(2u),
            ArchiveNodeReference::FromIndex(8u)};
    StaticSolidArchiveControlNode *node =
            model.TouchNode(quad, TMNF_CLASS_CControlQuad);
    if (!Check(node != nullptr, "control node could not be retained")) {
        return false;
    }
    node->id = "QuadBottom";
    node->styleId = "RaceText";
    node->size = {{0.4f, 0.22f}};
    node->hasSize = true;
    node->style = {StaticSolidArchiveId::FromIndex(2u),
                   ArchiveNodeReference::FromIndex(3u)};
    node->hasStyle = true;
    node->styleTextScale = {{0.04f, 1.0f}};
    node->hasStyleTextSettings = true;
    node->styleSheetDefaultStyle = ArchiveNodeReference::FromIndex(9u);
    node->fontBase = 2232u;
    node->fontAscent = 1674;
    node->fontAlignmentRect = {{-0.08f, -0.2f, 0.97f, 0.66f}};
    node->hasFontAlignmentRect = true;
    node->entryFormat = 5u;
    node->entryMaxCharacters = 12u;
    node->hasEntryFormat = true;
    node->fontGlyphs.push_back({65u, {{0.1f, 0.2f, 0.3f, 0.4f}},
                                {{1344, 0, 1408, -512, 1536}}, 0u});
    node->fontKerning.push_back({0x00010002u, -16});
    node->hasFontMetrics = true;
    StaticSolidArchiveControlChild child;
    child.parent = root;
    child.child = quad;
    child.instanceId = "QuadBottomInstance";
    child.archiveTransform[9] = -0.203125f;
    child.archiveTransform[10] = -0.25f;
    child.hasArchiveTransform = true;
    bool okay = Check(model.AddChild(child),
                      "control child could not be retained");
    const StaticSolidArchiveControlNode *found = model.FindById("QuadBottom");
    okay &= Check(found != nullptr && found->hasSize &&
                          NearlyEqual(found->size[0], 0.4f) &&
                          found->hasStyle &&
                          found->styleId == "RaceText" &&
                          found->hasStyleTextSettings &&
                          NearlyEqual(found->styleTextScale[0], 0.04f) &&
                          found->styleSheetDefaultStyle.Matches(
                                  ArchiveNodeReference::FromIndex(9u)) &&
                          found->hasFontMetrics && found->fontBase == 2232u &&
                          found->fontAscent == 1674 &&
                          found->hasFontAlignmentRect &&
                          NearlyEqual(found->fontAlignmentRect[1], -0.2f) &&
                          found->hasEntryFormat &&
                          found->entryFormat == 5u &&
                          found->entryMaxCharacters == 12u &&
                          found->fontGlyphs.size() == 1u &&
                          found->fontGlyphs[0].character == 65u &&
                          found->fontGlyphs[0].metrics[4] == 1536 &&
                          found->fontKerning.size() == 1u &&
                          found->fontKerning[0].adjustment == -16 &&
                          found->style.node.Matches(
                                  ArchiveNodeReference::FromIndex(3u)) &&
                          model.Children().size() == 1u &&
                          model.Children()[0].instanceId ==
                                  "QuadBottomInstance" &&
                          NearlyEqual(model.Children()[0].archiveTransform[10],
                                      -0.25f),
                  "control authored geometry was not preserved");
    okay &= Check(model.ResizePrefix(0u, 0u) &&
                          model.NodeCount() == 0u &&
                          model.ChildCount() == 0u,
                  "control archive rollback did not restore its prefix");
    return okay;
}

bool TestVpackerDirectShaderIdentity() {
    auto direct = MakeMwNod<CPlugShaderApply>();
    direct->SetVisibleId(0x1000u);
    MaterialRenderDefinition definition;
    definition.SetShaderVisibleId(0x0101u);
    auto material = MakeMwNod<CPlugMaterial>();
    material->SetReplayRenderDefinition(definition);
    CPlugTree source;
    source.SetShader(direct.Get());
    bool okay = Check(source.Shader() == direct.Get(),
                      "an empty tree did not retain its direct archive shader");
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    source.SetVisual(visual.Get(), direct.Get(), nullptr, 0);
    source.SetMaterialPreserveShader(material.Get());
    CPlugTree clone;
    clone.CopyFromModel(&source, 0);
    okay &= Check(clone.Shader() == direct.Get() &&
                          clone.Shader()->VisibleId() == 0x1000u &&
                          clone.Material() == material.Get() &&
                          clone.MaterialPreservesDirectShader(),
                  "model copy replaced the VPacker shader with material metadata");
    okay &= Check(material->ReplayArchiveShader() != nullptr &&
                          material->ReplayArchiveShader()->VisibleId() == 0x0101u,
                  "textureless archive shader lost its visible id");
    source.SetShader(nullptr);
    okay &= Check(source.Shader() == nullptr, "direct archive shader was not cleared");
    return okay;
}

bool TestDirectShaderRenderDefinition() {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3);
    vertices[0].position = {-1.0f, 0.0f, -1.0f};
    vertices[1].position = {1.0f, 0.0f, -1.0f};
    vertices[2].position = {0.0f, 0.0f, 1.0f};
    visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);

    MaterialRenderDefinition materialDefinition;
    materialDefinition.SetShaderPaths("Material.Shader.Gbx", {});
    materialDefinition.SetShaderVisibleId(0x101u);
    materialDefinition.SetShaderFlags(0x40000u);
    auto material = MakeMwNod<CPlugMaterial>();
    material->SetReplayRenderDefinition(materialDefinition);
    std::array<CMwNodRef<CPlugShaderApply>, 3u> shaders;
    for (unsigned i = 0; i < shaders.size(); ++i) {
        shaders[i] = MakeMwNod<CPlugShaderApply>();
        if (i == 2u) continue;
        MaterialRenderDefinition definition;
        definition.SetShaderPaths(i == 0u ? "First.Shader.Gbx" : "Second.Shader.Gbx", {});
        definition.SetShaderClassId(TMNF_CLASS_CPlugShaderApply);
        definition.SetShaderRequirementFlags(0xb003f800u | (i << 10u));
        definition.SetShaderFlags(0xfff0u | i);
        definition.SetShaderVisibleId(0x41u);
        definition.SetShaderTextureApplyMetadata(0u, true);
        definition.SetShaderPassesComplete(true);
        MaterialRenderGenericMaterialDefinition generic;
        generic.values[0] = static_cast<float>(i + 2u);
        definition.SetGenericMaterial(generic);
        MaterialRenderShaderPassDefinition pass;
        pass.renderState = 0x100u + i;
        pass.pixelProgram.source = i == 0u ? "first program" : "second program";
        definition.ReplaceShaderPasses({pass});
        shaders[i]->SetReplayRenderDefinition(definition);
        definition.SetShaderFlags(0u);
    }
    StaticSceneModelCollection models;
    const std::array<unsigned, 5u> selection{{0u, 1u, 0u, 2u, 3u}};
    for (unsigned selected : selection) {
        auto tree = std::make_unique<CPlugTree>();
        CPlugShader *shader = selected == 3u
                ? material->ReplayArchiveShader() : shaders[selected].Get();
        tree->SetVisual(visual.Get(), shader, nullptr, 0);
        tree->SetMaterialPreserveShader(material.Get());
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        GmIso4 location;
        location.SetIdentity();
        StaticSceneModel model(StaticSolidPrototype(solid.Get()), location,
                               StaticScenePurpose::PlacedBlock);
        models.Add(std::move(model));
    }
    ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
    if (!Check(session.InstallStaticScene(std::move(models)),
               "direct-shader render fixture could not be installed")) return false;
    const auto scene = session.StaticRenderScene();
    if (!Check(scene && scene->instances.size() == selection.size() &&
                       scene->materials.size() == 3u,
               "render cache conflated direct shaders sharing one material")) return false;
    bool okay = Check(scene->instances[0].materialIndex == scene->instances[2].materialIndex &&
                      scene->instances[3].materialIndex == scene->instances[4].materialIndex,
                      "render cache failed to share equal shader owners");
    for (std::size_t i = 0; i < selection.size(); ++i) {
        const unsigned selected = selection[i];
        const auto &render = scene->materials[scene->instances[i].materialIndex];
        const auto *expected = selected < 2u
                ? shaders[selected]->ReplayRenderDefinition()
                : &material->ReplayRenderDefinition();
        okay &= Check(render.shaderPath == expected->ShaderPlainPath() &&
                              render.shaderFlags == expected->ShaderFlags() &&
                              render.effectiveShaderRequirementFlags ==
                                      expected->EffectiveShaderRequirementFlags() &&
                              render.surfaceMaterialId == material->SurfaceMaterialId(),
                      "scene export substituted material state for its direct shader");
        if (selected < 2u) {
            okay &= Check(render.hasGenericMaterial &&
                                  render.genericMaterialValues[0] == selected + 2.0f &&
                                  render.shaderVisibleId == 0x41u &&
                                  render.shaderPasses.size() == 1u &&
                                  render.shaderPasses[0].renderState == 0x100u + selected &&
                                  render.shaderPasses[0].pixelProgram.source ==
                                          expected->ShaderPasses()[0].pixelProgram.source,
                          "direct shader lost generic material, program or visibility state");
        }
    }
    return okay;
}

bool TestVpackerMaterialShaderIdentity(bool directShader = true) {
    StaticSceneModelCollection models;
    bool parametersPreserved = true;
    const auto addModel = [&](const char *materialPath, float x) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3);
        vertices[0].position = {-1.0f, 0.0f, -1.0f};
        vertices[1].position = {1.0f, 0.0f, -1.0f};
        vertices[2].position = {0.0f, 0.0f, 1.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
        auto shader = MakeMwNod<CPlugShaderApply>();
        shader->SetVisibleId(0x1000u);
        MaterialRenderDefinition definition;
        definition.SetMaterialPaths(materialPath, {});
        definition.SetShaderPaths(
                "Media\\Shader\\SharedDay.Shader.Gbx", {});
        definition.InheritShaderBitmapParameter("Diffuse",
                x == 8.0f ? "Media\\Bitmap\\Different.Texture.Gbx"
                          : "Media\\Bitmap\\Shared.Texture.Gbx");
        definition.InheritShaderBitmapParameter("Diffuse",
                "Media\\Bitmap\\Inherited.Texture.Gbx");
        definition.InheritShaderBitmapParameter("Detail",
                "Media\\Bitmap\\Detail.Texture.Gbx");
        definition.InheritShaderFlagsParameter({
                x == 16.0f ? 9u : 1u, 0x7f00u,
                x == 12.0f ? 0xffff0004u : 0x00040004u,
                0xb0039800u, 0xfff0u});
        parametersPreserved &= Check(
                definition.ShaderBitmapParameters().at("Diffuse") ==
                        (x == 8.0f ? "Media\\Bitmap\\Different.Texture.Gbx"
                                   : "Media\\Bitmap\\Shared.Texture.Gbx"),
                "inherited bitmap parameter replaced a custom material binding");
        definition.SetShaderVisibleId(0x1000u);
        if (x == 20.0f || x == 24.0f) {
            definition.SetShaderFillValueParameter(x == 20.0f ? 1u : 2u);
        }
        MaterialRenderDefinition night = definition;
        night.SetShaderPaths("Media\\Shader\\SharedNight.Shader.Gbx", {});
        night.SetShaderVisibleId(0x1000u);
        definition.SetNightVariant(std::move(night));
        MaterialRenderBitmapDefinition preLight;
        preLight.samplerName = "PreLightGen";
        preLight.textureCoordinateIndex = 0u;
        definition.AppendBitmap(std::move(preLight));
        auto material = MakeMwNod<CPlugMaterial>();
        material->SetReplayRenderDefinition(std::move(definition));
        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), directShader ? shader.Get()
                : material->ReplayArchiveShader(), nullptr, 0);
        tree->SetMaterialPreserveShader(material.Get());
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        GmIso4 location;
        location.SetIdentity();
        location.SetTranslation({x, 0.0f, 0.0f});
        StaticSceneModel model(
                StaticSolidPrototype(solid.Get()), location,
                StaticScenePurpose::PlacedBlock);
        StaticSceneProvenance provenance;
        provenance.blockSkinPackDescriptors = {{
                {"Skins\\Primary.zip", "https://example.test/primary.zip"},
                {"Skins\\Secondary.zip", "https://example.test/secondary.zip"}}};
        model.SetProvenance(std::move(provenance));
        CHmsItem::Properties properties;
        properties.visionStatic = true;
        properties.active = true;
        model.SetItemProperties(properties);
        models.Add(std::move(model));
    };
    addModel("Media\\Material\\Shared.Material.Gbx", 0.0f);
    addModel("Media\\Material\\Shared.Material.Gbx", 4.0f);
    addModel("Media\\Material\\Distinct.Material.Gbx", 8.0f);
    addModel("Media\\Material\\SameParameters.Material.Gbx", 12.0f);
    addModel("Media\\Material\\DifferentFlags.Material.Gbx", 16.0f);
    addModel("Media\\Material\\Shared.Material.Gbx", 20.0f);
    addModel("Media\\Material\\Shared.Material.Gbx", 24.0f);

    ReplaySimulationSession daySession(
            forevervalidator::SimulationBackend::Reference);
    if (!Check(daySession.InstallStaticScene(models),
               "day VPacker shader-identity fixture could not be installed")) {
        return false;
    }
    const auto dayScene = daySession.StaticRenderScene();
    if (!Check(dayScene != nullptr, "day render scene is absent")) return false;
    for (const auto &instance : dayScene->instances) {
        const auto &descriptors = instance.provenance.blockSkinPackDescriptors;
        parametersPreserved &= Check(
                descriptors[0u].name == "Skins\\Primary.zip" &&
                        descriptors[0u].url == "https://example.test/primary.zip" &&
                        descriptors[1u].name == "Skins\\Secondary.zip" &&
                        descriptors[1u].url == "https://example.test/secondary.zip",
                "render provenance lost independent skin pack descriptors");
    }
    bool okay = Check(
            dayScene && dayScene->vpackerObjects.size() == 7u &&
                    dayScene->vpackerObjects[0].packingShaderIndex ==
                            dayScene->vpackerObjects[1].packingShaderIndex &&
                    (dayScene->vpackerObjects[0].packingShaderIndex ==
                            dayScene->vpackerObjects[2].packingShaderIndex) ==
                            directShader &&
                    dayScene->vpackerObjects[0].packingShaderIndex ==
                            dayScene->vpackerObjects[3].packingShaderIndex &&
                    (dayScene->vpackerObjects[0].packingShaderIndex ==
                            dayScene->vpackerObjects[4].packingShaderIndex) ==
                            directShader &&
                    (dayScene->vpackerObjects[0].packingShaderIndex ==
                            dayScene->vpackerObjects[5].packingShaderIndex) ==
                            directShader &&
                    (dayScene->vpackerObjects[5].packingShaderIndex ==
                            dayScene->vpackerObjects[6].packingShaderIndex) ==
                            directShader,
            "day VPacker lost direct or custom-bitmap shader identity");

    ReplaySimulationSession nightSession(
            forevervalidator::SimulationBackend::Reference);
    nightSession.ConfigureMaterialMood(true);
    if (!Check(nightSession.InstallStaticScene(std::move(models)),
               "night VPacker material-identity fixture could not be installed")) {
        return false;
    }
    const auto nightScene = nightSession.StaticRenderScene();
    okay &= Check(
            nightScene && nightScene->vpackerObjects.size() == 7u &&
                    nightScene->vpackerObjects[0].packingShaderIndex ==
                            nightScene->vpackerObjects[1].packingShaderIndex &&
                    nightScene->vpackerObjects[0].packingShaderIndex !=
                            nightScene->vpackerObjects[2].packingShaderIndex &&
                    nightScene->vpackerObjects[0].packingShaderIndex !=
                            nightScene->vpackerObjects[5].packingShaderIndex &&
                    nightScene->vpackerObjects[5].packingShaderIndex !=
                            nightScene->vpackerObjects[6].packingShaderIndex,
            "night VPacker split or merged material shader resources incorrectly");
    return okay && parametersPreserved;
}

bool TestNativeUnitVectorArchiveTransport() {
    using foreverviewer::NativeWorldUnitVectorCompressionMeshes;
    forevervalidator::experimental::PhysicsSandboxRenderScene shared;
    shared.meshes.resize(2);
    shared.meshes[0].nativeUnitVectorCompressionEligible = true;
    shared.meshes[0].nativeVertexPrelightEligible = true;
    shared.materials.resize(2);
    shared.materials[1].hasGenericMaterial = true;
    shared.materials[1].shaderPasses.resize(1);
    auto &program = shared.materials[1].shaderPasses[0].vertexProgram;
    program.classId = 0x09074000u;
    program.source = "DGbxVGenCodePC3_Prelight ";
    shared.instances.resize(2);
    shared.instances[1].materialIndex = 1;
    shared.collectionPrelightMode = 1;
    if (!Check(NativeWorldUnitVectorCompressionMeshes(shared, 3, 0.5f) == std::vector<bool>({false, false}),
               "prelight conversion did not preserve shared float geometry")) return false;
    shared.instances[1].dynamicVehicle = true;
    if (!Check(NativeWorldUnitVectorCompressionMeshes(shared, 3, 0.5f) == std::vector<bool>({true, false}),
               "dynamic vehicle triggered static prelight conversion")) return false;
    shared.instances[1].dynamicVehicle = false;
    shared.collectionPrelightMode = 0;
    if (!Check(NativeWorldUnitVectorCompressionMeshes(shared, 3, 0.5f) == std::vector<bool>({true, false}) &&
               NativeWorldUnitVectorCompressionMeshes(shared, 2, 0.5f) == std::vector<bool>({false, false}),
               "classic geometry ignored collection or shader quality")) return false;
    shared.collectionPrelightMode = 2;
    if (!Check(NativeWorldUnitVectorCompressionMeshes(shared, 3, 0.25f) == std::vector<bool>({false, false}) &&
               NativeWorldUnitVectorCompressionMeshes(shared, 3, std::nextafter(0.25f, 1.0f)) ==
                       std::vector<bool>({true, false}),
               "mode two prelight wrapping ignored the native mood-time boundary")) return false;
    for (const u32 flags : {0u, 8u, 0x3f0u, 0x3f8u}) {
        for (const bool sprite : {false, true}) {
            StaticSolidArchiveLoadSession archive;
            StaticSolidDecodedPayloads payloads(archive);
            CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition definition;
            definition.BeginGeometry(CGameCtnReplayStaticSolidArchiveNodeIdentity::Invalid(),
                    flags, 0u, {{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}});
            if (sprite) definition.MarkSprite();
            auto visual = MakeMwNod<StaticSolidArchiveVisual>();
            visual->ConfigureGeometry(StaticSolidDecodedVisualGeometry::FromArchiveDefinition(definition, payloads));
            if (!Check(visual->IsGeometryStatic() == ((flags & 8u) != 0u),
                       "visual archive lost geometry-static bit")) return false;
            std::vector<GxVertex> vertices(3);
            vertices[0].position = {-1.0f, 0.0f, -1.0f};
            vertices[1].position = {1.0f, 0.0f, -1.0f};
            vertices[2].position = {0.0f, 0.0f, 1.0f};
            visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
            auto tree = std::make_unique<CPlugTree>();
            tree->SetVisual(visual.Get(), nullptr, nullptr, 0);
            auto solid = MakeMwNod<CPlugSolid>();
            solid->SetOwnedTree(std::move(tree), 0);
            GmIso4 location;
            location.SetIdentity();
            StaticSceneModelCollection models;
            if (!models.Add(StaticSceneModel(StaticSolidPrototype(solid.Get()),
                    location, StaticScenePurpose::Environment))) return false;
            ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
            if (!session.InstallStaticScene(std::move(models))) return false;
            const auto scene = session.StaticRenderScene();
            if (!Check(scene && scene->meshes.size() == 1u &&
                       scene->meshes[0].nativeUnitVectorCompressionEligible ==
                               ((flags & 8u) != 0u && !sprite),
                       "scene transport changed native unit-vector eligibility")) return false;
            using ColorUpload = forevervalidator::experimental::PhysicsSandboxVertexColorUpload;
            const auto colorUpload = !sprite && visual->HasVertexColor()
                    ? (visual->IsGeometryStatic() ? ColorUpload::ClassicStatic
                                                 : ColorUpload::ClassicDynamic)
                    : ColorUpload::Unspecified;
            if (!Check(scene->meshes[0].vertexColorUpload == colorUpload,
                       "scene transport changed classic color upload selection")) return false;
        }
    }
    return true;
}

bool TestRenderTraversalShaderVisibility() {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3);
    vertices[0].position = {-1.0f, 0.0f, -1.0f};
    vertices[1].position = {1.0f, 0.0f, -1.0f};
    vertices[2].position = {0.0f, 0.0f, 1.0f};
    visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->SetVisibleId(0x1801u);
    MaterialRenderDefinition definition;
    definition.SetShaderVisibleId(0x1001u);
    MaterialRenderBitmapDefinition bitmap;
    bitmap.renderClassId = TMNF_CLASS_CPlugBitmapRender;
    bitmap.cameraRenderVisibleFilters = {0x338u, 0u, 0xb38u, 0x800u};
    definition.AppendBitmap(std::move(bitmap));
    auto material = MakeMwNod<CPlugMaterial>();
    material->SetReplayRenderDefinition(definition);
    bool okay = true;
    for (bool direct : {false, true}) {
        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        if (direct) tree->SetMaterialPreserveShader(material.Get());
        else tree->SetMaterial(material.Get());
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        GmIso4 location;
        location.SetIdentity();
        StaticSceneModelCollection models;
        models.Add(StaticSceneModel(StaticSolidPrototype(solid.Get()), location,
                                    StaticScenePurpose::PlacedBlock));
        ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
        okay &= Check(session.InstallStaticScene(std::move(models)),
                      "traversal shader fixture could not be installed");
        const auto scene = session.StaticRenderScene();
        if (!Check(scene && scene->instances.size() == 1u,
                   "traversal shader fixture lost its visual")) return false;
        const auto &instance = scene->instances.front();
        const auto &outputMaterial = scene->materials[instance.materialIndex];
        okay &= Check(instance.shaderVisibleId == (direct ? 0x1801u : 0x1001u) &&
                              outputMaterial.shaderVisibleId == 0x1001u,
                      "traversal visibility came from draw metadata instead of the tree shader");
        okay &= Check(outputMaterial.bitmaps.size() == 1u &&
                              outputMaterial.bitmaps[0].cameraRenderVisibleFilters ==
                                  std::array<std::uint16_t, 4u>{0x338u, 0u, 0xb38u, 0x800u},
                      "camera visibility filters were not exported to the render scene");
    }
    return okay;
}

bool TestShaderTextureApplyMetadataAndAuthoredBoundsCenter() {
    StaticSceneModelCollection models;
    const auto addModel = [&](const char *path, bool slotsComplete,
                              float translationX, bool automaticOpacity = false) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3);
        vertices[0].position = {-1.0f, 0.0f, -1.0f};
        vertices[1].position = {1.0f, 0.0f, -1.0f};
        vertices[2].position = {0.0f, 0.0f, 1.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        const GmBoxAligned authored{{0.0000001f, 2.0f, 3.0f},
                                    {1.0f, 1.0f, 1.0f}};
        visual->SetBoundingBox(authored);

        MaterialRenderDefinition definition;
        definition.SetMaterialPaths(path, {});
        definition.SetShaderRequirementFlags(automaticOpacity ? 0xb003f980u : 0x30039080u);
        definition.SetShaderClassId(TMNF_CLASS_CPlugShaderApply);
        definition.SetShaderApplyState(automaticOpacity ? 0x06400001u : 0xa4u, 0u, 0u);
        definition.SetShaderTextureApplyMetadata(3u, slotsComplete);
        std::vector<MaterialRenderTextureApplyDefinition> addresses(3u);
        for (unsigned slot = 0u; slot < addresses.size(); ++slot) {
            auto &address = addresses[slot];
            address.classId = TMNF_CLASS_CPlugBitmapApply;
            address.samplerName = "Repeated";
            address.hasBitmapReference = slot != 1u || automaticOpacity;
            address.samplerFlags = 0x1fffu;
            address.samplerBorderColor = 0xabcdef01u;
            address.textureOperation = 0x801u + slot;
            address.mipMapLodBias = -0.5f;
            address.archivedField2c = 2.0f;
            address.generatedUv = 0x2000u;
            address.textureCoordinateIndex = 31u;
            address.textureCoordinateTransform = std::array<float, 6u>{1, 2, 3, 4, 5, 6};
            address.textureCoordinateMatrix = std::array<float, 16u>{1, 2, 3, 4};
        }
        definition.ReplaceShaderTextureApplies(std::move(addresses));
        definition.SetShaderPassesComplete(slotsComplete);
        MaterialRenderBitmapDefinition slotZero;
        slotZero.samplerName = "Diffuse";
        slotZero.shaderTextureApplyIndex = 0u;
        definition.AppendBitmap(std::move(slotZero));
        if (automaticOpacity) {
            MaterialRenderBitmapDefinition slotOne;
            slotOne.shaderTextureApplyIndex = 1u;
            slotOne.archivedFlags4c = 0x01d40000u;
            definition.AppendBitmap(std::move(slotOne));
        }
        if (slotsComplete) {
            MaterialRenderBitmapDefinition slotTwo;
            slotTwo.samplerName = "Normal";
            slotTwo.shaderTextureApplyIndex = 2u;
            definition.AppendBitmap(std::move(slotTwo));
        }
        MaterialRenderShaderPassDefinition pass;
        pass.pixelProgram.outputAlphaTextureApplyIndex = 1u;
        definition.ReplaceShaderPasses({std::move(pass)});

        auto material = MakeMwNod<CPlugMaterial>();
        material->SetReplayRenderDefinition(std::move(definition));
        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), nullptr, nullptr, 0);
        tree->SetMaterial(material.Get());
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        GmIso4 location;
        location.SetIdentity();
        location.SetTranslation({translationX, 0.0f, 0.0f});
        return models.Add(StaticSceneModel(
                StaticSolidPrototype(solid.Get()), location,
                StaticScenePurpose::PlacedBlock));
    };

    bool okay = Check(addModel("KnownSlots.Material.Gbx", true, 0.0f) &&
                              addModel("IncompleteSlots.Material.Gbx", false,
                                       4.0f) &&
                              addModel("DeferredOpacity.Material.Gbx", true,
                                       8.0f, true),
                      "texture-apply metadata fixtures could not be stored");
    ReplaySimulationSession session(
            forevervalidator::SimulationBackend::Reference);
    okay &= Check(session.InstallStaticScene(std::move(models)),
                  "texture-apply metadata fixture scene could not be installed");
    const auto scene = session.StaticRenderScene();
    if (!Check(scene && scene->instances.size() == 3u,
               "texture-apply metadata fixture lost render instances")) {
        return false;
    }
    const auto materialFor = [&](const char *path)
            -> const forevervalidator::experimental::PhysicsSandboxRenderMaterial * {
        const auto found = std::find_if(
                scene->materials.begin(), scene->materials.end(),
                [path](const auto &material) {
                    return material.sourcePath == path;
                });
        return found == scene->materials.end() ? nullptr : &*found;
    };
    const auto *known = materialFor("KnownSlots.Material.Gbx");
    const auto *incomplete = materialFor("IncompleteSlots.Material.Gbx");
    const auto *deferred = materialFor("DeferredOpacity.Material.Gbx");
    for (const auto *material : {known, incomplete, deferred}) {
        if (!Check(material != nullptr && material->shaderTextureApplies.size() == 3u,
                   "ordered texture addresses were lost during scene export")) return false;
        for (unsigned slot = 0u; slot < material->shaderTextureApplies.size(); ++slot) {
            const auto &address = material->shaderTextureApplies[slot];
            okay &= Check(address.classId == TMNF_CLASS_CPlugBitmapApply &&
                    address.samplerName == "Repeated" &&
                    address.hasBitmapReference == (slot != 1u || material == deferred) &&
                    address.samplerFlags == 0x1fffu && address.samplerBorderColor == 0xabcdef01u &&
                    address.textureOperation == 0x801u + slot && address.mipMapLodBias == -0.5f &&
                    address.archivedField2c == 2.0f && address.generatedUv == 0x2000u &&
                    address.textureCoordinateIndex == 31u &&
                    address.textureCoordinateTransform == std::array<float, 6u>{1, 2, 3, 4, 5, 6} &&
                    address.textureCoordinateMatrix == std::array<float, 16u>{1, 2, 3, 4},
                    "a null or unresolved address lost its raw state during scene export");
        }
    }
    okay &= Check(
            known != nullptr && known->shaderTextureApplyCount == 3u &&
                    known->effectiveShaderRequirementFlags == 0x30039180u &&
                    known->shaderRequirementsByOpacity[0] == 0x30039180u &&
                    known->shaderRequirementsByOpacity[1] == 0x30039180u &&
                    known->shaderTextureApplySlotsComplete &&
                    known->shaderPassesComplete &&
                    known->bitmaps.size() == 2u &&
                    known->bitmaps[0].shaderTextureApplyIndex == 0u &&
                    known->bitmaps[1].shaderTextureApplyIndex == 2u &&
                    known->shaderPasses.size() == 1u &&
                    known->shaderPasses[0]
                                    .pixelProgram.outputAlphaTextureApplyIndex ==
                            1u &&
                    !known->hasGenericMaterial &&
                    known->genericMaterialValues[14] == 0.0f,
            "sparse apply slots, known-null selection, or native generic default were lost");
    okay &= Check(
            incomplete != nullptr &&
                    incomplete->shaderTextureApplyCount == 3u &&
                    !incomplete->effectiveShaderRequirementFlags &&
                    !incomplete->shaderRequirementsByOpacity[0] &&
                    !incomplete->shaderRequirementsByOpacity[1] &&
                    !incomplete->shaderTextureApplySlotsComplete &&
                    !incomplete->shaderPassesComplete,
            "incomplete texture applies or pass arrays were represented as complete");
    okay &= Check(deferred != nullptr &&
                          !deferred->effectiveShaderRequirementFlags &&
                          deferred->shaderRequirementsByOpacity[0] == 0xb003f800u &&
                          deferred->shaderRequirementsByOpacity[1] == 0xb003f980u,
                  "late image format requirements were lost or swapped in material transport");

    const auto &mesh = scene->meshes[scene->instances[0].meshIndex];
    const float authoredCenterX = 0.0000001f;
    const float reconstructed =
            (mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f;
    okay &= Check(
            mesh.boundsCenter.has_value() &&
                    std::memcmp(&mesh.boundsCenter->x, &authoredCenterX,
                                sizeof(float)) == 0 &&
                    std::memcmp(&reconstructed, &mesh.boundsCenter->x,
                                sizeof(float)) != 0,
            "authored visual box center was recomputed from rounded endpoints");
    return okay;
}

bool TestCompositeClipLightMapCorpuses() {
    std::vector<ReplaySceneAssetPlacement> placements;
    const std::vector<u32> blockCounts{3u, 1u, 0u};
    for (std::size_t index = 0u; index < blockCounts.size(); ++index) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3);
        vertices[0].position = {-1.0f, 0.0f, -2.0f};
        vertices[1].position = {1.0f, 0.0f, -2.0f};
        vertices[2].position = {0.0f, 0.0f, 2.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), nullptr, nullptr, 0);
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        solid->SetLightMapBlockCount(blockCounts[index]);
        auto asset = std::make_shared<StaticSolidAsset>();
        asset->SetPrototype(StaticSolidMaterialVariant::Base, solid.Get());
        GmIso4 relative;
        relative.SetIdentity();
        relative.rotation.SetRotateQuarterY(static_cast<u32>(index));
        relative.SetTranslation({static_cast<float>(index) * 32.0f, 4.0f, 8.0f});
        placements.emplace_back(asset, StaticSolidMaterialVariant::Base, relative);
    }
    bool okay = true;
    for (bool clip : {true, false}) {
        auto composite = clip ? ReplaySceneCompositeAsset::ForClip(placements)
                              : ReplaySceneCompositeAsset::ForHelpers(placements);
        const auto prototype = composite.TakePrototype();
        okay &= Check(prototype.LightMapBlockCount() == 4u &&
                              prototype.SourceSolid()->CollisionTree()->GetChildCount() == 3u,
                      "light-map grouping changed composite collision structure");
        okay &= Check(prototype.LightMapChildBlockCounts() ==
                              (clip ? blockCounts : std::vector<u32>{}),
                      "clip child light-map counts were lost or applied to helpers");
        GmIso4 location;
        location.SetIdentity();
        location.rotation.SetRotateQuarterY(1u);
        location.SetTranslation({100.0f, 20.0f, 200.0f});
        StaticSceneModelCollection models;
        models.Add(StaticSceneModel(prototype, location, StaticScenePurpose::Clip));
        ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
        okay &= Check(session.InstallStaticScene(std::move(models)),
                      "composite light-map fixture could not be installed");
        const auto scene = session.StaticRenderScene();
        if (!Check(scene != nullptr && scene->instances.size() == 3u,
                   "composite light-map grouping changed render instance count")) return false;
        okay &= Check(scene->preLightCorpuses.size() == (clip ? 2u : 1u),
                      "composite clips did not retain individual light-map corpuses");
        for (std::size_t index = 0u; index < 3u; ++index) {
            const auto &instance = scene->instances[index];
            GmBoxAligned expected;
            CPlugTree *root = prototype.SourceSolid()->CollisionTree();
            GmIso4 expectedIso;
            root->GetChild(static_cast<u32>(index))->ComposeCollisionIso(location, expectedIso);
            okay &= Check(NearlyEqual(instance.worldTransform.translation.x, expectedIso.translation.x) &&
                                  NearlyEqual(instance.worldTransform.translation.y, expectedIso.translation.y) &&
                                  NearlyEqual(instance.worldTransform.translation.z, expectedIso.translation.z) &&
                                  NearlyEqual(instance.worldTransform.basisX.x, expectedIso.rotation.basisX.x) &&
                                  NearlyEqual(instance.worldTransform.basisX.z, expectedIso.rotation.basisX.z) &&
                                  NearlyEqual(instance.worldTransform.basisZ.x, expectedIso.rotation.basisZ.x) &&
                                  NearlyEqual(instance.worldTransform.basisZ.z, expectedIso.rotation.basisZ.z),
                          "light-map splitting changed a rendered child transform");
            (clip ? root->GetChild(static_cast<u32>(index)) : root)
                    ->GetTransformedCollisionBox(location, expected);
            okay &= Check(instance.corpusLightMapBlockCount ==
                                  (clip ? blockCounts[index] : 4u) &&
                                  NearlyEqual(instance.corpusBoundsMin.x,
                                              expected.center.x - expected.halfExtents.x) &&
                                  NearlyEqual(instance.corpusBoundsMax.z,
                                              expected.center.z + expected.halfExtents.z),
                          "composite light-map corpus lost its own count or transformed bounds");
            if (index != 0u) {
                okay &= Check((instance.corpusIdentity != scene->instances[0].corpusIdentity) == clip,
                              "clip children still share one atlas mapping");
            }
        }
    }
    return okay;
}

bool TestVpackerSceneRegistration() {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3);
    vertices[0].position = {-1.0f, -2.0f, -3.0f};
    vertices[1].position = {1.0f, 2.0f, -3.0f};
    vertices[2].position = {0.0f, 0.0f, 3.0f};
    visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->SetVisibleId(0x1000u);
    MaterialRenderDefinition definition;
    definition.SetShaderFlags(0xa5a5ffd3u);
    MaterialRenderBitmapDefinition preLight;
    preLight.samplerName = "PreLightGen";
    preLight.textureCoordinateIndex = 0u;
    definition.AppendBitmap(std::move(preLight));
    auto material = MakeMwNod<CPlugMaterial>();
    material->SetReplayRenderDefinition(definition);
    auto tree = std::make_unique<CPlugTree>();
    tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
    tree->SetMaterialPreserveShader(material.Get());
    auto solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(tree), 0);
    GmIso4 location;
    location.SetIdentity();
    location.SetTranslation({10.0f, 20.0f, 30.0f});
    GmBoxAligned expected;
    expected.SetMult(visual->BoundingBox(), location);
    bool okay = true;
    for (unsigned variant = 0u; variant < 8u; ++variant) {
        CHmsItem::Properties properties;
        properties.visionStatic = variant != 1u;
        properties.background = variant == 2u;
        properties.active = variant != 3u;
        properties.shadowReceiverGroupMask = 1u << variant;
        properties.shadowTexCastedCount = variant == 3u || variant == 5u
                ? 0u : variant == 6u ? 255u : 1u;
        if (variant == 7u) properties.active = false;
        shader->SetVisibleId(variant == 4u ? 0x0100u : 0x1000u);
        StaticSceneModel model(StaticSolidPrototype(solid.Get()), location,
                               StaticScenePurpose::PlacedBlock);
        model.SetItemProperties(properties);
        StaticSceneModelCollection models;
        models.Add(std::move(model));
        ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
        okay &= Check(session.InstallStaticScene(std::move(models)),
                      "VPacker fixture scene could not be installed");
        const auto scene = session.StaticRenderScene();
        if (!Check(scene != nullptr, "VPacker fixture has no render scene")) return false;
        okay &= Check(scene->instances.front().renderLayer ==
                              (properties.background
                                       ? forevervalidator::experimental::PhysicsSandboxRenderLayer::Background
                                       : forevervalidator::experimental::PhysicsSandboxRenderLayer::World) &&
                              (!properties.background || !scene->instances.front().castsShadows),
                      "render layer did not retain the item's native background bit");
        okay &= Check(scene->instances.front().shadowReceiverGroupMask ==
                              properties.shadowReceiverGroupMask &&
                              scene->materials[scene->instances.front().materialIndex]
                                      .shaderShadowReceiverGroupMask == 0xffdu,
                      "world shadow receiver masks were lost between the corpus/material and renderer");
        const bool staticVision = variant == 0u || variant == 4u ||
                variant == 6u || variant == 7u;
        const bool registered = variant == 0u || variant == 5u || variant == 6u;
        okay &= Check(scene->vpackerObjects.size() == (registered ? 1u : 0u) &&
                              scene->vpackerHistory.size() == (registered ? 1u : 0u) &&
                              scene->instances.front().staticVisionCorpus == staticVision,
                      "Static-vision category did not follow the count byte independently of packing");
        if (registered)
            okay &= Check(scene->vpackerHistory.front().shadowTexCastedCount == properties.shadowTexCastedCount,
                          "VPacker history lost the original caster count byte");
        if (variant == 0u && !scene->vpackerObjects.empty()) {
            const auto &object = scene->vpackerObjects.front();
            okay &= Check(NearlyEqual(object.boundsMin.x, expected.center.x - expected.halfExtents.x) &&
                                  NearlyEqual(object.boundsMin.y, expected.center.y - expected.halfExtents.y) &&
                                  NearlyEqual(object.boundsMin.z, expected.center.z - expected.halfExtents.z) &&
                                  NearlyEqual(object.boundsMax.x, expected.center.x + expected.halfExtents.x) &&
                                  NearlyEqual(object.boundsMax.y, expected.center.y + expected.halfExtents.y) &&
                                  NearlyEqual(object.boundsMax.z, expected.center.z + expected.halfExtents.z) &&
                                  !object.contributesToShadowBounds,
                          "VPacker object bounds or missing-prelight state changed");
        }
    }
    return okay;
}

bool TestFixedAdvertisingLifecycle() {
    FixedAdvertisingDefinition advertising;
    advertising.imagePaths = {"Interface\\Advertising\\First.dds",
                              "Interface\\Advertising\\Second.dds"};
    for (u32 bits = 0u; bits < 512u; ++bits) {
        MaterialRenderDefinition definition;
        definition.SetShaderClassId(0x09026000u);
        definition.SetShaderRequirementFlags(0xb003f800u);
        definition.SetShaderFlags(0xfff0u);
        definition.SetShaderTextureApplyMetadata(0u, true);
        definition.SetShaderPassesComplete(true);
        if ((bits & 1u) != 0u) definition.SetShaderPaths("Shader\\Shared.Shader.Gbx", {});
        for (u32 layer = 0u; layer < 2u; ++layer) {
            if ((bits & (2u << layer)) == 0u) continue;
            MaterialRenderBitmapDefinition bitmap;
            bitmap.samplerName = layer == 0u ? "Advert" : "Diffuse";
            bitmap.plainPath = "Bitmap\\" + bitmap.samplerName + ".Bitmap.Gbx";
            bitmap.imagePlainPath = (bits & (8u << layer)) != 0u
                    ? advertising.imagePaths[layer] : "Elsewhere\\First.dds";
            bitmap.image = std::make_shared<const MaterialRenderImageDefinition>();
            if ((bits & 32u) != 0u) bitmap.imagePlainPath.clear();
            definition.AppendBitmap(bitmap);
        }
        auto material = MakeMwNod<CPlugMaterial>();
        material->SetReplayRenderDefinition(definition);
        auto original = CMwNodRef<CPlugShader>(material->ReplayArchiveShader());
        CPlugTree tree;
        if ((bits & 64u) != 0u) tree.SetShader(original.Get());
        tree.SetMaterialPreserveShader(material.Get());
        tree.SetIsVisible((bits & 128u) != 0u);
        const bool capable = (bits & 256u) != 0u;
        const bool match = (bits & 192u) == 192u && (bits & 6u) != 0u &&
                (bits & 32u) == 0u && (bits & ((bits & 2u) != 0u ? 8u : 16u)) != 0u;
        const bool reload = match && capable && (bits & 1u) != 0u;
        ApplyNativeFixedAdvertising(&tree, advertising, capable, false);
        if (!Check(tree.State().renderBeforeFidParametrization == match &&
                           (tree.Shader() != original.Get() && tree.Shader() != nullptr) == reload,
                   "fixed-ad gating or shader replacement differs from native")) return false;
        if (!Check(!material->ReplayRenderDefinition().ShaderFillValueParameter(),
                   "fixed-ad reload mutated a shared source shader")) return false;
        if (reload) {
            const auto &actual = tree.Material()->ReplayRenderDefinition();
            if (!Check(actual.ShaderFillValueParameter() == 1u &&
                               actual.ShaderFlags() == 0x2fff0u &&
                               actual.EffectiveShaderRequirementFlags() == 0xb807f800u &&
                               actual.Bitmaps().size() == definition.Bitmaps().size() &&
                               actual.Bitmaps().front().imagePlainPath ==
                                       definition.Bitmaps().front().imagePlainPath &&
                               actual.Bitmaps().front().image == definition.Bitmaps().front().image &&
                               actual.ShaderPlainPath() == definition.ShaderPlainPath(),
                       "fixed-ad reload lost native state or the original bitmap binding")) return false;
        }
    }
    MaterialRenderDefinition day;
    day.SetShaderPaths("Day.Shader.Gbx", {});
    MaterialRenderDefinition night = day;
    night.SetShaderPaths("Night.Shader.Gbx", {});
    MaterialRenderBitmapDefinition bitmap;
    bitmap.samplerName = "Diffuse";
    bitmap.imagePlainPath = advertising.imagePaths.front();
    night.AppendBitmap(bitmap);
    day.SetNightVariant(night);
    auto material = MakeMwNod<CPlugMaterial>();
    material->SetReplayRenderDefinition(day);
    CPlugTree tree;
    tree.SetShader(material->ReplayArchiveShader());
    tree.SetMaterialPreserveShader(material.Get());
    ApplyNativeFixedAdvertising(&tree, advertising, true, false);
    if (!Check(!tree.State().renderBeforeFidParametrization,
               "night-only advertisement changed the day shader")) return false;
    ApplyNativeFixedAdvertising(&tree, advertising, true, true);
    if (!Check(tree.State().renderBeforeFidParametrization &&
                       tree.Material()->ReplayRenderDefinition().ShaderPlainPath() == "Night.Shader.Gbx" &&
                       tree.Material()->ReplayRenderDefinition().ShaderFillValueParameter() == 1u,
               "fixed-ad reload did not retain the selected night shader")) return false;
    MaterialRenderTextureApplyDefinition unresolved;
    unresolved.samplerName = "Advert";
    night.ReplaceShaderTextureApplies({unresolved});
    material->SetReplayRenderDefinition(night);
    tree.SetShader(material->ReplayArchiveShader());
    tree.SetMaterialPreserveShader(material.Get());
    auto state = tree.State();
    state.renderBeforeFidParametrization = false;
    tree.ApplyLoadedState(state);
    ApplyNativeFixedAdvertising(&tree, advertising, true, false);
    return Check(!tree.State().renderBeforeFidParametrization,
                 "unresolved Advert layer incorrectly fell back to Diffuse");
}

bool TestSpecialPackBitmapDisablesVpackerMerge() {
    const auto build = [](bool specialPackBitmap) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3);
        vertices[0].position = {-1.0f, 0.0f, -1.0f};
        vertices[1].position = {1.0f, 0.0f, -1.0f};
        vertices[2].position = {0.0f, 0.0f, 1.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);

        auto shader = MakeMwNod<CPlugShaderApply>();
        shader->SetVisibleId(0x1000u);
        MaterialRenderDefinition definition;
        MaterialRenderBitmapDefinition diffuse;
        diffuse.samplerName = "Diffuse";
        diffuse.plainPath = "Interface\\Advertising\\RaceAd8x1B.Bitmap.Gbx";
        if (specialPackBitmap) {
            diffuse.selectedPath =
                    "Interface\\220123456789ABCDEF0123456789ABCDEF";
        }
        definition.AppendBitmap(std::move(diffuse));
        auto material = MakeMwNod<CPlugMaterial>();
        material->SetReplayRenderDefinition(definition);

        auto tree = std::make_unique<CPlugTree>();
        tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        tree->SetMaterialPreserveShader(material.Get());
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        GmIso4 location;
        location.SetIdentity();
        StaticSceneModel model(
                StaticSolidPrototype(solid.Get()), location,
                StaticScenePurpose::PlacedBlock);
        CHmsItem::Properties properties;
        properties.visionStatic = true;
        properties.active = true;
        model.SetItemProperties(properties);
        StaticSceneModelCollection models;
        models.Add(std::move(model));
        ReplaySimulationSession session(
                forevervalidator::SimulationBackend::Reference);
        if (!session.InstallStaticScene(std::move(models))) return false;
        const auto scene = session.StaticRenderScene();
        return scene != nullptr && scene->vpackerObjects.size() == 1u &&
                scene->vpackerObjects.front().packable == !specialPackBitmap;
    };

    return Check(
            build(false) && build(true),
            "special-pack bitmap tree did not stay an ordinary VPacker object");
}

bool TestNightMoodSelectsVpackerShader() {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3);
    vertices[0].position = {-1.0f, 0.0f, -1.0f};
    vertices[1].position = {1.0f, 0.0f, -1.0f};
    vertices[2].position = {0.0f, 0.0f, 1.0f};
    visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);

    auto direct = MakeMwNod<CPlugShaderApply>();
    direct->SetVisibleId(0x0101u);
    MaterialRenderDefinition day;
    day.SetMaterialPaths("Media\\Material\\Glow.Material.Gbx", {});
    day.SetShaderVisibleId(0x0101u);
    MaterialRenderDefinition night = day;
    night.SetShaderPaths("Media\\Shader\\GlowNight.Shader.Gbx", {});
    night.SetShaderVisibleId(0x0041u);
    MaterialRenderBitmapDefinition preLight;
    preLight.samplerName = "PreLightGen";
    preLight.textureCoordinateIndex = 0u;
    night.AppendBitmap(std::move(preLight));
    day.SetNightVariant(std::move(night));
    auto material = MakeMwNod<CPlugMaterial>();
    material->SetReplayRenderDefinition(day);

    auto tree = std::make_unique<CPlugTree>();
    tree->SetVisual(visual.Get(), direct.Get(), nullptr, 0);
    tree->SetMaterialPreserveShader(material.Get());
    auto solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(tree), 0);
    const auto models = [&]() {
        GmIso4 location;
        location.SetIdentity();
        StaticSceneModel model(
                StaticSolidPrototype(solid.Get()), location,
                StaticScenePurpose::PlacedBlock);
        CHmsItem::Properties properties;
        properties.visionStatic = true;
        properties.active = true;
        model.SetItemProperties(properties);
        StaticSceneModelCollection result;
        result.Add(std::move(model));
        return result;
    };

    ReplaySimulationSession daySession(
            forevervalidator::SimulationBackend::Reference);
    if (!Check(daySession.InstallStaticScene(models()),
               "day VPacker mood fixture could not be installed")) {
        return false;
    }
    const auto dayScene = daySession.StaticRenderScene();
    if (!Check(dayScene && dayScene->vpackerObjects.empty() &&
                       !dayScene->instances.front().vpackerRegisteredObject,
               "day VPacker accepted a shader with visible-id bit 8")) {
        return false;
    }

    ReplaySimulationSession nightSession(
            forevervalidator::SimulationBackend::Reference);
    nightSession.ConfigureMaterialMood(true);
    if (!Check(nightSession.InstallStaticScene(models()),
               "night VPacker mood fixture could not be installed")) {
        return false;
    }
    const auto nightScene = nightSession.StaticRenderScene();
    return Check(
            nightScene && nightScene->vpackerObjects.size() == 1u &&
                    nightScene->vpackerObjects.front().shaderVisibleId ==
                            0x0041u &&
                    nightScene->instances.front().vpackerRegisteredObject &&
                    nightScene->instances.front().vpackerShaderVisibleId ==
                            0x0041u,
            "night VPacker did not select the material mood shader");
}

bool TestVpackerMipShadowRegistration() {
    bool okay = true;
    for (unsigned members : {0u, 2u, 3u}) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3);
        vertices[0].position = {-1.0f, -2.0f, -3.0f};
        vertices[1].position = {1.0f, 2.0f, -3.0f};
        vertices[2].position = {0.0f, 0.0f, 3.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
        auto shader = MakeMwNod<CPlugShaderApply>();
        shader->SetVisibleId(0x1000u);
        auto mip = std::make_unique<CPlugTreeVisualMip>();
        auto high = std::make_unique<CPlugTree>();
        high->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        mip->AddOwnedLevel(std::move(high), 64.0f);
        auto low = std::make_unique<CPlugTree>();
        for (unsigned index = 0u; index < members; ++index) {
            auto child = std::make_unique<CPlugTree>();
            child->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
            child->SetUseLocation(1);
            const std::array<float, 3u> unionRegressionTranslations{
                    707.123f, -52.345f, 900.777f};
            child->SetTranslation({members == 3u
                                           ? unionRegressionTranslations[index]
                                           : 100.0f * index,
                                   0.0f, 0.0f});
            low->AddOwnedChild(std::move(child));
        }
        mip->AddOwnedLevel(std::move(low), 4096.0f);
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(mip), 0);
        GmIso4 location;
        location.SetIdentity();
        CHmsItem::Properties properties;
        properties.visionStatic = true;
        properties.active = true;
        StaticSceneModel model(StaticSolidPrototype(solid.Get()), location,
                               StaticScenePurpose::PlacedBlock);
        model.SetItemProperties(properties);
        StaticSceneModelCollection models;
        models.Add(std::move(model));
        ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
        okay &= Check(session.InstallStaticScene(std::move(models)),
                      "MIP VPacker fixture could not be installed");
        const auto scene = session.StaticRenderScene();
        if (!Check(scene && scene->vpackerObjects.size() == members + 1u,
                   "MIP VPacker lost its logical record or physical members")) return false;
        okay &= Check(scene->vpackerObjects.back().contributesToShadowBounds &&
                              !scene->vpackerObjects.back().incrementsPackedShadowCount,
                      "logical MIP bounds were omitted from AllTreesHq");
        for (unsigned index = 0u; index < members; ++index) {
            const auto &object = scene->vpackerObjects[index];
            const bool exactRepeatedUnion = members != 3u ||
                    (Binary32::HaveSameEncoding(
                             object.packingBoundsCenter.x,
                             0x1.a8374ap+8f) &&
                     Binary32::HaveSameEncoding(
                             object.packingBoundsHalfExtents.x,
                             0x1.dd8f9ep+8f));
            okay &= Check(object.contributesToShadowBounds &&
                                  !object.incrementsPackedShadowCount &&
                                  object.mipSelectorIndex ==
                                          scene->vpackerObjects.back().mipSelectorIndex &&
                                  object.hasPackingBounds &&
                                  (members == 3u ||
                                   (NearlyEqual(object.packingBoundsMin.x, -1.0f) &&
                                    NearlyEqual(object.packingBoundsMax.x, 101.0f))) &&
                                  NearlyEqual(object.packingBoundsMax.z, 3.0f) &&
                                  exactRepeatedUnion,
                          "MIP member lost its native packed-count state or shared bounds");
        }
    }
    return okay;
}

bool TestVpackerMipRegistrationOrder() {
    bool okay = true;
    for (unsigned children : {0u, 1u, 3u}) {
        auto visual = MakeMwNod<StaticSolidArchiveVisual>();
        std::vector<GxVertex> vertices(3);
        vertices[0].position = {-1.0f, -2.0f, -3.0f};
        vertices[1].position = {1.0f, 2.0f, -3.0f};
        vertices[2].position = {0.0f, 0.0f, 3.0f};
        visual->SetOwnedGeometry(vertices, {0u, 1u, 2u});
        visual->ComputeBoundingBox(UINT32_MAX, UINT32_MAX);
        auto shader = MakeMwNod<CPlugShaderApply>();
        shader->SetVisibleId(0x1000u);
        const auto leaf = [&]() {
            auto tree = std::make_unique<CPlugTree>();
            tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
            return tree;
        };
        auto mip = std::make_unique<CPlugTreeVisualMip>();
        mip->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
        for (unsigned i = 0u; i < children; ++i) {
            mip->AddOwnedChild(leaf());
        }
        mip->AddOwnedLevel(leaf(), 64.0f);
        mip->AddOwnedLevel(leaf(), 4096.0f);
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(mip), 0);
        GmIso4 location;
        location.SetIdentity();
        CHmsItem::Properties properties;
        properties.visionStatic = true;
        properties.active = true;
        StaticSceneModel model(StaticSolidPrototype(solid.Get()), location,
                               StaticScenePurpose::PlacedBlock);
        model.SetItemProperties(properties);
        StaticSceneModelCollection models;
        models.Add(std::move(model));
        ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
        okay &= Check(session.InstallStaticScene(std::move(models)),
                      "MIP registration-order fixture could not be installed");
        const auto scene = session.StaticRenderScene();
        if (!Check(scene && scene->instances.size() == children + 3u,
                   "MIP registration changed render instance enumeration")) return false;
        std::vector<std::uint32_t> physical;
        for (const auto &object : scene->vpackerObjects) {
            if (!object.mipRecord) physical.push_back(object.sourceInstanceIndex);
        }
        std::vector<std::uint32_t> expected{0u, children + 2u};
        for (unsigned i = 0u; i < children; ++i) expected.push_back(i + 1u);
        okay &= Check(physical == expected,
                      "AddTree must register its lowest MIP level before ordinary children");
    }
    return okay;
}

bool TestEmbeddedShaderMaterialRetention() {
    const auto materialIdentity =
            CGameCtnReplayStaticSolidArchiveNodeIdentity::
                    FromIndexAndArchiveIndex(3u, 7u);
    const auto shaderIdentity =
            CGameCtnReplayStaticSolidArchiveNodeIdentity::
                    FromIndexAndArchiveIndex(3u, 8u);
    CGameCtnReplayStaticSolidArchiveGraph graph;
    auto *shader = graph.SurfaceGraph().FindOrAddShaderDefinition(
            shaderIdentity);
    if (!Check(shader != nullptr,
               "embedded shader graph entry could not be created")) {
        return false;
    }
    MaterialRenderGenericMaterialDefinition generic;
    generic.values[0] = 0.25f;
    generic.flags = 0x205u;
    shader->MutableRender().SetShaderFlags(0xfff0u);
    shader->MutableRender().SetShaderApplyState(
            0x06000001u, 0x007f007fu, 0x01010101u);
    shader->MutableRender().SetGenericMaterial(generic);

    CPlugMaterial material;
    CGameCtnReplayStaticSolidArchiveMaterialDefinition renderDefinition;
    renderDefinition.InstallRender(materialIdentity, shader->Render());
    renderDefinition.ApplyToMaterial(&material);
    CGameCtnReplayStaticSolidArchiveMaterialDefinition surfaceDefinition;
    surfaceDefinition.InstallEmbedded(materialIdentity,
                                      MaterialSurfaceDefinition{});
    surfaceDefinition.ApplyToMaterial(&material);

    const MaterialRenderDefinition &retained =
            material.ReplayRenderDefinition();
    bool okay = Check(
            retained.ShaderFlags() == 0xfff0u &&
                    retained.GenericMaterial().has_value() &&
                    NearlyEqual(retained.GenericMaterial()->values[0],
                                0.25f) &&
                    retained.GenericMaterial()->flags == 0x205u,
            "surface flags erased the embedded device shader render state");
    StaticSolidArchiveLoadSession archive;
    StaticSolidDecodedPayloads payloads(archive);
    StaticSolidSurfaceAssembler assembler;
    if (!Check(assembler.MaterializeArchiveGraphWithDefaultMaterials(
                       graph.Nodes(), graph.SurfaceGraph(), payloads),
               "embedded shader graph could not be materialized")) return false;
    const CPlugShader *direct = assembler.ShaderForNode(shaderIdentity);
    const auto *directDefinition = direct != nullptr
            ? direct->ReplayRenderDefinition() : nullptr;
    okay &= Check(directDefinition != nullptr &&
                          directDefinition->ShaderFlags() == 0xfff0u &&
                          directDefinition->GenericMaterial().has_value() &&
                          directDefinition->GenericMaterial()->values[0] == 0.25f,
                  "archive materialization discarded direct shader render state");
    return okay;
}

bool TestIndependentDecorationMaterialRemaps() {
    bool okay = true;
    const auto render = [](u32 flags, const char *path) {
        MaterialRenderDefinition definition;
        definition.SetShaderFlags(flags);
        definition.SetShaderPaths(path, "");
        MaterialRenderBitmapDefinition bitmap;
        bitmap.samplerName = "Diffuse";
        bitmap.plainPath = path;
        definition.AppendBitmap(std::move(bitmap));
        return definition;
    };
    for (unsigned mask = 0; mask != 4; ++mask) {
        const auto identity = CGameCtnReplayStaticSolidArchiveNodeIdentity::
                FromIndexAndArchiveIndex(0u, 1u);
        CGameCtnReplayStaticSolidArchiveGraph graph;
        CGameCtnReplayStaticSolidArchiveNode node;
        node.Install(identity, TMNF_CLASS_CPlugMaterial);
        ResolvedMaterialDefinition resolved;
        resolved.material.render = render(0x123u, "Source.Shader.Gbx");
        if ((mask & 1u) != 0u) {
            resolved.remaps.terrainModifierDirt.emplace();
            resolved.remaps.terrainModifierDirt->render =
                    render(0x234u, "Replacement.Shader.Gbx");
        }
        if ((mask & 2u) != 0u) {
            resolved.remaps.decorationSkin.emplace();
            resolved.remaps.decorationSkin->render =
                    render(0x345u, "Skin.Shader.Gbx");
        }
        CGameCtnReplayStaticSolidArchiveMaterialDefinition definition;
        definition.InstallResolved(identity, resolved);
        StaticSolidArchiveLoadSession archive;
        StaticSolidDecodedPayloads payloads(archive);
        StaticSolidSurfaceAssembler assembler;
        if (!Check(graph.Nodes().Add(node) &&
                           graph.SurfaceGraph().AddMaterialDefinition(definition) &&
                           assembler.MaterializeArchiveGraphWithDefaultMaterials(
                                   graph.Nodes(), graph.SurfaceGraph(), payloads),
                   "material remap fixture could not be installed")) return false;
        {
            auto tree = MakeMwNod<CPlugTree>();
            CPlugMaterial *source = assembler.MaterialForNode(identity);
            tree->SetMaterialPreserveShader(source);
            assembler.ApplyMaterialRemapToTree(tree.Get(), identity.Payload(),
                                                StaticSolidMaterialRemap::DecorationSkin);
            okay &= Check(tree->Material() != nullptr &&
                                  tree->Material()->ReplayRenderDefinition().ShaderFlags() ==
                                          ((mask & 2u) ? 0x345u : 0x123u),
                          "decoration skin was replaced by collection terrain material");
            tree->SetMaterialPreserveShader(source);
            assembler.ApplyMaterialRemapToTree(tree.Get(), identity.Payload(),
                                                StaticSolidMaterialRemap::Replacement);
            okay &= Check(tree->Material() != nullptr &&
                                  ((mask & 1u) != 0u) == (tree->Material() != source) &&
                                  tree->Material()->ReplayRenderDefinition().ShaderFlags() ==
                                          ((mask & 1u) ? 0x234u : 0x123u),
                          "collection replacement inherited decoration skin rendering");
        }
        for (unsigned kind = 0u; kind != 2u; ++kind) {
            for (bool ownsShader : {false, true}) {
                auto tree = MakeMwNod<CPlugTree>();
                auto unrelated = MakeMwNod<CPlugShaderApply>();
                CPlugMaterial *source = assembler.MaterialForNode(identity);
                CPlugShader *before = ownsShader
                        ? source->ReplayArchiveShader() : unrelated.Get();
                tree->SetShader(before);
                tree->SetMaterialPreserveShader(source);
                assembler.ApplyMaterialRemapToTree(tree.Get(), identity.Payload(),
                        kind == 0u ? StaticSolidMaterialRemap::Replacement
                                   : StaticSolidMaterialRemap::DecorationSkin);
                const bool changed = (mask & (1u << kind)) != 0u;
                CPlugShader *expected = changed && ownsShader
                        ? tree->Material()->ReplayArchiveShader() : before;
                okay &= Check(tree->Shader() == expected && expected != nullptr,
                              "remap did not retain the selected material's shader ownership");
                if (changed && ownsShader && tree->Shader() != nullptr) {
                    const auto *selected = tree->Shader()->ReplayRenderDefinition();
                    okay &= Check(selected != nullptr && selected->ShaderFlags() ==
                                          (kind == 0u ? 0x234u : 0x345u),
                                  "material FID remap discarded the replacement shader state");
                }
            }
        }
        assembler.Free();
    }
    return okay;
}

bool TestTerrainModifierArchiveFields() {
    const std::string folder = "Stadium\\Media\\MaterialTerrainModifierFabric\\";
    std::vector<std::uint8_t> bytes;
    AppendU32(&bytes, 1u);
    AppendU32(&bytes, folder.size());
    bytes.insert(bytes.end(), folder.begin(), folder.end());
    const auto identityOffset = bytes.size();
    AppendU32(&bytes, 3u);
    AppendU32(&bytes, 0x80000000u);
    AppendU32(&bytes, 6u);
    const std::string identity = "Fabric";
    bytes.insert(bytes.end(), identity.begin(), identity.end());
    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        explicit NodeReader(CGameCtnReplayStaticSolidArchiveByteStream &value)
                : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *out) override {
            u32 value = 0;
            if (!stream.ReadU32(&value)) return 0;
            if (out) *out = ArchiveNodeReference::FromIndex(value);
            return 1;
        }
    };
    bool okay = true;
    for (std::size_t size = 0; size <= bytes.size(); ++size) {
        StaticSolidArchivePayload payload{};
        payload.payloadUncompressedSize = size;
        CGameCtnReplayStaticSolidArchiveByteStream stream;
        stream.OpenDecodedPayload(&payload, bytes.data(), size);
        NodeReader refs(stream);
        CGameCtnReplayStaticSolidArchiveCMwIdState ids;
        ids.ResetSharedNameCache(8u);
        CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
        context.byteStream = &stream;
        context.nodeRefs = &refs;
        context.cmwIdState = &ids;
        const bool decoded = CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                context, TMNF_CLASS_CGameCtnDecorationTerrainModifier, 0x0303c000u);
        okay &= Check(decoded == (size >= identityOffset),
                      "terrain modifier folder was treated as a bool or accepted truncated");
        if (!decoded) continue;
        okay &= Check(stream.Offset() == identityOffset,
                      "terrain modifier folder did not advance over its string payload");
        const bool decodedId = CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                context, TMNF_CLASS_CGameCtnDecorationTerrainModifier, 0x0303c001u);
        okay &= Check(decodedId == (size == bytes.size()),
                      "terrain modifier identifier accepted truncated data");
        if (decodedId) {
            okay &= Check(stream.Offset() == bytes.size() &&
                                  ids.LastTextOrNull() != nullptr &&
                                  std::string(ids.LastTextOrNull()) == identity,
                          "terrain modifier identifier was discarded");
        }
    }
    using ClassInfo = CGameCtnReplayStaticSolidArchiveClassInfo;
    return Check(ClassInfo::ChunkInfo(TMNF_CLASS_CGameCtnDecorationTerrainModifier, 0x0303c000u) == 3u &&
                         ClassInfo::ChunkInfo(TMNF_CLASS_CGameCtnDecorationTerrainModifier, 0x0303c001u) == 3u,
                 "terrain modifier chunks lost native feedback metadata") && okay;
}

bool TestInheritedCollectorArchiveFields() {
    std::vector<std::uint8_t> bytes(24u, 0u);
    bool okay = true;
    for (std::size_t size = 0u; size <= bytes.size(); ++size) {
        StaticSolidArchivePayload payload{};
        payload.payloadUncompressedSize = size;
        CGameCtnReplayStaticSolidArchiveByteStream stream;
        stream.OpenDecodedPayload(&payload, bytes.data(), size);
        CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
        context.byteStream = &stream;
        const bool decoded =
                CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                        context,
                        TMNF_CLASS_CGameCtnDecoration,
                        TMNF_CGameCtnCollectorChunk_0301A007);
        okay &= Check(decoded == (size == bytes.size()),
                      "collector real fields accepted truncated data");
        if (decoded) {
            okay &= Check(stream.Offset() == bytes.size(),
                          "collector real fields did not consume their payload");
        }
    }
    using ClassInfo = CGameCtnReplayStaticSolidArchiveClassInfo;
    return Check(ClassInfo::FeedbackClassId(
                         TMNF_CLASS_CGameCtnDecoration) ==
                         0x2400a000u,
                 "decoration lost collector crypt feedback") &&
           Check(ClassInfo::ChunkInfo(
                         TMNF_CLASS_CGameCtnDecoration,
                         TMNF_CGameCtnCollectorChunk_0301A007) == 3u,
                 "inherited collector chunk lost native feedback metadata") &&
           okay;
}

}  // namespace

int main() {
    bool okay = TestCloudLightOccTargetSize();
    okay &= TestNativeUnitVectorArchiveTransport();
    okay &= TestCollectionPrelightArchiveRange();
    okay &= TestCollectionPrelightSceneTransport();
    okay &= TestActiveDecorationAmbientTransport();
    okay &= TestDirectionalShadowFarPointTransport();
    okay &= TestIndependentDecorationMaterialRemaps();
    okay &= TestInheritedCollectorArchiveFields();
    okay &= TestTerrainModifierArchiveFields();
    okay &= TestHemiSpecTargetSize();
    okay &= TestArchiveSpriteRecordDecoding();
    okay &= TestArchiveSpriteParametersAndAtlasGrid();
    okay &= TestArchiveSpriteBoundsSurviveRefresh();
    okay &= TestStaticSolidFidSiblingShaderIdentity();
    okay &= TestExternalStaticModelLateFidContextReplay();
    okay &= TestCachedExternalFidContextReplay();
    okay &= TestStaticSolidFidDependencyPriorityUpgrade();
    okay &= TestGameSkinImageAliases();
    okay &= TestCollectorSkinImageBindings();
    okay &= TestNativeCloudLightOccComposition();
    okay &= TestNativeCloudLightOccCopyUv();
    okay &= TestNativeCloudLightOccTextureBias();
    okay &= TestNativeCloudAtlasSampler();
    okay &= TestNativeCloudSpriteTriangleIndices();
    okay &= TestNativeCloudWeatherTime();
    okay &= TestNativeCloudBoundsPlaneVisibility();
    okay &= TestNativeCloudLightOccArchiveParameters();
    okay &= TestNativeCloudLightOccProjectionAgreement();
    okay &= TestNativeCloudLightOccFadeBounds();
    okay &= TestNativeCloudLightOccFrustum();
    okay &= TestNativeVehicleSpotShadowFactor();
    okay &= TestNativeVisualMipSelection();
    okay &= TestNativePackedVisualMipDepth();
    okay &= TestNativeVisualTangentGeneration();
    okay &= TestUvDecoding();
    okay &= TestDecorationMoodDirectionalLighting();
    okay &= TestDecorationWeatherFog();
    okay &= TestArchiveVisualSplitCount();
    okay &= TestCompressedFrustumLightDecoding();
    okay &= TestWaterDisplayConfigDecoding();
    okay &= TestTransformComposition();
    okay &= TestProvenanceAndImmutableScene();
    okay &= TestGenericBackgroundLayerClassification();
    okay &= TestVisibleIdArchiveRoundTrip();
    okay &= TestLightFromMapMaterialRetention();
    okay &= TestLightOccMaterialRetention();
    okay &= TestEmitterLeavesMainVisualPlacement();
    okay &= TestRetiredSceneInstallationKeepsOriginalGeometry();
    okay &= TestRetiredSolidRemovalOrderSpansLightMapBlocks();
    okay &= TestRenderScenePreservesLightRegistrationHistory();
    okay &= TestClipJunctionSourceResolution();
    okay &= TestNativeClipMobilOrder();
    okay &= TestRecursiveBlockShadowPreparation();
    okay &= TestNativeLightTreeBounds();
    okay &= TestNativeLightTreeOptimization();
    okay &= TestControlArchiveFeedbackParents();
    okay &= TestSceneFxArchiveFeedback();
    okay &= TestSceneFxArchiveChunkTraversal();
    okay &= TestControlArchiveModelRetention();
    okay &= TestEmbeddedShaderMaterialRetention();
    okay &= TestVpackerDirectShaderIdentity();
    okay &= TestDirectShaderRenderDefinition();
    okay &= TestVpackerMaterialShaderIdentity();
    okay &= TestVpackerMaterialShaderIdentity(false);
    okay &= TestRenderTraversalShaderVisibility();
    okay &= TestShaderTextureApplyMetadataAndAuthoredBoundsCenter();
    okay &= TestVpackerSceneRegistration();
    okay &= TestSpecialPackBitmapDisablesVpackerMerge();
    okay &= TestFixedAdvertisingLifecycle();
    okay &= TestNightMoodSelectsVpackerShader();
    okay &= TestCompositeClipLightMapCorpuses();
    okay &= TestVpackerMipShadowRegistration();
    okay &= TestVpackerMipRegistrationOrder();
    return okay ? 0 : 1;
}
