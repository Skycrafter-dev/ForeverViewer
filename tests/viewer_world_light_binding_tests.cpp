#include "app/viewer/world_light_binding.h"
#include "app/viewer/native_surface_sampler.h"
#include "fixtures/native_world_sampler_fixtures.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_world_prelight.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

bool TestBaseDiffusePrelightSelection() {
    using foreverviewer::NativeWorldBaseDiffusePrelightShader;
    using foreverviewer::NativeWorldTwoSidedDiffusePrelightShader;
    using foreverviewer::NativeWorldNormYDiffusePrelightShader;
    using forevervalidator::experimental::PhysicsSandboxRenderMaterial;
    for (unsigned variant = 0; variant < 4; ++variant) {
        const bool transparent = variant != 0, twoSided = variant == 2, normY = variant == 3;
        const auto qualifies = normY ? NativeWorldNormYDiffusePrelightShader
                : twoSided ? NativeWorldTwoSidedDiffusePrelightShader : NativeWorldBaseDiffusePrelightShader;
        PhysicsSandboxRenderMaterial material;
        material.shaderPath = transparent ? "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"
                : "Techno\\Media\\Shader\\TDiff PX2 PC3.Shader.Gbx";
        material.shaderPassesComplete = true;
        material.shaderPasses.resize(1);
        auto &pass = material.shaderPasses.front();
        pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\TexPosPC3.VHlsl.Txt";
        pass.pixelProgram.sourcePath = transparent ? "Techno\\Media\\Text\\PHLSL\\Diff X2 Trans PC3.PHlsl.Txt"
                : "Techno\\Media\\Text\\PHLSL\\Diff X2 PC3.PHlsl.Txt";
        if (twoSided) {
            material.shaderPath = "Techno\\Media\\Shader\\TDiff PX2 Trans 2Sided PC3.Shader.Gbx";
            pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\TexPos 2Sided PC3.VHlsl.Txt";
            pass.pixelProgram.sourcePath = "Techno\\Media\\Text\\PHLSL\\Diff X2 2Sided Trans PC3.PHlsl.Txt";
        }
        if (normY) {
            material.shaderPath = "Techno\\Media\\Shader\\TDiff PX2 Trans NormY PC3.Shader.Gbx";
            pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\TexPos NormY PC3.VHlsl.Txt";
        }
        for (auto *program : {&pass.vertexProgram, &pass.pixelProgram}) {
            program->usesFileReference = true;
            program->source = "qualification source";
        }
        pass.vertexProgram.classId = 0x09074000u;
        pass.pixelProgram.classId = 0x09077000u;
        if (twoSided) pass.vertexProgram.source = "DGbxVGenCodePC3_Prelight_NoDot;";
        if (normY) pass.vertexProgram.source = "DGbxVGenCodePC3_Prelight; DGbxVGenCodePC3_TransTreeMip;";
        if (!qualifies(material) || (twoSided ? NativeWorldBaseDiffusePrelightShader(material)
                : NativeWorldTwoSidedDiffusePrelightShader(material))) return false;
        if (normY) {
            auto packed = material;
            if (foreverviewer::NativeWorldPackedNormYPrelightShader(packed)) return false;
            packed.effectiveShaderRequirementFlags = 0xb0039b80u;
            if (!foreverviewer::NativeWorldPackedNormYPrelightShader(packed)) return false;
            *packed.effectiveShaderRequirementFlags |= 0x40u;
            if (foreverviewer::NativeWorldPackedNormYPrelightShader(packed)) return false;
            packed.effectiveShaderRequirementFlags = 0xb0039b80u;
            packed.shaderPasses.front().vertexProgram.source.clear();
            if (foreverviewer::NativeWorldPackedNormYPrelightShader(packed)) return false;
        }
        for (unsigned test = 0; test < (normY ? 19u : twoSided ? 18u : 14u); ++test) {
            auto candidate = material;
            auto &p = candidate.shaderPasses.front();
            switch (test) {
            case 0: candidate.shaderPath = twoSided ? "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"
                    : "Techno\\Media\\Shader\\TDiff PX2 Trans 2Sided PC3.Shader.Gbx"; break;
            case 1: candidate.shaderPath = normY ? "Techno\\Media\\Shader\\TDiff PX2 PC3.Shader.Gbx"
                    : "Techno\\Media\\Shader\\TDiff PX2 Trans NormY PC3.Shader.Gbx"; break;
            case 2: candidate.shaderTransTreeMipEnabled = true; break;
            case 3: candidate.shaderPassesComplete = false; break;
            case 4: candidate.shaderPasses.push_back(p); break;
            case 5: p.parameterIds.push_back("Opacity"); break;
            case 6: p.vertexProgram.sourcePath = "TexPos 2Sided PC3.VHlsl.Txt"; break;
            case 7: p.pixelProgram.sourcePath = "Diff X2 2Sided Trans PC3.PHlsl.Txt"; break;
            case 8: p.vertexProgram.usesFileReference = false; break;
            case 9: p.pixelProgram.usesFileReference = false; break;
            case 10: p.vertexProgram.source.clear(); break;
            case 11: p.pixelProgram.loads.emplace_back(); break;
            case 12: p.vertexProgram.values.emplace_back(); break;
            case 13: p.pixelProgram.skippedSamplers.push_back("Clouds"); break;
            case 14: p.vertexProgram.classId = 0u; break;
            case 15: p.pixelProgram.classId = 0u; break;
            case 16: if (normY) p.vertexProgram.source = "DGbxVGenCodePC3_Prelight;";
                    else p.vertexProgram.source += "// DGbxVGenCodePC3_TransTreeMip\n"; break;
            case 17: p.vertexProgram.source = normY ? "DGbxVGenCodePC3_TransTreeMip;" : "DGbxVGenCodePC3_Prelight;"; break;
            case 18: p.vertexProgram.source += "// DGbxVGenCodePC3_Prelight_NoDot\n"; break;
            }
            if (qualifies(candidate) != ((twoSided || normY) && test == 2)) {
                std::cerr << "Unqualified base diffuse program selected: " << test << '\n';
                return false;
            }
        }
    }
    return true;
}

bool TestTwoSidedAmbientNormalRequirement() {
    using foreverviewer::NativeWorldVertexPrelightUsesNormal;
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;
    material.shaderRequirementFlags = 0x40u;
    if (NativeWorldVertexPrelightUsesNormal(material).has_value()) return false;
    // Complete original PrecalcLighting: 512 fixtures, 1280 cube queries,
    // 8192 RGBA words and 2048 packed colors. Cube pixels are sentinels;
    // native requirement dispatch, arithmetic and packing are unmodified.
    std::uint64_t hash = 14695981039346656037ull;
    const auto add = [&](std::uint32_t word) { hash = (hash ^ word) * 1099511628211ull; };
    for (unsigned fixture = 0; fixture < 256; ++fixture) for (unsigned normal = 0; normal < 2; ++normal) {
        material.effectiveShaderRequirementFlags = normal ? 0x40u : 0u;
        material.shaderRequirementFlags = normal ? 0u : 0x40u;
        const auto usesNormal = NativeWorldVertexPrelightUsesNormal(material);
        if (!usesNormal.has_value() || *usesNormal != (normal != 0)) return false;
        foreverviewer::NativePrelightCubeMipChains cube;
        for (unsigned face = 0; face < cube.size(); ++face) {
            TgaFormat::RgbaImage image;
            image.width = image.height = 1;
            image.pixels = {static_cast<std::uint8_t>(fixture + face * 13),
                static_cast<std::uint8_t>(fixture * 37 + face * 7),
                static_cast<std::uint8_t>(fixture * 91 + face * 3), 255};
            cube[face].push_back(std::move(image));
        }
        std::array<std::uint32_t, 4> packed{};
        for (unsigned v = 0; v < 4; ++v) {
            std::array<float, 3> direction{0, 1, 0};
            if (*usesNormal) {
                direction = {0, 0, 0};
                const unsigned face = (fixture + v) % 6;
                direction[face / 2] = (face & 1 ? -1.0f : 1.0f) * (v + 1);
            }
            const auto sample = foreverviewer::NativeSampleWorldAmbientPrelight(
                    &cube, nullptr, 0, 0, 1, {0, 0, 0}, direction);
            for (const auto channel : sample.rgb) {
                std::uint32_t word;
                std::memcpy(&word, &channel, sizeof word);
                add(word);
            }
            add(0x3f800000u);
            packed[v] = sample.packedArgb;
        }
        for (const auto color : packed) add(color);
    }
    if (hash != 0xabee75ec7a433ddfull) {
        std::cerr << "Two-sided ambient normal requirement differs from native prelight\n";
        return false;
    }
    return true;
}

