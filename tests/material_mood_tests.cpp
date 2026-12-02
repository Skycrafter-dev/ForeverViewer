#include "app/viewer/material_mood.h"
#include "app/viewer/native_scene_fx_capabilities.h"
#include "app/viewer/native_render_device.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/world_light_binding.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/fixed_advertising_archive.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"
#include "format/static_solid/static_solid_archive_shader_reader.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;
constexpr std::uint32_t Null = 0xffffffffu;
constexpr std::uint32_t End = 0xfacade01u;

void Word(Bytes &bytes, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(value >> (8u * i));
}

void Text(Bytes &bytes, const std::string &value) {
    Word(bytes, value.size());
    bytes.insert(bytes.end(), value.begin(), value.end());
}

Bytes Gbx(std::uint32_t classId, const std::vector<std::string> &references,
          const Bytes &body, unsigned inlineNodes = 0u) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(bytes, classId);
    Word(bytes, 0u);
    Word(bytes, references.size() + 1u + inlineNodes);
    Word(bytes, references.size());
    if (!references.empty()) {
        Word(bytes, 0u);
        Word(bytes, 0u);
        for (std::size_t i = 0; i < references.size(); ++i) {
            Word(bytes, 1u);
            Text(bytes, references[i]);
            Word(bytes, i + 1u);
            Word(bytes, 1u);
            Word(bytes, 0u);
        }
    }
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}

Bytes ShaderBody(std::uint32_t blend, std::uint16_t visible) {
    Bytes body;
    for (auto word : {0x09002016u, 0xb0038800u, 0u, 0u, Null}) Word(body, word);
    body.push_back(visible & 255u);
    body.push_back(visible >> 8u);
    for (auto word : {0x09026002u, 0u, 0x09026008u, blend, 0x007f007fu, End}) Word(body, word);
    return body;
}

Bytes Shader(std::uint32_t blend, std::uint16_t visible) {
    return Gbx(TMNF_CLASS_CPlugShaderApply, {}, ShaderBody(blend, visible));
}

Bytes Model(std::uint32_t day, std::uint32_t night, bool multipleDevices = false) {
    Bytes body;
    for (auto word : {0x0907900du, Null, multipleDevices ? 2u : 1u}) Word(body, word);
    if (multipleDevices) {
        for (auto word : {0u, 1u, 1u, 1u, 1u}) Word(body, word);
    }
    // The saved active slot deliberately names the night shader. IsNight=0
    // must select the following day FID rather than replay that cached slot.
    for (auto word : {0x03000003u, 1u, 2u, day, night, 0u, End}) Word(body, word);
    return Gbx(TMNF_CLASS_CPlugMaterial, {"Morning.Shader.Gbx", "Evening.Shader.Gbx"}, body);
}

Bytes InheritedModel(const std::string &parent) {
    Bytes body;
    for (auto word : {0x0907900du, 1u, End}) Word(body, word);
    return Gbx(TMNF_CLASS_CPlugMaterial, {parent}, body);
}

void Add(CPlugFilePack &pack, const std::string &name, const Bytes &bytes,
         std::uint32_t classId) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = Null;
    file.name = name;
    file.uncompressedSize = bytes.size();
    file.compressedSize = bytes.size();
    file.offsetRel = pack.bytes.Size();
    file.classId = classId;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size());
    pack.files.push_back(file);
}

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestCachedInlineMaterialShader() {
    for (unsigned devices : {1u, 2u}) {
        Bytes body;
        for (u32 word : {0x0907900du, Null, devices}) Word(body, word);
        for (unsigned device = 0; device < devices; ++device) {
            for (u32 word : {device == 0u ? 0u : 0x03000003u, 0u, 1u}) Word(body, word);
            if (device == 0u) {
                Word(body, TMNF_CLASS_CPlugShaderApply);
                const Bytes shader = ShaderBody(0x06000001u, 0x41u);
                body.insert(body.end(), shader.begin(), shader.end());
            }
            Word(body, Null);
            Word(body, Null);
        }
        Word(body, 0u);
        Word(body, End);
        const Bytes bytes = Gbx(TMNF_CLASS_CPlugMaterial, {}, body, 1u);
        for (std::size_t size = 0; size <= bytes.size(); ++size) {
            CPlugFilePack pack;
            Add(pack, "Inline.Material.Gbx", Bytes(bytes.begin(), bytes.begin() + size),
                TMNF_CLASS_CPlugMaterial);
            const auto decoded = DecodeMaterialRenderArchive(pack, "Inline.Material.Gbx");
            if (!Check(decoded.has_value() == (size == bytes.size()),
                       "cached inline shader rejected its alias or accepted a truncated material")) return false;
            if (!decoded) continue;
            if (!Check(decoded->ShaderClassId() == TMNF_CLASS_CPlugShaderApply &&
                               decoded->ShaderPlainPath().empty() &&
                               decoded->ShaderSelectedPath().empty() &&
                               decoded->ShaderVisibleId() == 0x41u &&
                               decoded->ShaderTextureApplyCount() == 0u &&
                               decoded->ShaderTextureApplySlotsComplete() &&
                               decoded->ShaderPassesComplete() &&
                               decoded->ShaderPasses().empty() &&
                               decoded->EffectiveShaderRequirementFlags() == 0xb0038800u &&
                               !decoded->ShaderDisabled() && decoded->NightVariant() == nullptr &&
                               decoded->ShaderRenderDeviceWord() == (devices == 1u ? 0u : 0x30003u),
                       "cached inline shader was replaced by an absent FID or lost its decoded state")) return false;
        }
    }
    return true;
}

bool TestEncryptedGameSkinFeedbackRouting() {
    CPlugFileFidContainer_SFileDesc file;
    file.classId = TMNF_CLASS_CGameSkin;
    const char *path = "Coast\\GameSkin\\DayTime.GameSkin.gbx";
    bool okay = Check(file.ShouldTryStreamFeedbackExtraction(path),
                      "encrypted GameSkin skipped archive feedback");
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    okay &= Check(!file.ShouldTryStreamFeedbackExtraction(path),
                  "plain GameSkin incorrectly used archive feedback");
    return okay;
}

