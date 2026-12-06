#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer::lightmap_bake {

Vec3 operator+(const Vec3 &a, const Vec3 &b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 operator-(const Vec3 &a, const Vec3 &b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 operator*(const Vec3 &value, float scalar) {
    return {value.x * scalar, value.y * scalar, value.z * scalar};
}

Vec3 operator/(const Vec3 &value, float scalar) {
    return {value.x / scalar, value.y / scalar, value.z / scalar};
}

float Dot(const Vec3 &a, const Vec3 &b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

float NativeShaderDp4(
        const Vec3 &point, const Vec3 &row, float translation) {
    const float zAndW = point.z * row.z + translation;
    const float zWy = zAndW + point.y * row.y;
    return zWy + point.x * row.x;
}

Vec2 NativeLightMapRasterPosition(
        const Vec2 &sourceUv, const std::array<float, 4u> &mapping,
        float atlasSize, bool preconvertMultiBlock) {
    const float inverseAtlasSize = 1.0f / atlasSize;
    const float halfAtlasSize = atlasSize * 0.5f;
    Vec3 uv{sourceUv.x, sourceUv.y, 0.0f};
    std::array<float, 4u> shaderMapping = mapping;
    if (preconvertMultiBlock) {
        // ConvertPreLightVertexToTexel rewrites multi-block UVs into their
        // atlas allocation before RasterLmPosNrm runs with identity mapping.
        uv.x = NativeShaderDp4(
                uv, {mapping[0], 0.0f, 0.0f}, mapping[2]);
        uv.y = NativeShaderDp4(
                uv, {0.0f, mapping[1], 0.0f}, mapping[3]);
        shaderMapping = {1.0f, 1.0f, 0.0f, 0.0f};
    }
    // RasterLmPosNrm receives clip-space constants made from the packed
    // mapping, including D3D9's half-pixel correction. Wine then applies its
    // inverse position fix before Mesa's viewport transform. The terms cancel
    // algebraically, but preserving the shader and viewport stages matters at
    // exact atlas-texel boundaries.
    const float clipX = NativeShaderDp4(
            uv, {shaderMapping[0] * 2.0f, 0.0f, 0.0f},
            shaderMapping[2] * 2.0f - 1.0f - inverseAtlasSize);
    const float clipY = NativeShaderDp4(
            uv, {0.0f, shaderMapping[1] * -2.0f, 0.0f},
            1.0f - shaderMapping[3] * 2.0f + inverseAtlasSize);
    return {
            std::fma(clipX + inverseAtlasSize,
                     halfAtlasSize, halfAtlasSize),
            std::fma(-clipY + inverseAtlasSize,
                     halfAtlasSize, halfAtlasSize)};
}

Vec3 Cross(const Vec3 &a, const Vec3 &b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

float LengthSquared(const Vec3 &value) {
    return Dot(value, value);
}

float Length(const Vec3 &value) {
    return std::sqrt(LengthSquared(value));
}

Vec3 Normalize(const Vec3 &value) {
    const float length = Length(value);
    return length > 1.0e-20f ? value / length : Vec3{0.0f, 1.0f, 0.0f};
}

Vec3 NativeX87Normalize(const Vec3 &value) {
    // Direct3D leaves the native process's x87 unit in 24-bit precision.
    // GmVec3 therefore rounds each product and sum here to binary32 even
    // though the instructions use the x87 register stack.
    const float squaredX = value.x * value.x;
    const float squaredY = value.y * value.y;
    const float squaredZ = value.z * value.z;
    const float lengthSquared = (squaredX + squaredY) + squaredZ;
    if (!(lengthSquared > 1.0e-40f)) return {0.0f, 1.0f, 0.0f};
    // It also spills both fsqrt and its reciprocal before multiplying the
    // components. Direct division produces different last bits.
    const float length = std::sqrt(lengthSquared);
    const float inverseLength = 1.0f / length;
    return {
            value.x * inverseLength,
            value.y * inverseLength,
            value.z * inverseLength};
}

Vec3 Minimum(const Vec3 &a, const Vec3 &b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y),
            std::min(a.z, b.z)};
}

Vec3 Maximum(const Vec3 &a, const Vec3 &b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y),
            std::max(a.z, b.z)};
}

Vec3 ToVec3(const forevervalidator::Vector3 &value) {
    return {value.x, value.y, value.z};
}

Vec2 ToVec2(const sandbox::PhysicsSandboxVector2 &value) {
    return {value.x, value.y};
}

Vec3 TransformPoint(const sandbox::PhysicsSandboxTransform &transform,
                    const Vec3 &point) {
    const Vec3 basisX = ToVec3(transform.basisX);
    const Vec3 basisY = ToVec3(transform.basisY);
    const Vec3 basisZ = ToVec3(transform.basisZ);
    return ToVec3(transform.translation) + basisX * point.x +
            basisY * point.y + basisZ * point.z;
}

