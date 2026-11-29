#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "fixtures/native_terrain_uv_fixtures.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;
constexpr u32 Null = 0xffffffffu;
constexpr u32 End = 0xfacade01u;

void Word(Bytes &bytes, u32 value) {
    for (unsigned i = 0u; i != 4u; ++i) {
        bytes.push_back(static_cast<unsigned char>(value >> (8u * i)));
    }
}

void Text(Bytes &bytes, const std::string &text) {
    Word(bytes, static_cast<u32>(text.size()));
    bytes.insert(bytes.end(), text.begin(), text.end());
}

Bytes Gbx(u32 classId, const std::vector<std::string> &references,
          const Bytes &body, u32 inlineNodes = 0u, bool resource = false) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(bytes, classId);
    Word(bytes, 0u);
    Word(bytes, static_cast<u32>(references.size()) + 1u + inlineNodes);
    Word(bytes, static_cast<u32>(references.size()));
    if (!references.empty()) {
        Word(bytes, 0u);
        Word(bytes, 0u);
        for (u32 index = 0u; index != references.size(); ++index) {
            Word(bytes, resource ? 4u : 1u);
            if (resource) Word(bytes, 42u);
            else Text(bytes, references[index]);
            Word(bytes, index + 1u);
            Word(bytes, resource ? 0u : 1u);
            if (!resource) Word(bytes, 0u);
        }
    }
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}

void Add(CPlugFilePack &pack, const std::string &name, u32 classId,
         const Bytes &bytes) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = Null;
    file.name = name;
    file.uncompressedSize = bytes.size();
    file.compressedSize = bytes.size();
    file.offsetRel = pack.bytes.Size();
    file.classId = classId;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size());
    pack.files.push_back(file);
}

Bytes Bitmap(const std::array<float, 5> *uv = nullptr, u32 flags54 = 0x02000a00u) {
    Bytes body;
    for (const u32 word : {0x09011022u, Null, 0x11f40000u,
                          0x04640003u, 0x3f000000u, 0x3f800000u,
                          0u, 0u}) {
        Word(body, word);
    }
    if (uv) {
        Word(body, 0x0901101cu);
        for (float value : *uv) {
            u32 bits;
            std::memcpy(&bits, &value, sizeof bits);
            Word(body, bits);
        }
    }
    Word(body, 0x09011024u);
    Word(body, flags54);
    Word(body, End);
    return Gbx(TMNF_CLASS_CPlugBitmap, {}, body);
}

Bytes Shader(bool hasBitmap, u32 flags,
             const std::array<MaterialRenderTextureApplyDefinition, 2u> *addresses = nullptr,
             bool resource = false) {
    Bytes body;
    for (const u32 word : {0x09002016u, 0xb0038800u, 0u, 0u, Null}) {
        Word(body, word);
    }
    body.push_back(1u);
    body.push_back(0u);
    Word(body, 0x09026002u);
    Word(body, 2u);
    for (u32 slot = 0u; slot != 2u; ++slot) {
        const auto *state = addresses != nullptr ? &(*addresses)[slot] : nullptr;
        Word(body, slot + 2u);
        Word(body, TMNF_CLASS_CPlugBitmapApply);
        Word(body, 0x0907e008u);
        if (slot == 0u) Word(body, 1u);
        Word(body, 1u);
        Text(body, state != nullptr ? state->samplerName : slot == 0u ? "Diffuse" : "Unrelated");
        Word(body, slot != 0u || hasBitmap ? 1u : Null);
        const auto samplerFlags = state != nullptr ? state->samplerFlags : slot == 0u ? flags : 0x1605u;
        Word(body, samplerFlags);
        const auto real = [&](float value) {
            u32 bits = 0u;
            std::memcpy(&bits, &value, sizeof(bits));
            Word(body, bits);
        };
        real(state != nullptr ? state->mipMapLodBias : 0.0f);
        if ((samplerFlags & 0x18u) == 0x18u || (samplerFlags & 0x60u) == 0x60u ||
            (samplerFlags & 0x1800u) == 0x1800u) {
            Word(body, state != nullptr ? state->samplerBorderColor : 0u);
        }
        Word(body, 0x09047007u);
        Word(body, state != nullptr ? state->generatedUv : 0u);
        Word(body, state != nullptr ? state->textureCoordinateIndex : 0u);
        const bool transform = state != nullptr && state->textureCoordinateTransform.has_value();
        const bool matrix = state != nullptr && state->textureCoordinateMatrix.has_value();
        body.push_back(static_cast<unsigned char>(transform | (matrix << 1u)));
        if (transform) for (float value : *state->textureCoordinateTransform) real(value);
        if (matrix) for (float value : *state->textureCoordinateMatrix) real(value);
        Word(body, 0x09047009u);
        real(state != nullptr ? state->archivedField2c : 0.0f);
        for (const u32 word : {0x09012004u, state != nullptr ? state->textureOperation : 1u, End}) {
            Word(body, word);
        }
    }
    for (const u32 word : {0x09026008u, 0x06000001u, 0x007f007fu, End}) {
        Word(body, word);
    }
    return Gbx(TMNF_CLASS_CPlugShaderApply, {"Default.Texture.Gbx"}, body, 2u, resource);
}

