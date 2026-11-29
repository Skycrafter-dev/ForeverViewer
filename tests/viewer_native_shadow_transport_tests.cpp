#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_shadow_caster_constants.h"
#include "app/viewer/native_directional_shadow.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/physics/geometry/plug_surface.h"
#include "engine/scene/static_scene_model.h"
#include "format/static_solid/static_solid_geometry_decoder.h"
#include "simulation/runtime/replay_simulation_session.h"
#include "fixtures/native_shadow_scene_fixtures.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
namespace sandbox = forevervalidator::experimental;
template<std::size_t N>
std::array<float, N> Floats(const std::uint32_t *source) {
    std::array<float, N> result{};
    std::memcpy(result.data(), source, sizeof result);
    return result;
}
GmIso4 EnginePose(const std::uint32_t *source) {
    const auto v = Floats<12>(source);
    GmIso4 result;
    result.rotation.basisX = {v[0], v[3], v[6]};
    result.rotation.basisY = {v[1], v[4], v[7]};
    result.rotation.basisZ = {v[2], v[5], v[8]};
    result.translation = {v[9], v[10], v[11]};
    return result;
}
NativeVisualTransform::Pose PublicPose(const sandbox::PhysicsSandboxTransform &t) {
    return {{t.basisX.x,t.basisY.x,t.basisZ.x,t.basisX.y,t.basisY.y,t.basisZ.y,
             t.basisX.z,t.basisY.z,t.basisZ.z,t.translation.x,t.translation.y,t.translation.z}};
}
void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
sandbox::PhysicsSandboxRenderSceneHandle Scene(
        const NativeShadowSceneFixtures::Fixture &fixture, bool mip, unsigned unsupported = 0,
        unsigned surfacePlacement = 0) {
    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    std::vector<GxVertex> vertices(3);
    vertices[0].position = {-1,0,-1};
    vertices[1].position = {1,0,-1};
    vertices[2].position = {0,0,1};
    visual->SetOwnedGeometry(vertices, {0u,1u,2u});
    visual->ComputeBoundingBox(0xffffffffu, 0xffffffffu);
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->SetVisibleId(0x1000u);
    shader->SetArchiveFlags(fixture.input[47]);
    auto root = std::make_unique<CPlugTree>();
    CPlugTree *leaf = root.get();
    for (std::size_t i = 0; i < fixture.locals.size(); ++i) {
        if (i) {
            auto child = std::make_unique<CPlugTree>();
            auto *next = child.get();
            leaf->AddOwnedChild(std::move(child));
            leaf = next;
        }
        leaf->SetLocation(EnginePose(fixture.locals[i].data()));
        leaf->SetUseLocation(1);
    }
    leaf->SetVisual(visual.Get(), shader.Get(), nullptr, 0);
    const auto attachSurface = [](CPlugTree &tree) {
        auto surface = MakeMwNod<CPlugSurface>();
        tree.SetSurface(surface.Get());
    };
    if (surfacePlacement & 1u) attachSurface(*root);
    if (surfacePlacement & 2u) attachSurface(*leaf);
    if (mip) {
        auto selector = std::make_unique<CPlugTreeVisualMip>();
        auto state = selector->State();
        state.renderBeforeFidParametrization = true;
        selector->ApplyLoadedState(state);
        selector->AddOwnedLevel(std::move(root), 64.0f);
        selector->AddOwnedLevel(std::make_unique<CPlugTree>(), 4096.0f);
        if (surfacePlacement & 4u) attachSurface(*selector);
        root = std::move(selector);
    }
    if (surfacePlacement & 8u) {
        auto parent = std::make_unique<CPlugTree>();
        attachSurface(*parent);
        parent->AddOwnedChild(std::move(root));
        root = std::move(parent);
    }
    if (unsupported) {
        auto parent = std::make_unique<CPlugTree>();
        auto state = parent->State();
        state.groupingMarker = unsupported == 1;
        state.renderBeforeFidParametrization = unsupported == 2;
        parent->ApplyLoadedState(state);
        parent->AddOwnedChild(std::move(root));
        root = std::move(parent);
    }
    root->UpdateBoundingBox(0u);
    auto solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(root), 0);
    StaticSceneModel model(StaticSolidPrototype(solid.Get()), EnginePose(fixture.input.data() + 2),
            StaticScenePurpose::PlacedBlock);
    CHmsItem::Properties properties;
    properties.active = properties.visionStatic = true;
    model.SetItemProperties(properties);
    StaticSceneModelCollection models;
    Check(models.Add(std::move(model)), "Scene fixture rejected its model");
    ReplaySimulationSession session(forevervalidator::SimulationBackend::Reference);
    Check(session.InstallStaticScene(models), "Scene fixture could not be installed");
    return session.StaticRenderScene();
}

