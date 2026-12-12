#include "format/pack/default_vehicle_pack_archive.h"
#include "format/materials/tga_image.h"
#include "format/vehicle_tuning/vehicle_tuning_archive.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <unordered_set>
#include <vector>

#include "format/archive/classic_archive_reader.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/block_info_catalog/blockinfo_descriptor_external_refs.h"
#include "format/archive/archive_node_reference.h"
#include "format/pack/installed_vehicle_asset_graph.h"
#include "format/pack/installed/plug_file_pack_crypto_constants.h"
#include "format/archive/scene_vehicle_car_archive_schema.h"
#include "format/vehicle_tuning/default_vehicle_archive_schema.h"
#include "format/archive/tmnf_archive_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"
#include "format/static_solid/static_solid_archive_payload_decode.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include <new>
constexpr u32 DefaultVehicleMaterialNaturalIdCount = 31u;
constexpr u32 ClassicArchiveEndMarker = 0xfacade01u;
constexpr u32 ClassicArchiveSkipMarker = 0x534b4950u;
constexpr std::array<const char *, OfficialVehicleWheelCount>
        DefaultVehicleWheelSurfaceNames{
                "FLSurf",
                "FRSurf",
                "RRSurf",
                "RLSurf",
        };

static int extract_pack_path_bytes(
        CPlugFilePack &pack,
        const char *path,
        std::vector<uint8_t> *out) {
    if (path == nullptr || out == nullptr) {
        return 0;
    }
    out->clear();
    ByteBuffer bytes;
    if (!pack.ExtractPath(path, &bytes) || bytes.Empty()) {
        return 0;
    }
    try {
        out->assign(bytes.Data(), bytes.Data() + bytes.Size());
    } catch (const std::bad_alloc &) {
        out->clear();
        return 0;
    }
    return 1;
}

static int parse_default_vehicle_mobil_member(
        const std::vector<uint8_t> &bytes,
        ReplayVehicleSourceDefinition *packData) {
    u32 classId = 0u;
    u32 bodyOffset = 0u;
    if (packData == nullptr ||
        bytes.size() > UINT32_MAX ||
        !GbxBodyOffsetReader::TryParse(bytes.data(),
                                       (u32)bytes.size(),
                                       &classId,
                                       &bodyOffset) ||
        classId != TMNF_CLASS_CSceneVehicleCar) {
        return 0;
    }
    constexpr size_t PhysicalParameterByteCount = 8u * sizeof(float);
    constexpr size_t TerminalChunkByteCount =
            sizeof(u32) + PhysicalParameterByteCount + sizeof(u32);
    if (bytes.size() < TerminalChunkByteCount ||
        bytes.size() - TerminalChunkByteCount < bodyOffset) {
        return 0;
    }
    TmnfFormat::ClassicArchiveReader archive;
    u32 chunkId = 0u;
    u32 endMarker = 0u;
    VehicleInitialParameters parameters;
    if (!archive.Open(bytes.data(), bytes.size(), 0u) ||
        !archive.Seek(bytes.size() - TerminalChunkByteCount) ||
        !archive.ReadU32(chunkId) ||
        chunkId != ArchiveChunkIdValue(
                           CSceneVehicleCarArchiveChunkId::PhysicalParams) ||
        !archive.ReadF32(parameters.linearSpeedCap) ||
        !archive.ReadF32(parameters.reverseGearSpeedThreshold) ||
        !archive.ReadF32(parameters.waterBoxLocal.center.x) ||
        !archive.ReadF32(parameters.waterBoxLocal.center.y) ||
        !archive.ReadF32(parameters.waterBoxLocal.center.z) ||
        !archive.ReadF32(parameters.waterBoxLocal.halfExtents.x) ||
        !archive.ReadF32(parameters.waterBoxLocal.halfExtents.y) ||
        !archive.ReadF32(parameters.waterBoxLocal.halfExtents.z) ||
        !archive.ReadU32(endMarker) ||
        endMarker != ClassicArchiveEndMarker || archive.Remaining() != 0u) {
        return 0;
    }
    packData->initialParameters = parameters;
    return 1;
}

