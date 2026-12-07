// Translates a pipeline's SPIR-V stages as the web layer does and prints the
// WGSL and bindings: spirv-to-wgsl [--bindless set.binding] [--spec id=value]
// [--gl-depth] stage.vert.spv [stage.frag.spv | stage.comp.spv]
#include "vk/spirv_web.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    vkweb::PipelineOptions options;
    std::vector<std::vector<std::uint32_t>> words;
    std::vector<vkweb::StageInput> stages;
    bool quiet = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--bindless" && i + 1 < argc) {
            unsigned set = 0, binding = 0;
            std::sscanf(argv[++i], "%u.%u", &set, &binding);
            options.bindlessTables.push_back(set << 16u | binding);
        } else if (arg == "--spec" && i + 1 < argc) {
            unsigned id = 0, value = 0;
            std::sscanf(argv[++i], "%u=%u", &id, &value);
            options.specialization[id] = value;
        } else if (arg == "--decode" && i + 1 < argc) {
            options.vertexDecode[static_cast<std::uint32_t>(std::atoi(argv[++i]))] = vkweb::DecodeSnorm1010102;
        } else if (arg == "--max-textures" && i + 1 < argc) {
            options.maxTexturesPerStage = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--gl-depth") {
            options.negativeOneToOneDepth = true;
        } else if (arg == "--quiet") {
            quiet = true;
        } else {
            std::ifstream in(arg, std::ios::binary);
            std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            words.emplace_back(bytes.size() / 4u);
            std::memcpy(words.back().data(), bytes.data(), words.back().size() * 4u);
            vkweb::StageInput stage;
            stage.stage = arg.find(".vert") != std::string::npos ? vkweb::ShaderStage::Vertex
                    : arg.find(".comp") != std::string::npos   ? vkweb::ShaderStage::Compute
                                                                : vkweb::ShaderStage::Fragment;
            stages.push_back(stage);
        }
    }
    for (std::size_t i = 0; i < stages.size(); ++i) {
        stages[i].words = words[i].data();
        stages[i].wordCount = words[i].size();
    }
    const vkweb::PipelineShaders out = vkweb::TranslatePipeline(stages, options);
    if (!out.ok) {
        std::printf("FAILED (%.1f ms): %s\n", out.milliseconds, out.error.c_str());
        return 1;
    }
    std::printf("OK %.1f ms, %zu bindings, ndc %d\n", out.milliseconds, out.bindings.size(), out.usesNdc ? 1 : 0);
    for (const auto &binding : out.bindings) {
        std::printf("  @group(%u) @binding(%u) type %d dim %d sample %d cmp %d source %d set %u binding %u push %d "
                    "index %u.%u@%u\n",
                    binding.group, binding.binding, static_cast<int>(binding.type), static_cast<int>(binding.dim),
                    static_cast<int>(binding.sample), binding.comparison ? 1 : 0,
                    static_cast<int>(binding.source.kind), binding.source.set, binding.source.binding,
                    binding.source.indexInPush ? 1 : 0, binding.source.indexSet, binding.source.indexBinding,
                    binding.source.indexOffset);
    }
    if (!quiet) {
        for (const auto &wgsl : out.wgsl) std::printf("----\n%s\n", wgsl.c_str());
    }
    return 0;
}