bool TestWeatherImageRgb() {
    // Original UpdateAsync block 00573083..00573191, 1024 cases including
    // absent, resident, failed regeneration and successful regeneration.
    std::uint64_t hash = 14695981039346656037ull;
    unsigned divisionDifferences = 0;
    for (unsigned state = 0; state < 4; ++state) for (unsigned value = 0; value < 256; ++value) {
        const auto byte = [](unsigned x) { return static_cast<std::uint8_t>(x); };
        const std::array<std::uint8_t, 4> sample = state == 0
                ? std::array<std::uint8_t, 4>{byte(value), byte(255-value), byte(value*37), 255}
                : state == 2 ? std::array<std::uint8_t, 4>{255,255,255,255}
                : std::array<std::uint8_t, 4>{byte(255-value), byte(value), byte(value*91), 255};
        const auto result = foreverviewer::NativeWeatherImageRgb(sample);
        for (unsigned c = 0; c < 3; ++c) {
            std::uint32_t bits;
            std::memcpy(&bits, &result[c], sizeof bits);
            hash = (hash ^ bits) * 1099511628211ull;
            divisionDifferences += result[c] != sample[c] / 255.0f;
        }
    }
    return hash == 0x3d065a6ec97f6cfcull && divisionDifferences == 1134;
}

bool TestDirectionalShadowReceiverMasks() {
    using foreverviewer::NativeWorldDirectionalShadowReceiverRejected;
    // Original 0053b740/0086bcd0 setters feed 009698f0. Native group-one
    // results, 28,672 rows, SHA256 10534f6d6269fee4eb28aea331e70a4ba6583e04733524c4ced7fb929baeae3a.
    constexpr std::array<std::uint32_t, 7> itemMasks{
            0u, 1u, 2u, 3u, 0xffdu, 0xfffu, 0xffffffffu};
    std::uint64_t hash = 14695981039346656037ull;
    for (std::uint32_t shader = 0; shader < 4096; ++shader) {
        for (const auto item : itemMasks) {
            const bool accepts = !NativeWorldDirectionalShadowReceiverRejected(item, shader);
            hash = (hash ^ static_cast<std::uint64_t>(accepts)) * 1099511628211ull;
        }
    }
    if (hash != 0x3d820450f80f6325ull) {
        std::cerr << "native world receiver mask decisions changed\n";
        return false;
    }
    if (NativeWorldDirectionalShadowReceiverRejected(std::nullopt, std::nullopt) ||
        NativeWorldDirectionalShadowReceiverRejected(2u, std::nullopt) ||
        NativeWorldDirectionalShadowReceiverRejected(std::nullopt, 2u) ||
        !NativeWorldDirectionalShadowReceiverRejected(0u, std::nullopt) ||
        !NativeWorldDirectionalShadowReceiverRejected(std::nullopt, 0u)) {
        std::cerr << "unknown receiver metadata was confused with an explicit empty mask\n";
        return false;
    }
    return true;
}

bool TestEffectiveShaderApplyField() {
    using foreverviewer::NativeWorldEffectiveShaderApplyField;

    struct RuntimeFixture {
        std::uint32_t count;
        bool formatEligible;
        std::uint32_t bitmapFlags54;
        std::uint32_t expected;
    };
    // The sealed native Stadium trace has 190 applications of the same
    // authored word: 160 ineligible, six eligible without Alpha01, and 24
    // eligible with Alpha01. These typed rows preserve all observed outcomes.
    constexpr std::array<RuntimeFixture, 3u> runtimeFixtures{{
            {160u, false, 0u, 0x06400001u},
            {6u, true, 0u, 0x064000a4u},
            {24u, true, 0x01000000u, 0x0e4000a4u},
    }};
    std::uint32_t checked = 0u;
    for (const auto &fixture : runtimeFixtures) {
        for (std::uint32_t index = 0u; index < fixture.count; ++index) {
            const auto effective = NativeWorldEffectiveShaderApplyField(
                    0x06400001u, fixture.formatEligible,
                    fixture.bitmapFlags54);
            if (effective != fixture.expected) {
                std::cerr << "native opacity normalization fixture changed\n";
                return false;
            }
            ++checked;
        }
    }
    if (checked != 190u) return false;

    // StadiumRoadGrid is represented by two of the Alpha01 fixtures above.
    if (NativeWorldEffectiveShaderApplyField(
                0x06400001u, true, 0x03000a00u) != 0x0e4000a4u) {
        std::cerr << "RoadGrid opacity normalization changed\n";
        return false;
    }

    constexpr std::uint32_t unrelatedBits = 0xa125e000u;
    constexpr std::uint32_t authored =
            unrelatedBits | 0x00400000u | 0x08001dffu;
    const std::uint32_t preserved = authored &
            ~(0x08000000u | 0x00001c00u | 0x000003ffu);
    if (NativeWorldEffectiveShaderApplyField(
                authored, false, std::nullopt) != (preserved | 0x1u) ||
        NativeWorldEffectiveShaderApplyField(
                authored, true, 0xfeffffffu) != (preserved | 0xa4u) ||
        NativeWorldEffectiveShaderApplyField(
                authored, true, 0x01000000u) !=
                (preserved | 0x080000a4u)) {
        std::cerr << "effective apply field did not preserve unrelated bits\n";
        return false;
    }

    if (NativeWorldEffectiveShaderApplyField(
                0x06401dffu, false, std::nullopt) != 0x06400001u ||
        NativeWorldEffectiveShaderApplyField(
                0x06401dffu, true, 0u) != 0x064000a4u) {
        std::cerr << "native blend factor or operation clearing changed\n";
        return false;
    }

    if (NativeWorldEffectiveShaderApplyField(
                0x06400001u, std::nullopt, 0x01000000u).has_value() ||
        NativeWorldEffectiveShaderApplyField(
                0x06400001u, true, std::nullopt).has_value() ||
        NativeWorldEffectiveShaderApplyField(
                0x06400001u, false, std::nullopt) != 0x06400001u) {
        std::cerr << "opacity normalization guessed missing metadata\n";
        return false;
    }

    constexpr std::uint32_t unflagged = 0x8f35d6abu;
    if (NativeWorldEffectiveShaderApplyField(
                unflagged, std::nullopt, std::nullopt) != unflagged ||
        NativeWorldEffectiveShaderApplyField(
                unflagged, false, 0xffffffffu) != unflagged ||
        NativeWorldEffectiveShaderApplyField(
                unflagged, true, std::nullopt) != unflagged) {
        std::cerr << "unflagged apply field consulted opacity metadata\n";
        return false;
    }
    // The unflagged OnNodLoaded tail is distinct from the opacity-property
    // branch: only this exact blend tuple may gain Alpha01, and never lose it.
    constexpr std::uint32_t authoredAlpha = 0x060000a4u;
    if (NativeWorldEffectiveShaderApplyField(
                authoredAlpha, true, 0x01000000u) != 0x0e0000a4u ||
        NativeWorldEffectiveShaderApplyField(
                authoredAlpha, true, 0xfeffffffu) != authoredAlpha ||
        NativeWorldEffectiveShaderApplyField(
                authoredAlpha, false, std::nullopt) != authoredAlpha ||
        NativeWorldEffectiveShaderApplyField(
                authoredAlpha, std::nullopt, 0x01000000u).has_value() ||
        NativeWorldEffectiveShaderApplyField(
                authoredAlpha, true, std::nullopt).has_value() ||
        NativeWorldEffectiveShaderApplyField(
                0x0e0000a4u, false, 0u) != 0x0e0000a4u ||
        NativeWorldEffectiveShaderApplyField(
                0x0e0000a4u, std::nullopt, std::nullopt) != 0x0e0000a4u) {
        std::cerr << "authored alpha blending load tail changed\n";
        return false;
    }
    for (std::uint32_t source = 0u; source < 32u; ++source) {
        for (std::uint32_t destination = 0u; destination < 32u; ++destination) {
            for (std::uint32_t operation = 0u; operation < 8u; ++operation) {
                const std::uint32_t word = 0xa635e000u | source |
                        (destination << 5u) | (operation << 10u);
                const bool matches = source == 4u && destination == 5u &&
                        operation == 0u;
                if (NativeWorldEffectiveShaderApplyField(
                            word, true, 0x01000000u) !=
                        (word | (matches ? 0x08000000u : 0u))) {
                    std::cerr << "authored blend tuple admitted a different mode\n";
                    return false;
                }
            }
        }
    }
    return true;
}