// The vehicle's environments' material lists: each CSceneVehicleEnvironment
// node (chunk 0x0a033002: a count, then that many node references) in the
// vehicle mobil's body, in archive order, resolved through its external
// references. Fewer than two lists leave the vehicle without environments.
static void parse_default_vehicle_environments(
        const std::vector<uint8_t> &bytes,
        const CPlugFilePack &pack,
        ReplayVehicleSourceDefinition *packData) {
    if (packData == nullptr || bytes.size() > UINT32_MAX) return;
    BlockInfoDescriptorExternalRefs refs;
    if (!refs.ParseGbx(bytes.data(), static_cast<u32>(bytes.size()))) return;
    refs.AttachInstalledPack(&pack);
    constexpr u32 MaterialRefArrayChunk = 0x0a033002u;
    std::array<std::vector<std::string>, 2> lists;
    std::size_t found = 0u;
    const auto readU32 = [&](std::size_t offset, u32 *value) {
        if (offset + 4u > bytes.size()) return false;
        std::memcpy(value, bytes.data() + offset, 4u);
        return true;
    };
    for (std::size_t offset = refs.BodyOffsetForFormatParser(); offset + 8u <= bytes.size() && found < lists.size(); ++offset) {
        u32 chunkId = 0u, count = 0u;
        if (!readU32(offset, &chunkId) || chunkId != MaterialRefArrayChunk || !readU32(offset + 4u, &count) ||
            count == 0u || count > 16u)
            continue;
        std::vector<std::string> paths;
        for (u32 index = 0u; index < count; ++index) {
            u32 node = 0u;
            char path[512]{};
            if (!readU32(offset + 8u + 4u * index, &node) ||
                !refs.PlainPathForReference(ArchiveNodeReference::FromIndex(node), path, sizeof path)) {
                paths.clear();
                break;
            }
            paths.emplace_back(path);
        }
        if (paths.size() != count) continue;
        lists[found++] = std::move(paths);
        offset += 8u + 4u * count - 1u;
    }
    if (found != lists.size() || lists[0].size() != lists[1].size()) return;
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
        for (std::size_t list = 0u; list < lists.size(); ++list)
            for (const std::string &path : lists[list])
                std::fprintf(stderr, "vehicle environment %zu material %s\n", list, path.c_str());
    packData->environmentMaterialPaths = std::move(lists);
}

