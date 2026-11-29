#include "engine/scene/static_scene_water_planes.h"

#include "engine/game/game_ctn_challenge.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_visual.h"
#include "engine/scene/plug_solid.h"
#include "engine/scene/replay_scene_composite_asset.h"
#include "engine/scene/static_scene_model.h"
#include "scene/replay_challenge_construction.h"
#include "simulation/runtime/replay_simulation_session.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using NativeWaterGeometry::Plane;
using NativeWaterGeometry::Pose;
unsigned checks = 0, failures = 0;

void Check(bool value, const char *message) {
    ++checks;
    if (!value && ++failures <= 12u) std::cerr << message << '\n';
}

std::uint32_t Word(std::istringstream &row) {
    std::uint32_t word;
    if (!(row >> std::hex >> word)) throw std::runtime_error("truncated native record");
    return word;
}

template <std::size_t N> std::array<float, N> Floats(std::istringstream &row) {
    std::array<float, N> result{};
    for (auto &value : result) {
        const auto word = Word(row);
        std::memcpy(&value, &word, 4u);
    }
    return result;
}

void Same(const Plane &actual, const Plane &expected) {
    for (unsigned i = 0; i < 4; ++i) {
        if (std::memcmp(&actual[i], &expected[i], 4u) != 0) {
            std::uint32_t a, b;
            std::memcpy(&a, &actual[i], 4u);
            std::memcpy(&b, &expected[i], 4u);
            std::cerr << "plane component " << i << ": " << std::hex << a << " != " << b << std::dec << '\n';
        }
        Check(std::memcmp(&actual[i], &expected[i], 4u) == 0, "scene plane bits differ");
    }
}

void Same(const std::vector<Plane> &actual, const std::vector<Plane> &expected) {
    Check(actual.size() == expected.size(), "scene plane count differs");
    for (std::size_t i = 0; i < std::min(actual.size(), expected.size()); ++i)
        Same(actual[i], expected[i]);
}

GmIso4 Iso(const Pose &pose) {
    GmIso4 iso;
    iso.rotation.basisX = {pose[0], pose[3], pose[6]};
    iso.rotation.basisY = {pose[1], pose[4], pose[7]};
    iso.rotation.basisZ = {pose[2], pose[5], pose[8]};
    iso.translation = {pose[9], pose[10], pose[11]};
    return iso;
}

std::unique_ptr<CPlugTree> WaterTree(float center, bool eligible = true, bool water = true) {
    auto visual = MakeMwNod<CPlugVisualIndexedTriangles>();
    visual->SetBoundingBox({{0.0f, center, 0.0f}, {2.0f, 1.0f, 2.0f}});
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->SetArchiveFlags(eligible ? 0x00800000u : 0x00c00000u);
    if (water) {
        auto bitmap = MakeMwNod<CPlugBitmap>();
        auto render = MakeMwNod<CPlugBitmapRenderWater>();
        bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render.Get());
        shader->AddTextureApply(bitmap.Get(), 1, 0);
    }
    auto tree = std::make_unique<CPlugTree>();
    tree->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
    return tree;
}

StaticSolidPrototype Prototype(std::unique_ptr<CPlugTree> tree) {
    auto solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(tree), 0);
    return StaticSolidPrototype(solid.Get());
}

void NativeSurfaces(const char *path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("missing geometry fixture");
    std::string line;
    unsigned records = 0;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] != 'S') continue;
        std::istringstream row(line.substr(1));
        const auto mode = Word(row);
        const bool eligible = Word(row), water = Word(row);
        const auto local = Floats<12>(row), parent = Floats<12>(row), corpus = Floats<12>(row);
        const float center = Floats<1>(row)[0];
        const bool found = Word(row);
        const auto expected = Floats<4>(row);
        auto root = std::make_unique<CPlugTree>();
        root->SetUseLocation((mode & 2u) != 0u);
        root->SetLocation(Iso(parent));
        auto child = WaterTree(center, eligible, water);
        child->SetUseLocation((mode & 1u) != 0u);
        child->SetLocation(Iso(local));
        root->AddOwnedChild(std::move(child));
        const auto actual = NativeWaterCorpusPlane(*root, Iso(corpus));
        Check(actual.has_value() == found, "native shader/provider selection differs");
        if (actual && found) Same(*actual, expected);
        ++records;
    }
    Check(records == 384u, "incomplete original surface corpus");
}