Vec3 NativeRasterShaderTransform(
        const sandbox::PhysicsSandboxTransform &transform,
        const Vec3 &value, bool position) {
    const Vec3 basisX = ToVec3(transform.basisX);
    const Vec3 basisY = ToVec3(transform.basisY);
    const Vec3 basisZ = ToVec3(transform.basisZ);
    const Vec3 translation = position ? ToVec3(transform.translation) : Vec3{};
    return {
            NativeShaderDp4(
                    value, {basisX.x, basisY.x, basisZ.x}, translation.x),
            NativeShaderDp4(
                    value, {basisX.y, basisY.y, basisZ.y}, translation.y),
            NativeShaderDp4(
                    value, {basisX.z, basisY.z, basisZ.z}, translation.z)};
}

float NativeRasterVertexNormalComponent(float value) {
    // Native's legacy compression-mode-1 GxVertex upload uses SHORT4N and
    // truncates the source component while packing it. Mesa's
    // SSE vertex fetch then expands the signed integer by multiplying with a
    // pre-rounded 1 / 32767 constant, rather than dividing by 32767.
    constexpr float Maximum = 32767.0f;
    constexpr float InverseMaximum = 1.0f / Maximum;
    const float clamped = std::clamp(value, -1.0f, 1.0f);
    const auto packed = static_cast<std::int32_t>(clamped * Maximum);
    return static_cast<float>(packed) * InverseMaximum;
}

Vec3 NativeRasterVertexNormal(const Vec3 &value, std::uint32_t compression) {
    if (compression == 0u) return value;
    if (compression == 2u) {
        const auto packed = NativePackUnitVector({value.x, value.y, value.z});
        if (!packed) return value;
        const auto component = [&](std::uint32_t shift) {
            const std::int32_t bits = (*packed >> shift) & 1023u;
            const std::int32_t signedValue = bits >= 512 ? bits - 1024 : bits;
            return std::max(-1.0f, static_cast<float>(signedValue) / 511.0f);
        };
        return {component(0u), component(10u), component(20u)};
    }
    return {
            NativeRasterVertexNormalComponent(value.x),
            NativeRasterVertexNormalComponent(value.y),
            NativeRasterVertexNormalComponent(value.z)};
}

Vec2 VertexUv(const sandbox::PhysicsSandboxRenderVertex &vertex,
              std::uint32_t index) {
    switch (index) {
    case 1u: return ToVec2(vertex.uv1);
    case 2u: return ToVec2(vertex.uv2);
    default: return ToVec2(vertex.uv0);
    }
}

void SetDiagnostic(std::string *diagnostic, const std::string &message) {
    if (diagnostic != nullptr) *diagnostic = message;
}

std::optional<std::uint32_t> PreLightUvIndex(
        const sandbox::PhysicsSandboxRenderMaterial &material) {
    for (const auto &bitmap : material.bitmaps) {
        if (bitmap.samplerName == "PreLightGen") {
            return bitmap.textureCoordinateIndex.value_or(0u);
        }
    }
    return std::nullopt;
}

bool HighestDetailInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    if (instance.lodLevel != 0u) return false;
    return std::all_of(
            instance.mipBindings.begin(), instance.mipBindings.end(),
            [](const auto &binding) { return binding.level == 0u; });
}

bool HighestDetailLight(
        const sandbox::PhysicsSandboxRenderLight &light) {
    if (light.lodLevel != 0u) return false;
    return std::all_of(
            light.mipBindings.begin(), light.mipBindings.end(),
            [](const auto &binding) { return binding.level == 0u; });
}

bool StaticWorldGeometry(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    return !instance.dynamicVehicle && !instance.dynamicCloud &&
            HighestDetailInstance(instance) &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World;
}

bool StaticWorldInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    return instance.visible && StaticWorldGeometry(instance);
}

bool ShadowWorldInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    // Shadow_RenderCaster sets CHmsViewport's render-mode bit 2 (value 4).
    // RenderVisual_PrepareVisualShader consequently requires the tree's
    // shadow-caster flag (0x4000), independently of normal scene visibility.
    return instance.castsShadows &&
            !instance.dynamicVehicle && !instance.dynamicCloud &&
            HighestDetailInstance(instance) &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World;
}