Bytes Material(bool hasCustom, bool nullCustom = false,
               bool trailingNullCustom = false, bool trailingMissingCustom = false) {
    Bytes body;
    if (hasCustom) {
        for (const u32 word : {0x09079007u, trailingMissingCustom ? 5u : 3u, 0x0903a000u,
                              0x0903a006u, trailingNullCustom || trailingMissingCustom ? 2u : 1u,
                              1u, 1u}) {
            Word(body, word);
        }
        Text(body, "Diffuse");
        for (const u32 word : {0u, nullCustom ? Null : 2u}) Word(body, word);
        if (trailingNullCustom || trailingMissingCustom) {
            Word(body, 1u);
            Text(body, "Diffuse");
            Word(body, 0u);
            Word(body, trailingMissingCustom ? 4u : Null);
        }
        Word(body, End);
    }
    for (const u32 word : {0x0907900du, Null, 1u, 0x04000003u,
                          1u, 1u, 1u, 1u, 0u, End}) {
        Word(body, word);
    }
    return Gbx(TMNF_CLASS_CPlugMaterial,
               trailingMissingCustom
                       ? std::vector<std::string>{"Test.Shader.Gbx", "Custom.Texture.Gbx", "Unused.Texture.Gbx", "Missing.Texture.Gbx"}
                       : std::vector<std::string>{"Test.Shader.Gbx", "Custom.Texture.Gbx"}, body,
               hasCustom ? 1u : 0u);
}

bool Matches(const MaterialRenderDefinition &definition,
             bool hasBitmap, u32 flags, bool customApplied) {
    if (definition.ShaderTextureApplyCount() != 2u ||
        !definition.ShaderTextureApplySlotsComplete()) {
        return false;
    }
    const auto &addresses = definition.ShaderTextureApplies();
    if (addresses.size() != 2u || addresses[0].classId != TMNF_CLASS_CPlugBitmapApply ||
        addresses[1].classId != TMNF_CLASS_CPlugBitmapApply ||
        addresses[0].samplerName != "Diffuse" || addresses[1].samplerName != "Unrelated" ||
        addresses[0].hasBitmapReference != hasBitmap || !addresses[1].hasBitmapReference ||
        addresses[0].samplerFlags != flags || addresses[1].samplerFlags != 0x1605u ||
        addresses[0].textureOperation != 1u || addresses[1].archivedField2c != 0.0f) {
        return false;
    }
    const auto &bitmaps = definition.Bitmaps();
    const auto first = std::find_if(bitmaps.begin(), bitmaps.end(),
            [](const auto &bitmap) { return bitmap.shaderTextureApplyIndex == 0u; });
    const auto second = std::find_if(bitmaps.begin(), bitmaps.end(),
            [](const auto &bitmap) { return bitmap.shaderTextureApplyIndex == 1u; });
    if (second == bitmaps.end() || second->plainPath != "Default.Texture.Gbx" ||
        second->samplerName != "Unrelated") {
        return false;
    }
    if (!hasBitmap) return first == bitmaps.end();
    return first != bitmaps.end() && first->samplerName == "Diffuse" &&
           first->plainPath == (customApplied ? "Custom.Texture.Gbx" : "Default.Texture.Gbx") &&
           first->archivedSamplerFlags == flags;
}

