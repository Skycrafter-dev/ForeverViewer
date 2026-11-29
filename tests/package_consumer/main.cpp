// Builds a two-block scene (two Stadium road blocks) from an installed TMUF through the render
// library alone: assets, map construction, render scene, vehicle visual.
// No GPU is needed for this part.
// Without arguments it needs no game files: it checks the library's version
// against the header and that a context without packs fails cleanly.
#include <foreverviewer/embed.h>
#include <foreverviewer/render.h>

#include <cstdio>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

int CheckWithoutPacks() {
    const uint32_t version = fvr_version();
    std::printf("foreverviewer %u.%u.%u (header %u.%u.%u)\n", static_cast<unsigned>(version >> 22),
                static_cast<unsigned>((version >> 12) & 0x3ffu), static_cast<unsigned>(version & 0xfffu),
                static_cast<unsigned>(FVR_VERSION_MAJOR), static_cast<unsigned>(FVR_VERSION_MINOR),
                static_cast<unsigned>(FVR_VERSION_PATCH));
    if (version >> 22 != FVR_VERSION_MAJOR || ((version >> 12) & 0x3ffu) < FVR_VERSION_MINOR) {
        std::fprintf(stderr, "library version does not match the header\n");
        return 1;
    }
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    fvr_context context = nullptr;
    const fvr_result result = fvr_context_create(&desc, &context);
    const char *error = fvr_last_error();
    std::printf("create without packs: %d (%s)\n", static_cast<int>(result), error ? error : "");
    if (result != FVR_ERROR_INVALID_ARGUMENT || context != nullptr || error == nullptr || *error == '\0') {
        std::fprintf(stderr, "a context without packs must fail with FVR_ERROR_INVALID_ARGUMENT\n");
        if (context != nullptr) fvr_context_destroy(context);
        return 1;
    }
    std::printf("package ok\n");
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::printf("no PACKS_DIR [GAME_DATA_DIR]: checking the library without game files\n");
        return CheckWithoutPacks();
    }
    namespace embed = foreverviewer::embed;
    embed::Options options;
    options.packDirectory = argv[1];
    if (argc > 2) options.gameDataDirectory = argv[2];
    std::string error;
    std::unique_ptr<embed::Renderer> renderer =
            embed::Renderer::Create(options, &error);
    if (!renderer) {
        std::fprintf(stderr, "create: %s\n", error.c_str());
        return 1;
    }
    embed::Scene scene;
    scene.name = "package consumer";
    scene.decoration = false;
    scene.blocks.push_back({"StadiumRoadMain", 16u, 1u, 16u, 0u, 0u, false});
    scene.blocks.push_back({"StadiumRoadMain", 16u, 1u, 17u, 0u, 0u, false});
    if (!renderer->PrepareScene(scene, &error)) {
        std::fprintf(stderr, "scene: %s\n", error.c_str());
        return 1;
    }
    std::printf("scene prepared\n");
    // The assets API links from the library too.
    namespace assets = foreverviewer::assets;
    auto memory = std::make_shared<assets::MemoryProvider>();
    std::vector<std::uint8_t> bytes;
    std::printf("assets: %s, %s\n",
                assets::NormalizePath("GameData\\Skins").c_str(),
                memory->Read(assets::Area::GameData, "missing", &bytes)
                        ? "read" : "not found");
    return 0;
}