static int parse_default_vehicle_struct_member(
        const std::vector<uint8_t> &bytes,
        ReplayVehicleSourceDefinition *packData) {
    u32 classId = 0u;
    u32 offset = 0u;
    if (packData == nullptr ||
        bytes.size() > UINT32_MAX ||
        !GbxBodyOffsetReader::TryParse(bytes.data(),
                                       (u32)bytes.size(),
                                       &classId,
                                       &offset) ||
        classId != TMNF_CLASS_CSceneVehicleStruct ||
        offset > bytes.size()) {
        return 0;
    }
    // The visual variants reuse more than 32 tree identifiers. The native
    // vehicle-struct reader keeps the complete shared-name table for this
    // resource; 256 comfortably covers the installed vehicle archives.
    static constexpr size_t VehicleStructStoredCMwIdNameLimit = 256u;
    TmnfFormat::ClassicArchiveReader archive;
    if (!archive.Open(bytes.data(),
                      bytes.size(),
                      VehicleStructStoredCMwIdNameLimit) ||
        !archive.Seek(offset)) {
        return 0;
    }
    u32 chunkId = 0u;
    u32 count = 0u;
    if (!archive.ReadU32(chunkId) ||
        chunkId != ArchiveChunkIdValue(
                           CSceneVehicleStructArchiveChunkId::
                                   SimulationWheelBuffer) ||
        !archive.ReadU32(count) || count != OfficialVehicleWheelCount) {
        return 0;
    }
    for (u32 i = 0u; i < count; i++) {
        u32 side = 0u;
        u32 bucket = 0u;
        TmnfFormat::ClassicArchiveIdentifier surface;
        if (!archive.ReadU32(side) ||
            !archive.ReadU32(bucket) ||
            !archive.ReadIdentifier(surface)) {
            return 0;
        }
        if (surface.text != DefaultVehicleWheelSurfaceNames[i]) {
            return 0;
        }
        packData->wheelContactSettings[i] = VehicleWheelContactSettings{
                VehicleWheelSurfaceIdForIndex(i),
                side != 0u,
                ((bucket) == 0u
            ? VehicleWheelAxle::Rear
            : VehicleWheelAxle::Front),
        };
    }

    const auto readVisualTarget = [&archive](
            VehicleVisualTargetDefinition *target) {
        TmnfFormat::ClassicArchiveIdentifier id;
        u32 subVisualIndex = 0u;
        if (target == nullptr || !archive.ReadIdentifier(id) ||
            !archive.ReadU32(subVisualIndex)) {
            return false;
        }
        target->treeId = std::move(id.text);
        target->absoluteTransform = subVisualIndex != 0u;
        return true;
    };
    bool hasVisualVehicleCount = false;
    bool hasVisualWheels = false;
    bool hasVisualArms = false;
    bool hasVisualLights = false;
    bool hasVisualIds = false;
    for (;;) {
        if (!archive.ReadU32(chunkId)) {
            return 0;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "vehicle struct chunk=0x%08x offset=0x%zx\n",
                         chunkId, archive.Offset() - sizeof(u32));
        }
        if (chunkId == ClassicArchiveEndMarker) {
            break;
        }
        if (chunkId == ArchiveChunkIdValue(
                               CSceneVehicleStructArchiveChunkId::
                                       VisualVehicleCount)) {
            if (hasVisualVehicleCount || !archive.ReadU32(count) ||
                count == 0u || count > 16u) {
                return 0;
            }
            packData->visualVehicles.resize(count);
            hasVisualVehicleCount = true;
            continue;
        }
        if (!hasVisualVehicleCount) {
            return 0;
        }
        if (chunkId == ArchiveChunkIdValue(
                               CSceneVehicleStructArchiveChunkId::
                                       VisualArms)) {
            if (hasVisualArms) {
                return 0;
            }
            for (VehicleVisualVehicleDefinition &vehicle :
                 packData->visualVehicles) {
                if (!archive.ReadU32(count) || count > 256u) {
                    return 0;
                }
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr,
                                 "vehicle visual arm count=%u offset=0x%zx\n",
                                 count, archive.Offset());
                }
                vehicle.arms.resize(count);
                for (std::size_t armIndex = 0u;
                     armIndex < vehicle.arms.size(); ++armIndex) {
                    VehicleVisualArmDefinition &arm = vehicle.arms[armIndex];
                    u32 scales = 0u;
                    u32 followsWheel = 0u;
                    if (!readVisualTarget(&arm.visual) ||
                        !readVisualTarget(&arm.firstEndpoint) ||
                        !readVisualTarget(&arm.secondEndpoint) ||
                        !archive.ReadU32(scales) ||
                        !archive.ReadU32(followsWheel) ||
                        !archive.ReadU32(arm.simulationWheelIndex)) {
                        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") !=
                            nullptr) {
                            std::fprintf(stderr,
                                         "vehicle visual arm parse failed "
                                         "index=%zu offset=0x%zx\n",
                                         armIndex, archive.Offset());
                        }
                        return 0;
                    }
                    arm.scalesToEndpoints = scales != 0u;
                    arm.followsWheelRotation = followsWheel != 0u;
                }
            }
            hasVisualArms = true;
            continue;
        }
        if (chunkId == ArchiveChunkIdValue(
                               CSceneVehicleStructArchiveChunkId::
                                       VisualLights)) {
            if (hasVisualLights) {
                return 0;
            }
            for (VehicleVisualVehicleDefinition &vehicle :
                 packData->visualVehicles) {
                if (!archive.ReadU32(count) || count > 256u) {
                    return 0;
                }
                vehicle.lights.resize(count);
                for (VehicleVisualLightDefinition &light : vehicle.lights) {
                    u32 includesBrakeInput = 0u;
                    if (!readVisualTarget(&light.visual) ||
                        !archive.ReadU32(includesBrakeInput)) {
                        return 0;
                    }
                    light.includesBrakeInput = includesBrakeInput != 0u;
                }
            }
            hasVisualLights = true;
            continue;
        }
        if (chunkId == ArchiveChunkIdValue(
                               CSceneVehicleStructArchiveChunkId::
                                       VisualWheels)) {
            if (hasVisualWheels) {
                return 0;
            }
            for (VehicleVisualVehicleDefinition &vehicle :
                 packData->visualVehicles) {
                if (!archive.ReadU32(count) || count > 256u) {
                    return 0;
                }
                vehicle.wheels.resize(count);
                for (VehicleVisualWheelDefinition &wheel : vehicle.wheels) {
                    u32 followsSurface = 0u;
                    // Native chunk 0x0a03900f serializes the four SVisualId
                    // fields in offset order 0, 16, 8, 24.
                    if (!readVisualTarget(&wheel.wheel) ||
                        !readVisualTarget(&wheel.secondary) ||
                        !readVisualTarget(&wheel.armTarget) ||
                        !readVisualTarget(&wheel.guard) ||
                        !archive.ReadU32(wheel.simulationWheelIndex) ||
                        !archive.ReadU32(followsSurface)) {
                        return 0;
                    }
                    wheel.followsSurfaceRotation = followsSurface != 0u;
                }
            }
            hasVisualWheels = true;
            continue;
        }
        if (chunkId == ArchiveChunkIdValue(
                               CSceneVehicleStructArchiveChunkId::VisualIds)) {
            if (hasVisualIds) {
                return 0;
            }
            for (VehicleVisualVehicleDefinition &vehicle :
                 packData->visualVehicles) {
                if (!readVisualTarget(&vehicle.targets[0]) ||
                    !readVisualTarget(&vehicle.targets[1]) ||
                    !readVisualTarget(&vehicle.targets[2]) ||
                    !readVisualTarget(&vehicle.targets[3]) ||
                    !archive.ReadU32(vehicle.quality)) {
                    return 0;
                }
            }
            hasVisualIds = true;
            break;
        }
        return 0;
    }
    if (!packData->HasCompleteWheelContactSettings() ||
        !hasVisualVehicleCount || !hasVisualWheels || !hasVisualArms ||
        !hasVisualIds) {
        return 0;
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        for (std::size_t visualIndex = 0u;
             visualIndex < packData->visualVehicles.size(); ++visualIndex) {
            const VehicleVisualVehicleDefinition &vehicle =
                    packData->visualVehicles[visualIndex];
            std::fprintf(stderr,
                         "vehicle visual config[%zu] quality=%u wheels=%zu "
                         "arms=%zu lights=%zu\n",
                         visualIndex, vehicle.quality,
                         vehicle.wheels.size(), vehicle.arms.size(),
                         vehicle.lights.size());
            std::fprintf(stderr,
                         "vehicle visual targets=%s|%s|%s|%s\n",
                         vehicle.targets[0].treeId.c_str(),
                         vehicle.targets[1].treeId.c_str(),
                         vehicle.targets[2].treeId.c_str(),
                         vehicle.targets[3].treeId.c_str());
            for (std::size_t wheelIndex = 0u;
                 wheelIndex < vehicle.wheels.size(); ++wheelIndex) {
                const VehicleVisualWheelDefinition &wheel =
                        vehicle.wheels[wheelIndex];
                std::fprintf(stderr,
                             "vehicle visual wheel[%zu] sim=%u rotate=%u "
                             "ids=%s:%u|%s:%u|%s:%u|%s:%u\n",
                             wheelIndex, wheel.simulationWheelIndex,
                             wheel.followsSurfaceRotation ? 1u : 0u,
                             wheel.wheel.treeId.c_str(),
                             wheel.wheel.absoluteTransform ? 1u : 0u,
                             wheel.secondary.treeId.c_str(),
                             wheel.secondary.absoluteTransform ? 1u : 0u,
                             wheel.armTarget.treeId.c_str(),
                             wheel.armTarget.absoluteTransform ? 1u : 0u,
                             wheel.guard.treeId.c_str(),
                             wheel.guard.absoluteTransform ? 1u : 0u);
            }
            for (std::size_t armIndex = 0u;
                 armIndex < vehicle.arms.size(); ++armIndex) {
                const VehicleVisualArmDefinition &arm =
                        vehicle.arms[armIndex];
                std::fprintf(stderr,
                             "vehicle visual arm[%zu] sim=%u scale=%u "
                             "rotate=%u ids=%s|%s|%s\n",
                             armIndex, arm.simulationWheelIndex,
                             arm.scalesToEndpoints ? 1u : 0u,
                             arm.followsWheelRotation ? 1u : 0u,
                             arm.visual.treeId.c_str(),
                             arm.firstEndpoint.treeId.c_str(),
                             arm.secondEndpoint.treeId.c_str());
            }
            for (std::size_t lightIndex = 0u;
                 lightIndex < vehicle.lights.size(); ++lightIndex) {
                const VehicleVisualLightDefinition &light =
                        vehicle.lights[lightIndex];
                std::fprintf(stderr,
                             "vehicle visual light[%zu] brake=%u id=%s\n",
                             lightIndex,
                             light.includesBrakeInput ? 1u : 0u,
                             light.visual.treeId.c_str());
            }
        }
    }
    return 1;
}