bool TestMoodArchiveFeedback() {
    using Info = CGameCtnReplayStaticSolidArchiveClassInfo;
    bool okay = true;
    // TMUF 2.12.0: native class initializers and CMwNod::Archive use the
    // immediate CMwNod parent, including for the mood's crypted chunks.
    for (const auto classId : {TMNF_CLASS_CGameCtnDecorationMood,
                               TMNF_CLASS_CHmsAmbientOcc,
                               TMNF_CLASS_CGameAdvertising}) {
        CPlugFileFidContainer_SFileDesc file;
        file.classId = classId;
        const char *path = "Rally/ConstructionDecorationMood/Settings.gbx";
        okay &= Check(file.ShouldTryStreamFeedbackExtraction(path) &&
                              Info::IsKnownNodeClass(classId) &&
                              Info::FeedbackClassId(classId) ==
                                      (classId == TMNF_CLASS_CGameAdvertising
                                               ? TMNF_CLASS_CGameNod
                                               : TMNF_CLASS_CMwNod),
                      "mood or ambient-occlusion extraction omitted native feedback");
        okay &= Check(!file.ShouldTryStreamFeedbackExtraction(nullptr),
                      "mood feedback accepted a missing path");
        for (const auto flag : {CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag,
                                CPlugFileFidContainer_SFileDesc::PublicFileFlag}) {
            file.flags = flag;
            okay &= Check(!file.ShouldTryStreamFeedbackExtraction(path),
                          "plain mood incorrectly requested encryption feedback");
        }
    }
    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        unsigned nodes = 0u;
        unsigned fids = 0u;
        explicit NodeReader(CGameCtnReplayStaticSolidArchiveByteStream &value)
            : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *) override {
            ++nodes;
            return stream.Skip(4u);
        }
        int ReadFidRef(ArchiveNodeReference *) override {
            ++fids;
            return stream.Skip(4u);
        }
    };
    struct Case {
        u32 classId, chunkId, info, nodes, fids;
        Bytes bytes;
    };
    Bytes skin;
    Word(skin, 0u);
    Word(skin, Null);
    Text(skin, "Mood/Day");
    Bytes legacyAdvertising;
    Text(legacyAdvertising, "obsolete");
    Text(legacyAdvertising, "settings");
    Bytes advertisementFids;
    Word(advertisementFids, 13u);
    for (u32 index = 0u; index < 13u; ++index) Word(advertisementFids, index + 1u);
    Bytes advertisingString;
    Text(advertisingString, "embedded 0x0303d001 is not a chunk");
    Bytes advertisingId;
    Word(advertisingId, 3u);
    Word(advertisingId, Null);
    const std::vector<Case> cases{
        {TMNF_CLASS_CGameCtnDecorationMood, 0x0303a000u, 3u, 0u, 0u, Bytes(20u)},
        {TMNF_CLASS_CGameCtnDecorationMood, 0x0303a001u, 3u, 1u, 0u, skin},
        {TMNF_CLASS_CGameCtnDecorationMood, 0x0303a002u, 3u, 0u, 0u, Bytes(20u)},
        {TMNF_CLASS_CGameCtnDecorationMood, 0x0303a003u, 1u, 0u, 0u, Bytes(4u)},
        {TMNF_CLASS_CGameCtnDecorationMood, 0x0303a004u, 3u, 0u, 1u, Bytes(4u)},
        {TMNF_CLASS_CGameCtnDecorationMood, 0x0303a005u, 3u, 1u, 0u, Bytes(4u)},
        {TMNF_CLASS_CHmsAmbientOcc, 0x06026000u, 3u, 0u, 0u, Bytes(24u)},
        {TMNF_CLASS_CGameAdvertising, 0x0303d000u, 1u, 0u, 0u, legacyAdvertising},
        {TMNF_CLASS_CGameAdvertising, 0x0303d001u, 3u, 0u, 13u, advertisementFids},
        {TMNF_CLASS_CGameAdvertising, 0x0303d002u, 1u, 0u, 13u, advertisementFids},
        {TMNF_CLASS_CGameAdvertising, 0x0303d003u, 3u, 0u, 0u, Bytes(4u)},
        {TMNF_CLASS_CGameAdvertising, 0x0303d004u, 3u, 0u, 0u, advertisingString},
        {TMNF_CLASS_CGameAdvertising, 0x0303d005u, 7u, 0u, 1u, Bytes(4u)},
        {TMNF_CLASS_CGameAdvertising, 0x03008000u, 3u, 0u, 0u, advertisingId},
    };
    for (const auto &test : cases) {
        okay &= Check(Info::ChunkInfo(test.classId, test.chunkId) == test.info,
                      "mood archive flags differ from the native GetChunkInfo");
        for (u32 length = 0u; length <= test.bytes.size(); ++length) {
            StaticSolidArchivePayload payload{};
            payload.payloadUncompressedSize = length;
            CGameCtnReplayStaticSolidArchiveByteStream stream;
            stream.OpenDecodedPayload(&payload, test.bytes.data(), length);
            NodeReader refs(stream);
            CGameCtnReplayStaticSolidArchiveCMwIdState identifiers;
            CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
            context.byteStream = &stream;
            context.nodeRefs = &refs;
            context.cmwIdState = &identifiers;
            const bool parsed = CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                    context, test.classId, test.chunkId);
            okay &= Check(parsed == (length == test.bytes.size()),
                          "mood archive accepted truncation or rejected a complete chunk");
            if (parsed) {
                okay &= Check(stream.Offset() == test.bytes.size() &&
                                      refs.nodes == test.nodes && refs.fids == test.fids,
                              "mood archive did not follow the native field/reference sequence");
            }
        }
        okay &= Check(!CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
                              {}, test.classId, test.chunkId),
                      "mood chunk accepted a missing stream");
    }
    return okay;
}

bool TestCompleteMoodArchives() {
    Bytes ambient;
    Word(ambient, TMNF_CLASS_CHmsAmbientOcc);
    ambient.resize(ambient.size() + 24u, 0u);
    Word(ambient, End);
    Bytes mood;
    Word(mood, 0x0303a000u);
    mood.resize(mood.size() + 20u, 0u);
    for (const auto word : {0x0303a001u, 0u, 1u}) Word(mood, word);
    Text(mood, "Mood/Day");
    Word(mood, 0x0303a002u);
    mood.resize(mood.size() + 20u, 0u);
    for (const auto word : {0x0303a003u, 0u, 0x0303a004u, 2u,
                            0x0303a005u, 3u, u32(TMNF_CLASS_CHmsAmbientOcc)}) {
        Word(mood, word);
    }
    mood.insert(mood.end(), ambient.begin(), ambient.end());
    Word(mood, End);
    Bytes advertising;
    for (auto word : {0x03008000u, 3u, Null, 0x0303d000u}) Word(advertising, word);
    Text(advertising, "old");
    Text(advertising, "config");
    for (auto word : {0x0303d001u, 2u, 1u, 2u, 0x0303d002u, 1u, 1u,
                     0x0303d003u, 2u, 0x0303d004u}) Word(advertising, word);
    Text(advertising, "config");
    for (auto word : {0x0303d005u, 2u, End}) Word(advertising, word);
    bool okay = true;
    for (const auto &bytes : {
                 Gbx(TMNF_CLASS_CHmsAmbientOcc, {}, ambient),
                 Gbx(TMNF_CLASS_CGameCtnDecorationMood,
                     {"Day.GameSkin.gbx", "World.PackLightMap.gbx"}, mood, 1u),
                 Gbx(TMNF_CLASS_CGameAdvertising, {"Registered.dds", "Settings.xml"},
                     advertising)}) {
        auto parse = [](const Bytes &data, u32 size) {
            StaticSolidArchivePayload payload{};
            payload.payloadUncompressedSize = size;
            StaticSolidArchiveLoadSession store{};
            const bool parsed = CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
                    payload, data.data(), size, &store, nullptr,
                    StaticSolidArchiveId::Invalid(), nullptr);
            store.Free();
            return parsed;
        };
        for (u32 size = 0u; size <= bytes.size(); ++size) {
            okay &= Check(parse(bytes, size) == (size == bytes.size()),
                          "mood root accepted truncation or lost inline/external references");
        }
        auto trailing = bytes;
        Word(trailing, 0u);
        okay &= Check(!parse(trailing, trailing.size()),
                      "mood root silently accepted undecoded trailing bytes");
    }
    return okay;
}

