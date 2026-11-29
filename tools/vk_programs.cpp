// Builds GLSL programs through the Vulkan rewrite on a real device: each
// <name>.vert with its <name>.frag (or a lone <name>.comp) in a directory.
// Prints each program's constant block size, or the compiler's log.
//
//   foreverviewer-vk-programs <directory> [--print]

#include "app/vk/device.h"
#include "app/vk/frame.h"
#include "app/vk/program.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

using namespace foreverviewer::vk;

static std::string Read(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <directory> [--print]\n", argv[0]);
        return 2;
    }
    const bool print = argc > 2 && std::string(argv[2]) == "--print";
    std::map<std::string, ProgramSources> programs;
    for (const auto &entry : std::filesystem::directory_iterator(argv[1])) {
        const std::string stem = entry.path().stem().string();
        const std::string extension = entry.path().extension().string();
        ProgramSources &sources = programs[stem];
        sources.name = stem;
        if (extension == ".vert") sources.vertex = Read(entry.path());
        if (extension == ".frag") sources.fragment = Read(entry.path());
        if (extension == ".comp") sources.compute = Read(entry.path());
        if (extension == ".geom") sources.geometry = Read(entry.path());
    }
    Device device(DeviceOptions{});
    std::printf("device: %s\n", device.Name().c_str());
    Context context(device, 1u);
    int failures = 0;
    for (const auto &[name, sources] : programs) {
        if (print) {
            const RewrittenStages stages = RewriteProgram(sources);
            std::printf("==== %s vertex\n%s\n==== %s fragment\n%s\n", name.c_str(), stages.vertex.c_str(),
                        name.c_str(), stages.fragment.c_str());
        }
        std::string error;
        auto program = Program::Build(device, sources, &error);
        if (!program) {
            std::printf("FAIL %s\n%s\n", name.c_str(), error.c_str());
            ++failures;
            continue;
        }
        context.GetPipelines().Register(*program);
        std::printf("ok   %-40s constants %u bytes, %zu inputs\n", name.c_str(), program->ConstantBytes(),
                    program->VertexInputs().size());
        context.GetPipelines().Unregister(*program);
    }
    std::printf("%d failed of %zu\n", failures, programs.size());
    return failures == 0 ? 0 : 1;
}