bool TestOutputAlphaBitmapSelection() {
    using foreverviewer::NativeWorldOutputAlphaBitmap;
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;

    // Preprocessing occurs before effective requirement flags are available.
    material.effectiveShaderRequirementFlags.reset();
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) return false;
    material.shaderTextureApplyCount = 3u;
    material.shaderTextureApplySlotsComplete = true;
    material.shaderPassesComplete = true;
    material.bitmaps.resize(2u);
    material.bitmaps[0u].shaderTextureApplyIndex = 0u;
    material.bitmaps[1u].shaderTextureApplyIndex = 2u;
    if (NativeWorldOutputAlphaBitmap(material) != &material.bitmaps[0u]) {
        std::cerr << "program-less output alpha did not select slot zero\n";
        return false;
    }

    material.effectiveShaderRequirementFlags = 0u;
    if (NativeWorldOutputAlphaBitmap(material) != &material.bitmaps[0u]) {
        std::cerr << "requirement flags affected preprocessing selection\n";
        return false;
    }
    material.shaderPasses.resize(1u);
    auto &program = material.shaderPasses.front().pixelProgram;
    auto &selector = program.outputAlphaTextureApplyIndex;
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) return false;
    selector = 2u;
    if (NativeWorldOutputAlphaBitmap(material) != &material.bitmaps[1u]) {
        std::cerr << "output-alpha program selector was ignored\n";
        return false;
    }
    selector = 1u;
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) {
        std::cerr << "missing selected texture-apply slot was compacted\n";
        return false;
    }
    for (std::uint32_t invalid : {3u, 0xffffffffu}) {
        selector = invalid;
        if (NativeWorldOutputAlphaBitmap(material) != &material.bitmaps[0u]) {
            std::cerr << "out-of-range selector lost native slot-zero fallback\n";
            return false;
        }
    }

    material.shaderTextureApplyCount = 0u;
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) return false;
    material.shaderTextureApplyCount = 3u;
    material.shaderTextureApplySlotsComplete = false;
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) return false;
    material.shaderTextureApplySlotsComplete = true;
    material.shaderPassesComplete = false;
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) return false;
    material.shaderPassesComplete = true;
    material.shaderTextureApplyCount.reset();
    if (NativeWorldOutputAlphaBitmap(material) != nullptr) return false;
    return true;
}

bool TestOutputAlphaBinding() {
    using foreverviewer::NativeWorldOutputAlphaAvailable;
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.effectiveShaderRequirementFlags = 0u;
    if (NativeWorldOutputAlphaAvailable(material) != false) return false;
    material.effectiveShaderRequirementFlags = 0x80u;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.shaderTextureApplyCount = 0u;
    if (NativeWorldOutputAlphaAvailable(material) != false) return false;
    material.shaderTextureApplyCount = 3u;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.shaderTextureApplySlotsComplete = true;
    material.bitmaps.resize(2u);
    material.bitmaps[0u].shaderTextureApplyIndex = 0u;
    material.bitmaps[0u].archivedFlags4c = 0x200000u;
    material.bitmaps[1u].shaderTextureApplyIndex = 2u;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.shaderPassesComplete = true;
    if (NativeWorldOutputAlphaAvailable(material) != true) return false;
    // Native tests requirement bit 7, not the sign of material float 14.
    for (float unrelatedAlpha : {-1.0f, 0.0f, 1.0f}) {
        material.genericMaterialValues[14u] = unrelatedAlpha;
        if (NativeWorldOutputAlphaAvailable(material) != true) return false;
    }
    material.shaderPasses.resize(1u);
    auto &selector = material.shaderPasses[0u].pixelProgram.outputAlphaTextureApplyIndex;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    selector = 1u;
    if (NativeWorldOutputAlphaAvailable(material) != false) return false;
    selector = 2u;
    if (NativeWorldOutputAlphaAvailable(material) != false) return false;
    material.bitmaps[1u].archivedFlags4c = 0x200000u;
    if (NativeWorldOutputAlphaAvailable(material) != true) return false;
    for (std::uint32_t invalid : {3u, 0xffffffffu}) {
        selector = invalid;
        if (NativeWorldOutputAlphaAvailable(material) != true) return false;
    }
    material.bitmaps[0u].shaderTextureApplyIndex.reset();
    if (NativeWorldOutputAlphaAvailable(material) != false) return false;
    material.shaderTextureApplySlotsComplete = false;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.shaderTextureApplySlotsComplete = true;
    material.shaderPassesComplete = false;
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.shaderTextureApplyCount.reset();
    if (NativeWorldOutputAlphaAvailable(material).has_value()) return false;
    material.effectiveShaderRequirementFlags = 0x100u;
    if (NativeWorldOutputAlphaAvailable(material) != false) return false;
    return true;
}

bool TestMainDelayedBufferSelection() {
    using foreverviewer::NativeWorldMainDelayedBuffer;
    using foreverviewer::NativeWorldMainDelayedBufferForRequirementFlags;

    struct TestCase {
        std::uint32_t requirementFlags;
        NativeWorldMainDelayedBuffer expected;
    };
    constexpr std::array<TestCase, 8u> bitCombinations{{
            {0u, NativeWorldMainDelayedBuffer::Opaque406},
            {0x80u, NativeWorldMainDelayedBuffer::OutputAlpha415},
            {0x100u, NativeWorldMainDelayedBuffer::Distance424},
            {0x180u, NativeWorldMainDelayedBuffer::Distance424},
            {0x40000u, NativeWorldMainDelayedBuffer::SeparateOrUnsupported},
            {0x40080u, NativeWorldMainDelayedBuffer::SeparateOrUnsupported},
            {0x40100u, NativeWorldMainDelayedBuffer::SeparateOrUnsupported},
            {0x40180u, NativeWorldMainDelayedBuffer::SeparateOrUnsupported},
    }};
    constexpr std::array<std::uint32_t, 4u> unrelatedBits{{
            0u, 0x1u, 0x30000800u, 0x80020040u}};
    for (const auto &test : bitCombinations) {
        for (const std::uint32_t unrelated : unrelatedBits) {
            if (NativeWorldMainDelayedBufferForRequirementFlags(
                        test.requirementFlags | unrelated) != test.expected) {
                std::cerr << "native main delayed-buffer bit priority changed\n";
                return false;
            }
        }
    }

    // Rally HighQ's effective SRequirement word selects +415. Supplying the
    // adjacent serialized shader-flags word instead would incorrectly select
    // +424, so the two public fields must not be interchanged.
    if (NativeWorldMainDelayedBufferForRequirementFlags(0x30039080u) !=
                NativeWorldMainDelayedBuffer::OutputAlpha415 ||
        NativeWorldMainDelayedBufferForRequirementFlags(0x0020fff1u) !=
                NativeWorldMainDelayedBuffer::Distance424) {
        std::cerr << "HighQ requirement and archive shader flags were conflated\n";
        return false;
    }
    return true;
}

bool TestRuntimeOpacityRequirementSelection() {
    using foreverviewer::NativeWorldEffectiveShaderRequirements;
    using foreverviewer::NativeWorldPreparedShaderRequirements;
    using foreverviewer::NativeWorldOutputAlphaAvailable;
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;
    material.shaderApplyField = 0x06400001u;
    material.shaderRequirementsByOpacity = {{0xb003f800u, 0xb003f980u}};
    if (NativeWorldEffectiveShaderRequirements(material, std::nullopt) ||
        NativeWorldEffectiveShaderRequirements(material, false) != 0xb003f800u ||
        NativeWorldEffectiveShaderRequirements(material, true) != 0xb003f980u)
        return false;
    if (NativeWorldPreparedShaderRequirements(material, std::nullopt) ||
        NativeWorldPreparedShaderRequirements(material, false) != 0xb000f800u ||
        NativeWorldPreparedShaderRequirements(material, true) != 0xb000f980u)
        return false;
    material.effectiveShaderRequirementFlags = 0xb003f800u;
    if (NativeWorldEffectiveShaderRequirements(material, std::nullopt) ||
        NativeWorldEffectiveShaderRequirements(material, true) != 0xb003f980u)
        return false;
    material.shaderTextureApplyCount = 1u;
    material.shaderTextureApplySlotsComplete = true;
    material.shaderPassesComplete = true;
    material.bitmaps.resize(1u);
    material.bitmaps[0].shaderTextureApplyIndex = 0u;
    material.bitmaps[0].archivedFlags4c = 0x01d40000u;
    const auto requirements = NativeWorldEffectiveShaderRequirements(material, true);
    if (NativeWorldOutputAlphaAvailable(material, requirements) != false)
        return false;
    material.bitmaps[0].archivedFlags4c |= 0x200000u;
    if (NativeWorldOutputAlphaAvailable(material, requirements) != true ||
        NativeWorldOutputAlphaAvailable(material) != false)
        return false;
    material.shaderRequirementsByOpacity[1].reset();
    if (NativeWorldEffectiveShaderRequirements(material, true) ||
        NativeWorldPreparedShaderRequirements(material, true)) return false;
    material.shaderApplyField = 0x060000a4u;
    // A prepared copy must not mutate the archive/load state, and unknown
    // requirements must remain distinct from a known all-zero requirement.
    for (std::uint32_t bit = 0u; bit < 32u; ++bit) {
        const std::uint32_t flags = 1u << bit;
        material.effectiveShaderRequirementFlags = flags;
        if (NativeWorldPreparedShaderRequirements(material, std::nullopt) !=
                    ((bit == 16u || bit == 17u) ? 0u : flags) ||
                material.effectiveShaderRequirementFlags != flags) return false;
    }
    material.effectiveShaderRequirementFlags.reset();
    if (NativeWorldPreparedShaderRequirements(material, false)) return false;
    return NativeWorldEffectiveShaderRequirements(material, std::nullopt) ==
            material.effectiveShaderRequirementFlags;
}