bool TestDeviceMoodSelection() {
    for (std::uint32_t lightMapQuality : {1u, 2u, 3u}) {
        forevervalidator::config::SystemConfigDisplay display;
        display.lightMapQuality = lightMapQuality;
        display.activeProfileName = "user";
        display.screenWidth = 1920u;
        display.antiAliasQuality = 5u;
        display.motionBlur = true;
        foreverviewer::ApplyParityDisplayTarget(display);
        if (!Check(display.shaderQuality == 4u && display.textureQuality == 3u &&
                display.shadowQuality == 5u && display.anisotropicFilterQuality == 5u &&
                display.lightMapQuality == 1u && display.lightMapCompute == 2u &&
                display.lightFromMap == 2u && display.vehicleQuality == 3u &&
                display.vehicleParticleQuality == 3u && display.postProcessQuality == 1u &&
                display.geometryDetailScale == 1.0f && display.zClipMode == 0u &&
                display.waterGeometry && display.stadiumWaterGeometry && display.treeAlwaysHighQuality &&
                display.postProcessEffects && display.bloom && !display.colorEffects &&
                display.antiAliasQuality == 0u && !display.motionBlur &&
                display.activeProfileName == "user" && display.screenWidth == 1920u,
                "parity defaults lost the 2048 light maps, user identity, highest quality or exclusions")) return false;
    }
    const CPlugMaterial::DeviceScope parityDevice(
            foreverviewer::NativeConfiguredRenderDevice(4u));
    bool okay = Check(!MaterialRenderDefinition().ArchivedDeviceWords(),
                      "unparsed device table became an empty known table");
    CPlugFilePack pack;
    Add(pack, "Morning.Shader.Gbx", Shader(0x06000001u, 0x101u), TMNF_CLASS_CPlugShaderApply);
    Add(pack, "Evening.Shader.Gbx", Shader(0x06000021u, 1u), TMNF_CLASS_CPlugShaderApply);
    Add(pack, "Model.Material.Gbx", Model(1u, 2u, true), TMNF_CLASS_CPlugMaterial);
    Add(pack, "Child.Material.Gbx", InheritedModel("Model.Material.Gbx"), TMNF_CLASS_CPlugMaterial);
    Bytes distinguishing;
    for (u32 word : {0x0907900du, Null, 3u}) Word(distinguishing, word);
    // Disk words are byte-reversed to the comparison representation. The
    // old VHigh key incorrectly selected Evening instead of PC3 High Morning.
    for (u32 key : {0x01000003u, 0x03000003u, 0x04000003u}) {
        const bool veryHigh = key == 0x04000003u;
        for (u32 word : {key, 1u, veryHigh ? 2u : 1u, veryHigh ? 2u : 1u, veryHigh ? 1u : 2u})
            Word(distinguishing, word);
    }
    Word(distinguishing, 0u);
    Word(distinguishing, End);
    Add(pack, "Quality.Material.Gbx",
            Gbx(TMNF_CLASS_CPlugMaterial, {"Morning.Shader.Gbx", "Evening.Shader.Gbx"}, distinguishing),
            TMNF_CLASS_CPlugMaterial);
    const auto quality = DecodeMaterialRenderArchive(pack, "Quality.Material.Gbx");
    okay &= Check(quality && quality->ShaderRenderDeviceWord() == 0x00030003u &&
            quality->ShaderPlainPath() == "Morning.Shader.Gbx" && quality->NightVariant() &&
            quality->NightVariant()->ShaderPlainPath() == "Evening.Shader.Gbx",
            "PC3 High archive selection used the unused VHigh file default");
    auto definition = DecodeMaterialRenderArchive(pack, "Child.Material.Gbx");
    if (!Check(definition && definition->NightVariant(), "day/night shader variants were not decoded")) return false;
    okay &= Check(definition->ShaderPlainPath() == "Morning.Shader.Gbx" &&
                          definition->ShaderApplyField() == 0x06000001u &&
                          definition->ShaderVisibleId() == 0x101u &&
                          definition->ShaderRenderDeviceWord() == 0x00030003u,
                      "day selection used the cached slot or wrong device");
    okay &= Check(definition->ArchivedDeviceWords() ==
                          std::optional<std::vector<u32>>({{0u, 0x00030003u}}),
                      "inherited device table lost archive order or entries");
    for (std::uint32_t quality = 0u; quality <= 4u; ++quality) {
        const auto device = foreverviewer::NativeConfiguredRenderDevice(quality);
        const auto expected = quality == 0u ? PlugRenderDevice_PC0 :
                quality == 1u ? PlugRenderDevice_PC1 : quality == 2u ? PlugRenderDevice_PC2 : PlugRenderDevice_PC3;
        okay &= Check(device.device == expected &&
                device.subDevice == (quality == 2u ? 0xffu : 0u) &&
                device.quality == (quality == 3u ? PlugRenderQuality_Low :
                        quality == 4u ? PlugRenderQuality_High : PlugRenderQuality_VHigh),
                "configured device did not follow ApplySystemConfig");
        CPlugMaterial::DeviceScope scope(device);
        const auto selected = DecodeMaterialRenderArchive(pack, "Child.Material.Gbx");
        okay &= Check(selected && selected->ShaderRenderDeviceWord() == (quality == 4u ? 0x30003u : 0u),
                "archive decode ignored its device scope or selected a newer quality");
    }
    const auto restored = DecodeMaterialRenderArchive(pack, "Child.Material.Gbx");
    okay &= Check(restored && restored->ShaderRenderDeviceWord() == 0x30003u,
            "archive decode leaked a device scope");
    if (!definition->ArchivedDeviceWords()) return false;
    const foreverviewer::NativeSceneFxDeviceCapability legacyDevice{};
    okay &= Check(foreverviewer::NativeSceneFxLastCompatibleDeviceIndex(
                          *definition->ArchivedDeviceWords(), legacyDevice) ==
                          std::optional<std::size_t>(0u) &&
                          !foreverviewer::NativeSceneFxLastCompatibleDeviceIndex(
                                  {definition->ShaderRenderDeviceWord()},
                                  legacyDevice),
                      "hardware compatibility used the selected shader only");
    const auto *night = definition->NightVariant();
    okay &= Check(night->ArchivedDeviceWords() ==
                          definition->ArchivedDeviceWords(),
                      "night variant lost the complete device table");
    okay &= Check(night->ShaderPlainPath() == "Evening.Shader.Gbx" &&
                          night->ShaderApplyField() == 0x06000021u &&
                          night->ShaderVisibleId() == 1u && !night->NightVariant(),
                      "night shader state was lost or recursively duplicated");
    CPlugMaterial material;
    material.SetReplayRenderDefinition(*definition);
    okay &= Check(material.ReplayRenderDefinition().NightVariant() != nullptr &&
                          material.ReplayRenderDefinition().NightVariant()->ShaderApplyField() == 0x06000021u,
                      "material installation lost the night variant");
    for (const auto slots : {std::array<std::uint32_t, 2>{1u, 1u},
                             std::array<std::uint32_t, 2>{Null, 2u},
                             std::array<std::uint32_t, 2>{1u, Null},
                             std::array<std::uint32_t, 2>{Null, Null}}) {
        CPlugFilePack variantPack;
        Add(variantPack, "Morning.Shader.Gbx", Shader(0x06000001u, 0x101u), TMNF_CLASS_CPlugShaderApply);
        Add(variantPack, "Evening.Shader.Gbx", Shader(0x06000021u, 1u), TMNF_CLASS_CPlugShaderApply);
        Add(variantPack, "Model.Material.Gbx", Model(slots[0], slots[1]), TMNF_CLASS_CPlugMaterial);
        const auto decoded = DecodeMaterialRenderArchive(variantPack, "Model.Material.Gbx");
        okay &= Check(decoded.has_value(), "valid null/shared shader slot failed");
        if (!decoded) continue;
        okay &= Check(decoded->ShaderDisabled() == (slots[0] == Null), "null day shader rendered");
        if (slots[0] == slots[1]) {
            okay &= Check(!decoded->NightVariant(), "identical slots duplicated a material");
        } else {
            okay &= Check(decoded->NightVariant() &&
                                  decoded->NightVariant()->ShaderDisabled() == (slots[1] == Null),
                          "null night shader selection was not retained");
        }
    }
    return okay;
}

