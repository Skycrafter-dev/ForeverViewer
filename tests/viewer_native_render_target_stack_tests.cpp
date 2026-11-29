#include "app/viewer/native_render_target_stack.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using Word = std::uint32_t;
using View = std::array<Word, 21>;
using namespace foreverviewer;
struct Input {
    Word target_count, rect_count, old_color, old_depth, request_color, request_depth;
    Word keeper, resolved_color, clear_flags, flags_pointer;
    Word base_width, base_height, width, height, samples, base_samples;
    Word color_format, base_depth_format, dx9, supported_formats, allocation_success;
    Word initial_stencil, force_depth;
};
struct Output {
    Word push, first, second, first_flags, second_flags;
    Word target_count, rect_count, color_sets, depth_sets, viewport_sets, format_checks, allocations;
    Word bound_color, bound_depth, width, height, depth_enabled, stencil_bits;
    Word first_target[18], second_target[18], final_target[18];
    Word first_rect[21], second_rect[21], final_rect[21];
    Word viewport[6], allocated_format;
};
static_assert(sizeof(Input) == 92 && sizeof(Output) == 568);
Word Bits(float value) { Word result; std::memcpy(&result, &value, 4); return result; }
float Float(Word value) { float result; std::memcpy(&result, &value, 4); return result; }

struct Backend {
    const Input &input;
    Output output{};
    Word extraColorMask = 0, extraColorOrder = 0;
    std::array<NativeRenderSurfaceDescription, 6> surfaces{};
    explicit Backend(const Input &in) : input(in) {
        const unsigned bytes = in.color_format == 20 ? 3 : in.color_format == 23 ? 2 :
                in.color_format == 28 ? 1 : in.color_format == 115 ? 8 : in.color_format == 116 ? 16 : 4;
        surfaces[1] = {in.base_width, in.base_height, 21, in.base_samples, 4};
        surfaces[2] = {in.width, in.height, in.color_format, in.samples, bytes};
        surfaces[3] = {in.base_width, in.base_height, in.base_depth_format, in.base_samples, 4};
        surfaces[4] = {in.width, in.height, 80, in.samples, 2};
        surfaces[5] = {in.width, in.height, 75, in.samples, 4};
    }
    Word ResolveColor(Word keeper) { return keeper ? input.resolved_color : 0; }
    NativeRenderSurfaceDescription DescribeSurface(Word id) const { return surfaces.at(id); }
    bool DepthFormatCompatible(Word, Word format, Word) {
        constexpr std::array<Word, 7> formats{75, 79, 71, 77, 80, 73, 70};
        ++output.format_checks;
        for (unsigned i = 0; i < formats.size(); ++i)
            if (format == formats[i]) return (input.supported_formats & (1u << i)) != 0;
        throw std::runtime_error("Unknown depth fallback format");
    }
    Word FindDepthSurface(Word width, Word height, Word format, Word samples) {
        ++output.allocations; output.allocated_format = format;
        if (!input.allocation_success) return 0;
        surfaces[5] = {width, height, format, samples, 4};
        return 5;
    }
    void BindColor(Word id) { output.bound_color = id; ++output.color_sets; }
    void UnbindExtraColor(Word index) {
        extraColorMask |= 1u << (index - 1u);
        extraColorOrder = (extraColorOrder << 4u) | index;
        ++output.color_sets;
    }
    void BindDepth(Word id) { output.bound_depth = id; ++output.depth_sets; }
    void ResetView(View &view) {
        view[0] = 0; view[1] = Bits(1.0f);
        view[9] = view[10] = Bits(-1.0f);
        view[11] = view[12] = view[13] = view[14] = Bits(1.0f);
        view[15] = view[16] = view[19] = view[20] = 0;
        view[17] = view[18] = Bits(1.0f);
    }
    void PrepareViewport(NativeRenderTargetRecord &target, View &view) {
        view[2] = view[3] = 0; view[4] = target.description.width; view[5] = target.description.height;
        view[6] = view[0]; view[7] = view[1];
        target.viewport = {0, 0, target.description.width, target.description.height,
            Float(view[0]), Float(view[1])};
    }
    void BindViewport(const NativeRenderTargetViewport &v, View &view) {
        const Word words[]{v.x, v.y, v.width, v.height, Bits(v.minimumDepth), Bits(v.maximumDepth)};
        std::memcpy(output.viewport, words, sizeof words); ++output.viewport_sets;
        view[8] = 0;
    }
    void SetDepthEnabled(bool) {}
    NativeRenderTargetRecord InitialTarget(Word color, Word depth) const {
        NativeRenderTargetRecord target;
        target.color = color; target.depthStencil = depth;
        target.description = surfaces.at(color);
        target.depthFormat = depth ? surfaces.at(depth).format : 0;
        target.viewport = {0, 0, target.description.width, target.description.height, 0, 1};
        return target;
    }
};

