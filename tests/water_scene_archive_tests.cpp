#include "app/viewer/native_water_plane.h"
#include "engine/scene/static_scene_model.h"
#include "format/archive/archive_class_ids.h"
#include "format/static_solid/static_scene_archive_models.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_hms_reader.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"
#include "simulation/runtime/replay_simulation_session.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
using Bytes = std::vector<unsigned char>;
unsigned checks = 0, failures = 0, archives = 0, planes = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value && ++failures <= 12) std::cerr << message << '\n';
}
void Require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
void Word(Bytes &bytes, u32 word) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(word >> (i * 8));
}
float Float(u32 word) { float value; std::memcpy(&value, &word, 4); return value; }
u32 Bits(float value) { u32 word; std::memcpy(&word, &value, 4); return word; }
template <std::size_t N> std::array<u32, N> Words(std::istringstream &row) {
    std::array<u32, N> result;
    for (auto &word : result) Require(bool(row >> std::hex >> word), "incomplete native record");
    return result;
}
StaticSceneWater State(const std::array<u32, 7> &words) {
    StaticSceneWater result; result.enabled = words[0];
    std::memcpy(result.position.data(), words.data() + 1, 12);
    std::memcpy(result.normal.data(), words.data() + 4, 12);
    return result;
}
void Same(const StaticSceneWater &water, const std::array<u32, 7> &words) {
    Check(water.enabled == words[0], "raw zone enable differs");
    for (unsigned i = 0; i < 3; ++i) {
        Check(Bits(water.position[i]) == words[i + 1], "zone position differs");
        Check(Bits(water.normal[i]) == words[i + 4], "zone normal differs");
    }
}
int ReadGround(CHmsReflectGroundArchivePayload &ground, const Bytes &bytes, u32 size) {
    StaticSolidArchivePayload payload{}; payload.payloadUncompressedSize = size;
    CGameCtnReplayStaticSolidArchiveByteStream stream;
    return stream.OpenDecodedPayload(&payload, bytes.data(), size) && ground.Read(&stream) &&
           stream.Offset() == size;
}
void ArchiveRow(std::istringstream &row) {
    const auto before = Words<7>(row), input = Words<7>(row), expected = Words<7>(row);
    Bytes bytes;
    for (unsigned i = 0; i < (input[0] ? 7u : 1u); ++i) Word(bytes, input[i]);
    CHmsReflectGroundArchivePayload ground; ground.water = State(before);
    Require(ReadGround(ground, bytes, bytes.size()), "native zone chunk rejected");
    Same(ground.water, expected);
    for (unsigned size = 0; size < bytes.size(); ++size) {
        ground.water = State(before);
        Check(!ReadGround(ground, bytes, size), "truncated zone accepted");
        Same(ground.water, before);
    }
    ++archives;
}
void PlaneRow(std::istringstream &row) {
    const auto input = Words<8>(row);
    const auto expected = Words<4>(row);
    const auto index = Words<1>(row);
    const auto clip = Words<4>(row);
    const auto zone = Words<1>(row);
    const auto depth = Words<4>(row);
    std::array<float, 3> position, normal;
    std::memcpy(position.data(), input.data(), 12); std::memcpy(normal.data(), input.data() + 3, 12);
    const auto plane = NativeWaterPlane(1u, position, normal);
    for (unsigned i = 0; i < 4; ++i) Check(Bits(plane[i]) == expected[i], "native capture plane differs");
    const auto userClip = NativeWaterUserClipPlane(input[6], Float(input[7]), plane);
    Check(userClip.has_value() == (index[0] != UINT32_MAX), "native clip admission differs");
    if (userClip) for (unsigned i = 0; i < 4; ++i)
        Check(Bits((*userClip)[i]) == clip[i], "native clip plane differs");
    const auto captureClip = NativeWaterCaptureClipPlane(input[6], Float(input[7]), plane);
    Check(captureClip.has_value() == ((input[6] & 5u) == 5u), "environment capture gained clip plane");
    const auto actualDepth = NativeWaterDepthPlane(zone[0] != 0u, position, normal);
    for (unsigned i = 0; i < 4; ++i) Check(Bits(actualDepth[i]) == depth[i], "native water-depth constant differs");
    Check(NativeWaterPlane(0u, position, normal) == std::array<float, 4>{0,1,0,0}, "disabled capture plane differs");
    ++planes;
}