bool TestPc3HighIsNotVeryHigh() {
    CPlugFilePack pack;
    Add(pack, "Morning.Shader.Gbx", Shader(0x06000001u, 1u), TMNF_CLASS_CPlugShaderApply);
    Add(pack, "Evening.Shader.Gbx", Shader(0x06000021u, 1u), TMNF_CLASS_CPlugShaderApply);
    Bytes body;
    for (auto word : {0x0907900du, Null, 4u}) Word(body, word);
    for (auto key : {0u, 0x01000003u, 0x03000003u, 0x04000003u}) {
        const u32 fid = key == 0x03000003u ? 2u : 1u;
        for (auto word : {key, 1u, fid, fid, fid}) Word(body, word);
    }
    Word(body, 0u);
    Word(body, End);
    Add(pack, "Quality.Material.Gbx", Gbx(TMNF_CLASS_CPlugMaterial,
            {"Morning.Shader.Gbx", "Evening.Shader.Gbx"}, body), TMNF_CLASS_CPlugMaterial);
    for (const auto quality : {PlugRenderQuality_Low, PlugRenderQuality_High,
                               PlugRenderQuality_VHigh}) {
        // Native clears the hardware subdevice for PC3, retaining quality.
        const CPlugMaterial::DeviceScope scope({PlugRenderDevice_PC3, 0x10u, quality});
        const auto selected = DecodeMaterialRenderArchive(pack, "Quality.Material.Gbx");
        const bool high = quality == PlugRenderQuality_High;
        if (!Check(selected && selected->ShaderRenderDeviceWord() ==
                        (0x30000u | static_cast<u32>(quality)) &&
                        selected->ShaderPlainPath() ==
                                (high ? "Evening.Shader.Gbx" : "Morning.Shader.Gbx"),
                   "PC3 Low/High/VeryHigh archive selection lost the native quality key")) return false;
    }
    return true;
}

bool TestBitmapSamplerDefaults() {
    for (const auto chunk : {0x09011014u, 0x09011015u, 0x09011018u, 0x09011022u}) {
        for (float bias : {-1.0f, 0.0f, 0.75f}) {
            CPlugFilePack pack;
            std::uint32_t biasBits = 0u;
            std::memcpy(&biasBits, &bias, sizeof(bias));
            Bytes bitmap;
            // Distinct adjacent alpha-fade/bump/border values catch offsets.
            for (auto word : {chunk, Null, 0x11f40000u, 0x04640003u,
                              0x3f000000u, 0x40800000u, biasBits, 0xff123456u,
                              0x09011019u, 0x3eb33333u, End})
                Word(bitmap, word);
            Add(pack, "Fence.Texture.Gbx", Gbx(TMNF_CLASS_CPlugBitmap, {}, bitmap),
                TMNF_CLASS_CPlugBitmap);
            Bytes shader;
            for (auto word : {0x09002016u, 0xb0038800u, 0u, 0u, Null}) Word(shader, word);
            shader.push_back(1u);
            shader.push_back(0u);
            for (auto word : {0x09026002u, 1u, 2u, std::uint32_t(TMNF_CLASS_CPlugBitmapApply),
                              0x0907e008u, 1u, 1u}) Word(shader, word);
            Text(shader, "FenceA");
            for (auto word : {1u, 0x1605u, 0x3e800000u, 0x09047007u, 0u, 0u})
                Word(shader, word);
            shader.push_back(0u);
            for (auto word : {0x09047009u, 0u, 0x09012004u, 1u, End,
                              0x09026008u, 0x06000021u, 0x007f007fu, End})
                Word(shader, word);
            Add(pack, "Fence.Shader.Gbx",
                Gbx(TMNF_CLASS_CPlugShaderApply, {"Fence.Texture.Gbx"}, shader),
                TMNF_CLASS_CPlugShaderApply);
            const auto decoded = DecodeShaderRenderArchive(pack, "Fence.Shader.Gbx");
            if (!Check(decoded && decoded->Bitmaps().size() == 1u,
                       "bitmap sampler fixture failed to decode")) return false;
            const auto &result = decoded->Bitmaps()[0];
            if (!Check(result.archivedBitmapMipMapLodBias == bias &&
                               result.archivedBumpScale == 4.0f &&
                               result.archivedBumpMipScale == 0.35f &&
                               result.archivedMipMapLodBias == 0.25f &&
                               result.archivedFlags4c == 0x11f40000u &&
                               result.archivedFlags50 == 0x04640003u &&
                               result.archivedSamplerFlags == 0x1605u,
                       "bitmap defaults were skipped or conflated with keeper state")) return false;
        }
    }
    return true;
}

bool TestViewerMoodSelection() {
    namespace sandbox = forevervalidator::experimental;
    sandbox::PhysicsSandboxRenderMaterial day;
    day.id = 17u;
    day.shaderPath = "Morning";
    day.shaderDisabled = true;
    sandbox::PhysicsSandboxRenderMaterial night;
    night.shaderPath = "Evening";
    night.shaderApplyField = 0x06000021u;
    night.bitmaps.resize(1u);
    night.bitmaps[0].imageSourcePath = "DistinctNightImage";
    night.bitmaps[0].archivedSamplerFlags = 0x1655u;
    night.bitmaps[0].archivedSamplerBorderColor = 0xa17fc20bu;
    day.nightVariant = std::make_shared<const sandbox::PhysicsSandboxRenderMaterial>(night);
    sandbox::PhysicsSandboxRenderScene source;
    source.materials = {day, night};
    auto scene = source;
    foreverviewer::ApplyMaterialMood(&scene, false);
    bool okay = Check(scene.materials[0].shaderDisabled && scene.materials[0].shaderPath == "Morning",
                      "day selection changed the source material");
    foreverviewer::ApplyMaterialMood(&scene, true);
    okay &= Check(scene.materials[0].id == 17u &&
                          scene.materials[0].shaderPath == "Evening" &&
                          !scene.materials[0].shaderDisabled &&
                          scene.materials[0].shaderApplyField == 0x06000021u &&
                          scene.materials[0].bitmaps[0].imageSourcePath == "DistinctNightImage" &&
                          scene.materials[0].bitmaps[0].archivedSamplerFlags == 0x1655u &&
                          scene.materials[0].bitmaps[0].archivedSamplerBorderColor == 0xa17fc20bu &&
                          source.materials[0].shaderPath == "Morning" &&
                          scene.materials[1].shaderPath == "Evening",
                      "night selection lost bindings, changed identity, or mutated the shared source");
    foreverviewer::ApplyMaterialMood(&scene, true);
    foreverviewer::ApplyMaterialMood(nullptr, true);
    return okay;
}