bool ShadowCasterMaterial(
        const sandbox::PhysicsSandboxRenderMaterial &material) {
    // PackLightMap's shadow bitmap is TexRender_RenderTexture case 9. It
    // calls Shadow_RenderCaster with a4=-1 and a null direct-corpus pointer.
    // Shadow_RenderCaster uses RenderStaticTrees only when the VPacker shadow
    // state is exactly 1; otherwise it enumerates StaticVision corpus category
    // 1 directly. Material behavior is then handled by the forced-shadow path.
    // Shadow_RenderCaster installs SPlugVisibleFilter's default 0x0338 mask
    // with a zero expected value. RenderVisual therefore rejects a shader
    // whenever one of those visible-id bits is set.
    // EditorHelpers is the construction/editor picking shader. Race render
    // traversal does not submit those visuals, including to the forced
    // shadow pass; otherwise checkpoint and clip helper meshes become false
    // occluders in generated light maps.
    return NativeShadowMaterialCasts(material.shaderFlags) &&
            (material.shaderVisibleId & 0x0338u) == 0u &&
            material.sourcePath !=
                    "Techno\\Media\\Material\\EditorHelpers.Material.Gbx" &&
            material.shaderPath !=
                    "Interface\\Media\\Shader\\EditorHelpers.Shader.Gbx" &&
            material.shaderPath !=
                    "Techno\\Media\\Shader\\EditorHelpersPC3.Shader.Gbx";
}

bool NativeVpackerTreeMaterial(
        const sandbox::PhysicsSandboxRenderMaterial &material) {
    // CPlugShader chunk 0x09002016 archives this Nat16 at native object
    // offset +0x28. CHmsZoneVPacker::AddTree tests bit 8 before creating an
    // SHmsVPackerObject. This affects only the optimized VPacker path: native
    // Shadow_RenderCaster can still render the item through its StaticVision
    // fallback when the aggregate VPacker shadow state is not exactly 1.
    return (material.shaderVisibleId & 0x0100u) == 0u;
}

bool NativeRgbAmbientMaterial(
        const sandbox::PhysicsSandboxRenderMaterial &material) {
    // ShaderToLightShader requires the source shader's LightMap bit and, for
    // its RGB base-pass mode, rejects shaders that already carry an authored
    // CubeAmbient layer. The retained bitmap sampler names are the archived
    // layer identifiers used by CPlugShader::FindLayerByName.
    if ((material.shaderRequirementFlags & 0x1000u) == 0u) return false;
    return std::none_of(
            material.bitmaps.begin(), material.bitmaps.end(),
            [](const auto &bitmap) {
                return bitmap.samplerName == "CubeAmbient";
            });
}

Vec3 SampleRgbAmbientCube(
        const std::array<std::vector<StandaloneLightMapCubeLevel>, 6u> &faces,
        const Vec3 &direction) {
    const float absoluteX = std::fabs(direction.x);
    const float absoluteY = std::fabs(direction.y);
    const float absoluteZ = std::fabs(direction.z);
    std::size_t face = 0u;
    float major = absoluteX;
    float faceX = direction.x >= 0.0f ? -direction.z : direction.z;
    float faceY = -direction.y;
    if (absoluteY > major) {
        major = absoluteY;
        face = direction.y >= 0.0f ? 2u : 3u;
        faceX = direction.x;
        faceY = direction.y >= 0.0f ? direction.z : -direction.z;
    }
    if (absoluteZ > major) {
        major = absoluteZ;
        face = direction.z >= 0.0f ? 4u : 5u;
        faceX = direction.z >= 0.0f ? direction.x : -direction.x;
        faceY = -direction.y;
    } else if (face == 0u) {
        face = direction.x >= 0.0f ? 0u : 1u;
    }
    if (!(major > 1.0e-20f) || faces[face].empty()) return {};
    const StandaloneLightMapCubeLevel &level = faces[face].front();
    if (level.width == 0u || level.height == 0u ||
        level.rgbaPixels.size() !=
                static_cast<std::size_t>(level.width) * level.height * 4u) {
        return {};
    }

    const float u = (faceX / major + 1.0f) * 0.5f;
    const float v = (faceY / major + 1.0f) * 0.5f;
    const float texelX = u * static_cast<float>(level.width) - 0.5f;
    const float texelY = v * static_cast<float>(level.height) - 0.5f;
    const int x0 = static_cast<int>(std::floor(texelX));
    const int y0 = static_cast<int>(std::floor(texelY));
    const float fractionX = texelX - static_cast<float>(x0);
    const float fractionY = texelY - static_cast<float>(y0);
    const auto sample = [&](int x, int y, std::size_t channel) {
        x = std::clamp(x, 0, static_cast<int>(level.width) - 1);
        y = std::clamp(y, 0, static_cast<int>(level.height) - 1);
        return static_cast<float>(level.rgbaPixels[
                (static_cast<std::size_t>(y) * level.width +
                 static_cast<std::size_t>(x)) * 4u + channel]) / 255.0f;
    };
    const auto channel = [&](std::size_t index) {
        const float top = sample(x0, y0, index) * (1.0f - fractionX) +
                sample(x0 + 1, y0, index) * fractionX;
        const float bottom = sample(x0, y0 + 1, index) *
                        (1.0f - fractionX) +
                sample(x0 + 1, y0 + 1, index) * fractionX;
        return top * (1.0f - fractionY) + bottom * fractionY;
    };
    return {channel(0u), channel(1u), channel(2u)};
}

