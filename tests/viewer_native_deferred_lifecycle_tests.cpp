#include "app/viewer/native_deferred_lifecycle.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using Word = std::uint32_t;
struct Input {
    Word quality, enabled, resource, global_enabled;
    Word group_count, group_tests[3], group_flags[3], shadow_flags[3];
    Word shadow_count, first_split, resolve_shader, ao_passes, ao_object;
    Word depth_bitmap, normal_bitmap, mask_bitmap, push_success, fail_target;
    Word width, height, depth_width, depth_height, normal_width, normal_height;
    Word clear_flags[3], color_mask, shadow_blur_result, ao_blur, ao_blur_result;
};
enum Event : Word {
    Push = 1, Origin, Resize, Dirty, Target, Clear, Viewport, Standard,
    Queue, Pop, MaskBitmap, ColorMask, Scissor, ResolveConstants,
    Cascade, FullQuad, Blur, ShaderBegin, ShaderEnd, ResetViewport,
    OcclusionConstants
};
struct Trace {
    Word count = 0;
    std::array<std::array<Word, 6>, 128> events{};
    std::array<Word, 13> final{};
};
static_assert(sizeof(Input) == 148 && sizeof(Trace) == 3128);

struct Backend {
    const Input &input;
    Trace trace;
    std::array<std::array<Word, 2>, 3> sizes;
    Word target = 0u, mask;
    explicit Backend(const Input &in) : input(in), sizes{{
        {in.depth_width, in.depth_height}, {in.normal_width, in.normal_height}, {in.width, in.height}}},
        mask(in.color_mask) {}
    void Emit(Event kind, Word a = 0, Word b = 0, Word c = 0, Word d = 0, Word e = 0) {
        if (trace.count == trace.events.size()) throw std::runtime_error("Trace overflow");
        trace.events[trace.count++] = {kind, a, b, c, d, e};
    }
    bool PushTarget() { Emit(Push, input.push_success); return input.push_success != 0; }
    void PopTarget() { Emit(Pop); target = 0; }
    Word ColorMask() const { return mask; }
    Word ResolveShader(Word count) const {
        if (count != input.shadow_count) throw std::runtime_error("Wrong cascade count");
        return input.resolve_shader ? 101u : 0u;
    }
    Word OcclusionShader() const { return 102; }
    Word ShaderPassCount(Word shader) const {
        if (shader != 102) throw std::runtime_error("Wrong occlusion material");
        return input.ao_passes;
    }
    Word DepthTarget() const { return input.depth_bitmap ? 1u : 0u; }
    Word NormalTarget() const { return input.normal_bitmap ? 2u : 0u; }
    Word LightMaskTarget() { Emit(MaskBitmap); return input.mask_bitmap ? 3u : 0u; }
    void SetNativeOrigin(Word id) { Emit(Origin, id); }
    std::array<Word, 2> TargetSize(Word id) const { return sizes.at(id - 1); }
    void ResizeTarget(Word id, Word width, Word height, bool depth) {
        sizes.at(id - 1) = {width, height}; Emit(Resize, id, width, height, depth ? 1 : 3, depth);
    }
    void MarkDirty(Word id) { Emit(Dirty, id); }
    bool SetTarget(Word id, Word &flags) {
        const bool succeeds = id != 0 && input.fail_target != id;
        Emit(Target, id, flags, succeeds);
        if (succeeds) { flags = input.clear_flags[id - 1]; target = id; }
        return succeeds;
    }
    void Clear(Word flags, Word color) { Emit(Event::Clear, target, flags, color); }
    void RestoreCameraViewport() { Emit(Viewport); }
    Word StandardPrepassShader(bool normals, bool alpha) {
        const Word mode = normals ? 3 : 0, shader = 200 + mode * 10 + alpha;
        Emit(Standard, shader, mode, alpha); return shader;
    }
    Word StandardShadowShader(Word mode) { Emit(Standard, 300 + mode, mode); return 300 + mode; }
    void DrawBasicQueue(Word slot, Word shader) { Emit(Queue, slot, shader); }
    void DrawGeneralQueue(Word slot, Word shader, bool alpha) { Emit(Queue, slot, shader, alpha, 1, 1); }
    void PrepareImageSpaceView() {}
    void SetColorMask(Word value) { mask = value; Emit(Event::ColorMask, value); }
    void SetImageSpaceScissor(bool active) {
        Emit(Scissor, active, 0, 0, active ? input.width : 0, active ? input.height : 0);
    }
    void LoadResolveConstants(Word index, const foreverviewer::NativeDeferredImageSpaceGroup &group) {
        Emit(ResolveConstants, index, group.activeShadowCount);
        for (Word i = 0; i < group.activeShadowCount; ++i)
            Emit(Cascade, i, index * 16 + (i == 0 ? 0 : group.firstSplit + i));
    }
    void DrawFullQuad(Word shader) { Emit(FullQuad, shader); }
    void Blur(Word bitmap, Word depth, Word &count, Word write, float power) {
        if (bitmap != 3) throw std::runtime_error("Wrong light-mask target");
        const auto initial = count; count = write == 15 ? input.shadow_blur_result : input.ao_blur_result;
        Word bits; std::memcpy(&bits, &power, sizeof bits); Emit(Event::Blur, depth, write, initial, count, bits);
    }
    void BeginShadowShader(Word shader, Word group) { Emit(ShaderBegin, shader, group); }
    void EndShadowShader(Word shader, Word group) { Emit(ShaderEnd, shader, group); }
    void ResetViewport() { Emit(Event::ResetViewport); }
    void LoadOcclusionConstants() { Emit(OcclusionConstants); }
};