bool TestInlineShaderClassRetention() {
    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        explicit NodeReader(CGameCtnReplayStaticSolidArchiveByteStream &value)
            : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *reference) override {
            *reference = ArchiveNodeReference::Invalid();
            return stream.Skip(4u);
        }
    };
    for (u32 requirements : {0xb003f800u, 0xb0038800u, 0xb003fc00u}) {
        Bytes bytes;
        for (u32 word : {requirements, 0xfff0u, 0u, Null}) Word(bytes, word);
        bytes.insert(bytes.end(), {0x41u, 0u});
        StaticSolidArchivePayload payload{};
        payload.payloadUncompressedSize = bytes.size();
        CGameCtnReplayStaticSolidArchiveByteStream stream;
        stream.OpenDecodedPayload(&payload, bytes.data(), bytes.size());
        CGameCtnReplayStaticSolidArchiveCMwIdState ids;
        StaticSolidArchiveLoadSession store{};
        NodeReader refs(stream);
        const auto identity = CGameCtnReplayStaticSolidArchiveNodeIdentity::
                FromIndexAndArchiveIndex(0u, 1u);
        if (!Check(CGameCtnReplayStaticSolidArchiveShaderReader::ParseCPlugShaderChunk(
                           &stream, &ids, TMNF_CLASS_CPlugShaderApply, 0x09002016u,
                           identity.Payload(), ArchiveNodeReference::FromIndex(1u), &store, &refs),
                   "inline shader requirement chunk failed to decode")) return false;
        const auto *shader = store.MutableArchiveGraph().SurfaceGraph().FindShaderDefinition(identity);
        if (!Check(shader && shader->Render().ShaderClassId() == TMNF_CLASS_CPlugShaderApply &&
                           shader->Render().ShaderRequirementFlags() == requirements &&
                           shader->Render().ShaderFlags() == 0xfff0u &&
                           shader->Render().ShaderVisibleId() == 0x41u &&
                           shader->Render().EffectiveShaderRequirementFlags() == requirements,
                   "inline shader lost the class needed to prepare its requirements")) return false;
    }
    return true;
}

bool TestSamplerBorderArchive() {
    struct NodeReader : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        explicit NodeReader(CGameCtnReplayStaticSolidArchiveByteStream &value)
            : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *) override { return stream.Skip(4u); }
    };
    // Original 0085C680/0085C090 output, indexed by (U*16 + V*4 + W).
    constexpr std::uint64_t borderCases = 0xfffff888f888f888ull;
    for (std::uint32_t extra : {0u, 1u, 0x80u, 0x81u, 0x80000000u,
                                0x80000001u, 0x80000080u, 0x80000081u}) {
        for (unsigned index = 0u; index < 64u; ++index) {
            const bool hasBorder = ((borderCases >> index) & 1u) != 0u;
            const auto flags = extra | ((index / 16u) << 3u) |
                    (((index / 4u) % 4u) << 5u) | ((index % 4u) << 11u) | 4u;
            CPlugFilePack pack;
            Bytes bitmap;
            for (auto word : {0x09011022u, Null, 0x11f40000u, 0x04640003u,
                              0u, 0x3f800000u, 0u, 0xff123456u, End}) Word(bitmap, word);
            Add(pack, "Border.Texture.Gbx", Gbx(TMNF_CLASS_CPlugBitmap, {}, bitmap),
                TMNF_CLASS_CPlugBitmap);
            Bytes shader;
            for (auto word : {0x09002016u, 0xb0038800u, 0u, 0u, Null}) Word(shader, word);
            shader.insert(shader.end(), {1u, 0u});
            for (auto word : {0x09026002u, 1u, 2u, std::uint32_t(TMNF_CLASS_CPlugBitmapApply),
                              0x0907e008u, 1u, 1u}) Word(shader, word);
            const auto samplerBegin = shader.size() - 8u;
            Text(shader, "Diffuse");
            for (auto word : {1u, flags, 0x3e800000u}) Word(shader, word);
            if (hasBorder) Word(shader, 0xa17fc20bu);
            const auto samplerSize = shader.size() - samplerBegin;
            for (u32 length = 0u; length <= samplerSize; ++length) {
                StaticSolidArchivePayload payload{};
                payload.payloadUncompressedSize = length;
                CGameCtnReplayStaticSolidArchiveByteStream stream;
                stream.OpenDecodedPayload(&payload, shader.data() + samplerBegin, length);
                CGameCtnReplayStaticSolidArchiveCMwIdState ids;
                NodeReader refs(stream);
                const bool parsed = CGameCtnReplayStaticSolidArchiveShaderReader::ParseCPlugShaderChunk(
                        &stream, &ids, TMNF_CLASS_CPlugBitmapApply, 0x0907e008u,
                        StaticSolidArchiveId::Invalid(), ArchiveNodeReference::Invalid(), nullptr, &refs);
                if (!Check(parsed == (length == samplerSize) &&
                                   (!parsed || stream.Offset() == samplerSize),
                           "inline sampler border archive lost alignment or accepted truncation")) return false;
            }
            for (auto word : {0x09047007u, 0u, 0u}) Word(shader, word);
            shader.push_back(0u);
            for (auto word : {0x09047009u, 0u, 0x09012004u, 1u, End,
                              0x09026008u, 0x06000021u, 0x007f007fu, End}) Word(shader, word);
            Add(pack, "Border.Shader.Gbx",
                Gbx(TMNF_CLASS_CPlugShaderApply, {"Border.Texture.Gbx"}, shader),
                TMNF_CLASS_CPlugShaderApply);
            const auto decoded = DecodeShaderRenderArchive(pack, "Border.Shader.Gbx");
            if (!Check(decoded && decoded->Bitmaps().size() == 1u,
                       "native sampler border archive failed to decode")) return false;
            const auto &result = decoded->Bitmaps()[0];
            if (!Check(result.archivedSamplerFlags == flags &&
                               result.archivedSamplerBorderColor == (hasBorder ? 0xa17fc20bu : 0u) &&
                               result.archivedMipMapLodBias == 0.25f &&
                               result.archivedTextureOperation == 1u,
                       "sampler border color or following fields differ from native archive")) return false;
        }
    }
    return true;
}

bool TestDecorationMoodEnvironment() {
    forevervalidator::experimental::PhysicsSandboxRenderScene scene;
    bool okay = true;
    for (const std::string environment : {"Stadium", "Alpine", "Speed",
                                          "Rally", "Island", "Coast", "Bay"}) {
        scene.decorationPackName.clear();
        okay &= Check(foreverviewer::DecorationMoodEnvironment(
                              scene, environment) == environment,
                      "legacy scenes lost their mood environment fallback");
        scene.decorationPackName = "Stadium";
        okay &= Check(foreverviewer::DecorationMoodEnvironment(
                              scene, environment) == "Stadium",
                      "block collection replaced the decoration mood owner");
        scene.decorationPackName = environment;
        okay &= Check(foreverviewer::DecorationMoodEnvironment(
                              scene, "Stadium") == environment,
                      "legacy decoration mood owner was ignored");
    }
    return okay;
}

bool TestPlainBitmapSamplerSkip() {
    for (unsigned kind : {0u, 1u, 2u, 5u}) {
        Bytes body;
        for (auto word : {0x09011022u, 1u, 0x0902f000u, kind,
                          3u, 16u, 16u, 3u, 1u,
                          0x3f000000u, 0x3f000000u, 0x3f000000u, 0x3f800000u,
                          0x15c40001u, 0x00440002u, 0u, 0u, 0u, 0u, End}) Word(body, word);
        const auto bytes = Gbx(TMNF_CLASS_CPlugBitmap, {}, body);
        const auto bitmap = DecodeBitmapRenderArchive(bytes.data(), bytes.size(), "Mood\\Clouds.Texture.Gbx");
        // ArchiveLoad (008735f0): unversioned GenRender stores a boolean here.
        if (!Check(bitmap && bitmap->fileGen && bitmap->fileGen->kind == kind &&
                           bitmap->fileGen->integerParameters ==
                                   std::vector<std::uint32_t>({16, 16, kind == 5u ? 4u : 3u}),
                   "standalone mood bitmap lost its native generator")) return false;
        for (unsigned passes : {0u, 1u, 2u}) {
            if (!Check(foreverviewer::NativeWorldSkipsPlainSampler(passes, bitmap->fileGen->kind) ==
                               (passes == 1u && kind == 2u),
                       "plain sampler skip escaped the single-pass GenPlain contract")) return false;
        }
        if (!Check(!DecodeBitmapRenderArchive(bytes.data(), bytes.size()-4, "Clouds.Texture.Gbx"),
                   "truncated bitmap accepted")) return false;
    }
    return Check(!DecodeBitmapRenderArchive(nullptr, 0, nullptr), "null bitmap accepted");
}