Bytes Scene(u32 enabled, u32 mode) {
    Bytes bytes{'G','B','X',6,0,'B','U','U','R'};
    for (u32 word : std::initializer_list<u32>{TMNF_CLASS_CScene3d,0u,5u,0u}) Word(bytes, word);
    Word(bytes, mode == 0u ? 0x0a003000u : 0x0a003015u + mode);
    if (mode != 0u) Word(bytes, 0u);
    Word(bytes, 2u);
    for (u32 sector : {1u,3u}) {
        for (u32 word : std::initializer_list<u32>{sector,TMNF_CLASS_CSceneSector,0x0a004000u,0u,
                        sector+1,TMNF_CLASS_CHmsZone,0x06004003u}) Word(bytes, word);
        const u32 on = sector == 1u ? enabled : 1u;
        Word(bytes, on);
        if (on) for (float v : {1.25f,sector == 1u ? 17.0f : 99.0f,-3.0f,0.25f,0.5f,-0.75f}) Word(bytes, Bits(v));
        Word(bytes,0xfacade01u);
        Word(bytes,0x0a004001u);
        for (unsigned i = 0; i < 12; ++i) Word(bytes,Bits(10.0f + i));
        Word(bytes,0xfacade01u);
    }
    if (mode != 0u) {
        if (mode == 1u) { Word(bytes,0u); Word(bytes,0u); }
        if (mode == 3u) Word(bytes,1u);
        for (unsigned i = 0; i < (mode == 3u ? 17u : 18u); ++i) Word(bytes,0u);
        if (mode >= 2u) { Word(bytes,0u); Word(bytes,0u); }
        for (u32 word : {0u,0u,UINT32_MAX,0u,0u,UINT32_MAX}) Word(bytes,word);
    }
    // Repeated sector input and the discarded default-sector iso cannot
    // replace the first sector or transform its authored world-space plane.
    for (u32 word : {0x0a003000u,1u,3u,0x0a003007u,1u}) Word(bytes,word);
    for (unsigned i = 0; i < 12; ++i) Word(bytes,Bits(100.0f + i));
    Word(bytes,0xfacade01u);
    return bytes;
}
bool ReadScene(const Bytes &bytes, u32 size, CGameCtnReplayArchiveStaticModelCollection &models) {
    StaticSolidArchivePayload payload{}; payload.payloadUncompressedSize = size;
    StaticSolidArchiveLoadSession store;
    return CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
            payload,bytes.data(),size,&store,&models,StaticSolidArchiveId::Invalid(),nullptr);
}
void Ownership() {
    for (u32 mode = 0u; mode <= 3u; ++mode) for (u32 enabled : {0u,1u,0xffffffffu}) {
        const auto bytes = Scene(enabled, mode);
        CGameCtnReplayArchiveStaticModelCollection models;
        Require(ReadScene(bytes,bytes.size(),models), "complete scene archive rejected");
        Require(models.Water().has_value(), "root scene lost its attached zone");
        const auto water = *models.Water();
        Check(water.enabled == enabled, "first attached sector enable lost");
        Check(water.position == (enabled ? std::array<float,3>{1.25f,17,-3} : std::array<float,3>{}), "second sector or iso replaced water position");
        Check(water.normal == (enabled ? std::array<float,3>{0.25f,0.5f,-0.75f} : std::array<float,3>{0,1,0}), "authored normal normalized or lost");
        for (unsigned size = 0; size < bytes.size(); ++size) {
            CGameCtnReplayArchiveStaticModelCollection incomplete;
            Check(!ReadScene(bytes,size,incomplete), "truncated scene accepted");
            Check(!incomplete.Water(), "incomplete scene published water");
        }
        StaticSolidArchiveLoadSession store;
        const auto rollback = store.MarkDecodedArchiveTail(&models);
        models.SetWater({});
        Check(store.RestoreDecodedArchiveTail(rollback,&models) && models.Water()->position == water.position &&
                models.Water()->enabled == enabled, "rollback lost water state");
        StaticSceneModelCollection sceneModels; sceneModels.SetWater(water);
        ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
        Require(session.InstallStaticScene(sceneModels), "scene install failed");
        const auto scene = session.StaticRenderScene();
        Check(scene && scene->water && scene->water->enabled == enabled &&
                scene->water->position == water.position && scene->water->normal == water.normal,
                "public render scene lost zone water");
        models.Free(); sceneModels.Clear();
        Check(!models.Water() && !sceneModels.Water(), "reset retained water state");
    }
    CGameCtnReplayStaticSolidArchiveNodeGraph graph;
    const auto scene = ArchiveNodeReference::FromIndex(0), sector = ArchiveNodeReference::FromIndex(1),
            zone = ArchiveNodeReference::FromIndex(2), orphan = ArchiveNodeReference::FromIndex(3);
    Require(graph.EnsureNodeCapacity(3), "node capacity");
    graph.MarkInlineNode(scene,TMNF_CLASS_CScene3d); graph.MarkInlineNode(sector,TMNF_CLASS_CSceneSector);
    graph.MarkInlineNode(zone,TMNF_CLASS_CHmsZone); graph.MarkInlineNode(orphan,TMNF_CLASS_CHmsZone);
    Require(graph.RememberFirstSector(scene,sector) && graph.RememberSectorZone(sector,zone), "scene links");
    const StaticSceneWater authored{1u,{0,35,0},{0,1,0}};
    Require(graph.RememberZoneWater(orphan,authored), "orphan setup");
    Check(graph.WaterForScene(scene) && graph.WaterForScene(scene)->enabled == 0u, "orphan changed attached zone");
    Require(graph.RememberZoneWater(zone,authored), "zone setup");
    graph.MarkInlineNode(zone,TMNF_CLASS_CHmsZone);
    Check(graph.WaterForScene(scene) && graph.WaterForScene(scene)->enabled == 0u, "inline reuse retained water");
    Require(graph.RememberZoneWater(zone,authored) && graph.MarkExternalNode(zone,1,0,"Zone.Gbx"), "external setup");
    Check(!graph.WaterForScene(scene), "unresolved external node retained old water");
    graph.MarkInlineNode(sector,TMNF_CLASS_CSceneSector);
    Check(!graph.WaterForScene(scene), "reused sector retained zone link");
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        std::ifstream fixture(argv[1]), rendererFile(argv[2]);
        Require(bool(fixture) && bool(rendererFile), "fixture/source missing");
        std::string line;
        while (std::getline(fixture,line)) {
            if (line.empty() || line.front() == '#') continue;
            std::istringstream row(line); char type; row >> type;
            if (type == 'A') ArchiveRow(row); else if (type == 'M') PlaneRow(row);
            else throw std::runtime_error("unknown record");
            row >> std::ws; Require(row.eof(), "extra record words");
        }
        Check(archives == 128 && planes == 1024, "native corpus extent differs");
        Ownership();
        const std::string renderer(std::istreambuf_iterator<char>(rendererFile), {});
        for (const char *route : {"NativeWaterPlane(waterZone.enabled, waterZone.position, waterZone.normal)",
                "BuildNativeWaterCamera(mainCameraLocation, capture.reflection ? &waterPlane : nullptr)", "NativeWaterFog::Load(",
                "glUniform4fv(waterFogPlaneLocation_, 1, waterFogConstants.plane.data())",
                "NativeWaterCaptureClipPlane(metadata->waterFlags", "capture.reflection",
                "bindWaterClipPlane(clipPlane.has_value())", "clipPlane->data()"})
            Check(renderer.find(route) != std::string::npos, "production water route missing");
        Check(renderer.find("waterPlaneSampleCount") == std::string::npos, "mesh-average plane still used");
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
    std::cout << "Water scene: " << archives << " archive records, " << planes << " native plane records, "
              << checks << " checks, " << failures << " mismatches\n";
    return failures ? 1 : 0;
}