void Snapshot(const NativeRenderTargetStack<View> &state, Word *target, Word *view) {
    if (!state.targets.empty()) {
        const auto &t = state.targets.back(); const auto &d = t.description; const auto &v = t.viewport;
        const Word words[]{d.width, d.height, d.format, t.depthStencil ? t.depthFormat : 0,
            t.color, t.depthStencil, t.colorKeepers[0], t.colorKeepers[1], t.colorKeepers[2], t.colorKeepers[3],
            t.depthKeeper, d.samples, v.x, v.y, v.width, v.height, Bits(v.minimumDepth), Bits(v.maximumDepth)};
        std::memcpy(target, words, sizeof words);
    }
    if (!state.views.empty()) {
        std::memcpy(view, state.views.back().data(), 84);
        std::memset(view + 2, 0, 28);
    }
}

Output Run(const Input &input) {
    Backend backend(input);
    NativeRenderTargetStack<View> state;
    state.targets = {backend.InitialTarget(1, 3), backend.InitialTarget(input.old_color, input.old_depth)};
    if (input.target_count == 1) state.targets[0] = state.targets[1];
    state.views.resize(2);
    for (unsigned i = 0; i < 2; ++i) {
        backend.ResetView(state.views[i]);
        state.views[i][4] = state.targets[i].description.width;
        state.views[i][5] = state.targets[i].description.height;
        state.views[i][7] = Bits(1.0f);
    }
    state.targets.resize(input.target_count); state.views.resize(input.rect_count);
    state.stencilBits = input.initial_stencil;
    state.allowSmallerColorTarget = input.dx9 != 0;
    state.forceDepthWithoutSurface = input.force_depth != 0;
    auto &out = backend.output;
    if (!state.targets.empty()) {
        const auto &top = state.targets.back();
        state.width = top.description.width; state.height = top.description.height;
        state.depthEnabled = top.depthStencil || input.force_depth;
        out.bound_color = top.color; out.bound_depth = top.depthStencil;
        const auto &v = top.viewport;
        const Word words[]{v.x, v.y, v.width, v.height, Bits(v.minimumDepth), Bits(v.maximumDepth)};
        std::memcpy(out.viewport, words, sizeof words);
    }
    out.push = PushNativeRenderTarget(state, backend);
    Word flags = input.clear_flags;
    if (out.push) {
        const auto set = [&] { return SetNativeRenderTarget(state, backend, input.request_color,
            input.request_depth, input.keeper ? 6 : 0, 0, input.flags_pointer ? &flags : nullptr); };
        out.first = set(); out.first_flags = flags; Snapshot(state, out.first_target, out.first_rect);
        out.second = set(); out.second_flags = flags; Snapshot(state, out.second_target, out.second_rect);
        PopNativeRenderTarget(state, backend);
    }
    Snapshot(state, out.final_target, out.final_rect);
    out.target_count = static_cast<Word>(state.targets.size()); out.rect_count = static_cast<Word>(state.views.size());
    out.width = state.width; out.height = state.height; out.depth_enabled = state.depthEnabled;
    out.stencil_bits = state.stencilBits;
    return out;
}