void CheckScene(const NativeShadowSceneFixtures::Fixture &fixture, bool mip, unsigned surfacePlacement = 0) {
    using namespace foreverviewer;
    const auto scene = Scene(fixture, mip, 0, surfacePlacement);
    Check(scene && scene->instances.size() == 1, "Scene transport changed visual count");
    const auto &instance = scene->instances[0];
    Check(instance.corpusVisualPose.has_value(), "Corpus traversal lost its retained local path");
    if (mip) Check(instance.highMipVisualPose.has_value(), "High-MIP traversal lost its retained local path");
    Check(instance.sourceShaderFlags == fixture.input[47], "Original tree shader flags were replaced");
    if (!mip) {
        const auto registration = std::find_if(scene->vpackerObjects.begin(), scene->vpackerObjects.end(),
                [](const auto &object) { return object.sourceInstanceIndex == 0u; });
        Check(registration != scene->vpackerObjects.end() && registration->packingShaderFlags == fixture.input[47],
                "Physical registration lost its effective shader flags");
    }
    const auto camera = Floats<12>(fixture.input.data() + 14);
    const NativeShadowCasterLight light{fixture.input[46], fixture.input[48] != 0,
        Floats<3>(fixture.input.data() + 50), Floats<1>(fixture.input.data() + 49)[0]};
    for (const auto *retained : {&instance.corpusVisualPose, &instance.highMipVisualPose}) {
        if (!*retained) continue;
        const auto &pose = **retained;
        NativeWorldObjectVisual visual;
        visual.world = PublicPose(pose.parentTransform);
        for (const auto &local : pose.localTransforms) visual.localTransforms.push_back(PublicPose(local));
        const auto result = BuildNativeShadowCasterSceneLocation(visual, camera, *instance.sourceShaderFlags, light);
        Check(result.has_value(), "Transported caster was rejected");
        Check(!std::memcmp(result->world.data(), fixture.expected.data() + 24, 48), "Transported world disagrees with native");
        Check(!std::memcmp(result->modelView.data(), fixture.expected.data() + 36, 48), "Transported model-view disagrees with native");
        const auto vertex = BuildNativeShadowCasterVertexConstants(result->modelView,
            Floats<16>(fixture.input.data() + 26), Floats<4>(fixture.input.data() + 42));
        Check(!std::memcmp(vertex.data(), fixture.expected.data() + 48, 80), "Transported vertex registers disagree with native");
    }
}

void CheckBiasAdapter(const NativeShadowSceneFixtures::Fixture &fixture) {
    const auto collected = Floats<12>(fixture.expected.data());
    glm::mat4 model(1.0f);
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned column = 0; column < 3; ++column) model[column][row] = collected[row * 3 + column];
        model[3][row] = collected[9 + row];
    }
    const auto direction = Floats<3>(fixture.input.data() + 50);
    const auto flags = (fixture.input[46] & 8u) && !fixture.input[48] ? fixture.input[47] : 0u;
    const auto biased = foreverviewer::NativeDirectionalShadowCasterModel(model,
        {-direction[0], -direction[1], -direction[2]}, flags, Floats<1>(fixture.input.data() + 49)[0]);
    std::array<float, 12> result{};
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned column = 0; column < 3; ++column) result[row * 3 + column] = biased[column][row];
        result[9 + row] = biased[3][row];
    }
    Check(!std::memcmp(result.data(), fixture.expected.data() + 24, 48), "GL caster bias adapter changed native stores");
    Check(biased[3][3] == 1.0f, "Caster bias modified the homogeneous coordinate");
}
}

int main() {
    try {
        unsigned count = 0;
        for (const auto &fixture : NativeShadowSceneFixtures::Cases) {
            CheckBiasAdapter(fixture);
            if (!fixture.input[0]) continue; // An unlocated packed visual is not a corpus tree.
            for (bool mip : {false, true}) {
                for (unsigned surfaces : {0u, 1u, 2u, 4u, 8u, 15u}) {
                    CheckScene(fixture, mip, surfaces);
                    ++count;
                }
            }
        }
        for (unsigned unsupported : {1u, 2u}) {
            const auto scene = Scene(NativeShadowSceneFixtures::Cases.front(), false, unsupported, 15u);
            Check(scene && scene->instances.size() == 1 && !scene->instances[0].corpusVisualPose,
                "Unsupported parent callback was flattened into a guessed native location");
        }
        std::cout << count << " production scene-to-caster cases match original native output.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