static int skip_unknown_archive_chunk(
        TmnfFormat::ClassicArchiveReader &archive) {
    u32 marker = 0u;
    u32 byteCount = 0u;
    return archive.ReadU32(marker) && marker == ClassicArchiveSkipMarker &&
           archive.ReadU32(byteCount) && archive.Skip(byteCount);
}

static int parse_vehicle_material_chunks(
        TmnfFormat::ClassicArchiveReader &archive,
        VehicleMaterialDefinition *materialOut) {
    if (materialOut == nullptr) {
        return 0;
    }
    VehicleMaterialDefinition material;
    bool hasBitmapAndPeriod = false;
    bool hasBlendableValues = false;
    bool hasNaturalIdAndFakeContact = false;
    bool hasFeedbackResponse = false;
    for (;;) {
        u32 chunkId = 0u;
        if (!archive.ReadU32(chunkId)) {
            return 0;
        }
        if (chunkId == ClassicArchiveEndMarker) {
            break;
        }
        switch (chunkId) {
            case ArchiveChunkIdValue(
                    CSceneVehicleMaterialArchiveChunkId::
                            FakeContactBitmapAndPeriod): {
                u32 textureReference = 0u;
                if (hasBitmapAndPeriod ||
                    !archive.ReadU32(textureReference) ||
                    !archive.ReadF32(material.fakeContactPeriodX) ||
                    !archive.ReadF32(material.fakeContactPeriodZ)) {
                    return 0;
                }
                material.usesFakeContactTexture =
                        textureReference != UINT32_MAX;
                hasBitmapAndPeriod = true;
                break;
            }
            case ArchiveChunkIdValue(
                    CSceneVehicleMaterialArchiveChunkId::BlendableValues):
                if (hasBlendableValues ||
                    !archive.ReadF32(material.blendableValues.x) ||
                    !archive.ReadF32(material.blendableValues.w) ||
                    !archive.ReadF32(material.blendableValues.y) ||
                    !archive.ReadF32(material.blendableValues.z)) {
                    return 0;
                }
                hasBlendableValues = true;
                break;
            case ArchiveChunkIdValue(
                    CSceneVehicleMaterialArchiveChunkId::
                            NaturalIdAndFakeContact): {
                std::uint8_t naturalId = 0u;
                if (hasNaturalIdAndFakeContact ||
                    !archive.ReadU8(naturalId) ||
                    !archive.ReadF32(material.fakeContactSpeedScale) ||
                    !archive.ReadF32(material.fakeContactDepthMax)) {
                    return 0;
                }
                material.naturalId = naturalId;
                hasNaturalIdAndFakeContact = true;
                break;
            }
            case ArchiveChunkIdValue(
                    CSceneVehicleMaterialArchiveChunkId::FeedbackResponse):
                if (hasFeedbackResponse ||
                    !archive.ReadF32(material.feedbackSpeedDivisor) ||
                    !archive.ReadF32(material.feedbackScale)) {
                    return 0;
                }
                hasFeedbackResponse = true;
                break;
            default:
                if (!skip_unknown_archive_chunk(archive)) {
                    return 0;
                }
                break;
        }
    }
    if (!hasBitmapAndPeriod || !hasBlendableValues ||
        !hasNaturalIdAndFakeContact || !hasFeedbackResponse ||
        material.naturalId >= DefaultVehicleMaterialNaturalIdCount) {
        return 0;
    }
    *materialOut = material;
    return 1;
}

