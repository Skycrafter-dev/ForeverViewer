#include "app/viewer/native_std_gpu_programs.h"

namespace foreverviewer {
namespace {
constexpr NativeStdGpuProgram kPrograms[] = {
#include "app/viewer/native_std_gpu_programs.inc"
};
} // namespace

const NativeStdGpuProgram *FindNativeStdGpuProgram(NativeStdGpuStage stage, std::uint32_t index, std::uint32_t flags) {
    for (const auto &program : kPrograms)
        if (program.stage == stage && program.index == index && program.flags == flags) return &program;
    return nullptr;
}

} // namespace foreverviewer
