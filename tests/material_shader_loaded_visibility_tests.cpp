#include "engine/game/material_render_definition.h"
#include "engine/rendering/plug_shader.h"
#include "format/archive/archive_class_ids.h"
#include "fixtures/native_shader_loaded_visibility_fixtures.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>
#include <vector>

namespace {

using Input = std::array<u32, 28>;
using Output = std::array<u32, 13>;
constexpr const char *Names[] = {"", "Ordinary", "PreLightGen", "PreLightGenTx", "PreLightGenTy",
                                "PreLightGenTz", "prelightgen", "PRELIGHTGENTX", "PreLightGenTs"};

MaterialRenderDefinition Definition(const Input &input) {
    MaterialRenderDefinition definition;
    definition.SetShaderClassId(TMNF_CLASS_CPlugShaderApply);
    definition.SetShaderVisibleId(input[0]);
    definition.SetShaderTextureApplyMetadata(input[3], true);
    std::vector<MaterialRenderTextureApplyDefinition> applies(input[3]);
    for (unsigned i = 0; i < applies.size(); ++i) {
        applies[i].classId = TMNF_CLASS_CPlugBitmapApply;
        applies[i].samplerName = Names[input[8 + i]];
    }
    definition.ReplaceShaderTextureApplies(std::move(applies));
    std::vector<MaterialRenderShaderPassDefinition> passes(input[1]);
    for (unsigned i = 0; i < passes.size(); ++i) {
        if (input[4] & (1u << (i * 2))) passes[i].vertexProgram.classId = 0x09075000u;
        if (input[4] & (2u << (i * 2))) passes[i].pixelProgram.classId = 0x09076000u;
    }
    definition.ReplaceShaderPasses(std::move(passes));
    definition.SetShaderPassesComplete(true);
    return definition;
}

bool ReflectionRequired(const Input &input) {
    if (input[3] == 0u) return false;
    for (unsigned i = 0u; i < input[1]; ++i)
        if (((input[4] >> (i * 2u)) & 3u) == 3u) return true;
    return false;
}

std::optional<u32> Effective(const MaterialRenderDefinition &definition, const Input &input) {
#ifdef FV_BEFORE
    return ReflectionRequired(input) ? std::nullopt : std::optional<u32>(definition.ShaderVisibleId());
#else
    (void)input;
    return definition.EffectiveShaderVisibleId();
#endif
}

bool BoundaryControls() {
#ifdef FV_BEFORE
    return true;
#else
    Input input{};
    input[0] = 4u; input[3] = 1u; input[8] = 2u;
    auto definition = Definition(input);
    if (definition.ShaderVisibleId() != 4u || definition.EffectiveShaderVisibleId() != 0x1004u) return false;
    CPlugShader shader;
    shader.SetReplayRenderDefinition(definition);
    if (shader.VisibleId() != 0x1004u || shader.ReplayRenderDefinition()->ShaderVisibleId() != 4u) return false;
    // ApplyFidParameters uses the loaded word, not the other way around.
    definition.InheritShaderVisibleFilter(0x1001u, 1u);
    if (definition.EffectiveShaderVisibleId() != 5u || definition.ShaderVisibleId() != 5u) return false;
    definition.SetShaderPassesComplete(false);
    if (definition.EffectiveShaderVisibleId()) return false;
    definition.SetShaderPassesComplete(true);
    definition.SetShaderTextureApplyMetadata(2u, true);
    if (definition.EffectiveShaderVisibleId()) return false;
    definition.SetShaderTextureApplyMetadata(1u, false);
    if (definition.EffectiveShaderVisibleId()) return false;
    definition.SetShaderTextureApplyMetadata(1u, true);
    for (u32 type : {0u, u32(TMNF_CLASS_CPlugShader), u32(TMNF_CLASS_CPlugShaderGeneric)}) {
        definition.SetShaderClassId(type);
        if (definition.EffectiveShaderVisibleId()) return false;
    }
    return true;
#endif
}

} // namespace

int main(int argc, char **argv) {
    std::size_t cases = 0u, unknown = 0u, failures = 0u, changes = 0u;
    const auto check = [&](const Input &input, const Output &expected) {
        ++cases;
        const auto definition = Definition(input);
        const auto actual = Effective(definition, input);
        if (definition.ShaderVisibleId() != input[0]) ++failures;
        if (ReflectionRequired(input)) {
            ++unknown;
            if (actual) ++failures;
        } else {
            if (!actual || *actual != expected[0]) ++failures;
            if (expected[0] != input[0]) ++changes;
        }
    };
    if (argc == 3) {
        std::ifstream inputs(argv[1], std::ios::binary), outputs(argv[2], std::ios::binary);
        Input input{}; Output expected{};
        while (inputs.read(reinterpret_cast<char *>(input.data()), sizeof input)) {
            if (!outputs.read(reinterpret_cast<char *>(expected.data()), sizeof expected)) return 2;
            check(input, expected);
        }
        if (!inputs.eof() || outputs.peek() != std::ifstream::traits_type::eof()) return 2;
    } else {
        for (const auto &fixture : NativeShaderLoadedVisibilityFixtures::Cases) check(fixture.input, fixture.output);
    }
    if (!BoundaryControls()) { ++failures; std::cerr << "Loaded visibility boundary failed\n"; }
    std::cout << cases << " native shader loads, " << failures << " mismatches, " << unknown
              << " awaiting compiled reflection, " << changes << " corrected visibility words\n";
    return failures != 0u;
}
