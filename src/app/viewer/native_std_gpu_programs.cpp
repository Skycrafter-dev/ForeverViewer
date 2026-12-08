#include "app/viewer/native_std_gpu_programs.h"

namespace foreverviewer {
namespace {
constexpr NativeStdGpuProgram kPrograms[] = {
#include "app/viewer/native_std_gpu_programs.inc"
};
constexpr NativeStdShaderProgram kShaderPrograms[] = {
#include "app/viewer/native_std_shader_programs.inc"
};
} // namespace

const NativeStdShaderProgram *FindNativeStdShaderProgram(std::uint32_t shader, std::uint32_t pass,
                                                         NativeStdGpuStage stage) {
    for (const auto &program : kShaderPrograms)
        if (program.shader == shader && program.pass == pass && program.stage == stage) return &program;
    return nullptr;
}

const NativeStdGpuProgram *FindNativeStdGpuProgram(NativeStdGpuStage stage, std::uint32_t index, std::uint32_t flags) {
    for (const auto &program : kPrograms)
        if (program.stage == stage && program.index == index && program.flags == flags) return &program;
    return nullptr;
}

} // namespace foreverviewer