std::array<MaterialRenderTextureApplyDefinition, 2u> Addresses(unsigned seed) {
    std::array<MaterialRenderTextureApplyDefinition, 2u> result;
    for (unsigned slot = 0u; slot < result.size(); ++slot) {
        auto &address = result[slot];
        address.classId = TMNF_CLASS_CPlugBitmapApply;
        address.samplerName = "Repeated";
        address.hasBitmapReference = slot != 0u || (seed & 1u) != 0u;
        address.samplerFlags = 0x605u | ((seed & 7u) << 3u) | ((seed & 3u) << 11u);
        const bool border = (address.samplerFlags & 0x18u) == 0x18u ||
                (address.samplerFlags & 0x60u) == 0x60u ||
                (address.samplerFlags & 0x1800u) == 0x1800u;
        address.samplerBorderColor = border ? 0xa50001ffu ^ (seed << 16u) : 0u;
        address.textureOperation = (seed << 11u) | (slot << 14u) | (seed & 31u);
        address.mipMapLodBias = static_cast<float>(seed) * -0.125f;
        address.archivedField2c = static_cast<float>(seed) * 0.25f;
        address.generatedUv = (seed % 24u) | ((seed & 3u) << 12u);
        address.textureCoordinateIndex = seed % 16u == 15u ? Null : seed % 32u;
        if ((seed & 2u) != 0u) {
            address.textureCoordinateTransform = std::array<float, 6u>{};
            for (unsigned i = 0u; i < 6u; ++i)
                (*address.textureCoordinateTransform)[i] = static_cast<float>(i + seed) * 0.25f;
        }
        if ((seed & 4u) != 0u) {
            address.textureCoordinateMatrix = std::array<float, 16u>{};
            for (unsigned i = 0u; i < 16u; ++i)
                (*address.textureCoordinateMatrix)[i] = -static_cast<float>(i + seed) * 0.5f;
        }
    }
    return result;
}

bool SameAddress(const MaterialRenderTextureApplyDefinition &a,
                 const MaterialRenderTextureApplyDefinition &b) {
    return a.classId == b.classId && a.samplerName == b.samplerName &&
            a.hasBitmapReference == b.hasBitmapReference && a.samplerFlags == b.samplerFlags &&
            a.samplerBorderColor == b.samplerBorderColor && a.textureOperation == b.textureOperation &&
            a.mipMapLodBias == b.mipMapLodBias && a.archivedField2c == b.archivedField2c &&
            a.generatedUv == b.generatedUv && a.textureCoordinateIndex == b.textureCoordinateIndex &&
            a.textureCoordinateTransform == b.textureCoordinateTransform &&
            a.textureCoordinateMatrix == b.textureCoordinateMatrix;
}

}  // namespace