bool TestVertexPrelightRange() {
    using foreverviewer::NativeVertexPrelightScaleTrans;
    const auto rally = NativeVertexPrelightScaleTrans({0.65f, 1.0f});
    std::array<std::uint32_t, 2> rallyBits{};
    std::memcpy(rallyBits.data(), rally.data(), sizeof(rallyBits));
    if (rallyBits[0] != 0x3eb33334u || rallyBits[1] != 0x3f266666u ||
        NativeVertexPrelightScaleTrans({0.0f, 1.0f}) !=
                std::array<float, 2>{1.0f, 0.0f} ||
        NativeVertexPrelightScaleTrans({-2.0f, 2.0f}) !=
                std::array<float, 2>{1.0f, 0.0f} ||
        NativeVertexPrelightScaleTrans({2.0f, -2.0f}) !=
                std::array<float, 2>{-1.0f, 1.0f}) {
        std::cerr << "native prelight endpoint clamp or register bits changed\n";
        return false;
    }
    return true;
}

bool TestVertexPrelightEligibility() {
    using forevervalidator::experimental::PhysicsSandboxRenderMesh;
    using forevervalidator::experimental::PhysicsSandboxRenderMaterial;
    using forevervalidator::experimental::PhysicsSandboxShaderPass;
    using foreverviewer::NativeWorldCanVertexPrelight;
    using foreverviewer::NativeWorldVertexPrelightUsesAmbient;
    constexpr std::uint32_t VhlslClassId = 0x09074000u;
    constexpr std::array<const char *, 7u> identifiers{{
            "DGbxGenCodePC3_PrelightCV",
            "DGbxGenCodePC3_PrelightCV_DblSidedAmbient",
            "DGbxVGenCodePC2_Prelight",
            "DGbxVGenCodePC3_Prelight",
            "DGbxVGenCodePC3_Prelight_NoDot",
            "DGbxVGenCodePC3_Prelight_NoAmbient",
            "DGbxVGenCodePC3_Prelight_NoVertexColor"}};

    PhysicsSandboxRenderMaterial material;
    if (NativeWorldCanVertexPrelight(material)) {
        std::cerr << "material without a first vertex program became prelightable\n";
        return false;
    }
    material.shaderPasses.emplace_back();
    auto &program = material.shaderPasses.front().vertexProgram;
    program.classId = VhlslClassId;
    material.hasGenericMaterial = true;
    PhysicsSandboxRenderMesh mesh;
    mesh.nativeVertexPrelightEligible = true;
    for (const char *identifier : identifiers) {
        program.source = std::string{"vs_1_1 main() { "} + identifier + "; }";
        if (!NativeWorldCanVertexPrelight(material) ||
            !NativeWorldCanVertexPrelight(mesh, material)) {
            std::cerr << "native PreLightV identifier was not recognized\n";
            return false;
        }
    }

    program.source = "DGbxVGenCodePC3_Prelight;";
    mesh.nativeVertexPrelightEligible = false;
    if (NativeWorldCanVertexPrelight(mesh, material)) {
        std::cerr << "non-indexed or sprite visual became prelightable\n";
        return false;
    }
    mesh.nativeVertexPrelightEligible = true;
    material.hasGenericMaterial = false;
    if (NativeWorldCanVertexPrelight(mesh, material)) {
        std::cerr << "non-generic shader became prelightable\n";
        return false;
    }
    material.hasGenericMaterial = true;
    material.shaderFlags = 0x1000u;
    if (!NativeWorldCanVertexPrelight(material) ||
        !NativeWorldCanVertexPrelight(mesh, material)) {
        std::cerr << "serialized shader flags were confused with transient native state\n";
        return false;
    }
    material.shaderFlags = 0u;

    if (!NativeWorldVertexPrelightUsesAmbient(material)) {
        std::cerr << "ordinary native prelight lost ambient initialization\n";
        return false;
    }
    program.source = "DGbxVGenCodePC3_Prelight_NoAmbient;";
    if (!NativeWorldCanVertexPrelight(mesh, material) ||
        NativeWorldVertexPrelightUsesAmbient(material)) {
        std::cerr << "NoAmbient changed eligibility or kept ambient enabled\n";
        return false;
    }
    program.source = "// DGbxVGenCodePC3_Prelight_NoAmbient\n";
    if (NativeWorldVertexPrelightUsesAmbient(material)) {
        std::cerr << "commented native NoAmbient define was ignored\n";
        return false;
    }

    // DefineIdUpdateFromText scans raw text rather than stripping comments,
    // and does not require an identifier boundary before its DGbx prefix.
    program.source = "// DGbxVGenCodePC3_Prelight_NoDot\n";
    if (!NativeWorldCanVertexPrelight(material)) {
        std::cerr << "native raw-source comment scan changed\n";
        return false;
    }
    program.source = "prefixDGbxVGenCodePC3_Prelight();";
    if (!NativeWorldCanVertexPrelight(material)) {
        std::cerr << "native DGbx substring scan gained a leading boundary\n";
        return false;
    }
    for (const std::string &source : {
                 std::string{"DGbxVGenCodePC3_PrelightSuffix;"},
                 std::string{"DGbxVGenCodePC3_Projector;"},
                 std::string{"DGbxVGenCodePC3_Prelight"}}) {
        program.source = source;
        if (NativeWorldCanVertexPrelight(material)) {
            std::cerr << "non-native or unterminated PreLightV token was accepted\n";
            return false;
        }
    }

    program.source = "DGbxVGenCodePC3_Prelight;";
    program.classId = 0u;
    if (NativeWorldCanVertexPrelight(material)) {
        std::cerr << "untyped vertex source became prelightable\n";
        return false;
    }
    program.classId = VhlslClassId;
    program.source.clear();
    if (NativeWorldCanVertexPrelight(material)) {
        std::cerr << "unavailable vertex source became prelightable\n";
        return false;
    }

    program.source = "DGbxVGenCodePC3_Projector;";
    PhysicsSandboxShaderPass later;
    later.vertexProgram.classId = VhlslClassId;
    later.vertexProgram.source = "DGbxVGenCodePC3_Prelight;";
    material.shaderPasses.push_back(std::move(later));
    if (NativeWorldCanVertexPrelight(material)) {
        std::cerr << "later shader pass changed first-pass PreLightV eligibility\n";
        return false;
    }
    return true;
}