static int parse_default_vehicle_materials_member(
        const std::vector<uint8_t> &bytes,
        ReplayVehicleSourceDefinition *packData) {
    u32 classId = 0u;
    u32 bodyOffset = 0u;
    if (packData == nullptr ||
        bytes.size() > UINT32_MAX ||
        !GbxBodyOffsetReader::TryParse(bytes.data(),
                                       (u32)bytes.size(),
                                       &classId,
                                       &bodyOffset) ||
        classId != TMNF_CLASS_CMwRefBuffer) {
        return 0;
    }
    VehicleMaterialSetDefinition materialSet;
    try {
        materialSet.materials.reserve(DefaultVehicleMaterialNaturalIdCount);
    } catch (const std::bad_alloc &) {
        return 0;
    }
    TmnfFormat::ClassicArchiveReader archive;
    u32 rootClassId = 0u;
    u32 elementClassId = 0u;
    u32 serializationVersion = 0u;
    u32 allocationIncrement = 0u;
    u32 materialCount = 0u;
    if (!archive.Open(bytes.data(), bytes.size(), 0u) ||
        !archive.Seek(bodyOffset) ||
        !archive.ReadU32(rootClassId) || rootClassId != TMNF_CLASS_CMwRefBuffer ||
        !archive.ReadU32(elementClassId) ||
        elementClassId != TMNF_CLASS_CSceneVehicleMaterial ||
        !archive.ReadU32(serializationVersion) || serializationVersion != 1u ||
        !archive.ReadU32(allocationIncrement) || allocationIncrement == 0u ||
        !archive.ReadU32(materialCount) || materialCount == 0u ||
        materialCount > DefaultVehicleMaterialNaturalIdCount) {
        return 0;
    }
    u32 previousNodeReference = 0u;
    for (u32 materialIndex = 0u;
         materialIndex < materialCount;
         materialIndex++) {
        u32 nodeReference = 0u;
        u32 nodeClassId = 0u;
        VehicleMaterialDefinition material;
        if (!archive.ReadU32(nodeReference) ||
            nodeReference <= previousNodeReference ||
            !archive.ReadU32(nodeClassId) ||
            nodeClassId != TMNF_CLASS_CSceneVehicleMaterial ||
            !parse_vehicle_material_chunks(archive, &material)) {
            return 0;
        }
        previousNodeReference = nodeReference;
        materialSet.materials.push_back(material);
    }
    u32 rootEndMarker = 0u;
    if (!archive.ReadU32(rootEndMarker) ||
        rootEndMarker != ClassicArchiveEndMarker ||
        archive.Remaining() != 0u) {
        return 0;
    }
    materialSet.materialIndexByNaturalId.assign(
            DefaultVehicleMaterialNaturalIdCount,
            0u);
    for (u32 i = 0u; i < materialSet.materials.size(); i++) {
        materialSet.materialIndexByNaturalId[
                materialSet.materials[i].naturalId] = i;
    }
    packData->materials = std::move(materialSet);
    return 1;
}