void NativeSceneTables(const char *path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("missing scene-table fixture");
    std::string line;
    unsigned records = 0;
    std::vector<StaticSceneModel> input;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        char tag;
        row >> tag;
        if (tag == 'B') {
            (void)Word(row);
            Check(Word(row) == 16u, "native scene fixture extent differs");
            input.clear();
        } else if (tag == 'C') {
            const auto id = Word(row), flags = Word(row);
            const bool found = Word(row);
            const auto pose = Floats<12>(row);
            const auto center = Floats<1>(row)[0];
            const auto expected = Floats<4>(row);
            auto tree = WaterTree(center, found);
            const auto actual = NativeWaterCorpusPlane(*tree, Iso(pose));
            Check(actual.has_value() == found, "scene input selection differs");
            if (actual && found) Same(*actual, expected);
            StaticSceneModel model(Prototype(std::move(tree)), Iso(pose), StaticScenePurpose::PlacedBlock);
            CHmsItem::Properties properties;
            properties.background = (flags & 0x200u) != 0u;
            properties.visionStatic = (flags & 0x100u) != 0u;
            properties.shadowTexCastedCount = flags & 255u;
            properties.active = properties.shadowTexCastedCount == 0u;
            model.SetItemProperties(properties);
            if (id >= 8u) model.SetLifetime({id, id == 12u ? std::optional<std::uint64_t>(17u)
                                                                       : std::nullopt, 0u});
            input.push_back(std::move(model));
        } else if (tag == 'F') {
            (void)Word(row);
            const float tileHeight = Floats<1>(row)[0];
            const float nativeHeight = Floats<1>(row)[0];
            const auto count = Word(row);
            std::vector<Plane> expected;
            for (unsigned i = 0; i < count; ++i) expected.push_back(Floats<4>(row));
            StaticSceneModelCollection models;
            // Archive order is retained; later additions are deliberately
            // scrambled and the retired entry is outside the live vector.
            for (unsigned i = 0; i < 8; ++i) models.Add(input.at(i));
            for (unsigned i = 16; i-- > 8;) {
                if (i == 12u) models.AddRetiredRenderModel(input.at(i));
                else models.Add(input.at(i));
            }
            const auto actual = BuildNativeSceneWaterPlanes(models, tileHeight);
            Check(actual.TileHeight() == nativeHeight, "scene tile-height state differs");
            Same(actual.Planes(), expected);

            models.SetWater({1u, {0.0f, 42.0f, 0.0f}, {0.0f, 1.0f, 0.0f}});
            auto challenge = std::make_unique<CGameCtnChallenge>();
            challenge->SetCollectionGrid(32.0f, tileHeight);
            challenge->SetCollectionGeometryWaterPlanes(true);
            CGameCtnChallengeConstruction construction;
            construction.SetChallenge(std::move(challenge));
            construction.SetPreparedBlockPlacements({});
            ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
            Check(session.PreloadChallenge(construction) && session.InstallStaticScene(models),
                    "scene transport fixture did not install");
            const auto scene = session.StaticRenderScene();
            if (scene && scene->water) {
                Check(scene->water->renderTileHeight == nativeHeight, "public tile-height transport differs");
                Same(scene->water->geometryPlanes, expected);
                Check(scene->water->position[1] == 42.0f, "geometry table overwrote the base zone plane");
            } else Check(false, "public water transport missing");
            models.SetWater({0u});
            Check(session.InstallStaticScene(std::move(models)), "disabled water fixture did not install");
            Check(session.StaticRenderScene()->water->geometryPlanes.empty() &&
                    session.StaticRenderScene()->water->renderTileHeight == -1.0f,
                    "disabled zone collected geometry planes");
            ++records;
        } else throw std::runtime_error("unknown scene-table record");
    }
    Check(records == 64u, "incomplete original scene tables");
}

void ClipOwnership() {
    auto root = std::make_unique<CPlugTree>();
    GmIso4 wrapper;
    wrapper.SetIdentity();
    wrapper.translation.y = 1000.0f;
    root->SetLocation(wrapper);
    root->SetUseLocation(1);
    for (unsigned i : {0u, 3u, 1u, 2u}) root->AddOwnedChild(WaterTree(static_cast<float>(i * 8u)));
    GmIso4 location;
    location.SetIdentity();
    StaticSceneModel model(Prototype(std::move(root)), location, StaticScenePurpose::Clip);
    model.SetLifetime({0u, std::nullopt, 0u});
    model.SetRenderCorpusesUseChildSolids(true);
    StaticSceneModelCollection models;
    models.Add(model);
    Same(BuildNativeSceneWaterPlanes(models, 8.0f).Planes(),
            {{0,1,0,-0.0f}, {0,1,0,-24}, {0,1,0,-8}, {0,1,0,-16}});
    model.SetRenderCorpusesUseChildSolids(false);
    models.Clear();
    models.Add(model);
    Same(BuildNativeSceneWaterPlanes(models, 8.0f).Planes(), {{0,1,0,-1000}});
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        NativeSurfaces(argv[1]);
        NativeSceneTables(argv[2]);
        ClipOwnership();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    std::cout << checks << " scene-water checks, " << failures << " mismatches\n";
    return failures ? 1 : 0;
}
