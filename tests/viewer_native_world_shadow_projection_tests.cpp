#include "app/viewer/native_world_shadow_projection.h"
#ifndef NATIVE_WORLD_PROJECTION_BULK
#include "fixtures/native_world_shadow_projection_fixtures.h"
#endif

#include <cstring>
#include <iostream>

namespace {
using namespace foreverviewer;
template <class T> void Load(T &value, const std::uint32_t *words) { std::memcpy(&value, words, sizeof value); }
template <class T> void Save(std::uint32_t *words, const T &value) { std::memcpy(words, &value, sizeof value); }

std::array<std::uint32_t, 68> RunCase(const std::array<std::uint32_t, 136> &r) {
    namespace P = NativeWorldShadowProjection;
    P::Input input;
    P::State state;
    if (r[0] & 1u) input.colorTarget = P::Target{r[4], r[5], 0};
    if (r[0] & 2u) input.depthTarget = P::Target{r[6], r[7], r[8]};
    state.flags = r[1]; input.groupFlags = r[2]; input.cascadeIndex = static_cast<std::int32_t>(r[3]);
    input.graphicsApiVersion = r[9]; input.flipAxes = r[10];
    Load(input.view, r.data()+16); Load(input.casters, r.data()+40);
    if (r[11]) { input.receivers.emplace(); Load(*input.receivers, r.data()+46); }
    if (r[12]) {
        input.camera.emplace(); auto &camera = *input.camera;
        camera.orthographic = r[13] != 0; camera.clipCasterZ = r[14] != 0;
        Load(camera.world, r.data()+52); Load(camera.view, r.data()+64); Load(camera.frustum, r.data()+76);
    }
    if (r[15]) { input.farPoint.emplace(); Load(*input.farPoint, r.data()+82); }
    Load(input.groupBias, r.data()+85); Load(input.shadeSlope, r.data()+86); Load(input.renderHeight, r.data()+87);
    Load(state.nearOverride, r.data()+88); Load(state.frustum, r.data()+89); state.orthographic = r[95] != 0;
    Load(state.receiver, r.data()+96); Load(state.worldDepthPlane, r.data()+112);
    Load(state.cameraDepthPlane, r.data()+116); Load(state.activeProjection, r.data()+120);
    const bool success = P::ComputeDirectional(input, state);
    std::array<std::uint32_t, 68> result{{success ? 1u : 0u, state.flags, 0, state.orthographic ? 1u : 0u}};
    Save(result.data()+2, state.nearOverride); Save(result.data()+4, state.frustum); Save(result.data()+10, state.receiver);
    Save(result.data()+26, state.worldDepthPlane); Save(result.data()+30, state.cameraDepthPlane);
    Save(result.data()+34, state.activeProjection);
    Save(result.data()+50, NativeShadowFrame::Project(input.view, state.activeProjection));
    result[66] = success ? 0x1234u : 0;
    return result;
}
} // namespace

#ifndef NATIVE_WORLD_PROJECTION_BULK
int main() {
    for (const auto &fixture : NativeWorldShadowProjectionFixtures::Cases) {
        if (RunCase(fixture.input) != fixture.output) {
            std::cerr << "Native directional projection/depth state differs\n";
            return 1;
        }
    }
    return 0;
}
#endif