Trace Run(const Input &input) {
    using namespace foreverviewer;
    NativeDeferredImageSpaceState state;
    std::memcpy(&state.shadowQuality, &input.quality, sizeof input.quality);
    state.enabled = input.enabled != 0; state.resourcesAvailable = input.resource != 0;
    state.shadowRenderingEnabled = input.global_enabled != 0; state.hasOcclusionSettings = input.ao_object != 0;
    state.width = input.width; state.height = input.height; state.occlusionBlur = input.ao_blur;
    state.occlusionPower = 0.75f;
    if (input.group_count > 3) throw std::runtime_error("Fixture group overflow");
    for (Word i = 0; i < 3; ++i) {
        const auto tests = input.group_tests[i];
        state.groups.push_back({(input.group_flags[i] & ~1u) | (tests & 1u),
            (input.shadow_flags[i] & ~0x4000u) | ((tests & 4u) ? 0x4000u : 0u),
            (tests & 2u) != 0u, (tests & 24u) != 0u, (tests & 32u) ? 11u : 0u,
            input.shadow_count, input.first_split});
    }
    const auto untouched = state.groups;
    state.groups.resize(input.group_count);
    Backend backend(input);
    RenderNativeDeferredImageSpace(state, backend);
    for (Word i = 0; i < 3; ++i) {
        const auto &group = i < state.groups.size() ? state.groups[i] : untouched[i];
        backend.trace.final[i] = group.flags; backend.trace.final[3 + i] = group.baseShadowFlags;
    }
    backend.trace.final[6] = backend.sizes[0][0]; backend.trace.final[7] = backend.sizes[0][1];
    backend.trace.final[8] = backend.sizes[1][0]; backend.trace.final[9] = backend.sizes[1][1];
    backend.trace.final[10] = state.occlusionBlur; backend.trace.final[11] = backend.mask;
    backend.trace.final[12] = backend.target;
    return backend.trace;
}

Input Fixture(unsigned index) {
    Input value{5,1,1,1,1,{63,0,0},{0xab000001,0x66000000,0x10000000},{0x12344000,0,0},
        6,0,1,3,1,1,1,1,1,0,1280,960,800,600,1280,960,{7,1,1},9,5,7,3};
    switch (index) {
    case 1: value.quality = 3; break;
    case 2: value.quality = 4; break;
    case 3: value.resolve_shader = 0; break;
    case 4: value.ao_object = 0; break;
    case 5: value.fail_target = 1; break;
    case 6: value.fail_target = 3; break;
    case 7: value.clear_flags[2] = 7; break;
    case 8: value.depth_width = value.width; value.depth_height = value.height; break;
    case 9: value.group_count = 3; value.group_tests[0] = 0; value.group_tests[1] = value.group_tests[2] = 63; break;
    }
    return value;
}

std::uint64_t Hash(const Trace &trace) {
    std::uint64_t hash = 14695981039346656037ull;
    const auto add = [&](Word word) { hash = (hash ^ word) * 1099511628211ull; };
    add(trace.count);
    for (const auto &row : trace.events) for (auto word : row) add(word);
    for (auto word : trace.final) add(word);
    return hash;
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 3) {
            std::ifstream in(argv[1], std::ios::binary);
            std::ofstream out(argv[2], std::ios::binary);
            if (!in || !out) throw std::runtime_error("Missing lifecycle probe input/output");
            Input input; unsigned cases = 0;
            while (in.read(reinterpret_cast<char *>(&input), sizeof input)) {
                const auto trace = Run(input);
                out.write(reinterpret_cast<const char *>(&trace), sizeof trace); ++cases;
            }
            if (!in.eof() || in.gcount() || !out) throw std::runtime_error("Incomplete lifecycle probe record");
            std::cout << cases << " image-space lifecycle cases\n";
            return 0;
        }
        if (argc != 1) throw std::runtime_error("Expected optional native fixture input/output");
        // Complete original 009a1010 executions; see native-deferred-lifecycle-batch.
        constexpr std::array<std::uint64_t, 10> expected{
            382412197521040174ull, 15676854112705607754ull,
            16368776804632823461ull, 2906402484998118741ull,
            16368776804632823461ull, 1185268726216237366ull,
            15121441007175750989ull, 259328531990630254ull,
            7907659585509275079ull, 16163351983470725539ull};
        for (unsigned i = 0; i < expected.size(); ++i) {
            const auto actual = Hash(Run(Fixture(i)));
            if (actual != expected[i]) {
                std::cerr << "Lifecycle fixture " << i << ": " << actual << '\n';
                return 1;
            }
        }
        std::cout << "Ten native image-space lifecycle fixtures match.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
