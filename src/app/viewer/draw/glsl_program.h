#pragma once

// A Vulkan program from GLSL sources.

#include "app/vk/gpu.h"

#include <memory>
#include <string>

namespace foreverviewer {

// A program from GLSL sources; null with the compiler's log on failure.
inline std::unique_ptr<vk::Program> BuildGlslProgram(vk::Gpu &gpu, const std::string &vertex,
                                              const std::string &fragment, const char *name,
                                              std::string *error) {
    vk::ProgramSources sources;
    sources.name = name;
    sources.vertex = vertex;
    sources.fragment = fragment;
    return vk::Program::Build(gpu.GetDevice(), sources, error);
}

}  // namespace foreverviewer