Input Fixture(unsigned index) {
    Input value{2,2,1,3,2,3,0,2,1,1,1280,960,800,600,0,0,21,75,1,127,1,8,0};
    switch (index) {
    case 1: value.target_count = 0; break;
    case 2: value.rect_count = 0; break;
    case 3: value.width = 1600; break;
    case 4: value.request_depth = 0; break;
    case 5: value.dx9 = 0; break;
    case 6: value.width = 1600; value.allocation_success = 0; break;
    case 7: value.width = 1600; value.supported_formats = 2; break;
    case 8: value.request_color = 0; value.keeper = 1; break;
    case 9: value.width = 1600; value.color_format = 23; break;
    }
    return value;
}
std::uint64_t Hash(const Output &output) {
    std::array<Word, 142> words; std::memcpy(words.data(), &output, sizeof output);
    std::uint64_t hash = 14695981039346656037ull;
    for (const auto word : words) hash = (hash ^ word) * 1099511628211ull;
    return hash;
}
std::array<Word, 6> RunExtraColor(unsigned mask) {
    const auto input = Fixture(0);
    Backend backend(input);
    NativeRenderTargetStack<View> state;
    state.targets = {backend.InitialTarget(1, 3), backend.InitialTarget(1, 3)};
    state.views.resize(2);
    for (unsigned i = 1; i < 4; ++i) state.targets.back().colorKeepers[i] = mask & (1u << (i - 1u)) ? 6 : 0;
    if (!PushNativeRenderTarget(state, backend)) throw std::runtime_error("Extra-color push failed");
    PopNativeRenderTarget(state, backend);
    unsigned parent = 0;
    for (unsigned i = 1; i < 4; ++i) if (state.targets.back().colorKeepers[i]) parent |= 1u << (i - 1u);
    return {mask, backend.output.color_sets, backend.extraColorMask, backend.extraColorOrder,
        parent, static_cast<Word>(state.targets.size())};
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--extra-color") {
            std::ofstream out(argv[2], std::ios::binary);
            for (unsigned i = 0; i < 8; ++i) {
                const auto result = RunExtraColor(i);
                out.write(reinterpret_cast<const char *>(result.data()), sizeof result);
            }
            if (!out) throw std::runtime_error("Cannot write extra-color probe");
            return 0;
        }
        if (argc == 3) {
            std::ifstream in(argv[1], std::ios::binary);
            std::ofstream out(argv[2], std::ios::binary);
            if (!in || !out) throw std::runtime_error("Missing target-stack probe input/output");
            Input input; unsigned cases = 0;
            while (in.read(reinterpret_cast<char *>(&input), sizeof input)) {
                const auto result = Run(input);
                out.write(reinterpret_cast<const char *>(&result), sizeof result); ++cases;
            }
            if (!in.eof() || in.gcount() || !out) throw std::runtime_error("Incomplete target-stack probe record");
            std::cout << cases << " native target-stack cases\n";
            return 0;
        }
        if (argc != 1) throw std::runtime_error("Expected optional native fixture input/output");
        // Complete original 009b4c00/009b4d50/009b46d0/009b4fa0 executions.
        constexpr std::array<std::uint64_t, 10> expected{
            12829179456719563631ull, 8880534126577917239ull, 4347087714837081550ull,
            3013410271965734059ull, 13478028092969852111ull, 12091698591081183467ull,
            13087260857177882178ull, 14300272565346646025ull, 16401409534443545738ull,
            17822473116481332006ull};
        for (unsigned i = 0; i < expected.size(); ++i)
            if (Hash(Run(Fixture(i))) != expected[i]) throw std::runtime_error("Native target-stack fixture differs");
        constexpr std::array<std::array<Word, 6>, 8> extraColorExpected{{
            {0,0,0,0,0,2}, {1,1,1,1,1,2}, {2,0,0,0,2,2}, {3,2,3,18,3,2},
            {4,0,0,0,4,2}, {5,1,1,1,5,2}, {6,0,0,0,6,2}, {7,3,7,291,7,2}}};
        for (unsigned i = 0; i < extraColorExpected.size(); ++i)
            if (RunExtraColor(i) != extraColorExpected[i]) throw std::runtime_error("Native extra-color removal differs");
        std::cout << "Ten native target-stack/device and eight extra-color fixtures match.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