static int parse_default_vehicle_fake_contact_texture(
        const std::vector<uint8_t> &bytes,
        ReplayVehicleSourceDefinition *packData) {
    if (packData == nullptr || !packData->materials.has_value()) {
        return 0;
    }
    std::optional<TgaFormat::TrueColorImage> image =
            TgaFormat::DecodeUncompressedTrueColor(bytes.data(), bytes.size());
    if (!image.has_value() ||
        !image->HasDimensions(
                static_cast<std::uint16_t>(VehicleFakeContactTextureWidth),
                static_cast<std::uint16_t>(VehicleFakeContactTextureHeight),
                static_cast<std::uint8_t>(
                        VehicleFakeContactTextureBytesPerPixel * 8u))) {
        return 0;
    }
    VehicleFakeContactTextureDefinition texture;
    texture.width = image->width;
    texture.height = image->height;
    texture.rgbPixels = std::move(image->storedPixels);
    packData->materials->fakeContactTexture = std::move(texture);
    return 1;
}

static int parse_default_vehicle_particle_models(
        CPlugFilePack &pack,
        ReplayVehicleSourceDefinition *packData) {
    if (packData == nullptr) return 0;
    std::unordered_set<std::string> seen;
    std::vector<VehicleParticleModelAssetDefinition> models;
    try {
        for (const VehicleParticleEmitterDefinition &emitter :
             packData->particleEmitters) {
            for (const std::string &path : emitter.particleModelPaths) {
                if (path.empty() || !seen.insert(path).second) continue;
                VehicleParticleModelAssetDefinition asset;
                asset.sourcePath = path;
                std::array<char, 2048u> selectedPath{};
                const std::string vehiclePath = "Vehicles\\" + path;
                if ((!pack.SelectedPathForPlainRef(
                              path.c_str(), selectedPath.data(),
                              selectedPath.size()) &&
                     !pack.SelectedPathForPlainRef(
                              vehiclePath.c_str(), selectedPath.data(),
                              selectedPath.size())) ||
                    pack.FindFileDescByPath(selectedPath.data()) == nullptr) {
                    return 0;
                }
                const CPlugFileFidContainer_SFileDesc *file =
                        pack.FindFileDescByPath(selectedPath.data());
                StaticSolidArchiveLoadSession archive;
                CGameCtnReplayStaticSolidDecodedPayload decoded;
                CGameCtnReplayStaticSolidArchiveDecodeStats stats;
                if (!archive.InstallPackSource(pack) ||
                    !archive.DecodePackFilePayloadWithStreamFeedback(
                            pack, *file, 0u, 1u, path.c_str(),
                            selectedPath.data(), &decoded, &stats) ||
                    !decoded.IsReady() ||
                    !CGameCtnReplayStaticSolidArchivePayloadReader::
                            ParseParticleModelDefinitions(
                                    decoded.Bytes(), decoded.ByteCount(),
                                    &pack,
                                    &asset.model)) {
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                        std::fprintf(stderr,
                                     "vehicle particle model parse failed: %s "
                                     "selected=%s\n",
                                     path.c_str(), selectedPath.data());
                    }
                    return 0;
                }
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr,
                                 "vehicle particle model=%s selected=%s types=%zu\n",
                                 path.c_str(), selectedPath.data(),
                                 asset.model.particleTypes.size());
                }
                models.push_back(std::move(asset));
            }
        }
    } catch (const std::bad_alloc &) {
        return 0;
    }
    packData->particleModels = std::move(models);
    return 1;
}