bool TestMoodImageBindings() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() /
            ("foreverviewer-mood-bindings-" + std::to_string(
                    std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {
        fs::path root;
        ~Cleanup() {
            std::error_code error;
            fs::remove_all(root, error);
        }
    } cleanup{root};
    const auto mood = root / "Mood";
    fs::create_directories(mood / "Nested");
    for (const auto *name : {"EnvCubicSoft.dds", "EnvCubicSpecA.dds",
                             "DefaultCubeReflectSoft.dds",
                             "Grass.tga", "Fallback.dds", "Nested/Custom.dds"}) {
        std::ofstream(mood / name).put('x');
    }
    const std::string prefix = "Techno2\\Media\\Texture\\Image\\";
    const std::vector<GameSkinImageRemap> aliases{
            {prefix + "DefaultCubeReflectSoft.dds", "EnvCubicSoft"},
            {prefix + "DefaultCubeReflectHardSpecA.dds", "EnvCubicSpecA"},
            {prefix + "GrassFresnel.tga", "Grass"},
            {prefix + "Custom.dds", "Nested\\Custom"},
            {prefix + "Fallback.dds", "Missing"},
            {prefix + "Unavailable.dds", "Missing"}};
    foreverviewer::assets::Install install;
    install.gameData = root;
    const auto files = foreverviewer::assets::OpenInstall(install);
    using foreverviewer::assets::GameFile;
    const GameFile gameRoot(*files, foreverviewer::assets::Area::GameData);
    const auto resolve = [&](const std::string &name) {
        return foreverviewer::ResolveMoodImagePath(
                prefix + name, gameRoot / "Installed" / name, gameRoot / "Mood", aliases);
    };
    const GameFile moodFile = gameRoot / "Mood";
    if (resolve("DefaultCubeReflectSoft.dds") != moodFile / "EnvCubicSoft.dds" ||
        resolve("DefaultCubeReflectHardSpecA.dds") != moodFile / "EnvCubicSpecA.dds" ||
        resolve("GrassFresnel.tga") != moodFile / "Grass.tga" ||
        resolve("Custom.dds") != moodFile / "Nested\\Custom.dds" ||
        resolve("Fallback.dds") != moodFile / "Fallback.dds" ||
        resolve("Unavailable.dds") != gameRoot / "Installed\\Unavailable.dds" ||
        resolve("Other.dds") != gameRoot / "Installed\\Other.dds") {
        std::cerr << "mood image aliases or installed-image fallbacks changed\n";
        return false;
    }
    fs::remove(mood / "EnvCubicSpecA.dds");
    if (resolve("DefaultCubeReflectHardSpecA.dds") !=
            gameRoot / "Installed\\DefaultCubeReflectHardSpecA.dds") {
        std::cerr << "missing mood cube must retain the archived resource\n";
        return false;
    }
    if (foreverviewer::ResolveMoodImagePath(
                prefix + "DefaultCubeReflectSoft.dds",
                gameRoot / "Installed\\DefaultCubeReflectSoft.dds", moodFile, aliases, false) !=
                moodFile / "EnvCubicSoft.dds" ||
        foreverviewer::ResolveMoodImagePath(
                prefix + "Fallback.dds", gameRoot / "Installed\\Fallback.dds",
                moodFile, aliases, false) != gameRoot / "Installed\\Fallback.dds") {
        std::cerr << "cube images must use authored aliases, not filename guesses\n";
        return false;
    }
    return true;
}

bool TestReflectionBindings() {
    for (int mode = 0; mode <= 63; ++mode) {
        if (foreverviewer::NativeWorldUsesClampedFresnel(mode) !=
                (mode == 5 || mode == 36 || mode == 52 || mode == 53 || mode == 61 || mode == 62 ||
                 mode == 20 || mode == 30 || mode == 31 || mode == 32 || mode == 41 || mode == 42)) {
            std::cerr << "world Fresnel addressing escaped its shader family\n";
            return false;
        }
        for (unsigned available = 0; available != 16; ++available) {
            const unsigned environment = (available & 1u) ? 11u : 0u;
            const unsigned authored = (available & 2u) ? 22u : 0u;
            const unsigned material = (available & 4u) ? 33u : 0u;
            const unsigned soft = (available & 8u) ? 44u : 0u;
            for (bool remapped : {false, true}) {
                for (bool warp : {false, true}) {
                    const unsigned expected = mode == 8 && environment
                            ? environment
                            : remapped && authored ? authored
                            : warp && material ? material
                            : (mode == 5 || mode == 36 || mode == 37 || mode == 52 || mode == 53 ||
                               mode == 61 || mode == 62) && soft
                            ? soft : authored ? authored : environment;
                    if (foreverviewer::NativeWorldReflectionTexture(
                                mode, environment, authored, remapped,
                                warp, material, soft) != expected) {
                        std::cerr << "mood cube binding or existing fallback changed\n";
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

}  // namespace

int main() {
    if (!TestBaseDiffusePrelightSelection() || !TestTwoSidedAmbientNormalRequirement() ||
        !TestWeatherImageRgb() ||
        !TestDirectionalShadowReceiverMasks() || !TestEffectiveShaderApplyField() ||
        !TestOutputAlphaBitmapSelection() || !TestOutputAlphaBinding() ||
        !TestRuntimeOpacityRequirementSelection() ||
        !TestMainDelayedBufferSelection() ||
        !TestVertexPrelightRange() || !TestVertexPrelightEligibility() ||
        !TestMoodImageBindings() ||
        !TestReflectionBindings()) return 1;
    using foreverviewer::NativeWorldBitmapUsesMipMaps;
    for (std::uint32_t bit = 0u; bit < 32u; ++bit) {
        const std::uint32_t unrelated = (1u << bit) & ~0x100000u;
        if (NativeWorldBitmapUsesMipMaps(0x09011000u, unrelated) ||
            !NativeWorldBitmapUsesMipMaps(0x09011000u, unrelated | 0x100000u) ||
            !NativeWorldBitmapUsesMipMaps(0u, unrelated)) {
            std::cerr << "bitmap mipmapping must follow its archived enable bit\n";
            return 1;
        }
    }
    // Native FlagE binds 128x128 with one mip despite eight DDS levels.
    // FlagC retains the enabled policy; absent metadata keeps the fallback.
    // Alpine/Rally mood Clouds disable bit 20; the other mood families set it.
    if (NativeWorldBitmapUsesMipMaps(0x09011000u, 0x01c40000u) ||
        !NativeWorldBitmapUsesMipMaps(0x09011000u, 0x01d40000u) ||
        NativeWorldBitmapUsesMipMaps(0x09011000u, 0x15c40000u) ||
        !NativeWorldBitmapUsesMipMaps(0x09011000u, 0x15d40000u) ||
        !NativeWorldBitmapUsesMipMaps(0u, 0u)) {
        std::cerr << "native bitmap mip policy changed\n";
        return 1;
    }
    using foreverviewer::NativeWorldDisablesFaceCulling;
    for (std::uint32_t passMode = 0; passMode != 4; ++passMode) {
        for (std::uint32_t bit = 0; bit != 32; ++bit) {
            const std::uint32_t unrelated = (1u << bit) & ~0x400u;
            const std::uint32_t pass = 0xfffc00ffu | (passMode << 8u);
            if (NativeWorldDisablesFaceCulling(unrelated, pass) ||
                NativeWorldDisablesFaceCulling(unrelated | 0x400u, pass) !=
                        (passMode != 2u)) {
                std::cerr << "native culling must follow requirement and pass bits\n";
                return 1;
            }
        }
    }
    // SkyDay, roof cutouts and authored grass fences use the same native rule.
    if (NativeWorldDisablesFaceCulling(0xb003f800u, 0x1u) ||
        !NativeWorldDisablesFaceCulling(0xb0038480u, 0x1u) ||
        !NativeWorldDisablesFaceCulling(0x800b8d80u, 0x1u) ||
        NativeWorldDisablesFaceCulling(0xb0038480u, 0x201u) ||
        NativeWorldDisablesFaceCulling(0x94f489f8u, 0x1u) ||
        !NativeWorldDisablesFaceCulling(0x94f48df8u, 0x1u) ||
        NativeWorldDisablesFaceCulling(0x94f48df8u, 0x201u)) {
        std::cerr << "native sky, roof, fence, and two-pass culling were conflated\n";
        return 1;
    }
    using foreverviewer::NativeShadowMaterialCasts;
    for (std::uint32_t bit = 0u; bit < 32u; ++bit) {
        const std::uint32_t flags = 1u << bit;
        if (NativeShadowMaterialCasts(flags) != (bit != 18u) ||
            NativeShadowMaterialCasts(flags | 0x40000u) ||
            !NativeShadowMaterialCasts(flags & ~0x40000u)) {
            std::cerr << "native no-shadow shader flag was not isolated\n";
            return 1;
        }
    }
    using foreverviewer::NativeShadowAlphaTest;
    using foreverviewer::NativeShadowShader;
    using foreverviewer::NativeShadowShaderInput;
    using foreverviewer::NativeShadowShaderKind;
    using foreverviewer::NativeShadowTextureAddress;
    for (std::uint32_t mode = 0u; mode < 24u; ++mode) {
        for (std::uint32_t index = 0u; index < 64u; ++index) {
            const auto address = NativeShadowTextureAddress(0xabff0000u | mode, index);
            const auto expectedIndex = mode == 0u || mode == 13u || mode == 20u
                    ? index & 31u : 31u;
            if (!address || ((*address >> 15u) & 31u) != expectedIndex ||
                (*address & ~0xf8000u) != ((0xabff0000u | mode) & ~0xf8000u)) {
                std::cerr << "native shadow packed texture-coordinate load changed\n";
                return 1;
            }
        }
    }
    if (NativeShadowTextureAddress(24u, 0u)) return 1;
    NativeShadowShaderInput shadowInput;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Unknown) return 1;
    shadowInput.requirements = 0u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Opaque) return 1;
    shadowInput.requirements = 0x80u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Unknown) return 1;
    shadowInput.isApply = false;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Rejected) return 1;
    shadowInput.isApply = true;
    shadowInput.hasOutputAlphaSampler = true;
    shadowInput.outputAlphaAddress = 0u;
    shadowInput.outputAlphaFormatIsRgba = true;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Alpha) return 1;
    shadowInput.requirements = 0x580u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Unknown) return 1;
    shadowInput.outputAlphaBitmapFlags50 = 0u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Alpha ||
        !NativeShadowShader(shadowInput).doubleSided) return 1;
    shadowInput.outputAlphaBitmapFlags50 = 4u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Opaque) return 1;
    shadowInput.requirements = 0x80u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Alpha) return 1;
    shadowInput.outputAlphaAddress = 1u << 15u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Rejected) return 1;
    shadowInput.requirements = 0x180u;
    if (NativeShadowShader(shadowInput).kind != NativeShadowShaderKind::Opaque) return 1;
    const auto forcedAlpha = foreverviewer::NativeForcedShadowAlphaTest(0x06000001u, 0x7f007fu);
    if (forcedAlpha.compare != 3 || forcedAlpha.reference != 51.0f / 255.0f) return 1;
    for (bool textured : {false, true}) {
        for (bool opacityMap : {false, true}) {
            for (std::uint32_t compare = 0u; compare != 8u; ++compare) {
                for (std::uint32_t reference = 0u; reference != 256u; ++reference) {
                    const auto state = NativeShadowAlphaTest(
                            (compare << 24u) | (reference << 14u) |
                                    (opacityMap ? 0x400000u : 0u) | 1u,
                            textured);
                    const bool automatic = compare == 6u;
                    const bool enabled = textured && (!automatic || opacityMap);
                    const int expectedCompare = enabled
                            ? (automatic ? 3 : static_cast<int>(compare)) : 6;
                    const float expectedReference = enabled
                            ? static_cast<float>(automatic ? 51u : reference) /
                                    255.0f : 0.0f;
                    if (state.compare != expectedCompare ||
                        state.reference != expectedReference) {
                        std::cerr << "native forced-depth alpha state changed\n";
                        return 1;
                    }
                }
            }
        }
    }
    const auto depthCutout = NativeShadowAlphaTest(0x06400001u, true);
    for (std::uint32_t compare = 0u; compare < 8u; ++compare) {
        for (std::uint32_t reference = 0u; reference < 256u; ++reference) {
            const std::uint32_t field = (compare << 24u) |
                    ((255u - reference) << 14u) | 0x400001u;
            const std::uint32_t field2 = 0xc35a0080u | (reference << 8u);
            const auto shadow = NativeShadowAlphaTest(field, true, field2);
            const auto disabled = NativeShadowAlphaTest(field, true, field2 & ~0x80u);
            const auto untextured = NativeShadowAlphaTest(field, false, field2);
            if (shadow.compare != (compare == 6u ? 3 : static_cast<int>(compare)) ||
                shadow.reference != static_cast<float>(compare == 6u ? 51u : reference) / 255.0f ||
                disabled.reference != static_cast<float>(compare == 6u ? 51u : 255u - reference) / 255.0f ||
                untextured.compare != 6 || untextured.reference != 0.0f) {
                std::cerr << "native shadow alpha-reference override changed\n";
                return 1;
            }
        }
    }
    for (std::uint32_t alpha : {0u, 50u, 51u, 52u, 127u, 128u, 255u}) {
        if ((static_cast<float>(alpha) / 255.0f > depthCutout.reference) !=
                (alpha > 51u)) {
            std::cerr << "native shadow cutout must use strict GREATER 51\n";
            return 1;
        }
    }
    using foreverviewer::NativeWorldAlphaTest;
    for (bool transparent : {false, true}) {
        for (bool textured : {false, true}) {
            for (std::uint32_t source = 0; source != 32; ++source) {
                const auto automatic = NativeWorldAlphaTest(
                        0x06400000u | source, textured, transparent);
                const bool sourceCanInitiate = source == 0u || source == 4u;
                const bool cutout = textured && !transparent && sourceCanInitiate;
                if (automatic.compare != (cutout ? 3 : 6) ||
                    automatic.reference != (cutout ? 128.0f / 255.0f : 0.0f)) {
                    std::cerr << "automatic alpha source-factor gate changed\n";
                    return 1;
                }
            }
            for (std::uint32_t compare = 0; compare != 8; ++compare) {
                if (compare == 6) continue;
                for (std::uint32_t reference : {0u, 127u, 128u, 255u}) {
                    const auto authored = NativeWorldAlphaTest(
                            (compare << 24u) | (reference << 14u) | 0xa4u,
                            textured, transparent);
                    if (authored.compare != (textured
                                ? static_cast<std::int32_t>(compare) : 6) ||
                        authored.reference != (textured
                                ? static_cast<float>(reference) / 255.0f : 0.0f)) {
                        std::cerr << "authored alpha comparison changed\n";
                        return 1;
                    }
                }
            }
        }
    }
    const auto advertising = NativeWorldAlphaTest(0x06000001u, true, false);
    if (advertising.compare != 6 || advertising.reference != 0.0f) {
        std::cerr << "source ONE must not acquire automatic alpha testing\n";
        return 1;
    }
    const auto sourceAlpha = NativeWorldAlphaTest(0x06400004u, true, false);
    if (sourceAlpha.compare != 3 || sourceAlpha.reference != 128.0f / 255.0f) {
        std::cerr << "source alpha automatic cutout changed\n";
        return 1;
    }
    for (int mode = 0; mode <= 63; ++mode) {
        const bool expected = mode == 5 || mode == 36 || mode == 37 || mode == 52 || mode == 53 ||
                mode == 61 || mode == 62;
        if (foreverviewer::NativeWorldUsesSoftEnvironment(mode) != expected) {
            std::cerr << "native soft-environment shader binding changed\n";
            return 1;
        }
    }
    using foreverviewer::NativeWorldUsesPointSampler;
    if (!NativeWorldUsesPointSampler(0x1600u) ||
        !NativeWorldUsesPointSampler(0x121601u) ||
        NativeWorldUsesPointSampler(0x1602u) ||
        NativeWorldUsesPointSampler(0x1605u) ||
        NativeWorldUsesPointSampler(0x1607u)) {
        std::cerr << "native point filter must follow the keeper mode bits\n";
        return 1;
    }
    using foreverviewer::NativeWorldSamplerAnisotropy;
    using foreverviewer::NativeWorldUsesAnisotropicSampler;
    using foreverviewer::NativeWorldMaterialSamplerBindings;
    using foreverviewer::NativeWorldSamplerLodBias;
    using foreverviewer::NativeWorldSamplerAddress;
    for (int mode : {1, 2, 3, 18, 19, 49, 51}) {
        const auto bindings = foreverviewer::NativeWorldSurfaceSamplerBindings(mode);
        if (bindings[0].textureUnit != 0 || bindings[0].samplerName != "Blend1" ||
            bindings[1].textureUnit != 9 || bindings[1].samplerName != "Blend2" ||
            bindings[2].textureUnit != 10 || bindings[2].samplerName != "BlendI" ||
            bindings[3].samplerName != (mode <= 3 ? "Stripe" :
                    mode == 19 ? "Blend3" : mode == 51 ? "SoilFix" : "")) {
            std::cerr << "terrain sampler roles were lost or conflated\n";
            return 1;
        }
    }
    // Installed Stadium dirt maps inherit anisotropy from their bitmap;
    // grass/Clouds remain trilinear at the same maximum global setting.
    for (const auto flags50 : {0x1e640003u, 0x04640003u, 0x04440001u, 0x1e440001u}) {
        const auto state = foreverviewer::NativeWorldSampler(0x1605u,
                0x01d40000u, flags50, 0x02000a00u, 0, -0.5f, 0, 3u);
        const auto expected = (flags50 >> 21u) & 3u;
        if (state.filtering != expected || state.mipFiltering != 2 ||
            state.lodBias != -0.5f || state.minimumMipLevel != 0 ||
            state.address[0] != 0 || state.address[1] != 0 ||
            foreverviewer::NativeWorldSamplerAnisotropy(state.filtering == 3,
                    false, 16, 16) != (expected == 3 ? 16 : 1)) {
            std::cerr << "maximum quality changed inherited surface sampler state\n";
            return 1;
        }
    }
    for (int mode = 0; mode <= 63; ++mode) {
        const auto bindings = foreverviewer::NativeWorldWaterSamplerBindings(mode);
        const std::array<foreverviewer::WorldMaterialSamplerBinding, 4> expected{{
                {2u, "Normal"}, {19u, "Reflect"}, {7u, "Fresnel"}, {20u, "Refrac"}}};
        for (std::size_t slot = 0; slot < bindings.size(); ++slot) {
            const bool water = mode == 20 || mode == 30;
            if (bindings[slot].textureUnit != (water ? expected[slot].textureUnit : 0u) ||
                bindings[slot].samplerName != (water ? expected[slot].samplerName : "")) {
                std::cerr << "water sampler role escaped its native program\n";
                return 1;
            }
        }
    }
    for (int mode = 0; mode <= 63; ++mode) {
        const auto bindings = foreverviewer::NativeWorldClassicSamplerBindings(mode);
        if ((mode >= 13 && mode <= 17) || mode == 38) {
            if (bindings[0].textureUnit != 0u || bindings[0].samplerName != "Diffuse" ||
                bindings[1].textureUnit != 8u || bindings[1].samplerName != "Clouds") {
                std::cerr << "classic PX2 diffuse/cloud keepers were conflated\n";
                return 1;
            }
        } else if (!bindings[0].samplerName.empty() || !bindings[1].samplerName.empty()) {
            std::cerr << "classic samplers leaked into an unrelated shader family\n";
            return 1;
        }
    }
    // Original Snow RACE draw 3825: Diffuse clamps, Clouds wraps. Both use
    // the archived bitmap's trilinear filter, not the texture upload default.
    const auto snowDiffuse = foreverviewer::NativeWorldSampler(
            5637u, 368312320u, 71565313u, 50334208u, 0.0f, 0.0f, 0u, 3u);
    const auto snowClouds = foreverviewer::NativeWorldSampler(
            5893u, 30670849u, 507772929u, 33556992u, 0.0f, 0.0f, 0u, 3u);
    if (snowDiffuse.address[0] != 2u || snowDiffuse.address[1] != 2u ||
        snowClouds.address[0] != 0u || snowClouds.address[1] != 0u ||
        snowDiffuse.filtering != 2u || snowClouds.filtering != 2u ||
        snowDiffuse.mipFiltering != 2u || snowClouds.mipFiltering != 2u ||
        snowDiffuse.lodBias != 0.0f || snowClouds.lodBias != 0.0f ||
        snowDiffuse.minimumMipLevel != 0u || snowClouds.minimumMipLevel != 0u ||
        snowDiffuse.treeMipLodBias || snowClouds.treeMipLodBias) {
        std::cerr << "native Snow PX2 sampler records changed\n";
        return 1;
    }
    for (const auto &fixture : NativeWorldSamplerFixtures) {
        const auto &h = fixture.input;
        float bias, bitmapBias, minimumBias;
        std::memcpy(&bias, &h[2], sizeof(float));
        std::memcpy(&bitmapBias, &h[7], sizeof(float));
        std::memcpy(&minimumBias, &h[13], sizeof(float));
        const auto state = foreverviewer::NativeWorldSampler(
                h[1], h[4], h[5], h[6], bias, bitmapBias, h[3], h[12], minimumBias);
        constexpr unsigned filters[]{1u, 2u, 2u, 3u};
        const bool border = state.address[0] == 3u || state.address[1] == 3u || state.address[2] == 3u;
        std::array<std::uint32_t, 9> actual{{h[0], state.address[0] + 1u, state.address[1] + 1u,
                h[8] > 1u ? state.address[2] + 1u : UINT32_MAX,
                border ? state.borderColor : UINT32_MAX, filters[state.filtering],
                state.mipFiltering, 0u, state.minimumMipLevel}};
        std::memcpy(&actual[7], &state.lodBias, sizeof(float));
        if (actual != fixture.output || state.treeMipLodBias != ((h[1] & 0x80u) != 0u)) {
            std::cerr << "native recorded sampler states changed\n";
            return 1;
        }
    }
    for (unsigned quality = 0u; quality <= 5u; ++quality) {
        if (foreverviewer::NativeWorldMaximumFiltering(quality) != (quality < 2u ? quality + 1u : 3u)) {
            std::cerr << "native filtering quality conversion changed\n";
            return 1;
        }
    }
    for (std::uint32_t automatic : {0u, 1u}) {
        for (std::uint32_t overrideBias : {0u, 0x80u, 0x80000000u, 0x80000080u}) {
            for (unsigned u = 0u; u < 4u; ++u) {
                for (unsigned v = 0u; v < 4u; ++v) {
                    const auto flags = automatic | overrideBias | (u << 3u) | (v << 5u);
                    const auto bitmapFlags = ((3u - u) << 25u) | ((3u - v) << 27u);
                    const auto address = NativeWorldSamplerAddress(flags, bitmapFlags);
                    if (address[0] != (automatic ? 3u - u : u) ||
                        address[1] != (automatic ? 3u - v : v) ||
                        NativeWorldSamplerLodBias(flags, 0.25f, -1.0f) !=
                                (automatic && !(overrideBias & 0x80u) ? -1.0f : 0.25f) ||
                        NativeWorldSamplerAddress(flags, bitmapFlags | 0x80000000u) !=
                                std::array<unsigned, 2u>{2u, 2u}) {
                        std::cerr << "bitmap defaults overwrote explicit sampler state\n";
                        return 1;
                    }
                }
            }
        }
    }
    if (NativeWorldSamplerAddress(0x1605u, 0x11f40000u) !=
                std::array<unsigned, 2u>{0u, 2u} ||
        NativeWorldSamplerAddress(0x1755u, 0x15940001u) !=
                std::array<unsigned, 2u>{2u, 2u} ||
        NativeWorldSamplerLodBias(0x1605u, 0.0f, -1.0f) != -1.0f) {
        std::cerr << "captured VDep FenceA/FadeXZ defaults changed\n";
        return 1;
    }
    const auto screenBindings = NativeWorldMaterialSamplerBindings(4);
    if (screenBindings[0].samplerName != "Advert" ||
        screenBindings[0].textureUnit != 0u ||
        screenBindings[1].samplerName != "Mask" ||
        screenBindings[1].textureUnit != 14u ||
        !screenBindings[2].samplerName.empty()) {
        std::cerr << "screen mask lost its independent material sampler binding\n";
        return 1;
    }
    const auto highwayBindings = NativeWorldMaterialSamplerBindings(14);
    if (highwayBindings[0].samplerName != "Diffuse" ||
        highwayBindings[0].textureUnit != 0u ||
        !highwayBindings[1].samplerName.empty() ||
        !highwayBindings[2].samplerName.empty()) {
        std::cerr << "IslandHighway lost its sole Diffuse sampler binding\n";
        return 1;
    }
    for (int mode : {31, 32}) {
        const auto bindings = NativeWorldMaterialSamplerBindings(mode);
        if (bindings[0].samplerName != "Diffuse" || bindings[0].textureUnit != 0u ||
            bindings[1].samplerName != (mode == 31 ? "SelfIllum" : "TransluRGB") ||
            bindings[1].textureUnit != (mode == 31 ? 4u : 10u) ||
            !bindings[2].samplerName.empty()) {
            std::cerr << "Bay FCOut lost its independent diffuse/optical sampler bindings\n";
            return 1;
        }
    }
    // Draw 9293 inherits filter 3 from the bitmap and reaches the configured
    // hardware cap. An explicit filter 2 keeper must ignore that bitmap mode.
    if (!NativeWorldUsesAnisotropicSampler(0x1605u, 0x04640003u) ||
        NativeWorldSamplerAnisotropy(
                NativeWorldUsesAnisotropicSampler(0x1605u, 0x04640003u),
                false, 16.0f, 16.0f) != 16.0f ||
        NativeWorldUsesAnisotropicSampler(0x1604u, 0x04640003u) ||
        NativeWorldSamplerAnisotropy(
                NativeWorldUsesAnisotropicSampler(0x1604u, 0x04640003u),
                false, 16.0f, 16.0f) != 1.0f) {
        std::cerr << "IslandHighway Diffuse filtering lost native inheritance\n";
        return 1;
    }
    // The captured screen draw resolves its explicit point Advert keeper
    // and automatic anisotropic Mask keeper to different native samplers.
    if (NativeWorldSamplerAnisotropy(
                NativeWorldUsesAnisotropicSampler(0x1600u, 0x04040003u),
                false, 4.0f, 16.0f) != 1.0f ||
        NativeWorldSamplerAnisotropy(
                NativeWorldUsesAnisotropicSampler(0x1605u, 0x04640003u),
                false, 4.0f, 16.0f) != 4.0f) {
        std::cerr << "native screen Advert and Mask filtering were conflated\n";
        return 1;
    }
    for (float configured : {0.0f, 1.0f, 2.0f, 4.0f, 8.0f}) {
        for (float maximum : {1.0f, 2.0f, 16.0f}) {
            if (NativeWorldSamplerAnisotropy(true, false, configured, maximum) !=
                        std::max(1.0f, std::min(configured, maximum)) ||
                NativeWorldSamplerAnisotropy(false, false, configured, maximum) != 1.0f) {
                std::cerr << "material sampler failed to reset or clamp anisotropy\n";
                return 1;
            }
        }
    }
    for (int mode = 0; mode <= 63; ++mode) {
        const auto bindings = NativeWorldMaterialSamplerBindings(mode);
        if (mode == 4 || mode == 14 || mode == 31 || mode == 32) continue;
        if (mode == 5 || mode == 36 || mode == 61 || mode == 62) {
            if (bindings[0].samplerName != "Diffuse" || bindings[0].textureUnit != 0u ||
                bindings[1].samplerName != "Normal" || bindings[1].textureUnit != 2u ||
                bindings[2].samplerName != "Specular" || bindings[2].textureUnit != 3u) {
                std::cerr << "native world PC3 material sampler bindings changed\n";
                return 1;
            }
        } else if (mode == 22) {
            if (bindings[0].samplerName != "FenceA" || bindings[0].textureUnit != 0u ||
                bindings[1].samplerName != "FadeXZ" || bindings[1].textureUnit != 9u ||
                !bindings[2].samplerName.empty() ||
                !NativeWorldUsesAnisotropicSampler(0x1605u, 0x04640003u) ||
                NativeWorldUsesAnisotropicSampler(0x1755u, 0x04440003u)) {
                std::cerr << "VDep fence and fade lost their independent bitmap filtering\n";
                return 1;
            }
        } else {
            for (const auto &binding : bindings) {
                if (!binding.samplerName.empty()) {
                    std::cerr << "material sampler override escaped its shader family\n";
                    return 1;
                }
            }
        }
    }
    for (std::uint32_t base : {0x1u, 0xfffe0781u}) {
        for (std::uint32_t filter = 0; filter != 4; ++filter) {
            for (std::uint32_t u = 0; u != 4; ++u) {
                for (std::uint32_t v = 0; v != 4; ++v) {
                    for (std::uint32_t w = 0; w != 4; ++w) {
                        const std::uint32_t flags = base | (filter << 1u) |
                                (u << 3u) | (v << 5u) | (w << 11u);
                        if (NativeWorldUsesAnisotropicSampler(flags) !=
                            (filter == 3u)) {
                            std::cerr << "sampler addressing changed its filter\n";
                            return 1;
                        }
                    }
                }
            }
        }
    }
    if (NativeWorldUsesAnisotropicSampler(0x1655u) ||
        NativeWorldSamplerAnisotropy(
                NativeWorldUsesAnisotropicSampler(0x1655u),
                false, 4.0f, 16.0f) != 1.0f ||
        !NativeWorldUsesAnisotropicSampler(0x1607u) ||
        !NativeWorldUsesAnisotropicSampler(0x1657u)) {
        std::cerr << "native Fresnel and vehicle filter modes changed\n";
        return 1;
    }
    for (std::uint32_t automatic = 0; automatic != 2; ++automatic) {
        for (std::uint32_t keeperFilter = 0; keeperFilter != 4; ++keeperFilter) {
            for (std::uint32_t bitmapFilter = 0; bitmapFilter != 4; ++bitmapFilter) {
                const std::uint32_t keeper = 0xfffe1650u |
                        (keeperFilter << 1u) | automatic;
                const std::uint32_t bitmap = 0x05040003u |
                        (bitmapFilter << 21u);
                const bool expected =
                        (automatic ? bitmapFilter : keeperFilter) == 3u;
                if (NativeWorldUsesAnisotropicSampler(keeper, bitmap) != expected) {
                    std::cerr << "automatic keeper lost bitmap filtering\n";
                    return 1;
                }
            }
        }
    }
    // These keepers have identical archived filter bits. Native resolves
    // trilinear roof cutouts and anisotropic road maps from their bitmaps.
    if (NativeWorldUsesAnisotropicSampler(0x00121605u, 0x05440003u) ||
        NativeWorldUsesAnisotropicSampler(0x00001605u, 0x04440003u) ||
        !NativeWorldUsesAnisotropicSampler(0x00121605u, 0x04640003u) ||
        !NativeWorldUsesAnisotropicSampler(0xfffe1605u, 0x04640003u) ||
        NativeWorldUsesAnisotropicSampler(0x00001604u, 0x04640003u) ||
        !NativeWorldUsesAnisotropicSampler(0x00001606u, 0x04440003u)) {
        std::cerr << "native roof and road keeper filters were conflated\n";
        return 1;
    }
    struct PromotionCase {
        bool authoredLighting;
        bool startLogo;
        bool transparent;
        bool promoted;
    };
    constexpr PromotionCase promotionCases[] = {
        {false, false, false, false},
        {false, false, true, false},
        {false, true, false, false},
        {false, true, true, false},
        {true, false, false, false},
        {true, false, true, false},
        {true, true, false, false},
        {true, true, true, false},
    };
    for (const auto &state : promotionCases) {
        const bool promote = foreverviewer::NativeWorldPromotesTrilinear(
                state.authoredLighting, state.startLogo, state.transparent);
        if (promote != state.promoted ||
            NativeWorldSamplerAnisotropy(false, promote, 4.0f, 16.0f) !=
                    (state.promoted ? 4.0f : 1.0f) ||
            NativeWorldSamplerAnisotropy(true, promote, 4.0f, 16.0f) != 4.0f) {
            std::cerr << "material lighting promoted a trilinear keeper\n";
            return 1;
        }
    }
    if (NativeWorldSamplerAnisotropy(false, false, 4.0f, 16.0f) != 1.0f ||
        NativeWorldSamplerAnisotropy(false, true, 4.0f, 16.0f) != 4.0f ||
        NativeWorldSamplerAnisotropy(true, false, 4.0f, 16.0f) != 4.0f ||
        NativeWorldSamplerAnisotropy(true, false, 16.0f, 8.0f) != 8.0f ||
        NativeWorldSamplerAnisotropy(true, false, 0.0f, 16.0f) != 1.0f) {
        std::cerr << "native sampler permutation selection changed\n";
        return 1;
    }
    if (!foreverviewer::NativeWorldUsesAuthoredLighting(
                "Techno2\\Media\\Material\\PDiff PDiff PA TOcc PX2 Grass "
                "NoLightV.Material.Gbx") ||
        foreverviewer::NativeWorldUsesAuthoredLighting(
                "Techno2\\Media\\Material\\PDiff PDiff PA TOcc PX2 Grass.Material.Gbx") ||
        !foreverviewer::NativeWorldUsesAuthoredLighting(
                "Techno2\\Media\\Material\\TDiff_Spec_Nrm TOcc CSpecSoft "
                "NoLightV.Material.Gbx") ||
        foreverviewer::NativeWorldUsesAuthoredLighting(
                "Techno2\\Media\\Material\\TDiff_Spec_Nrm TOcc CSpecSoft.Material.Gbx") ||
        foreverviewer::NativeWorldUsesAuthoredLighting(
                "Stadium\\Media\\Material\\StadiumWarpAuvent.Material.Gbx") ||
        foreverviewer::NativeWorldUsesAuthoredLighting("")) {
        std::cerr << "native baked lighting must follow the material preset\n";
        return 1;
    }
    using foreverviewer::NativeWorldUsesAmbientOcclusion;
    constexpr std::string_view NoLightModel =
            "Techno2\\Media\\Material\\TDiff_Spec_Nrm TOcc CSpecSoft "
            "NoLightV.Material.Gbx";
    constexpr std::string_view DayShader =
            "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx";
    if (!NativeWorldUsesAmbientOcclusion(NoLightModel, DayShader) ||
        NativeWorldUsesAmbientOcclusion(NoLightModel,
            "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft NoLightV PC3.Shader.Gbx") ||
        NativeWorldUsesAmbientOcclusion("", DayShader) ||
        NativeWorldUsesAmbientOcclusion(NoLightModel, "")) {
        std::cerr << "NoLightV must retain the resolved day pixel lighting\n";
        return 1;
    }
    constexpr std::int32_t Lighting = 17;
    using foreverviewer::NativeGrassLightingScale;
    if (NativeGrassLightingScale(1, true) != 16.0f ||
        NativeGrassLightingScale(1, false) != 8.0f ||
        NativeGrassLightingScale(2, false) != 8.0f ||
        NativeGrassLightingScale(3, false) != 8.0f ||
        NativeGrassLightingScale(2, true) != 8.0f) {
        std::cerr << "native grass baked/generated color scale changed\n";
        return 1;
    }
    constexpr std::int32_t Occlusion = 23;
    if (foreverviewer::NativeWorldLightingInputIndex(
                5, Lighting, Occlusion) != Lighting ||
        foreverviewer::NativeWorldLightingInputIndex(
                36, Lighting, Occlusion) != Lighting ||
        foreverviewer::NativeWorldLightingInputIndex(
                3, Lighting, Occlusion) != Occlusion) {
        std::cerr << "native world Lighting/occlusion binding changed\n";
        return 1;
    }
    return 0;
}