bool TestWaterVisibleFilters() {
    for (bool archivedDepth : {false, true}) {
        Bytes body;
        // ArchivePixelUpdateOld22 selects render nodes with update byte 4.
        for (auto word : {0x09011022u, 1u, 0x0902f000u, 0u, 0u, 0u,
                          0x400u, 0u, 0u, 0x3f800000u, 0u, 0u,
                          2u, static_cast<std::uint32_t>(TMNF_CLASS_CPlugBitmapRenderWater),
                          0x09086003u, 0x00100030u, 0x0004000cu,
                          0x0908600au, 0x43960000u}) // Render distance is not fog depth.
            Word(body, word);
        if (archivedDepth) {
            Word(body, 0x09087006u);
            Word(body, 0x534b4950u);
            Word(body, 4u);
            Word(body, 0x41f00000u); // Native fixture's 30-unit fog depth.
        }
        Word(body, End);
        Word(body, End);
        const auto bytes = Gbx(TMNF_CLASS_CPlugBitmap, {}, body, 2u);
        const auto bitmap = DecodeBitmapRenderArchive(
                bytes.data(), bytes.size(), "Mood\\Water.Texture.Gbx");
        if (!Check(bitmap && bitmap->water && bitmap->water->visibleFilters ==
                             std::array<std::uint16_t, 4>{0x30u, 0x10u, 0x0cu, 4u} &&
                             bitmap->water->normalScaleY == (archivedDepth ? 30.0f : 1.0f),
                     "water bitmap discarded visibility filters or fog depth")) return false;
    }
    return true;
}

bool TestCameraRenderFlags() {
    for (auto flags : {0u, 1u, 8u, 9u, 0xffffffffu}) {
        for (bool archived : {false, true}) {
            Bytes body;
            for (auto word : {0x09011022u, 1u, 0x0902f000u, 0u, 0u, 0u,
                              0x400u, 0u, 0u, 0x3f800000u, 0u, 0u,
                              2u, 0x09089000u,
                              0x09089000u, 8u,
                              0x0908600cu, 3u, 0x09091000u,
                              0x0908600eu, 0x7808u, End}) Word(body, word);
            // Legacy chunk 00 and the nested render's post flags are not
            // camera flags. Only camera chunk 01 archives the field at +92.
            if (archived) {
                for (auto word : {0x09089001u, 0x534b4950u, 4u, flags})
                    Word(body, word);
            }
            Word(body, End);
            Word(body, End);
            const auto bytes = Gbx(TMNF_CLASS_CPlugBitmap, {}, body, 3u);
            const auto bitmap = DecodeBitmapRenderArchive(
                    bytes.data(), bytes.size(), "Mood\\Camera.Texture.Gbx");
            if (!Check(bitmap && bitmap->cameraRenderFlags ==
                                 (archived ? flags : 0u) && !bitmap->water &&
                                 bitmap->cameraRenderPostFlags == 0x7800u &&
                                 bitmap->cameraRenderVisibleFilters ==
                                     std::array<std::uint16_t, 4u>{824u, 0u, 824u, 0u},
                       "render camera flags lost archive/default ownership")) return false;
            for (std::size_t size = 0; size < bytes.size(); ++size) {
                if (!Check(!DecodeBitmapRenderArchive(bytes.data(), size,
                                  "Mood\\Camera.Texture.Gbx"),
                           "truncated camera bitmap accepted")) return false;
            }
        }
    }
    return true;
}

bool TestCameraVisibleFilters() {
    for (const std::array<std::uint16_t, 4u> filters : {
                std::array<std::uint16_t, 4u>{0u, 0xffffu, 0u, 0xffffu},
                std::array<std::uint16_t, 4u>{0xabcdu, 0x2345u, 0x6789u, 0xfedcu},
                std::array<std::uint16_t, 4u>{0x338u, 0u, 0xb38u, 0x800u}}) {
        Bytes body;
        for (auto word : {0x09011022u, 1u, 0x0902f000u, 0u, 0u, 0u,
                          0x400u, 0u, 0u, 0x3f800000u, 0u, 0u,
                          2u, 0x09089000u, 0x09086003u}) Word(body, word);
        Word(body, filters[0] | (std::uint32_t(filters[1]) << 16u));
        Word(body, filters[2] | (std::uint32_t(filters[3]) << 16u));
        Word(body, End);
        Word(body, End);
        const auto bytes = Gbx(TMNF_CLASS_CPlugBitmap, {}, body, 3u);
        const auto bitmap = DecodeBitmapRenderArchive(bytes.data(), bytes.size(),
                                                      "Mood\\Visibility.Texture.Gbx");
        if (!Check(bitmap && bitmap->cameraRenderVisibleFilters == filters,
                   "render camera visibility pairs were reordered or narrowed")) return false;
        for (std::size_t size = 0u; size < bytes.size(); ++size) {
            if (!Check(!DecodeBitmapRenderArchive(bytes.data(), size,
                               "Mood\\Visibility.Texture.Gbx"),
                       "truncated render camera visibility accepted")) return false;
        }
    }
    return true;
}

bool TestCameraGutterFlags() {
    for (auto chunk : {0x0908600du, 0x0908600eu}) {
        for (auto postFlags : {0u, 1u, 2u, 0x7802u, 0x7800u, 0xffffffffu}) {
            Bytes body;
            for (auto word : {0x09011022u, 1u, 0x0902f000u, 0u, 0u, 0u,
                              0x400u, 0u, 0u, 0x3f800000u, 0u, 0u,
                              2u, 0x09089000u, chunk, postFlags,
                              0x09086003u, 0x00000338u, 0x08000b38u,
                              0x0908600cu, 3u, 0x09091000u,
                              0x09086003u, 0x00010338u, 0x08080b38u,
                              0x0908600eu, 0x7807u, End, End, End}) Word(body, word);
            const auto bytes = Gbx(TMNF_CLASS_CPlugBitmap, {}, body, 3u);
            const auto bitmap = DecodeBitmapRenderArchive(
                    bytes.data(), bytes.size(), "Mood\\Gutter.Texture.Gbx");
            const auto expected = chunk == 0x0908600du ? postFlags | 0x7800u : postFlags;
            if (!Check(bitmap && bitmap->cameraRenderPostFlags == expected &&
                                 bitmap->cameraRenderFlags == 0u &&
                                 bitmap->cameraRenderVisibleFilters ==
                                     std::array<std::uint16_t, 4u>{824u, 0u, 2872u, 2048u},
                       "camera post flags lost legacy/default or nested ownership")) return false;
            for (std::size_t size = 0; size < bytes.size(); ++size) {
                if (!Check(!DecodeBitmapRenderArchive(bytes.data(), size,
                                  "Mood\\Gutter.Texture.Gbx"),
                           "truncated camera post flags accepted")) return false;
            }
        }
    }
    return true;
}

