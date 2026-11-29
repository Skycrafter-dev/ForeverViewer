#define NATIVE_WORLD_PROJECTION_BULK
#include "viewer_native_world_shadow_projection_tests.cpp"
#include "app/viewer/native_shadow_caster_submission.h"
#ifndef NATIVE_SHADOW_SUBMISSION_BULK
#include "fixtures/native_shadow_submission_fixtures.h"
#endif

#include <stdexcept>

namespace {
NativeDirectionalShadowCasterPass SubmissionPass(const std::array<std::uint32_t, 136> &input) {
    const auto result = RunCase(input);
    if (!result[0]) throw std::runtime_error("Native scene fixture has no projection target");
    NativeDirectionalShadowCasterPass pass;
    Load(pass.view, input.data()+16);
    pass.projection.flags = result[1]; pass.projection.orthographic = result[3] != 0;
    Load(pass.projection.nearOverride, result.data()+2);
    Load(pass.projection.frustum, result.data()+4);
    Load(pass.projection.activeProjection, result.data()+34);
    Load(pass.projection.cameraDepthPlane, result.data()+30);
    Load(pass.projection.worldDepthPlane, result.data()+26);
    // Keep the receiver matrix available to detect accidental substitution.
    Load(pass.projection.receiver, result.data()+10);
    return pass;
}

std::array<std::uint32_t, 21> SubmitCase(const std::array<std::uint32_t, 157> &input,
        const std::vector<std::array<std::uint32_t, 12>> &locals) {
    std::array<std::uint32_t, 136> projection;
    std::copy_n(input.begin(), projection.size(), projection.begin());
    auto pass = SubmissionPass(projection);
    NativeWorldObjectVisual visual;
    if (input[136]) { visual.world.emplace(); Load(*visual.world, input.data()+139); }
    if (input[137] != locals.size()) throw std::runtime_error("Incomplete retained scene fixture");
    for (const auto &local : locals) {
        visual.localTransforms.emplace_back(); Load(visual.localTransforms.back(), local.data());
    }
    Load(pass.lightDirection, input.data()+151); Load(pass.group, input.data()+154);
    const auto constants = BuildNativeShadowCasterSceneConstants(visual, input[138], pass);
    if (!constants) throw std::runtime_error("Qualified native scene submission was rejected");
    std::array<std::uint32_t, 21> result;
    Save(result.data(), constants->vertex); Save(result.data()+20, constants->slopeCoordinateScale);
    return result;
}
} // namespace

#ifndef NATIVE_SHADOW_SUBMISSION_BULK
int main() {
    try {
        for (const auto &fixture : NativeShadowSubmissionFixtures::Cases) {
            if (SubmitCase(fixture.input, fixture.locals) != fixture.expected)
                throw std::runtime_error("Native projection/retained scene/register submission differs");
        }
        NativeDirectionalShadowCasterPass pass;
        if (BuildNativeShadowCasterSceneConstants({}, 0, pass))
            throw std::runtime_error("Unqualified volume was accepted");
        pass.projection.flags = 2;
        pass.projection.orthographic = false;
        if (BuildNativeShadowCasterSceneConstants({}, 0, pass))
            throw std::runtime_error("Positional projection entered directional submission");
        pass.projection.orthographic = true;
        NativeWorldObjectVisual visual; visual.localTransforms.emplace_back();
        if (BuildNativeShadowCasterSceneConstants(visual, 0, pass))
            throw std::runtime_error("Missing retained root was guessed");
        std::cout << NativeShadowSubmissionFixtures::Cases.size()
                  << " original-native scene submission fixtures passed\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
