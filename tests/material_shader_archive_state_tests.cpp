#include "format/archive/archive_class_ids.h"
#include "format/archive/classic_archive_wire.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "fixtures/native_shader_archive_state_fixtures.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

using State = std::array<std::uint32_t, 28>;
using Bytes = std::vector<unsigned char>;

Bytes ShaderArchive(const State &state) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    const auto word = [&](std::uint32_t value) {
        const auto encoded = TmnfFormat::ClassicArchiveWire::EncodeNatural(value);
        bytes.insert(bytes.end(), encoded.begin(), encoded.end());
    };
    for (auto value : {static_cast<std::uint32_t>(TMNF_CLASS_CPlugShaderApply), 0u, 1u, 0u,
                       0x0900200eu, 0xffffffffu, 0u, 0xffffffffu, 0u,
                       0x09002016u, state[0], state[1], 0x3f800000u, 0xffffffffu})
        word(value);
    const auto visible = TmnfFormat::ClassicArchiveWire::EncodeSmallNatural(
            static_cast<std::uint16_t>(state[2]));
    bytes.insert(bytes.end(), visible.begin(), visible.end());
    word(0x09004003u);
    for (std::size_t index = 3u; index != 25u; ++index) word(state[index]);
    for (auto value : {0x09026002u, 0u, 0x09026004u, state[27],
                       0x09026008u, state[25], state[26], 0xfacade01u})
        word(value);
    return bytes;
}

bool CheckShaderArchiveState(const State &input, const State &expected) {
    CPlugFilePack pack;
    const auto bytes = ShaderArchive(input);
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = 0xffffffffu;
    file.name = "State.Shader.Gbx";
    file.uncompressedSize = bytes.size();
    file.compressedSize = bytes.size();
    file.offsetRel = 0u;
    file.classId = TMNF_CLASS_CPlugShaderApply;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size());
    pack.files.push_back(file);
    const auto decoded = DecodeShaderRenderArchive(pack, file.name.c_str());
    if (!decoded || !decoded->GenericMaterial() ||
        !decoded->ShaderTextureApplySlotsComplete() ||
        decoded->ShaderTextureApplyCount() != 0u ||
        !decoded->ShaderPassesComplete()) return false;
    State actual{};
    actual[0] = decoded->ShaderRequirementFlags();
    actual[1] = decoded->ShaderFlags();
    actual[2] = decoded->ShaderVisibleId();
    const auto &material = *decoded->GenericMaterial();
    for (std::size_t index = 0u; index != material.values.size(); ++index)
        std::memcpy(&actual[index + 3u], &material.values[index], sizeof(std::uint32_t));
    actual[24] = material.flags;
    actual[25] = decoded->ShaderApplyField();
    actual[26] = decoded->ShaderApplyField2();
    actual[27] = decoded->ShaderTextureOperationConstant();
    return actual == expected;
}

} // namespace

int main() {
    std::size_t failures = 0u;
    for (const auto &fixture : NativeShaderArchiveStateFixtures::Cases) {
        if (!CheckShaderArchiveState(fixture.input, fixture.loaded)) ++failures;
    }
    std::cout << NativeShaderArchiveStateFixtures::Cases.size()
              << " native shader archive states, " << failures << " mismatches\n";
    return failures != 0u;
}