const sandbox::PhysicsSandboxMaterialBitmap *ShadowAlphaBitmap(
        const sandbox::PhysicsSandboxRenderMaterial &material) {
    if (material.bitmaps.empty()) return nullptr;
    return &material.bitmaps.front();
}

// The texels of a scene texture kept encoded (CPU decode: this reference
// bake reads them); its sizes stay as the scene gave them.
void DecodeSceneTextureTexels(sandbox::PhysicsSandboxRenderTexture *texture) {
    if (texture->encoded == nullptr) return;
    const auto &bytes = *texture->encoded;
    auto levels = EncodedTexture::Decode(static_cast<EncodedTexture::Kind>(texture->encodedKind), bytes.data(),
                                         bytes.size());
    if (!levels || levels->empty()) return;
    texture->rgbaPixels = (*levels)[0].pixels;
    if (static_cast<EncodedTexture::Kind>(texture->encodedKind) == EncodedTexture::Kind::Dds) {
        for (std::size_t level = 0u; level < texture->mipLevels.size() && level < levels->size(); ++level) {
            texture->mipLevels[level].rgbaPixels = std::move((*levels)[level].pixels);
        }
    }
    texture->encoded.reset();
}

bool TextureHasNonOpaqueAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture) {
    if (texture.encoded != nullptr) {
        // Every level the decode would make (DDS chains include level 0).
        return EncodedTexture::HasNonOpaqueAlpha(static_cast<EncodedTexture::Kind>(texture.encodedKind),
                                                 texture.encoded->data(), texture.encoded->size());
    }
    const auto hasNonOpaqueAlpha = [](const auto &pixels) {
        for (std::size_t index = 3u; index < pixels.size(); index += 4u) {
            if (pixels[index] != 255u) return true;
        }
        return false;
    };
    if (texture.rgbaPixels.size() ==
                static_cast<std::size_t>(texture.width) * texture.height * 4u &&
        hasNonOpaqueAlpha(texture.rgbaPixels)) {
        return true;
    }
    return std::any_of(
            texture.mipLevels.begin(), texture.mipLevels.end(),
            [&](const auto &level) {
                return level.rgbaPixels.size() ==
                                static_cast<std::size_t>(level.width) *
                                        level.height * 4u &&
                        hasNonOpaqueAlpha(level.rgbaPixels);
            });
}

std::uint32_t ShadowAlphaTexCoordIndex(
        const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    // CPlugBitmapAddress stores the generated-UV selector and its native
    // texcoord index in the same 32-bit field. Generated coordinates force
    // bits 15..19 to 31 (0x000f8000); ordinary coordinates archive their
    // index separately, so reconstruct the same five-bit value when the raw
    // generated word does not already provide one.
    const std::uint32_t generated = bitmap.generatedUv.value_or(0u);
    const std::uint32_t generatedIndex = (generated >> 15u) & 0x1fu;
    if (generatedIndex != 0u) return generatedIndex;
    return bitmap.textureCoordinateIndex.value_or(0u) & 0x1fu;
}

float SampleAlphaFiltered(
        const sandbox::PhysicsSandboxRenderTexture &texture, const Vec2 &uv,
        float mipLevel, const std::array<unsigned, 2u> &address) {
    if (texture.width == 0u || texture.height == 0u ||
        texture.rgbaPixels.size() !=
                static_cast<std::size_t>(texture.width) * texture.height * 4u) {
        return 255.0f;
    }
    const auto sampleLevel = [&](std::uint32_t level) {
        const std::uint32_t width = level < texture.mipLevels.size()
                ? texture.mipLevels[level].width : texture.width;
        const std::uint32_t height = level < texture.mipLevels.size()
                ? texture.mipLevels[level].height : texture.height;
        const auto &pixels = level < texture.mipLevels.size()
                ? texture.mipLevels[level].rgbaPixels : texture.rgbaPixels;
        if (width == 0u || height == 0u ||
            pixels.size() != static_cast<std::size_t>(width) * height * 4u) {
            return 255.0f;
        }
        const float x = uv.x * static_cast<float>(width) - 0.5f;
        const float y = uv.y * static_cast<float>(height) - 0.5f;
        const int x0 = static_cast<int>(std::floor(x));
        const int y0 = static_cast<int>(std::floor(y));
        const float tx = x - std::floor(x);
        const float ty = y - std::floor(y);
        const float weights[4]{
                (1.0f - tx) * (1.0f - ty), tx * (1.0f - ty),
                (1.0f - tx) * ty, tx * ty};
        float alpha = 0.0f;
        for (std::size_t sample = 0u; sample < 4u; ++sample) {
            const auto addressedX = NativeAddressTexel(
                    x0 + static_cast<int>(sample & 1u),
                    width, address[0u]);
            const auto addressedY = NativeAddressTexel(
                    y0 + static_cast<int>(sample >> 1u),
                    height, address[1u]);
            if (!addressedX || !addressedY) continue;
            const std::uint32_t cpuY = height - 1u - *addressedY;
            alpha += weights[sample] * pixels[
                    (static_cast<std::size_t>(cpuY) * width +
                     *addressedX) * 4u + 3u];
        }
        return alpha;
    };
    const std::uint32_t maximumLevel = texture.mipLevels.empty()
            ? 0u : static_cast<std::uint32_t>(texture.mipLevels.size() - 1u);
    const float lod = std::clamp(mipLevel, 0.0f,
                                 static_cast<float>(maximumLevel));
    const std::uint32_t lower = static_cast<std::uint32_t>(std::floor(lod));
    const std::uint32_t upper = std::min(lower + 1u, maximumLevel);
    const float fraction = lod - static_cast<float>(lower);
    return sampleLevel(lower) * (1.0f - fraction) +
            sampleLevel(upper) * fraction;
}