bool TestMaterialVisibleOverride() {
    const auto custom = [](const char *parent, std::uint32_t flags,
                           std::uint16_t mask, std::uint16_t value,
                           std::uint32_t requirement = 0u,
                           std::uint32_t shaderFlags = 0u) {
        Bytes body;
        for (auto word : {0x09079007u, 2u, 0x0903a000u,
                          0x0903a00du, flags, 0u, requirement,
                          shaderFlags}) Word(body, word);
        if ((flags & 1u) != 0u)
            Word(body, mask | (static_cast<std::uint32_t>(value) << 16u));
        for (auto word : {End, 0x0907900du, 1u, End}) Word(body, word);
        return Gbx(TMNF_CLASS_CPlugMaterial, {parent}, body, 1u);
    };
    for (auto childFlags : {1u, 0u, 2u, 3u, 0x80000000u, 0x80000002u}) {
        CPlugFilePack pack;
        Add(pack, "Morning.Shader.Gbx", Shader(0x06000001u, 0x1001u), TMNF_CLASS_CPlugShaderApply);
        Add(pack, "Evening.Shader.Gbx", Shader(0x06000001u, 0x41u), TMNF_CLASS_CPlugShaderApply);
        Add(pack, "Base.Material.Gbx", Model(1u, 2u), TMNF_CLASS_CPlugMaterial);
        Add(pack, "Parent.Material.Gbx", custom("Base.Material.Gbx", 3u, 8u, 8u), TMNF_CLASS_CPlugMaterial);
        Add(pack, "Child.Material.Gbx", custom("Parent.Material.Gbx", childFlags, 4u, 4u), TMNF_CLASS_CPlugMaterial);
        const auto decoded = DecodeMaterialRenderArchive(pack, "Child.Material.Gbx");
        const bool inherit = (childFlags & 0x80000000u) != 0u;
        const auto expected = inherit ? 8u : (childFlags & 1u) != 0u ? 4u : 0u;
        const auto expectedExtra = inherit || (childFlags & 2u) != 0u ? 0x10000u : 0u;
        const std::optional<std::array<u32, 5u>> expectedParameter(
                {{inherit ? 3u : childFlags, 0u,
                  expected | (expected << 16u), 0u, 0u}});
        if (!Check(decoded && decoded->NightVariant() &&
                           decoded->ShaderFlagsParameter() == expectedParameter &&
                           decoded->NightVariant()->ShaderFlagsParameter() == expectedParameter &&
                           decoded->ShaderVisibleId() == (0x1001u | expected) &&
                           decoded->NightVariant()->ShaderVisibleId() == (0x41u | expected) &&
                           decoded->ShaderFlags() == expectedExtra &&
                           decoded->NightVariant()->ShaderFlags() == expectedExtra,
                   "custom shader flags lost derived/default/mood precedence")) return false;
    }

    CPlugFilePack snapshotPack;
    Add(snapshotPack, "Morning.Shader.Gbx",
        Shader(0x06000001u, 0x1001u), TMNF_CLASS_CPlugShaderApply);
    Add(snapshotPack, "Evening.Shader.Gbx",
        Shader(0x06000001u, 0x41u), TMNF_CLASS_CPlugShaderApply);
    Add(snapshotPack, "Base.Material.Gbx", Model(1u, 2u),
        TMNF_CLASS_CPlugMaterial);
    Add(snapshotPack, "Alpha.Material.Gbx",
        custom("Base.Material.Gbx", 1u, 1u, 1u,
               0xb003f880u, 0x0000fff2u),
        TMNF_CLASS_CPlugMaterial);
    const auto snapshot = DecodeMaterialRenderArchive(
            snapshotPack, "Alpha.Material.Gbx");
    // Control bit 0 changes visibility, not the shader's +0x20 flag word.
    if (!Check(snapshot && snapshot->NightVariant() &&
                       snapshot->ShaderRequirementFlags() == 0xb003f880u &&
                       snapshot->ShaderFlags() == 0u &&
                       snapshot->NightVariant()->ShaderRequirementFlags() ==
                               0xb003f880u &&
                       snapshot->NightVariant()->ShaderFlags() == 0u,
               "custom shader snapshot bypassed native field overrides")) {
        return false;
    }
    for (auto flags : {0u, 0x40u, 0x44u, 0x80000040u}) {
        for (auto requirement : {0xb0039d80u, 0xb0039f80u}) {
            CPlugFilePack pack;
            Add(pack, "Morning.Shader.Gbx", Shader(0x06000001u, 1u), TMNF_CLASS_CPlugShaderApply);
            Add(pack, "Evening.Shader.Gbx", Shader(0x06000001u, 1u), TMNF_CLASS_CPlugShaderApply);
            Add(pack, "Base.Material.Gbx", Model(1u, 2u), TMNF_CLASS_CPlugMaterial);
            Add(pack, "Parent.Material.Gbx", custom("Base.Material.Gbx", 0x44u, 0u, 0u,
                                                    0xb0039f80u, 0xff21u), TMNF_CLASS_CPlugMaterial);
            Add(pack, "Child.Material.Gbx", custom("Parent.Material.Gbx", flags, 0u, 0u,
                                                   requirement, 0xff21u), TMNF_CLASS_CPlugMaterial);
            const auto decoded = DecodeMaterialRenderArchive(pack, "Child.Material.Gbx");
            const bool expected = (flags & 0x80000000u) != 0u ||
                    ((flags & 0x40u) != 0u && (requirement & 0x200u) != 0u);
            if (!Check(decoded && decoded->NightVariant() &&
                               decoded->ShaderTransTreeMipEnabled() == expected &&
                               decoded->NightVariant()->ShaderTransTreeMipEnabled() == expected,
                       "TransTreeMip generator lost custom parameter precedence")) return false;
        }
    }
    return true;
}

bool TestNativeBitmapRenderFrustum() {
    GmFrustum frustum;
    frustum.SetFovY(150.0f, 1.0f, 0.2f, 50000.0f);
    const std::array<float, 4> actual{{frustum.HorizontalSlope(), frustum.VerticalSlope(),
            frustum.NearDistance(), frustum.FarDistance()}};
    const std::array<std::uint32_t, 4> expected{{0x406ed9f2u, 0x406ed9f2u, 0x3e4ccccdu, 0x47435000u}};
    return Check(std::memcmp(actual.data(), expected.data(), sizeof(actual)) == 0,
                 "bitmap render frustum lost native half-angle operation order");
}

