// Lavapipe frames against stored references (320x180): the showroom block
// scene, or corpus maps (by bytes) seen from their start. Lavapipe is
// deterministic, so a frame either matches its reference exactly or
// something changed the image. --update writes the references.

#include "module_test.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fvt {
namespace {

constexpr std::uint32_t Width = 320u, Height = 180u;

int ImageCase(const Options &options) {
    if (options.arguments.empty()) return Failed("image needs a scene: showroom or a corpus map stem");
    const std::string &name = options.arguments[0];
    std::vector<char> bytes;
    if (name != "showroom") {
        const std::string path = CorpusMap(options, name);
        if (path.empty()) return Skipped("no corpus map %s (--corpus)", name.c_str());
        std::ifstream file(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(file), {});
    }
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    const std::string device = context.Vulkan().device_name;
    if (device.find("llvmpipe") == std::string::npos) {
        return Skipped("the references are lavapipe frames; this device is %s (set VK_DRIVER_FILES)", device.c_str());
    }
    fvr::Scene scene;
    fvr_vehicle car{};
    fvr_view view{};
    if (bytes.empty()) {
        scene = LoadShowroom(context);
        car = ShowroomCarPose();
        view = ShowroomView(1, &car);
    } else {
        fvr_map_desc map = FVR_INIT(fvr_map_desc);
        map.bytes = bytes.data();
        map.byte_count = bytes.size();
        scene = fvr::Scene::LoadMap(context, map);
        if (scene) {
            const fvr_scene_info info = scene.Info();
            car = StartCar(info);
            view = StartView(info, &car, 1.0);
        }
    }
    if (!FVT_CHECK(scene)) return Fail;
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    Image frame;
    if (!FVT_CHECK(target) || !FVT_CHECK(scene.Render(target, view)) ||
        !ReadFrame(target.Get(), Width, Height, &frame)) {
        return Fail;
    }
    // A second frame of the same view is the same (no state leaks between
    // frames).
    Image again;
    if (!FVT_CHECK(scene.Render(target, view)) || !ReadFrame(target.Get(), Width, Height, &again)) return Fail;
    const Difference repeat = Compare(frame, again);
    const std::string reference = options.references + "/" + name + ".ppm.gz";
    if (options.update) {
        std::filesystem::create_directories(options.references);
        if (!WritePpm(reference, frame)) return Failed("cannot write %s", reference.c_str());
        std::printf("wrote %s (lit %.0f%%)\n", reference.c_str(), 100.0 * Lit(frame));
        return repeat.Identical() ? Pass : Failed("the same view drew differently twice");
    }
    Image expected;
    if (!ReadPpm(reference, &expected)) return Failed("no reference %s (make it with --update)", reference.c_str());
    const Difference difference = Compare(frame, expected);
    std::printf("%s: %zu of %zu bytes differ from the reference (max %d, mean %.4f); repeat: %zu bytes differ\n",
                name.c_str(), difference.differing, frame.rgb.size(), difference.largest, difference.mean,
                repeat.differing);
    if (!difference.Identical() || !repeat.Identical()) {
        Dump(options, "image-" + name, frame);
        Dump(options, "image-" + name + "-reference", expected);
        return Failed("%s does not match its reference%s", name.c_str(),
                      options.dump.empty() ? " (--dump DIR writes both)" : "");
    }
    return Pass;
}
FVT_CASE("image", ImageCase, "SCENE: a lavapipe frame equals tests/module/references/SCENE.ppm.gz");

} // namespace
} // namespace fvt