std::optional<std::uint32_t> NativeAddressTexel(
        int value, std::uint32_t extent, unsigned mode) {
    if (extent == 0u) return std::nullopt;
    const int size = static_cast<int>(extent);
    if (mode == 2u) {
        return static_cast<std::uint32_t>(std::clamp(value, 0, size - 1));
    }
    if (mode == 3u) {
        return value >= 0 && value < size
                ? std::optional<std::uint32_t>(
                          static_cast<std::uint32_t>(value))
                : std::nullopt;
    }
    const int period = mode == 1u ? size * 2 : size;
    int addressed = value % period;
    if (addressed < 0) addressed += period;
    if (mode == 1u && addressed >= size) {
        addressed = period - 1 - addressed;
    }
    return static_cast<std::uint32_t>(addressed);
}

std::array<std::optional<std::uint32_t>, 2u> NativeAddressTexelPair(
        int value, std::uint32_t extent, unsigned mode) {
    if (extent == 0u) return {};
    const int size = static_cast<int>(extent);
    if (mode == 2u) {
        return {{static_cast<std::uint32_t>(
                          std::clamp(value, 0, size - 1)),
                 static_cast<std::uint32_t>(
                          std::clamp(value + 1, 0, size - 1))}};
    }
    if (mode == 3u) {
        const auto border = [size](int coordinate) {
            return coordinate >= 0 && coordinate < size
                    ? std::optional<std::uint32_t>(
                              static_cast<std::uint32_t>(coordinate))
                    : std::nullopt;
        };
        return {{border(value), border(value + 1)}};
    }
    const int period = mode == 1u ? size * 2 : size;
    int first = value % period;
    if (first < 0) first += period;
    int second = first + 1;
    if (second == period) second = 0;
    const auto reflect = [=](int addressed) {
        if (mode == 1u && addressed >= size) {
            addressed = period - 1 - addressed;
        }
        return static_cast<std::uint32_t>(addressed);
    };
    return {{reflect(first), reflect(second)}};
}

float SampleAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture, const Vec2 &uv,
        float mipLevel, const std::array<unsigned, 2u> &address) {
    if (texture.width == 0u || texture.height == 0u ||
        texture.rgbaPixels.size() !=
                static_cast<std::size_t>(texture.width) * texture.height * 4u) {
        return 255.0f;
    }
    const auto lerpUnorm8 = [](std::uint8_t a, std::uint8_t b,
                               std::uint8_t weight) {
        const std::uint16_t delta = static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(b) -
                static_cast<std::uint16_t>(a));
        std::uint16_t product = static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(weight) * delta);
        const std::uint16_t odd =
                static_cast<std::uint16_t>((product & 0x100u) >> 8u);
        product = static_cast<std::uint16_t>(product + 0x7fu + odd);
        return static_cast<std::uint8_t>(
                a + static_cast<std::uint8_t>(product >> 8u));
    };
    const auto sampleLevel = [&](std::uint32_t level) {
        const std::uint32_t width = level < texture.mipLevels.size()
                ? texture.mipLevels[level].width : texture.width;
        const std::uint32_t height = level < texture.mipLevels.size()
                ? texture.mipLevels[level].height : texture.height;
        const auto &pixels = level < texture.mipLevels.size()
                ? texture.mipLevels[level].rgbaPixels : texture.rgbaPixels;
        if (width == 0u || height == 0u ||
            pixels.size() != static_cast<std::size_t>(width) * height * 4u) {
            return std::uint8_t{255u};
        }
        const auto fixedCoordinate = [](float coordinate,
                                        std::uint32_t extent) {
            const float scaled = coordinate * static_cast<float>(extent << 8u);
            return static_cast<int>(std::nearbyint(scaled)) - 128;
        };
        const int fixedX = fixedCoordinate(uv.x, width);
        // Address in native top-down texture space before mapping to the
        // decoder's bottom-up CPU rows. Negating a wrapped coordinate picks
        // the same texels in reverse order, but changes Gallivm's asymmetric
        // UNORM8 tie rounding at alpha-test boundaries.
        const int fixedY = fixedCoordinate(uv.y, height);
        const std::uint8_t weightX = static_cast<std::uint8_t>(fixedX & 0xff);
        const std::uint8_t weightY = static_cast<std::uint8_t>(fixedY & 0xff);
        const int x0 = fixedX >> 8;
        const int y0 = fixedY >> 8;
        const auto addressedX = NativeAddressTexelPair(
                x0, width, address[0u]);
        const auto addressedY = NativeAddressTexelPair(
                y0, height, address[1u]);
        const auto alpha = [&](std::size_t x, std::size_t y) {
            const auto &sampleX = addressedX[x];
            const auto &sampleY = addressedY[y];
            if (!sampleX || !sampleY) return std::uint8_t{0u};
            const std::uint32_t cpuY = height - 1u - *sampleY;
            return pixels[(static_cast<std::size_t>(cpuY) * width +
                           *sampleX) * 4u + 3u];
        };
        const std::uint8_t top = lerpUnorm8(
                alpha(0u, 0u), alpha(1u, 0u), weightX);
        const std::uint8_t bottom = lerpUnorm8(
                alpha(0u, 1u), alpha(1u, 1u), weightX);
        return lerpUnorm8(top, bottom, weightY);
    };
    const std::uint32_t maximumLevel = texture.mipLevels.empty()
            ? 0u
            : static_cast<std::uint32_t>(texture.mipLevels.size() - 1u);
    const float lod = std::clamp(
            mipLevel, 0.0f, static_cast<float>(maximumLevel));
    const std::uint32_t lower =
            static_cast<std::uint32_t>(std::floor(lod));
    const std::uint32_t upper = std::min(lower + 1u, maximumLevel);
    const std::uint8_t mipWeight = static_cast<std::uint8_t>(std::min(
            255u, static_cast<std::uint32_t>(
                          (lod - static_cast<float>(lower)) * 256.0f)));
    const std::uint8_t lowerAlpha = sampleLevel(lower);
    if (mipWeight == 0u || upper == lower) {
        return static_cast<float>(lowerAlpha);
    }
    return static_cast<float>(lerpUnorm8(
            lowerAlpha, sampleLevel(upper), mipWeight));
}

float SamplePreparedAlpha(
        const PreparedAlphaSampler &sampler, const Vec2 &uv,
        const std::array<unsigned, 2u> &address) {
    if (!sampler.sourceValid) return 255.0f;
    const auto lerpUnorm8 = [](std::uint8_t a, std::uint8_t b,
                               std::uint8_t weight) {
        const std::uint16_t delta = static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(b) -
                static_cast<std::uint16_t>(a));
        std::uint16_t product = static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(weight) * delta);
        const std::uint16_t odd =
                static_cast<std::uint16_t>((product & 0x100u) >> 8u);
        product = static_cast<std::uint16_t>(product + 0x7fu + odd);
        return static_cast<std::uint8_t>(
                a + static_cast<std::uint8_t>(product >> 8u));
    };
    const auto sampleLevel = [&](const PreparedAlphaLevel &level) {
        if (level.pixels == nullptr) return std::uint8_t{255u};
        const auto fixedCoordinate = [](float coordinate,
                                        std::uint32_t extent) {
            const float scaled =
                    coordinate * static_cast<float>(extent << 8u);
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
            return _mm_cvtss_si32(_mm_set_ss(scaled)) - 128;
#else
            return static_cast<int>(std::nearbyint(scaled)) - 128;
#endif
        };
        const int fixedX = fixedCoordinate(uv.x, level.width);
        const int fixedY = fixedCoordinate(uv.y, level.height);
        const std::uint8_t weightX =
                static_cast<std::uint8_t>(fixedX & 0xff);
        const std::uint8_t weightY =
                static_cast<std::uint8_t>(fixedY & 0xff);
        const int x0 = fixedX >> 8;
        const int y0 = fixedY >> 8;
        if (sampler.powerOfTwoWrap) {
            const std::uint32_t maskX = level.width - 1u;
            const std::uint32_t maskY = level.height - 1u;
            const std::uint32_t x00 =
                    static_cast<std::uint32_t>(x0) & maskX;
            const std::uint32_t x01 =
                    static_cast<std::uint32_t>(x0 + 1) & maskX;
            const std::uint32_t y00 =
                    static_cast<std::uint32_t>(y0) & maskY;
            const std::uint32_t y01 =
                    static_cast<std::uint32_t>(y0 + 1) & maskY;
            const auto alpha = [&](std::uint32_t x, std::uint32_t y) {
                return level.pixels[
                        (static_cast<std::size_t>(level.height - 1u - y) *
                                 level.width +
                         x) *
                                4u +
                        3u];
            };
            const std::uint8_t top = lerpUnorm8(
                    alpha(x00, y00), alpha(x01, y00), weightX);
            const std::uint8_t bottom = lerpUnorm8(
                    alpha(x00, y01), alpha(x01, y01), weightX);
            return lerpUnorm8(top, bottom, weightY);
        }
        const auto addressedX = NativeAddressTexelPair(
                x0, level.width, address[0u]);
        const auto addressedY = NativeAddressTexelPair(
                y0, level.height, address[1u]);
        const auto alpha = [&](std::size_t x, std::size_t y) {
            if (!addressedX[x] || !addressedY[y]) {
                return std::uint8_t{0u};
            }
            const std::uint32_t cpuY =
                    level.height - 1u - *addressedY[y];
            return level.pixels[
                    (static_cast<std::size_t>(cpuY) * level.width +
                     *addressedX[x]) *
                            4u +
                    3u];
        };
        const std::uint8_t top = lerpUnorm8(
                alpha(0u, 0u), alpha(1u, 0u), weightX);
        const std::uint8_t bottom = lerpUnorm8(
                alpha(0u, 1u), alpha(1u, 1u), weightX);
        return lerpUnorm8(top, bottom, weightY);
    };
    const std::uint8_t lower = sampleLevel(sampler.levels[0u]);
    if (sampler.mipWeight == 0u ||
        (sampler.levels[0u].pixels == sampler.levels[1u].pixels &&
         sampler.levels[0u].width == sampler.levels[1u].width &&
         sampler.levels[0u].height == sampler.levels[1u].height)) {
        return static_cast<float>(lower);
    }
    return static_cast<float>(lerpUnorm8(
            lower, sampleLevel(sampler.levels[1u]), sampler.mipWeight));
}