bool TestNightProgramDispatch() {
    using foreverviewer::NativeWorldFresnelImageSourcePath;
    using foreverviewer::NativeWorldFresnelTextureIndex;
    using foreverviewer::IsWorldProjectedRgbMaterialShader;
    using foreverviewer::IsWorldSeparateSpecularRgbMaterialShader;
    using foreverviewer::IsVehicleDetailsMaterialShader;
    using foreverviewer::IsWorldSpecularMaterialShader;
    return Check(
            IsWorldProjectedRgbMaterialShader("Techno2\\Media\\Shader\\PDiff_Spec_Nrm Night CSpecSoft PC3.Shader.Gbx") &&
            !IsWorldProjectedRgbMaterialShader("Techno2\\Media\\Shader\\PDiff_Spec_Nrm CSpecSoft PC3.Shader.Gbx") &&
            NativeWorldFresnelImageSourcePath(
                    "Techno2\\Media\\Shader\\PDiff_Spec_Nrm Night CSpecSoft PC3.Shader.Gbx",
                    "Techno2\\Media\\Texture\\Image\\GrassFresnel.tga") ==
                    "Techno2\\Media\\Texture\\Image\\FresnelSpec.dds" &&
            NativeWorldFresnelImageSourcePath(
                    "Techno2\\Media\\Shader\\Grass TLight NoLightGenVP PC3.Shader.Gbx",
                    "Techno2\\Media\\Texture\\Image\\GrassFresnel.tga") ==
                    "Techno2\\Media\\Texture\\Image\\GrassFresnel.tga" &&
            NativeWorldFresnelTextureIndex(
                    "Techno2\\Media\\Shader\\PDiff_Spec_Nrm Night CSpecSoft PC3.Shader.Gbx",
                    4, 13) == 13 &&
            NativeWorldFresnelTextureIndex(
                    "Techno2\\Media\\Shader\\PDiff_Spec_Nrm Night CSpecSoft PC3.Shader.Gbx",
                    4, -1) == 4 &&
            NativeWorldFresnelTextureIndex(
                    "Techno2\\Media\\Shader\\Grass TLight NoLightGenVP PC3.Shader.Gbx",
                    4, 13) == 4 &&
            IsWorldSeparateSpecularRgbMaterialShader("Techno2\\Media\\Shader\\TDiff_Light TSpec_Nrm CSpecSoft PC3.Shader.Gbx") &&
            !IsWorldSeparateSpecularRgbMaterialShader("Techno2\\Media\\Shader\\TDiff_Occ TSpec_Nrm CSpecSoft PC3.Shader.Gbx") &&
            !IsWorldSeparateSpecularRgbMaterialShader("Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft PC3.Shader.Gbx") &&
            IsWorldSpecularMaterialShader("Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx") &&
            IsWorldSpecularMaterialShader("Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft PC3.Shader.Gbx") &&
            IsWorldSpecularMaterialShader("Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft NoLightV PC3.Shader.Gbx") &&
            !IsWorldSpecularMaterialShader("Techno2\\Media\\Shader\\Unrelated.Shader.Gbx") &&
            IsVehicleDetailsMaterialShader("Vehicles\\Media\\Shader\\SportCarDetailsPC3.Shader.Gbx") &&
            IsVehicleDetailsMaterialShader("Vehicles\\Media\\Shader\\SportCarDetailsNightPC3.Shader.Gbx") &&
            !IsVehicleDetailsMaterialShader("Vehicles\\Media\\Shader\\SportCarSkinPC3.Shader.Gbx"),
            "a decoded night shader fell through to the generic renderer");
}

}  // namespace

bool TestFixedAdvertisingArchive() {
    Bytes body;
    Word(body, 0x0303d001u);
    Word(body, 18u);
    std::vector<std::string> refs;
    for (unsigned i = 0; i < 18; ++i) {
        refs.push_back("Image" + std::to_string(i) + ".dds");
        Word(body, i + 1u);
    }
    Word(body, 0x0303d002u);
    Word(body, 1u);
    Word(body, 18u);
    Word(body, End);
    auto bytes = Gbx(TMNF_CLASS_CGameAdvertising, refs, body);
    const std::string path = "Interface\\Advertising\\United.GameAdvertisement.Gbx";
    auto decoded = DecodeFixedAdvertisingArchive(bytes.data(), bytes.size(), path);
    if (!decoded || decoded->imagePaths.size() != 18u ||
        !decoded->ContainsImage("Interface\\Advertising\\Image12.dds") ||
        !decoded->ContainsImage("interface/advertising/image12.dds") ||
        decoded->ContainsImage("Elsewhere\\Image12.dds") ||
        decoded->ContainsImage("Interface\\Advertising\\Image13.dds")) return false;
    decoded->retainAllImages = true;
    if (!decoded->ContainsImage("Interface\\Advertising\\Image17.dds")) return false;
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        if (DecodeFixedAdvertisingArchive(bytes.data(), size, path)) return false;
    }
    bytes.push_back(0u);
    if (DecodeFixedAdvertisingArchive(bytes.data(), bytes.size(), path)) return false;
    bytes.pop_back();
    bytes[9] ^= 1u;
    if (DecodeFixedAdvertisingArchive(bytes.data(), bytes.size(), path)) return false;
    body.clear();
    for (auto word : {0x0303d001u, 1u, 2u, End}) Word(body, word);
    bytes = Gbx(TMNF_CLASS_CGameAdvertising, {"OnlyImage.dds"}, body);
    return !DecodeFixedAdvertisingArchive(bytes.data(), bytes.size(), path);
}

bool TestArchivedCloudImageSelection() {
    using foreverviewer::NativeMoodCloudImageSourcePath;
    constexpr auto Neutral = "Stadium\\Media\\Moods\\StadiumFXCloudsNight.dds";
    constexpr auto Patterned = "Stadium\\Media\\Moods\\StadiumFXClouds.dds";
    // Original Stadium.pak Sunrise/Clouds.Texture.Gbx. Chunk 09011022's
    // external image FID points up one folder, not into Sunrise itself.
    Bytes bytes;
    for (auto word : {
        0x06584247u, 0x55554200u, 0x01100052u, 0x00000009u, 0x00000200u, 0x00000100u,
        0x00000100u, 0x00000100u, 0x00000700u, 0x6e755300u, 0x65736972u, 0x00000000u,
        0x00000001u, 0x00000018u, 0x64617453u, 0x466d7569u, 0x6f6c4358u, 0x4e736475u,
        0x74686769u, 0x7364642eu, 0x00000001u, 0x00000000u, 0x00000000u, 0x09011019u,
        0x3f000000u, 0x0901101cu, 0x3f800000u, 0x3f800000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x0901101eu, 0x00000000u, 0x09011020u, 0x00000000u, 0x09011022u,
        0x00000001u, 0x15d40000u, 0x1e440003u, 0x00000000u, 0x3f800000u, 0x00000000u,
        0x00000000u, 0x09011024u, 0x02000a00u, 0xfacade01u}) Word(bytes, word);
    const auto bitmap = DecodeBitmapRenderArchive(bytes.data(), bytes.size(),
            "Stadium\\Media\\Moods\\Sunrise\\Clouds.Texture.Gbx");
    return Check(bitmap && bitmap->imagePlainPath == Neutral &&
                 NativeMoodCloudImageSourcePath(bitmap->imagePlainPath, Patterned) == Neutral &&
                 NativeMoodCloudImageSourcePath(Neutral, Patterned) == Neutral &&
                 NativeMoodCloudImageSourcePath(Patterned, Neutral) == Patterned &&
                 NativeMoodCloudImageSourcePath({}, Patterned) == Patterned,
                 "mood name displaced the archived Clouds image");
}

int main() {
    return TestCachedInlineMaterialShader() && TestEncryptedGameSkinFeedbackRouting() &&
                   TestMoodArchiveFeedback() &&
                   TestCompleteMoodArchives() && TestFixedAdvertisingArchive() &&
                   TestDeviceMoodSelection() && TestPc3HighIsNotVeryHigh() &&
                   TestBitmapSamplerDefaults() && TestViewerMoodSelection() &&
                   TestInlineShaderClassRetention() && TestSamplerBorderArchive() &&
                   TestDecorationMoodEnvironment() && TestArchivedCloudImageSelection() &&
                   TestNativeBitmapRenderFrustum() && TestNightProgramDispatch() && TestPlainBitmapSamplerSkip() &&
                   TestWaterVisibleFilters() && TestCameraRenderFlags() &&
                   TestCameraGutterFlags() && TestCameraVisibleFilters() &&
                   TestMaterialVisibleOverride() ? 0 : 1;
}
