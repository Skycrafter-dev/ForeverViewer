#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_shadow_caster_constants.h"
#include "fixtures/native_shadow_scene_fixtures.h"

#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
template<std::size_t N>
std::array<float, N> Floats(const std::uint32_t *source) {
    std::array<float, N> result{};
    std::memcpy(result.data(), source, sizeof(result));
    return result;
}
template<class T>
void Check(const T &actual, const std::uint32_t *expected, const char *message) {
    if (std::memcmp(&actual, expected, sizeof actual)) throw std::runtime_error(message);
}
}

int main() {
    try {
        using namespace foreverviewer;
        for (const auto &fixture : NativeShadowSceneFixtures::Cases) {
            const auto &input = fixture.input;
            NativeWorldObjectVisual visual;
            if (input[0]) visual.world = Floats<12>(input.data() + 2);
            if (fixture.locals.size() != input[1]) throw std::runtime_error("Incomplete native tree fixture");
            for (const auto &local : fixture.locals) visual.localTransforms.push_back(Floats<12>(local.data()));
            const auto camera = Floats<12>(input.data() + 14);
            const NativeShadowCasterLight light{input[46], input[48] != 0,
                Floats<3>(input.data() + 50), Floats<1>(input.data() + 49)[0]};
            const auto collected = BuildNativeWorldVisualLocation(visual, camera);
            const auto caster = BuildNativeShadowCasterSceneLocation(visual, camera, input[47], light);
            if (!collected || !caster) throw std::runtime_error("Native scene provider was rejected");
            const auto &expected = fixture.expected;
            Check(collected->world, expected.data(), "Native collected world changed");
            Check(collected->modelView, expected.data() + 12, "Native retained model-view changed");
            Check(caster->world, expected.data() + 24, "Native conditional extra-bias translation changed");
            Check(caster->modelView, expected.data() + 36, "Native conditional recomposition changed");
            const auto constants = BuildNativeShadowCasterVertexConstants(caster->modelView,
                Floats<16>(input.data() + 26), Floats<4>(input.data() + 42));
            Check(constants, expected.data() + 48, "Native scene-to-vertex provider changed");
            for (bool packed : {false, true}) {
                NativeWorldPlaneCullScene physical;
                physical.instanceCount = 5u;
                NativeWorldPlaneCullObject object;
                object.sourceInstanceIndices = {0u};
                object.visual = visual;
                object.sourceShaderFlags = input[47];
                object.packed = packed;
                physical.outside.push_back(object);
                object.sourceInstanceIndices = {1u};
                object.sourceShaderFlags.reset();
                physical.outside.push_back(object);
                object.sourceInstanceIndices = {2u};
                object.sourceShaderFlags = input[47];
                object.visual.reset();
                physical.outside.push_back(object);
                object.sourceInstanceIndices = {3u};
                object.visual = visual;
                physical.cells = {{object, object, object}};
                object.sourceInstanceIndices = {4u};
                physical.highMipOutside.push_back({0u, 0u, object});
                const auto sources = BuildNativeShadowPhysicalSources(physical);
                if (!sources[0] || sources[0]->packed != packed || sources[0]->shaderFlags != input[47] ||
                        sources[1] || sources[2] || sources[3] || sources[4])
                    throw std::runtime_error("Physical providers lost flags, accepted ambiguity or consumed a high-MIP callback");
                const auto location = BuildNativeShadowCasterSceneLocation(
                        sources[0]->visual, camera, sources[0]->shaderFlags, light);
                if (!location) throw std::runtime_error("Retained physical provider was rejected");
                Check(location->world, expected.data() + 24, "Physical caster world changed");
                Check(location->modelView, expected.data() + 36, "Physical caster model-view changed");
            }
        }
        NativeWorldObjectVisual unsupported;
        unsupported.localTransforms.emplace_back();
        if (BuildNativeWorldVisualLocation(unsupported, {}) ||
                BuildNativeShadowCasterSceneLocation(unsupported, {}, 0u, {}))
            throw std::runtime_error("An unlocated provider must not guess a tree root");
        std::cout << NativeShadowSceneFixtures::Cases.size()
            << " original-native retained location, conditional bias and vertex fixtures passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