[[maybe_unused]] float SampleWrappedAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture, const Vec2 &uv,
        float mipLevel) {
    return SampleAlpha(texture, uv, mipLevel, {{0u, 0u}});
}

bool NativeAlphaComparePasses(
        float alpha, std::uint8_t reference, std::uint32_t compare) {
    switch (compare) {
    case 0u: return alpha < reference;
    case 1u: return alpha == reference;
    case 2u: return alpha <= reference;
    case 3u: return alpha > reference;
    case 4u: return alpha != reference;
    case 5u: return alpha >= reference;
    default: return true;
    }
}

bool BoundsIntersect(const Aabb &left, const Aabb &right) {
    return left.minimum.x <= right.maximum.x &&
            left.maximum.x >= right.minimum.x &&
            left.minimum.y <= right.maximum.y &&
            left.maximum.y >= right.minimum.y &&
            left.minimum.z <= right.maximum.z &&
            left.maximum.z >= right.minimum.z;
}

PerspectiveTextureDerivatives PerspectiveTriangleUvDerivatives(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        const Vec2 & /*centerUv*/) {
    // llvmpipe computes implicit derivatives once for the whole 2x2 quad:
    // right - top-left and bottom-left - top-left. All four lanes then use
    // that same LOD, rather than derivatives from the lane being sampled.
    const int quadX = footprint.perspectiveTexelX & ~1;
    const int quadY = footprint.perspectiveTexelY & ~1;
    Vec2 topLeft{};
    Vec2 topRight{};
    Vec2 bottomLeft{};
    if (!PerspectiveTriangleUvAtTexel(
                triangle, footprint, quadX, quadY, &topLeft) ||
        !PerspectiveTriangleUvAtTexel(
                triangle, footprint, quadX + 1, quadY, &topRight) ||
        !PerspectiveTriangleUvAtTexel(
                triangle, footprint, quadX, quadY + 1, &bottomLeft)) {
        return {};
    }
    PerspectiveTextureDerivatives result;
    result.x = {topRight.x - topLeft.x, topRight.y - topLeft.y};
    result.y = {bottomLeft.x - topLeft.x, bottomLeft.y - topLeft.y};
    result.valid = true;
    return result;
}

float PerspectiveTriangleMipLevel(
        const PerspectiveTextureDerivatives &derivatives,
        float textureWidth, float textureHeight) {
    if (!derivatives.valid) return 0.0f;
    const float rhoX = std::sqrt(
            derivatives.x.x * derivatives.x.x * textureWidth * textureWidth +
            derivatives.x.y * derivatives.x.y * textureHeight * textureHeight);
    const float rhoY = std::sqrt(
            derivatives.y.x * derivatives.y.x * textureWidth * textureWidth +
            derivatives.y.y * derivatives.y.y * textureHeight * textureHeight);
    return NativeHardwareMipLevel(
            std::max(rhoX, rhoY),
            std::numeric_limits<float>::max());
}

float SampleDirectionalAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const Vec2 &uv, const Vec2 &scan, float scanLength,
        std::uint32_t tapCount, const std::array<unsigned, 2u> &address,
        float mipLodBias) {
    const float mipLevel = NativeHardwareMipLevel(
            scanLength / static_cast<float>(tapCount),
            std::numeric_limits<float>::max()) + mipLodBias;
    float alpha = 0.0f;
    const float inverseTapCount =
            1.0f / static_cast<float>(tapCount);
    const float inverseTapCountPlusOne =
            1.0f / static_cast<float>(tapCount + 1u);
    const float baseTap =
            -0.5f * static_cast<float>(tapCount) + 0.5f;
    for (std::uint32_t tap = 0u; tap < tapCount; ++tap) {
        const float offset =
                (static_cast<float>(tap) + baseTap) *
                inverseTapCountPlusOne;
        alpha += SampleAlphaFiltered(
                texture, {uv.x + scan.x * offset,
                          uv.y + scan.y * offset},
                mipLevel, address);
    }
    return alpha * inverseTapCount;
}

float SampleAnisotropicAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const Vec2 &uv, const PerspectiveTextureDerivatives &derivatives,
        const std::array<unsigned, 2u> &address, float mipLodBias) {
    if (!derivatives.valid || texture.width == 0u || texture.height == 0u) {
        return SampleAlpha(texture, uv, mipLodBias, address);
    }
    const Vec2 texelX{
            derivatives.x.x * static_cast<float>(texture.width),
            derivatives.x.y * static_cast<float>(texture.height)};
    const Vec2 texelY{
            derivatives.y.x * static_cast<float>(texture.width),
            derivatives.y.y * static_cast<float>(texture.height)};
    const float dsDx2 = texelX.x * texelX.x;
    const float dsDy2 = texelY.x * texelY.x;
    const float dtDx2 = texelX.y * texelX.y;
    const float dtDy2 = texelY.y * texelY.y;
    float rhoX2 = dsDx2 + dtDx2;
    float rhoY2 = dsDy2 + dtDy2;

    // llvmpipe rotates the derivative ellipse only for its LOD and rate
    // calculation. Sampling itself remains along the selected original screen
    // derivative. These float stages mirror lp_apply_ellipse_transform and
    // lp_build_rho_aniso from Mesa's Gallivm sampler.
    const float determinant =
            texelX.x * texelY.y - texelY.x * texelX.y;
    const float dot =
            texelX.x * texelY.x + texelX.y * texelY.y;
    const bool ellipseValid =
            rhoX2 >= 1.0e-12f && rhoY2 >= 1.0e-12f &&
            determinant * determinant >= 1.0e-12f &&
            std::fabs(dot) >= 1.0e-6f &&
            std::isfinite(rhoX2) && std::isfinite(rhoY2);
    if (ellipseValid) {
        const float a = dtDx2 + dtDy2;
        const float c = dsDx2 + dsDy2;
        const float b = -2.0f *
                (texelX.x * texelX.y + texelY.x * texelY.y);
        const float f = determinant * determinant;
        const float p = a - c;
        const float q = a + c;
        const float t = std::sqrt(p * p + b * b);
        const float fp = f * (t + p);
        const float fm = f * (t - p);
        const float tp = t * (q + t);
        const float tm = t * (q - t);
        const float transformedX2 = fp / tp + fm / tp;
        const float transformedY2 = fm / tm + fp / tm;
        if (std::isfinite(transformedX2) &&
            std::isfinite(transformedY2)) {
            rhoX2 = transformedX2;
            rhoY2 = transformedY2;
        }
    }

    const float rhoMaximum2 = std::max(rhoX2, rhoY2);
    const float rhoMinimum2 = std::min(rhoX2, rhoY2);
    const float eta2 = std::clamp(
            rhoMaximum2 / rhoMinimum2, 1.0f, 16.0f);
    const std::uint32_t tapCount = static_cast<std::uint32_t>(
            std::ceil(std::sqrt(eta2)));
    const Vec2 scan = rhoX2 > rhoY2 ? derivatives.x : derivatives.y;
    const float mipFootprint = std::sqrt(rhoMaximum2 / eta2);
    return SampleDirectionalAlpha(
            texture, uv, scan,
            mipFootprint * static_cast<float>(tapCount), tapCount,
            address, mipLodBias);
}

[[maybe_unused]] float SampleWrappedAnisotropicAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const Vec2 &uv, const PerspectiveTextureDerivatives &derivatives) {
    return SampleAnisotropicAlpha(
            texture, uv, derivatives, {{0u, 0u}}, 0.0f);
}

}  // namespace foreverviewer::lightmap_bake