int main() {
    unsigned cases = 0u;
    unsigned failures = 0u;
    for (const auto &fixture : NativeBitmapUvFixtures) {
        std::array<float, 5> uv;
        std::array<float, 6> xy;
        std::memcpy(uv.data(), fixture.input.data() + 3, sizeof uv);
        std::memcpy(xy.data(), fixture.input.data() + 8, sizeof xy);
        auto addresses = Addresses(0u);
        addresses[0].samplerName = "Diffuse";
        addresses[0].generatedUv = fixture.input[0];
        if (fixture.input[2]) addresses[0].textureCoordinateTransform = xy;
        for (const bool custom : {false, true}) {
            CPlugFilePack pack;
            Add(pack, "Default.Texture.Gbx", TMNF_CLASS_CPlugBitmap,
                    custom ? Bitmap() : Bitmap(&uv, fixture.input[1]));
            Add(pack, "Custom.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Bitmap(&uv, fixture.input[1]));
            Add(pack, "Test.Shader.Gbx", TMNF_CLASS_CPlugShaderApply, Shader(true, 0u, &addresses));
            Add(pack, "Test.Material.Gbx", TMNF_CLASS_CPlugMaterial, Material(custom));
            const auto decoded = DecodeMaterialRenderArchive(pack, "Test.Material.Gbx");
            ++cases;
            if (!decoded || decoded->Bitmaps().empty()) { ++failures; continue; }
            const auto &bitmap = decoded->Bitmaps().front();
            failures += bitmap.generatedUv != fixture.expected[0] || bitmap.archivedUvTransform != uv;
            failures += bitmap.textureCoordinateTransform.has_value() != (fixture.input[2] != 0u);
            if (bitmap.textureCoordinateTransform)
                failures += std::memcmp(bitmap.textureCoordinateTransform->data(),
                        fixture.expected.data() + 1, sizeof xy) != 0;
        }
    }
    // Native ApplyFidParameters (0085cc00) tests bit 8, not adjacent bit 9.
    for (const auto flags : {0u, 0x100u, 0x200u, 0x300u, 0x1605u, 0x1705u}) {
        for (const bool hasBitmap : {false, true}) {
            CPlugFilePack pack;
            Add(pack, "Default.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Bitmap());
            Add(pack, "Custom.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Bitmap());
            Add(pack, "Test.Shader.Gbx", TMNF_CLASS_CPlugShaderApply,
                Shader(hasBitmap, flags));
            const auto standalone = DecodeShaderRenderArchive(pack, "Test.Shader.Gbx");
            ++cases;
            failures += !standalone || !Matches(*standalone, hasBitmap, flags, false);
            const std::array<const char *, 4u> names{
                    "Plain.Material.Gbx", "Custom.Material.Gbx",
                    "NullCustom.Material.Gbx", "TrailingNull.Material.Gbx"};
            for (u32 customCase = 0u; customCase != names.size(); ++customCase) {
                const bool hasCustom = customCase != 0u;
                const bool nullCustom = customCase == 2u;
                const char *name = names[customCase];
                Add(pack, name, TMNF_CLASS_CPlugMaterial,
                    Material(hasCustom, nullCustom, customCase == 3u));
                const auto decoded = DecodeMaterialRenderArchive(pack, name);
                const bool applies = hasBitmap && hasCustom && !nullCustom && customCase != 3u &&
                        (flags & 0x100u) == 0u;
                ++cases;
                failures += !decoded || !Matches(*decoded, hasBitmap, flags, applies);
            }
        }
    }
    // Null and unresolved images must not erase address state or duplicate
    // sampler names. The decoded-image list remains a separate contract.
    for (unsigned seed = 0u; seed != 96u; ++seed) {
        for (unsigned referenceKind = 0u; referenceKind != 3u; ++referenceKind) {
            const bool missing = referenceKind == 1u;
            const bool resource = referenceKind == 2u;
            CPlugFilePack pack;
            if (!missing) Add(pack, "Default.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Bitmap());
            const auto expected = Addresses(seed);
            Add(pack, "Test.Shader.Gbx", TMNF_CLASS_CPlugShaderApply,
                Shader((seed & 1u) != 0u, 0u, &expected, resource));
            const auto decoded = DecodeShaderRenderArchive(pack, "Test.Shader.Gbx");
            ++cases;
            const bool matches = decoded && decoded->ShaderTextureApplyCount() == 2u &&
                    decoded->ShaderTextureApplySlotsComplete() == !missing &&
                    decoded->ShaderTextureApplies().size() == expected.size() &&
                    SameAddress(decoded->ShaderTextureApplies()[0], expected[0]) &&
                    SameAddress(decoded->ShaderTextureApplies()[1], expected[1]);
            failures += !matches;
            if (resource) failures += decoded && !decoded->Bitmaps().empty();
        }
    }
    // A custom FID is still a shader parameter when its load fails. Native
    // 0085cc00 keeps the authored bitmap, and cannot revive a null sampler.
    for (const bool defaultPresent : {false, true}) {
        for (const bool customPresent : {false, true}) {
            for (const bool hasBitmap : {false, true}) {
                for (const u32 flags : {0u, 0x100u, 0x200u, 0xffffffffu}) {
                    for (const bool trailingMissing : {false, true}) {
                        CPlugFilePack pack;
                        if (defaultPresent) Add(pack, "Default.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Bitmap());
                        if (customPresent) Add(pack, "Custom.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Bitmap());
                        Add(pack, "Test.Shader.Gbx", TMNF_CLASS_CPlugShaderApply, Shader(hasBitmap, flags));
                        Add(pack, "Test.Material.Gbx", TMNF_CLASS_CPlugMaterial,
                                Material(true, false, false, trailingMissing));
                        const auto decoded = DecodeMaterialRenderArchive(pack, "Test.Material.Gbx");
                        ++cases;
                        bool okay = decoded.has_value();
                        if (decoded) {
                            const auto parameter = decoded->ShaderBitmapParameters().find("Diffuse");
                            okay &= parameter != decoded->ShaderBitmapParameters().end() &&
                                    parameter->second == (trailingMissing ? "Missing.Texture.Gbx" : "Custom.Texture.Gbx");
                            okay &= decoded->ShaderTextureApplies().size() == 2u;
                            const auto &bitmaps = decoded->Bitmaps();
                            okay &= bitmaps.size() == (defaultPresent ? (hasBitmap ? 2u : 1u) : 0u);
                            const auto bound = std::find_if(bitmaps.begin(), bitmaps.end(), [](const auto &bitmap) {
                                return bitmap.shaderTextureApplyIndex == 0u;
                            });
                            if (defaultPresent && hasBitmap) {
                                const bool replaced = customPresent && !trailingMissing && (flags & 0x100u) == 0u;
                                okay &= bound != bitmaps.end() && bound->plainPath ==
                                        (replaced ? "Custom.Texture.Gbx" : "Default.Texture.Gbx");
                            } else {
                                okay &= bound == bitmaps.end();
                            }
                        }
                        if (!okay) {
                            ++failures;
                            std::cerr << "sampler load failure case default=" << defaultPresent
                                      << " custom=" << customPresent << " bitmap=" << hasBitmap
                                      << " flags=" << flags << " trailing=" << trailingMissing << '\n';
                        }
                    }
                }
            }
        }
    }
    std::cout << "sampler parameter archive cases=" << cases
              << " failures=" << failures << '\n';
    return failures == 0u ? 0 : 1;
}
