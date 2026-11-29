#include "format/effects/colors_gbx_reader.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

void Word(Bytes *bytes, std::uint32_t value) {
    for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        bytes->push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void Real(Bytes *bytes, float value) {
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    Word(bytes, bits);
}

void Text(Bytes *bytes, const std::string &value) {
    Word(bytes, static_cast<std::uint32_t>(value.size()));
    bytes->insert(bytes->end(), value.begin(), value.end());
}

void FileReference(Bytes *bytes, const std::string &name,
                   std::uint32_t nodeIndex) {
    Word(bytes, 1u);
    Text(bytes, name);
    Word(bytes, nodeIndex);
    Word(bytes, 1u);
    Word(bytes, 2u);
}

Bytes Colors(std::uint32_t firstMaterialNode = 1u,
             bool resourceFirstMaterial = false) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(&bytes, 0x0a034000u);
    Word(&bytes, 0u);
    Word(&bytes, 3u);
    Word(&bytes, 2u);
    Word(&bytes, 1u);
    Word(&bytes, 1u);
    Text(&bytes, "Media");
    Word(&bytes, 1u);
    Text(&bytes, "Material");
    Word(&bytes, 0u);
    if (resourceFirstMaterial) {
        Word(&bytes, 4u);
        Word(&bytes, 9u);
        Word(&bytes, 1u);
        Word(&bytes, 1u);
    } else {
        FileReference(&bytes, "Colors.Material.Gbx", 1u);
    }
    FileReference(&bytes, "ColorsAux.Material.Gbx", 2u);

    Word(&bytes, 0x0a072002u);
    Word(&bytes, 1u);
    Word(&bytes, 0x0a034002u);
    Word(&bytes, 1u);
    for (float value : {0.0f, 0.0f, 19.0f, 34.0f,
                        -0.3f, 0.3f, -0.08f, 0.08f,
                        -0.1f, 0.4f, 0.0f, 0.0f}) {
        Real(&bytes, value);
    }
    Word(&bytes, 0x0a034005u);
    Word(&bytes, firstMaterialNode);
    Word(&bytes, 2u);
    Word(&bytes, 0x0a034008u);
    for (std::size_t index = 0u; index < 11u; ++index) {
        Real(&bytes, index == 4u || index == 5u ? 1.0f : 0.0f);
    }
    for (std::size_t index = 0u; index < 24u; ++index) {
        Real(&bytes, 0.0f);
    }
    Word(&bytes, 0x0a034009u);
    for (std::size_t index = 0u; index < 36u; ++index) {
        Real(&bytes, 0.0f);
    }
    Word(&bytes, 0x0a03400au);
    Real(&bytes, 1.0f);
    Real(&bytes, 0.0f);
    Word(&bytes, 0xfacade01u);
    return bytes;
}

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

} // namespace

int main() {
    using forevervalidator::effects::ColorsConfig;
    using forevervalidator::effects::DecodeColorsGbx;

    const Bytes bytes = Colors();
    ColorsConfig config;
    std::string error;
    bool okay = Check(
            DecodeColorsGbx(
                    bytes.data(), bytes.size(),
                    "Effects\\SceneFx\\Colors.SceneFx.Gbx",
                    &config, &error),
            "Colors material references were not decoded");
    const auto &capability = config.CapabilityMaterialReference();
    okay &= Check(
            capability.archiveNodeIndex == 1u &&
                    capability.declaredPath ==
                            "Media\\Material\\Colors.Material.Gbx" &&
                    capability.resolvedPlainPath ==
                            "Effects\\Media\\Material\\Colors.Material.Gbx" &&
                    config.materialReferences[1].archiveNodeIndex == 2u &&
                    config.materialReferences[1].declaredPath ==
                            "Media\\Material\\ColorsAux.Material.Gbx" &&
                    config.materialReferences[1].resolvedPlainPath ==
                            "Effects\\Media\\Material\\ColorsAux.Material.Gbx",
            "Colors raw reference identity or relative resolution differs");

    ColorsConfig legacy;
    okay &= Check(
            DecodeColorsGbx(bytes.data(), bytes.size(), &legacy, &error) &&
                    legacy.CapabilityMaterialReference().archiveNodeIndex == 1u &&
                    legacy.CapabilityMaterialReference().declaredPath ==
                            "Media\\Material\\Colors.Material.Gbx" &&
                    legacy.CapabilityMaterialReference().resolvedPlainPath.empty(),
            "legacy Colors decoder did not retain declared references");

    ColorsConfig unchanged = config;
    ColorsConfig output = unchanged;
    const Bytes invalidNode = Colors(4u);
    okay &= Check(
            !DecodeColorsGbx(
                    invalidNode.data(), invalidNode.size(),
                    "Effects\\SceneFx\\Colors.SceneFx.Gbx",
                    &output, &error) &&
                    output.CapabilityMaterialReference().archiveNodeIndex == 1u,
            "out-of-range Colors material reference changed output");

    output = unchanged;
    const Bytes resourceNode = Colors(1u, true);
    okay &= Check(
            !DecodeColorsGbx(
                    resourceNode.data(), resourceNode.size(),
                    "Effects\\SceneFx\\Colors.SceneFx.Gbx",
                    &output, &error),
            "Colors material resource was accepted as a NodRef FID");

    return okay ? 0 : 1;
}
