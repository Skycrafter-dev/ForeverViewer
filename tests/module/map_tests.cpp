// Corpus maps load and draw: the scene builds, its info is sane, a frame
// from the start is lit. Run with the validation layer (ctest label
// validation), its errors fail the test.

#include "module_test.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace fvt {
namespace {

constexpr std::uint32_t Width = 320u, Height = 180u;

double Ms(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

int MapLoad(const Options &options) {
    if (options.arguments.empty()) return Failed("map-load needs corpus map stems");
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    if (!FVT_CHECK(target)) return Fail;
    int status = Pass;
    for (const std::string &stem : options.arguments) {
        const std::string path = CorpusMap(options, stem);
        if (path.empty()) return Skipped("no corpus map %s (--corpus)", stem.c_str());
        const auto start = std::chrono::steady_clock::now();
        fvr::Scene scene = fvr::Scene::LoadMap(context, path.c_str());
        if (!FVT_CHECK(scene)) {
            status = Fail;
            continue;
        }
        const double loadMs = Ms(start);
        const fvr_scene_info info = scene.Info();
        bool ok = FVT_CHECK(info.environment <= FVR_ENVIRONMENT_STADIUM) &&
                  FVT_CHECK(info.vehicle <= FVR_VEHICLE_STADIUM_CAR) &&
                  FVT_CHECK(info.uid != nullptr && info.uid[0] != '\0') && FVT_CHECK(info.name != nullptr);
        const fvr_vehicle car = StartCar(info);
        const fvr_view view = StartView(info, &car, 1.0);
        const auto frameStart = std::chrono::steady_clock::now();
        Image frame;
        ok = ok && FVT_CHECK(scene.Render(target, view)) && ReadFrame(target.Get(), Width, Height, &frame);
        std::printf("%s: \"%s\" (%s, environment %u) loaded in %.0f ms, first frame %.0f ms, lit %.0f%%\n",
                    stem.c_str(), info.name != nullptr ? info.name : "", info.mood != nullptr ? info.mood : "",
                    info.environment, loadMs, Ms(frameStart), 100.0 * Lit(frame));
        ok = ok && FVT_CHECK(Lit(frame) > 0.05);
        Dump(options, "map-" + stem, frame);
        if (!ok) status = Fail;
    }
    return status == Pass ? Pass : Failed("map loading");
}
FVT_CASE("map-load", MapLoad, "MAP...: corpus maps load and draw a lit frame from their start");

} // namespace
} // namespace fvt