std::optional<DefaultVehiclePackData>
DefaultVehiclePackArchive::LoadFromPack(
        CPlugFilePack &pack) {
    std::optional<InstalledVehicleAssetGraph> assets =
            InstalledVehicleAssetGraph::ResolveFromPack(pack);
    return assets.has_value()
            ? LoadFromPack(pack, *assets)
            : std::nullopt;
}

std::optional<DefaultVehiclePackData>
DefaultVehiclePackArchive::LoadFromPack(
        CPlugFilePack &pack,
        const InstalledVehicleAssetGraph &assets) {
// GCC's -Wmaybe-uninitialized produces a false positive here: it cannot prove
// that the nested std::optional<VehicleMaterialSetDefinition> inside `result`
// only ever holds a fully constructed VehicleFakeContactTextureDefinition
// vector. Clang does not emit this warning and does not support the flag, so
// the suppression is scoped to GCC only.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
    if (!assets.IsComplete()) {
        return std::nullopt;
    }
    try {
        std::vector<uint8_t> carBytes;
        std::vector<uint8_t> materialBytes;
        std::vector<uint8_t> structBytes;
        std::vector<uint8_t> tuningBytes;
        std::vector<uint8_t> fakeContactTextureBytes;
        DefaultVehiclePackData result;
        const bool loaded =
                extract_pack_path_bytes(
                        pack, assets.tuning.selectedPath.c_str(), &tuningBytes) &&
                extract_pack_path_bytes(pack, assets.mobil.selectedPath.c_str(),
                                        &carBytes) &&
                extract_pack_path_bytes(pack, assets.materials.selectedPath.c_str(),
                                        &materialBytes) &&
                extract_pack_path_bytes(pack, assets.vehicleStruct.selectedPath.c_str(),
                                        &structBytes) &&
                extract_pack_path_bytes(
                        pack,
                        assets.fakeContactTexture.selectedPath.c_str(),
                        &fakeContactTextureBytes) &&
                parse_default_vehicle_mobil_member(carBytes, &result.vehicle) &&
                parse_default_vehicle_materials_member(materialBytes,
                                                       &result.vehicle) &&
                parse_default_vehicle_struct_member(structBytes,
                                                    &result.vehicle) &&
                CGameCtnReplayStaticSolidArchivePayloadReader::
                        ParseVehicleStructDefinitions(
                                structBytes.data(),
                                static_cast<u32>(structBytes.size()),
                                &pack,
                                &result.vehicle) &&
                parse_default_vehicle_particle_models(
                        pack, &result.vehicle) &&
                parse_default_vehicle_fake_contact_texture(
                        fakeContactTextureBytes, &result.vehicle);
        if (loaded) parse_default_vehicle_environments(carBytes, pack, &result.vehicle);
        std::optional<ReplayVehicleTuningDefinition> tuning =
                VehicleTuningArchive::Decode(tuningBytes);
        if (!loaded || !tuning.has_value()) {
            return std::nullopt;
        }
        result.tuning = std::move(*tuning);
        return result;
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
}
