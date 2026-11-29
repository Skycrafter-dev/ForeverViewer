#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/lightmap_bake_passes.h"
#include "format/materials/encoded_texture.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/native_render_geometry.h"
#include "app/viewer/native_shadow_slope.h"
#include "app/viewer/native_unit_vectors.h"
#include "app/viewer/native_world_grid_bounds.h"
#include "app/viewer/world_light_binding.h"
#include "engine/core/binary32_math.h"
#include "engine/rendering/native_camera_view.h"
#include "engine/rendering/native_visual_transform.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <future>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#if ((defined(__i386__) || defined(__x86_64__)) && \
        (defined(__GNUC__) || defined(__clang__)) && defined(__SSE2__)) || \
        defined(_M_X64)
#define FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2 1
#include <emmintrin.h>
#include <xmmintrin.h>
#else
#define FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static inline int __builtin_ctzll(unsigned long long value) {
    unsigned long index = 0;
    _BitScanForward64(&index, value);
    return static_cast<int>(index);
}
#endif

#include <glm/glm.hpp>

namespace sandbox = forevervalidator::experimental;

namespace foreverviewer {
namespace {

class ParallelExecutor {
public:
    explicit ParallelExecutor(std::uint32_t threadCount) {
        threads_.reserve(threadCount);
        for (std::uint32_t index = 0u; index < threadCount; ++index) {
            threads_.emplace_back([this]() { Worker(); });
        }
    }

    ~ParallelExecutor() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            ++generation_;
        }
        workReady_.notify_all();
        for (std::thread &thread : threads_) thread.join();
    }

    std::uint32_t ThreadCount() const { return static_cast<std::uint32_t>(threads_.size()); }

    ParallelExecutor(const ParallelExecutor &) = delete;
    ParallelExecutor &operator=(const ParallelExecutor &) = delete;

    void Run(std::function<void()> work) {
        std::unique_lock<std::mutex> lock(mutex_);
        work_ = std::move(work);
        remaining_ = threads_.size();
        ++generation_;
        workReady_.notify_all();
        workFinished_.wait(lock, [&]() { return remaining_ == 0u; });
        work_ = {};
    }

private:
    void Worker() {
        std::uint64_t completedGeneration = 0u;
        for (;;) {
            std::function<void()> work;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                workReady_.wait(lock, [&]() {
                    return generation_ != completedGeneration;
                });
                if (stopping_) return;
                completedGeneration = generation_;
                work = work_;
            }
            work();
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (--remaining_ == 0u) workFinished_.notify_one();
            }
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable workReady_;
    std::condition_variable workFinished_;
    std::function<void()> work_;
    std::uint64_t generation_ = 0u;
    std::size_t remaining_ = 0u;
    bool stopping_ = false;
};

constexpr std::uint32_t InvalidIndex =
        std::numeric_limits<std::uint32_t>::max();
constexpr float Pi = 3.14159265358979323846f;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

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

Vec3 NativeRasterVertexNormal(const Vec3 &value, std::uint32_t compression = 1u) {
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

bool StaticWorldInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    return instance.visible && !instance.dynamicVehicle &&
            !instance.dynamicCloud && HighestDetailInstance(instance) &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World;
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

std::optional<std::uint32_t> NativeAddressTexel(
        int value, std::uint32_t extent, unsigned mode);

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

struct PreparedAlphaLevel {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    const std::uint8_t *pixels = nullptr;
};

struct PreparedAlphaSampler {
    std::array<PreparedAlphaLevel, 2u> levels{};
    std::uint8_t mipWeight = 0u;
    bool powerOfTwoWrap = false;
    bool sourceValid = false;
};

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
        float mipLevel = 0.0f) {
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

struct Aabb {
    Vec3 minimum{std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max()};
    Vec3 maximum{-std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max()};

    void Include(const Vec3 &point) {
        minimum = Minimum(minimum, point);
        maximum = Maximum(maximum, point);
    }

    void Include(const Aabb &bounds) {
        Include(bounds.minimum);
        Include(bounds.maximum);
    }

    bool IsValid() const {
        return minimum.x <= maximum.x && minimum.y <= maximum.y &&
                minimum.z <= maximum.z;
    }
};

// The native geometry library stores aligned boxes as center/half-extents.
// Keeping that representation through unions and intersections matters here:
// converting the cumulative spot-receiver box to min/max after every sample
// changes the final frustum by several float ULPs.
struct NativeAlignedBox {
    Vec3 center{};
    Vec3 half{-1.0f, -1.0f, -1.0f};

    static NativeAlignedBox FromMinMax(
            const Vec3 &minimum, const Vec3 &maximum) {
        NativeAlignedBox result;
        result.center = (minimum + maximum) * 0.5f;
        result.half = (maximum - minimum) * 0.5f;
        return result;
    }

    static NativeAlignedBox FromAabb(const Aabb &bounds) {
        return bounds.IsValid()
                ? FromMinMax(bounds.minimum, bounds.maximum)
                : NativeAlignedBox{};
    }

    bool IsValid() const {
        return half.x >= 0.0f;
    }

    Vec3 MinimumCorner() const {
        return center - half;
    }

    Vec3 MaximumCorner() const {
        return center + half;
    }

    Aabb ToAabb() const {
        return IsValid() ? Aabb{MinimumCorner(), MaximumCorner()} : Aabb{};
    }

    void Include(const NativeAlignedBox &bounds) {
        if (!IsValid()) {
            *this = bounds;
            return;
        }
        if (!bounds.IsValid()) return;
        const Vec3 minimum =
                Minimum(bounds.MinimumCorner(), MinimumCorner());
        const Vec3 maximum =
                Maximum(bounds.MaximumCorner(), MaximumCorner());
        *this = FromMinMax(minimum, maximum);
    }

    void Include(const Aabb &bounds) {
        if (!bounds.IsValid()) return;
        if (!IsValid()) {
            *this = FromMinMax(bounds.minimum, bounds.maximum);
            return;
        }
        *this = FromMinMax(
                Minimum(MinimumCorner(), bounds.minimum),
                Maximum(MaximumCorner(), bounds.maximum));
    }

    bool Intersect(const NativeAlignedBox &bounds) {
        const Vec3 minimum =
                Maximum(MinimumCorner(), bounds.MinimumCorner());
        const Vec3 maximum =
                Minimum(MaximumCorner(), bounds.MaximumCorner());
        if (minimum.x > maximum.x || minimum.y > maximum.y ||
            minimum.z > maximum.z) {
            center = {};
            half = {-1.0f, -1.0f, -1.0f};
            return false;
        }
        *this = FromMinMax(minimum, maximum);
        return true;
    }
};

bool BoundsIntersect(const Aabb &left, const Aabb &right) {
    return left.minimum.x <= right.maximum.x &&
            left.maximum.x >= right.minimum.x &&
            left.minimum.y <= right.maximum.y &&
            left.maximum.y >= right.minimum.y &&
            left.minimum.z <= right.maximum.z &&
            left.maximum.z >= right.minimum.z;
}

struct TraceTriangle {
    Vec3 a;
    Vec3 edge1;
    Vec3 edge2;
    Vec3 nativeLocalA;
    Vec3 nativeLocalEdge1;
    Vec3 nativeLocalEdge2;
    sandbox::PhysicsSandboxTransform nativeWorldTransform{};
    Vec2 uvA;
    Vec2 uvB;
    Vec2 uvC;
    Vec2 uvEdge1;
    Vec2 uvEdge2;
    Aabb bounds;
    Vec3 centroid;
    const sandbox::PhysicsSandboxRenderTexture *alphaTexture = nullptr;
    std::uint32_t alphaCompare = 6u;
    std::uint8_t alphaReference = 0u;
    std::array<unsigned, 2u> alphaAddress{{0u, 0u}};
    float alphaMipLodBias = 0.0f;
    std::uint32_t instanceIndex = InvalidIndex;
    std::uint32_t sourceTriangleIndex = InvalidIndex;
    Vec3 nativeShadowGroupCenter{};
    std::uint32_t nativeShadowGroupOrdinal = InvalidIndex;
    std::uint32_t nativeShadowMemberOrdinal = 0u;
    float shadowDepthOffset = 0.0f;
    bool nativeShadowAlphaSortKey = false;
    bool alphaAnisotropic = false;
    bool doubleSided = false;
    bool rootVpackerCell = false;
    bool vpackerCaster = false;
    bool staticVisionCaster = false;
    bool hasNativeLocalTransform = false;
    std::uint32_t alphaUvIndex = 0u;
    // Mesh casters (GPU bake): one TraceTriangle stands for its instance;
    // drawBounds bound the positions the shadow rows act on and
    // meshTriangles counts the instance's valid triangles.
    Aabb drawBounds;
    std::uint32_t meshTriangles = 0u;
};

struct BvhNode {
    Aabb bounds;
    std::uint32_t first = 0u;
    std::uint32_t count = 0u;
    std::uint32_t left = InvalidIndex;
    std::uint32_t right = InvalidIndex;
};

class PreparedPerspectiveTriangles;

struct AlphaRasterFootprint {
    Vec3 side;
    Vec3 up;
    Vec3 depth;
    float pixelsPerWorldX = 0.0f;
    float pixelsPerWorldY = 0.0f;
    float inverseDepthRange = 1.0f;
    float constantDepthBias = 0.0f;
    float slopeScaleDepthBias = 0.0f;
    bool perspective = false;
    Vec3 perspectivePosition{};
    Vec3 perspectiveDov{};
    float perspectiveNearZ = 0.0f;
    float perspectiveFarZ = 0.0f;
    float perspectiveLeftSlope = 0.0f;
    float perspectiveRightSlope = 0.0f;
    float perspectiveBottomSlope = 0.0f;
    float perspectiveTopSlope = 0.0f;
    int perspectiveTexelX = 0;
    int perspectiveTexelY = 0;
    std::array<float, 4u> orthographicViewX{};
    std::array<float, 4u> orthographicViewY{};
    std::array<float, 4u> orthographicViewZ{};
    float orthographicScaleX = 1.0f;
    float orthographicScaleY = 1.0f;
    float orthographicScaleZ = 1.0f;
    float orthographicTranslateZ = 0.0f;
    long double orthographicVerticalScaleY = 1.0L;
    long double orthographicVerticalOffsetY = 0.0L;
    bool orthographicExtendedVertical = false;
    int orthographicTexelX = 0;
    int orthographicTexelY = 0;
    bool orthographicShaderProjection = false;
    std::uint32_t shadowMapSize = 2048u;
    PreparedPerspectiveTriangles *preparedPerspective = nullptr;
    const void *perspectiveProjection = nullptr;
};

bool NativeSpotRayDirection(
        const Vec3 &side, const Vec3 &up, const Vec3 &dov,
        float sampleX, float sampleY, Vec3 *direction);

float NativeHardwareMipLevel(float rho, float maximumLevel);

bool PerspectiveTriangleUvAtTexel(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int texelX, int texelY, Vec2 *uv);

struct PerspectiveTextureDerivatives {
    Vec2 x{};
    Vec2 y{};
    bool valid = false;
};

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

struct NativeShaderRow {
    float x;
    float y;
    float z;
    float w;
};

float NativeExtendedTransformComponent(
        const Vec3 &point, const Vec3 &row, float translation) {
    long double value =
            static_cast<long double>(point.y) * row.y;
    value += static_cast<long double>(point.x) * row.x;
    value += static_cast<long double>(point.z) * row.z;
    value += translation;
    return static_cast<float>(value);
}

float NativeFloatTransformComponent(
        const Vec3 &point, const Vec3 &row, float translation) {
    float value = point.x * row.x;
    value += point.y * row.y;
    value += point.z * row.z;
    return value + translation;
}

float NativeShadowSortDistanceSquared(
        const Vec3 &center, const AlphaRasterFootprint &footprint) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const auto component = [&](const Vec3 &row) {
        const float translation = NativeFloatTransformComponent(
                inversePosition, row, 0.0f);
        return NativeExtendedTransformComponent(center, row, translation);
    };
    const float x = component(footprint.side);
    const float y = component(footprint.up);
    const float z = component(footprint.perspectiveDov);
    long double distance = static_cast<long double>(y) * y;
    distance += static_cast<long double>(x) * x;
    distance += static_cast<long double>(z) * z;
    return static_cast<float>(distance);
}

bool NativeShadowSubmissionPrecedes(
        const TraceTriangle &candidate, const TraceTriangle &current,
        const AlphaRasterFootprint &footprint) {
    if (candidate.nativeShadowAlphaSortKey !=
        current.nativeShadowAlphaSortKey) {
        return !candidate.nativeShadowAlphaSortKey;
    }
    const float candidateDistance = NativeShadowSortDistanceSquared(
            candidate.nativeShadowGroupCenter, footprint);
    const float currentDistance = NativeShadowSortDistanceSquared(
            current.nativeShadowGroupCenter, footprint);
    if (candidateDistance != currentDistance) {
        return candidateDistance < currentDistance;
    }
    if (candidate.nativeShadowGroupOrdinal !=
        current.nativeShadowGroupOrdinal) {
        return candidate.nativeShadowGroupOrdinal <
                current.nativeShadowGroupOrdinal;
    }
    if (candidate.nativeShadowMemberOrdinal !=
        current.nativeShadowMemberOrdinal) {
        return candidate.nativeShadowMemberOrdinal <
                current.nativeShadowMemberOrdinal;
    }
    return candidate.sourceTriangleIndex < current.sourceTriangleIndex;
}

NativeShaderRow NativeFloatComposeShaderRow(
        const sandbox::PhysicsSandboxTransform &transform,
        const NativeShaderRow &row) {
    const Vec3 basisX = ToVec3(transform.basisX);
    const Vec3 basisY = ToVec3(transform.basisY);
    const Vec3 basisZ = ToVec3(transform.basisZ);
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
    const Vec3 translation = ToVec3(transform.translation);
    __m128 composed = _mm_mul_ps(
            _mm_set_ps(translation.x, basisZ.x, basisY.x, basisX.x),
            _mm_set1_ps(row.x));
    composed = _mm_add_ps(
            composed,
            _mm_mul_ps(
                    _mm_set_ps(
                            translation.y, basisZ.y, basisY.y, basisX.y),
                    _mm_set1_ps(row.y)));
    composed = _mm_add_ps(
            composed,
            _mm_mul_ps(
                    _mm_set_ps(
                            translation.z, basisZ.z, basisY.z, basisX.z),
                    _mm_set1_ps(row.z)));
    composed = _mm_add_ps(composed, _mm_set_ps(row.w, 0.0f, 0.0f, 0.0f));
    alignas(16) std::array<float, 4u> values{};
    _mm_store_ps(values.data(), composed);
    return {values[0u], values[1u], values[2u], values[3u]};
#else
    return {
            NativeFloatTransformComponent(basisX, {row.x, row.y, row.z},
                                          0.0f),
            NativeFloatTransformComponent(basisY, {row.x, row.y, row.z},
                                          0.0f),
            NativeFloatTransformComponent(basisZ, {row.x, row.y, row.z},
                                          0.0f),
            NativeFloatTransformComponent(
                    ToVec3(transform.translation),
                    {row.x, row.y, row.z}, row.w)};
#endif
}

std::array<NativeShaderRow, 4u> NativePerspectiveProjectionRows(
        const AlphaRasterFootprint &footprint,
        const NativeShaderRow &viewX, const NativeShaderRow &viewY,
        const NativeShaderRow &viewZ, bool extendedComposition) {
    const float width = footprint.perspectiveRightSlope -
            footprint.perspectiveLeftSlope;
    const float height = footprint.perspectiveTopSlope -
            footprint.perspectiveBottomSlope;
    const float depthRange = footprint.perspectiveFarZ -
            footprint.perspectiveNearZ;
    if (!(width > 0.0f) || !(height > 0.0f) || !(depthRange > 0.0f)) {
        return {};
    }

    const float scaleX = -2.0f / width;
    const float offsetX =
            (footprint.perspectiveRightSlope +
             footprint.perspectiveLeftSlope) / width;
    const float scaleY = 2.0f / height;
    const float offsetY =
            -(footprint.perspectiveTopSlope +
              footprint.perspectiveBottomSlope) / height;
    const float depthScale = footprint.perspectiveFarZ / depthRange;
    const float depthTranslation =
            -footprint.perspectiveNearZ * depthScale;
    const auto combine = [&](const NativeShaderRow &a, float aScale,
                             const NativeShaderRow &b, float bScale,
                             bool useExtendedComposition) {
        const auto component = [&](float av, float bv) {
            if (useExtendedComposition) {
                return static_cast<float>(
                        static_cast<long double>(av) * aScale +
                        static_cast<long double>(bv) * bScale);
            }
            const float aProduct = av * aScale;
            const float bProduct = bv * bScale;
            return aProduct + bProduct;
        };
        return NativeShaderRow{
                component(a.x, b.x), component(a.y, b.y),
                component(a.z, b.z), component(a.w, b.w)};
    };
    const NativeShaderRow identityW{0.0f, 0.0f, 0.0f, 1.0f};
    return {
            combine(viewX, scaleX, viewZ, offsetX, extendedComposition),
            combine(viewY, scaleY, viewZ, offsetY, extendedComposition),
            // Native's projection depth row rounds each multiply before the
            // add. This is observable when a near-clamped spot volume makes
            // two packed surfaces tie in D24.
            combine(viewZ, depthScale, identityW, depthTranslation, false),
            viewZ};
}

std::array<NativeShaderRow, 4u> NativePerspectiveShaderRows(
        const AlphaRasterFootprint &footprint) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const NativeShaderRow viewX{
            footprint.side.x, footprint.side.y, footprint.side.z,
            NativeFloatTransformComponent(
                    inversePosition, footprint.side, 0.0f)};
    const NativeShaderRow viewY{
            footprint.up.x, footprint.up.y, footprint.up.z,
            NativeFloatTransformComponent(
                    inversePosition, footprint.up, 0.0f)};
    const NativeShaderRow viewZ{
            footprint.perspectiveDov.x, footprint.perspectiveDov.y,
            footprint.perspectiveDov.z,
            NativeFloatTransformComponent(
                    inversePosition, footprint.perspectiveDov, 0.0f)};
    return NativePerspectiveProjectionRows(
            footprint, viewX, viewY, viewZ, false);
}

std::array<NativeShaderRow, 3u> NativePerspectiveViewRows(
        const AlphaRasterFootprint &footprint) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const auto row = [&](const Vec3 &axis) {
        return NativeShaderRow{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(
                        inversePosition, axis, 0.0f)};
    };
    return {{row(footprint.side), row(footprint.up),
             row(footprint.perspectiveDov)}};
}

std::array<NativeShaderRow, 3u> NativePerspectiveShadowTextureRows(
        const AlphaRasterFootprint &footprint) {
    const float ShadowMapSize = static_cast<float>(footprint.shadowMapSize);
    const float BiasScale =
            (ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float BiasTranslate = 0.5f + 0.5f / ShadowMapSize;
    const float width = footprint.perspectiveRightSlope -
            footprint.perspectiveLeftSlope;
    const float height = footprint.perspectiveTopSlope -
            footprint.perspectiveBottomSlope;
    if (!(width > 0.0f) || !(height > 0.0f)) return {};

    const float scaleX = -2.0f / width;
    const float offsetX =
            (footprint.perspectiveRightSlope +
             footprint.perspectiveLeftSlope) / width;
    const float scaleY = 2.0f / height;
    const float offsetY =
            -(footprint.perspectiveTopSlope +
              footprint.perspectiveBottomSlope) / height;
    const float textureScaleX = scaleX * BiasScale;
    const float textureDepthX = offsetX * BiasScale + BiasTranslate;
    const float textureScaleY = scaleY * -BiasScale;
    const float textureDepthY = offsetY * -BiasScale + BiasTranslate;
    const auto view = NativePerspectiveViewRows(footprint);
    const auto combine = [](const NativeShaderRow &axis, float axisScale,
                            const NativeShaderRow &depth,
                            float depthScale) {
        const auto component = [&](float axisValue, float depthValue) {
            const float axisProduct = axisValue * axisScale;
            const float depthProduct = depthValue * depthScale;
            return axisProduct + depthProduct;
        };
        return NativeShaderRow{
                component(axis.x, depth.x),
                component(axis.y, depth.y),
                component(axis.z, depth.z),
                component(axis.w, depth.w)};
    };
    return {{
            combine(view[0u], textureScaleX,
                    view[2u], textureDepthX),
            combine(view[1u], textureScaleY,
                    view[2u], textureDepthY),
            view[2u]}};
}

[[maybe_unused]] std::array<float, 2u> NativePerspectiveShadowTexturePixel(
        const Vec3 &world,
        const std::array<NativeShaderRow, 4u> &projectionRows,
        std::uint32_t shadowMapSize = 2048u) {
    const float ShadowMapSize = static_cast<float>(shadowMapSize);
    const float BiasScale =
            (ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float BiasTranslate = 0.5f + 0.5f / ShadowMapSize;
    const auto textureRow = [&](const NativeShaderRow &projection,
                                float scale) {
        const auto component = [&](float projected, float depth) {
            return projected * scale + depth * BiasTranslate;
        };
        return NativeShaderRow{
                component(projection.x, projectionRows[3u].x),
                component(projection.y, projectionRows[3u].y),
                component(projection.z, projectionRows[3u].z),
                component(projection.w, projectionRows[3u].w)};
    };
    // WorldPw01Shadow folds the D3D texture bias into the projection before
    // the accumulation shader executes its dp4 instructions. Re-evaluating
    // the mathematically equivalent slopes moves exact texel-boundary
    // receivers to the adjacent point sample.
    const NativeShaderRow textureX = textureRow(
            projectionRows[0u], BiasScale);
    const NativeShaderRow textureY = textureRow(
            projectionRows[1u], -BiasScale);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(world, {row.x, row.y, row.z}, row.w);
    };
    const float homogeneousW = dp4(projectionRows[3u]);
    if (homogeneousW == 0.0f) {
        return {{-1.0f, -1.0f}};
    }
    const float inverseW = 1.0f / homogeneousW;
    const std::array<float, 2u> result{{
            (dp4(textureX) * inverseW) * ShadowMapSize,
            (dp4(textureY) * inverseW) * ShadowMapSize}};
    return result;
}

std::array<float, 2u> NativePerspectiveShadowTexturePixel(
        const Vec3 &world, const AlphaRasterFootprint &footprint) {
    const float ShadowMapSize = static_cast<float>(footprint.shadowMapSize);
    const auto rows = NativePerspectiveShadowTextureRows(footprint);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(world, {row.x, row.y, row.z}, row.w);
    };
    const float homogeneousW = dp4(rows[2u]);
    if (homogeneousW == 0.0f) return {{-1.0f, -1.0f}};
    const float inverseW = 1.0f / homogeneousW;
    return {{
            (dp4(rows[0u]) * inverseW) * ShadowMapSize,
            (dp4(rows[1u]) * inverseW) * ShadowMapSize}};
}

std::array<NativeShaderRow, 4u> NativePerspectiveLocalShaderRows(
        const AlphaRasterFootprint &footprint,
        const sandbox::PhysicsSandboxTransform &transform) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const auto localViewRow = [&](const Vec3 &row) {
        const NativeShaderRow view{
                row.x, row.y, row.z,
                NativeFloatTransformComponent(
                        inversePosition, row, 0.0f)};
        return NativeFloatComposeShaderRow(transform, view);
    };

    // Ordinary visuals keep local vertices. Native first multiplies their
    // object transform into the view matrix at float precision, then applies
    // the projection. Composing an already-rounded object-to-clip row moves
    // edge vertices by several D3D9 subpixels.
    const NativeShaderRow viewX = localViewRow(footprint.side);
    const NativeShaderRow viewY = localViewRow(footprint.up);
    const NativeShaderRow viewZ = localViewRow(footprint.perspectiveDov);
    return NativePerspectiveProjectionRows(
            footprint, viewX, viewY, viewZ, false);
}

struct NativePerspectiveProjectedPoint {
    float x;
    float y;
    float depth;
    float inverseW;
    float interpolationX;
    float interpolationY;
    float clipX;
    float clipY;
    float clipZ;
    float clipW;
};

std::array<float, 2u> NativeLlvmPipeWindowPosition(
        float clipX, float clipY, float clipW,
        std::uint32_t shadowMapSize = 2048u) {
    const float ViewportCenter = static_cast<float>(shadowMapSize) * 0.5f;
    const float ViewportHalf = ViewportCenter - 1.0f;
    const float WinePositionFixup = 1.0f / (shadowMapSize - 2.0f);
    const float inverseW = 1.0f / clipW;
    const float fixedX = clipX + clipW * WinePositionFixup;
    const float fixedY = -clipY + clipW * WinePositionFixup;
    return {{
            std::fma(fixedX * inverseW,
                     ViewportHalf, ViewportCenter),
            std::fma(fixedY * inverseW,
                     ViewportHalf, ViewportCenter)}};
}

NativePerspectiveProjectedPoint NativeLlvmPipeProjectedPoint(
        float clipX, float clipY, float clipZ, float clipW,
        std::uint32_t shadowMapSize = 2048u) {
    const float ViewportCenter = static_cast<float>(shadowMapSize) * 0.5f;
    const float ViewportHalf = ViewportCenter - 1.0f;
    const float inverseW = 1.0f / clipW;
    const std::array<float, 2u> interpolationPosition =
            NativeLlvmPipeWindowPosition(clipX, clipY, clipW, shadowMapSize);
    const float wineClipZ = 2.0f * clipZ - clipW;
    const float interpolationDepth =
            std::fma(wineClipZ * inverseW, 0.5f, 0.5f);
    return {
            ViewportCenter + ViewportHalf * (clipX * inverseW),
            ViewportCenter - ViewportHalf * (clipY * inverseW),
            interpolationDepth,
            inverseW,
            interpolationPosition[0u],
            interpolationPosition[1u],
            clipX,
            clipY,
            clipZ,
            clipW};
}

std::int64_t NativeLlvmPipeRasterCoordinate(
        float windowPosition, int targetTexel) {
    constexpr float SubpixelScale = 256.0f;
    const float pixelCoordinate = windowPosition - 0.5f;
    const float fixedCoordinate = pixelCoordinate * SubpixelScale;
    return static_cast<std::int64_t>(std::nearbyint(fixedCoordinate)) -
            static_cast<std::int64_t>(targetTexel) * 256;
}

struct NativeRasterPoint {
    std::int64_t x;
    std::int64_t y;
};

struct NativeRasterEdge {
    std::int64_t origin = 0;
    std::int64_t coefficientX = 0;
    std::int64_t coefficientY = 0;
    bool includesZero = false;
};

bool NativePrepareTriangleRasterEdges(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::array<NativeRasterEdge, 3u> *edges) {
    const NativeRasterPoint &a = polygon[0u];
    const NativeRasterPoint &b = polygon[1u];
    const NativeRasterPoint &c = polygon[2u];
    const auto orient = [](const NativeRasterPoint &from,
                           const NativeRasterPoint &to,
                           const NativeRasterPoint &point) {
        return (to.x - from.x) * (point.y - from.y) -
                (to.y - from.y) * (point.x - from.x);
    };
    const std::int64_t area = orient(a, b, c);
    if (area == 0) return false;
    const bool positive = area > 0;
    const auto prepare = [&](std::size_t index,
                             const NativeRasterPoint &from,
                             const NativeRasterPoint &to) {
        const NativeRasterPoint &edgeFrom = positive ? from : to;
        const NativeRasterPoint &edgeTo = positive ? to : from;
        const std::int64_t dx = edgeTo.x - edgeFrom.x;
        const std::int64_t dy = edgeTo.y - edgeFrom.y;
        (*edges)[index] = {
                dy * edgeFrom.x - dx * edgeFrom.y,
                -dy, dx, dy < 0 || (dy == 0 && dx > 0)};
    };
    prepare(0u, b, c);
    prepare(1u, c, a);
    prepare(2u, a, b);
    return true;
}

bool NativeTriangleRasterTileSpan(
        const std::array<NativeRasterEdge, 3u> &edges,
        std::uint32_t tileY, std::uint32_t tileSize,
        std::uint32_t *minimumTileX, std::uint32_t *maximumTileX) {
    const std::int64_t y = static_cast<std::int64_t>(tileY) * tileSize * 256;
    const std::int64_t span = static_cast<std::int64_t>(tileSize - 1u) * 256;
    const auto floorDiv = [](std::int64_t numerator,
                             std::int64_t denominator) {
        return numerator >= 0
                ? numerator / denominator
                : -((-numerator + denominator - 1) / denominator);
    };
    const auto ceilDiv = [](std::int64_t numerator,
                            std::int64_t denominator) {
        return numerator >= 0
                ? (numerator + denominator - 1) / denominator
                : -((-numerator) / denominator);
    };
    std::int64_t minimum = *minimumTileX;
    std::int64_t maximum = *maximumTileX;
    for (const NativeRasterEdge &edge : edges) {
        std::int64_t constant = edge.origin + edge.coefficientY * y;
        if (edge.coefficientX > 0) constant += edge.coefficientX * span;
        if (edge.coefficientY > 0) constant += edge.coefficientY * span;
        const std::int64_t threshold = edge.includesZero ? 0 : 1;
        const std::int64_t coefficient =
                edge.coefficientX * static_cast<std::int64_t>(tileSize) * 256;
        if (coefficient > 0) {
            minimum = std::max(
                    minimum, ceilDiv(threshold - constant, coefficient));
        } else if (coefficient < 0) {
            maximum = std::min(
                    maximum, floorDiv(constant - threshold, -coefficient));
        } else if (constant < threshold) {
            return false;
        }
    }
    if (minimum > maximum) return false;
    *minimumTileX = static_cast<std::uint32_t>(minimum);
    *maximumTileX = static_cast<std::uint32_t>(maximum);
    return true;
}

struct NativeClipPoint {
    float x;
    float y;
    float z;
    float w;
    float value = 0.0f;
};

bool NativeD3DTriangleRequiresClipping(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        std::uint32_t shadowMapSize = 2048u) {
    const float PositionFixup = 1.0f / (shadowMapSize - 2.0f);
    for (const NativeClipPoint &point : d3dVertices) {
        const float x = point.x + point.w * PositionFixup;
        const float y = -point.y + point.w * PositionFixup;
        const float z = 2.0f * point.z - point.w;
        if (-x + point.w < 0.0f || x + point.w < 0.0f ||
            -y + point.w < 0.0f || y + point.w < 0.0f ||
            z + point.w < 0.0f || -z + point.w < 0.0f) {
            return true;
        }
    }
    return false;
}

std::size_t NativeD3DClipPolygon(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        std::array<NativeClipPoint, 12u> *polygon,
        std::uint32_t shadowMapSize = 2048u) {
    // Wined3D converts D3D's integer pixel centers, top-down clip Y, and
    // [0,w] depth interval to OpenGL clip space before Mesa clips the
    // primitive. Attributes are clipped in the same linear operation.
    const float PositionFixup = 1.0f / (shadowMapSize - 2.0f);
    bool requiresClipping = false;
    for (std::size_t index = 0u; index < d3dVertices.size(); ++index) {
        const NativeClipPoint &point = d3dVertices[index];
        (*polygon)[index] = {
                point.x + point.w * PositionFixup,
                -point.y + point.w * PositionFixup,
                2.0f * point.z - point.w,
                point.w,
                point.value};
        const NativeClipPoint &transformed = (*polygon)[index];
        requiresClipping = requiresClipping ||
                -transformed.x + transformed.w < 0.0f ||
                transformed.x + transformed.w < 0.0f ||
                -transformed.y + transformed.w < 0.0f ||
                transformed.y + transformed.w < 0.0f ||
                transformed.z + transformed.w < 0.0f ||
                -transformed.z + transformed.w < 0.0f;
    }
    if (!requiresClipping) return d3dVertices.size();
    std::size_t vertexCount = d3dVertices.size();
    const auto distanceToPlane = [](const NativeClipPoint &point,
                                    unsigned plane) {
        switch (plane) {
            case 0u: return -point.x + point.w;
            case 1u: return point.x + point.w;
            case 2u: return -point.y + point.w;
            case 3u: return point.y + point.w;
            case 4u: return point.z + point.w;
            default: return -point.z + point.w;
        }
    };
    const auto interpolate = [](const NativeClipPoint &outside,
                                const NativeClipPoint &inside, float t) {
        const auto component = [t](float out, float in) {
            return out + t * (in - out);
        };
        return NativeClipPoint{
                component(outside.x, inside.x),
                component(outside.y, inside.y),
                component(outside.z, inside.z),
                component(outside.w, inside.w),
                outside.value + t * (inside.value - outside.value)};
    };
    std::array<NativeClipPoint, 12u> clipped{};
    for (unsigned plane = 0u; plane < 6u; ++plane) {
        if (vertexCount < 3u) return 0u;
        std::size_t clippedCount = 0u;
        NativeClipPoint previous = (*polygon)[0u];
        float previousDistance = distanceToPlane(previous, plane);
        for (std::size_t index = 1u; index <= vertexCount; ++index) {
            const NativeClipPoint current = (*polygon)[index % vertexCount];
            const float currentDistance = distanceToPlane(current, plane);
            if (previousDistance >= 0.0f) {
                clipped[clippedCount++] = previous;
            }
            const bool differentSign = previousDistance >= 0.0f
                    ? currentDistance < 0.0f
                    : currentDistance >= 0.0f;
            if (differentSign) {
                const float denominator =
                        currentDistance - previousDistance;
                if (currentDistance < 0.0f) {
                    if (-currentDistance < previousDistance) {
                        const float t = currentDistance / denominator;
                        clipped[clippedCount++] = interpolate(
                                current, previous, t);
                    } else {
                        const float t = -previousDistance / denominator;
                        clipped[clippedCount++] = interpolate(
                                previous, current, t);
                    }
                } else if (-previousDistance < currentDistance) {
                    const float t = -previousDistance / denominator;
                    clipped[clippedCount++] = interpolate(
                            previous, current, t);
                } else {
                    const float t = currentDistance / denominator;
                    clipped[clippedCount++] = interpolate(
                            current, previous, t);
                }
            }
            previous = current;
            previousDistance = currentDistance;
        }
        *polygon = clipped;
        vertexCount = clippedCount;
    }
    return vertexCount;
}

bool NativeFixedPolygonCoversSample(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::size_t vertexCount,
        NativeRasterPoint sample = {}) {
    const auto orient = [](const NativeRasterPoint &a,
                           const NativeRasterPoint &b,
                           const NativeRasterPoint &point) {
        return (b.x - a.x) * (point.y - a.y) -
                (b.y - a.y) * (point.x - a.x);
    };
    if (vertexCount == 3u) {
        const NativeRasterPoint &a = polygon[0u];
        const NativeRasterPoint &b = polygon[1u];
        const NativeRasterPoint &c = polygon[2u];
        const std::int64_t area = orient(a, b, c);
        if (area == 0) return false;
        const bool positive = area > 0;
        const auto coveredByEdge = [&](const NativeRasterPoint &from,
                                       const NativeRasterPoint &to) {
            const NativeRasterPoint &edgeFrom = positive ? from : to;
            const NativeRasterPoint &edgeTo = positive ? to : from;
            const std::int64_t value = orient(edgeFrom, edgeTo, sample);
            if (value < 0) return false;
            if (value > 0) return true;
            const std::int64_t dx = edgeTo.x - edgeFrom.x;
            const std::int64_t dy = edgeTo.y - edgeFrom.y;
            return dy < 0 || (dy == 0 && dx > 0);
        };
        return coveredByEdge(b, c) && coveredByEdge(c, a) &&
                coveredByEdge(a, b);
    }
    for (std::size_t index = 1u; index + 1u < vertexCount; ++index) {
        const NativeRasterPoint &a = polygon[0u];
        const NativeRasterPoint &b = polygon[index];
        const NativeRasterPoint &c = polygon[index + 1u];
        const std::int64_t area = orient(a, b, c);
        if (area == 0) continue;
        const bool positive = area > 0;
        const auto coveredByEdge = [&](const NativeRasterPoint &from,
                                       const NativeRasterPoint &to) {
            const NativeRasterPoint &edgeFrom = positive ? from : to;
            const NativeRasterPoint &edgeTo = positive ? to : from;
            const std::int64_t value = orient(edgeFrom, edgeTo, sample);
            if (value < 0) return false;
            if (value > 0) return true;
            const std::int64_t dx = edgeTo.x - edgeFrom.x;
            const std::int64_t dy = edgeTo.y - edgeFrom.y;
            return dy < 0 || (dy == 0 && dx > 0);
        };
        if (coveredByEdge(b, c) && coveredByEdge(c, a) &&
            coveredByEdge(a, b)) {
            return true;
        }
    }
    return false;
}

template <std::size_t SampleCount>
std::uint64_t NativeFixedPolygonCoverageMask(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::size_t vertexCount,
        const std::array<NativeRasterPoint, SampleCount> &samples,
        std::size_t rowLength,
        const std::array<NativeRasterEdge, 3u> *preparedEdges = nullptr) {
    static_assert(SampleCount <= 64u);
    if (vertexCount != 3u) {
        std::uint64_t mask = 0u;
        for (std::size_t sample = 0u; sample < samples.size(); ++sample) {
            if (NativeFixedPolygonCoversSample(
                        polygon, vertexCount, samples[sample])) {
                mask |= std::uint64_t{1u} << sample;
            }
        }
        return mask;
    }

    struct EdgeState {
        std::int64_t rowValue = 0;
        std::int64_t value = 0;
        std::int64_t stepX = 0;
        std::int64_t stepY = 0;
        bool includesZero = false;
    };
    std::array<EdgeState, 3u> edges{};
    std::array<NativeRasterEdge, 3u> fallbackEdges{};
    if (preparedEdges == nullptr) {
        if (!NativePrepareTriangleRasterEdges(polygon, &fallbackEdges)) {
            return 0u;
        }
        preparedEdges = &fallbackEdges;
    }
    for (std::size_t index = 0u; index < edges.size(); ++index) {
        const NativeRasterEdge &prepared = (*preparedEdges)[index];
        EdgeState &edge = edges[index];
        edge.rowValue = prepared.origin +
                prepared.coefficientX * samples[0u].x +
                prepared.coefficientY * samples[0u].y;
        edge.value = edge.rowValue;
        edge.stepX = prepared.coefficientX * 256;
        edge.stepY = prepared.coefficientY * 256;
        edge.includesZero = prepared.includesZero;
    }
    std::uint64_t mask = 0u;
    for (std::size_t sample = 0u; sample < samples.size(); ++sample) {
        const auto covered = [](const EdgeState &edge) {
            return edge.value > 0 ||
                    (edge.value == 0 && edge.includesZero);
        };
        if (covered(edges[0u]) &&
            covered(edges[1u]) && covered(edges[2u])) {
            mask |= std::uint64_t{1u} << sample;
        }
        if ((sample + 1u) % rowLength == 0u) {
            for (EdgeState &edge : edges) {
                edge.rowValue += edge.stepY;
                edge.value = edge.rowValue;
            }
        } else {
            for (EdgeState &edge : edges) edge.value += edge.stepX;
        }
    }
    return mask;
}

bool NativeD3DClipRasterCovers(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY, std::uint32_t shadowMapSize = 2048u) {
    std::array<NativeClipPoint, 12u> polygon{};
    const std::size_t vertexCount =
            NativeD3DClipPolygon(d3dVertices, &polygon, shadowMapSize);
    if (vertexCount < 3u) return false;

    std::array<NativeRasterPoint, 12u> rasterPolygon{};
    for (std::size_t index = 0u; index < vertexCount; ++index) {
        const float inverseW = 1.0f / polygon[index].w;
        const float windowX = std::fma(
                polygon[index].x * inverseW, shadowMapSize * 0.5f - 1.0f,
                shadowMapSize * 0.5f);
        const float windowY = std::fma(
                polygon[index].y * inverseW, shadowMapSize * 0.5f - 1.0f,
                shadowMapSize * 0.5f);
        rasterPolygon[index] = {
                NativeLlvmPipeRasterCoordinate(windowX, texelX),
                NativeLlvmPipeRasterCoordinate(windowY, texelY)};
    }
    return NativeFixedPolygonCoversSample(rasterPolygon, vertexCount);
}

bool NativeShadowRasterDistanceAccepted(
        const AlphaRasterFootprint *footprint, float distance,
        float minimumDistance, float maximumDistance) {
    return (footprint != nullptr && footprint->perspective) ||
            (distance > minimumDistance && distance < maximumDistance);
}

class NativePerspectiveProjector {
public:
    NativePerspectiveProjector(
            const TraceTriangle &triangle,
            const AlphaRasterFootprint &footprint)
            : useLocal_(triangle.hasNativeLocalTransform),
              shadowMapSize_(footprint.shadowMapSize),
              rows_(useLocal_
                            ? NativePerspectiveLocalShaderRows(
                                      footprint,
                                      triangle.nativeWorldTransform)
                            : NativePerspectiveShaderRows(footprint)) {}

    NativePerspectiveProjectedPoint Project(
            const Vec3 &worldPoint, const Vec3 &localPoint) const {
        const auto dp4 = [&](const NativeShaderRow &row) {
            return PositionTransform(row, worldPoint, localPoint);
        };
        return NativeLlvmPipeProjectedPoint(
                dp4(rows_[0u]), dp4(rows_[1u]),
                dp4(rows_[2u]), dp4(rows_[3u]), shadowMapSize_);
    }

    float Transform(
            const NativeShaderRow &row, const Vec3 &worldPoint,
            const Vec3 &localPoint) const {
        const Vec3 &point = useLocal_ ? localPoint : worldPoint;
        return NativeShaderDp4(
                point, {row.x, row.y, row.z}, row.w);
    }

    float PositionTransform(
            const NativeShaderRow &row, const Vec3 &worldPoint,
            const Vec3 &localPoint) const {
        const Vec3 &point = useLocal_ ? localPoint : worldPoint;
        return NativeShaderDp4(
                point, {row.x, row.y, row.z}, row.w);
    }

    const std::array<NativeShaderRow, 4u> &Rows() const { return rows_; }

private:
    bool useLocal_ = false;
    std::uint32_t shadowMapSize_ = 2048u;
    std::array<NativeShaderRow, 4u> rows_{};
};

bool GpuShadowBoundsMayIntersect(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize) {
    struct Range { float minimum, maximum; };
    const auto range = [&](const NativeShaderRow &row) {
        const Vec3 minimum{row.x < 0.0f ? bounds.maximum.x : bounds.minimum.x,
                row.y < 0.0f ? bounds.maximum.y : bounds.minimum.y,
                row.z < 0.0f ? bounds.maximum.z : bounds.minimum.z};
        const Vec3 maximum{row.x < 0.0f ? bounds.minimum.x : bounds.maximum.x,
                row.y < 0.0f ? bounds.minimum.y : bounds.maximum.y,
                row.z < 0.0f ? bounds.minimum.z : bounds.maximum.z};
        return Range{NativeShaderDp4(minimum, {row.x, row.y, row.z}, row.w),
                     NativeShaderDp4(maximum, {row.x, row.y, row.z}, row.w)};
    };
    if (!bounds.IsValid() || shadowMapSize < 4u) return true;
    const Range x = range(rows[0u]), y = range(rows[1u]);
    const Range z = range(rows[2u]), w = range(rows[3u]);
    const float fixup = 1.0f / (shadowMapSize - 2.0f);
    const Range clipX{x.minimum + w.minimum * fixup, x.maximum + w.maximum * fixup};
    const Range clipY{-y.maximum + w.minimum * fixup, -y.minimum + w.maximum * fixup};
    const Range clipZ{2.0f * z.minimum - w.maximum, 2.0f * z.maximum - w.minimum};
    const std::array<float, 6u> maximumDistance{{
            -clipX.minimum + w.maximum, clipX.maximum + w.maximum,
            -clipY.minimum + w.maximum, clipY.maximum + w.maximum,
            clipZ.maximum + w.maximum, -clipZ.minimum + w.maximum}};
    // Monotone float interval operations enclose every actual vertex shader
    // result, including Wine's clip fixup. Never reject non-finite bounds.
    return std::any_of(maximumDistance.begin(), maximumDistance.end(),
                   [](float value) { return !std::isfinite(value); }) ||
            std::none_of(maximumDistance.begin(), maximumDistance.end(),
                    [](float value) { return value < 0.0f; });
}

// Whether casters inside `bounds` may cover a texel of `rect` (inclusive
// x0, y0, x1, y1) in a shadow pass with these unfixed clip rows: the
// rectangle, two texels wider, as four clip-space half-planes. A box wholly
// outside one of them has no visible point (w > 0) inside the rectangle.
bool GpuShadowBoundsMayCoverRect(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize, const std::array<std::int32_t, 4u> &rect) {
    if (!bounds.IsValid() || shadowMapSize < 4u) return true;
    const double half = shadowMapSize * 0.5, scale = half - 1.0;
    const double fixup = 1.0 / (shadowMapSize - 2.0);
    constexpr double Margin = 2.0;
    const double left = (rect[0] - Margin - half) / scale, right = (rect[2] + 1.0 + Margin - half) / scale;
    const double bottom = (rect[1] - Margin - half) / scale, top = (rect[3] + 1.0 + Margin - half) / scale;
    using Row = std::array<double, 4u>;
    const auto row = [](const NativeShaderRow &r) { return Row{r.x, r.y, r.z, r.w}; };
    const auto combine = [](const Row &a, double sa, const Row &b, double sb) {
        return Row{a[0] * sa + b[0] * sb, a[1] * sa + b[1] * sb, a[2] * sa + b[2] * sb, a[3] * sa + b[3] * sb};
    };
    const Row w = row(rows[3u]);
    const Row clipX = combine(row(rows[0u]), 1.0, w, fixup);
    const Row clipY = combine(row(rows[1u]), -1.0, w, fixup);
    const std::array<Row, 4u> planes{{combine(clipX, 1.0, w, -left), combine(clipX, -1.0, w, right),
                                      combine(clipY, 1.0, w, -bottom), combine(clipY, -1.0, w, top)}};
    for (const Row &plane : planes) {
        const double maximum = plane[0] * (plane[0] < 0.0 ? bounds.minimum.x : bounds.maximum.x) +
                plane[1] * (plane[1] < 0.0 ? bounds.minimum.y : bounds.maximum.y) +
                plane[2] * (plane[2] < 0.0 ? bounds.minimum.z : bounds.maximum.z) + plane[3];
        if (std::isfinite(maximum) && maximum < 0.0) return false;
    }
    return true;
}

// Whether casters inside `bounds` may cover a queried tile: bit y * 64 + x
// of `tiles`, tiles of max(1, size / 64) texels. Every box corner in front
// of the light (w > 0) bounds the box's projection by its corners', two
// texels wider.
bool GpuShadowBoundsMayCoverTiles(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize, const std::array<std::uint32_t, 128u> &tiles) {
    if (!bounds.IsValid() || shadowMapSize < 4u) return true;
    const double half = shadowMapSize * 0.5, scale = half - 1.0;
    const double fixup = 1.0 / (shadowMapSize - 2.0);
    double minimumX = std::numeric_limits<double>::infinity(), maximumX = -minimumX;
    double minimumY = minimumX, maximumY = -minimumX;
    for (unsigned corner = 0u; corner < 8u; ++corner) {
        const double p[3] = {corner & 1u ? bounds.maximum.x : bounds.minimum.x,
                             corner & 2u ? bounds.maximum.y : bounds.minimum.y,
                             corner & 4u ? bounds.maximum.z : bounds.minimum.z};
        const auto dot = [&](const NativeShaderRow &r) { return r.x * p[0] + r.y * p[1] + r.z * p[2] + r.w; };
        const double w = dot(rows[3u]);
        if (!(w > 1.0e-6) || !std::isfinite(w)) return true;
        const double x = (dot(rows[0u]) + fixup * w) / w * scale + half;
        const double y = (-dot(rows[1u]) + fixup * w) / w * scale + half;
        if (!std::isfinite(x) || !std::isfinite(y)) return true;
        minimumX = std::min(minimumX, x);
        maximumX = std::max(maximumX, x);
        minimumY = std::min(minimumY, y);
        maximumY = std::max(maximumY, y);
    }
    constexpr double Margin = 2.0;
    const double last = shadowMapSize - 1.0;
    const double x0 = std::clamp(std::floor(minimumX - Margin), 0.0, last);
    const double x1 = std::clamp(std::floor(maximumX + Margin), 0.0, last);
    const double y0 = std::clamp(std::floor(minimumY - Margin), 0.0, last);
    const double y1 = std::clamp(std::floor(maximumY + Margin), 0.0, last);
    if (minimumX - Margin > last || maximumX + Margin < 0.0 || minimumY - Margin > last ||
        maximumY + Margin < 0.0) return false;
    const std::uint32_t tileSize = std::max(1u, shadowMapSize / 64u);
    const std::uint32_t tx0 = std::min(63u, std::uint32_t(x0) / tileSize);
    const std::uint32_t tx1 = std::min(63u, std::uint32_t(x1) / tileSize);
    const std::uint32_t ty0 = std::min(63u, std::uint32_t(y0) / tileSize);
    const std::uint32_t ty1 = std::min(63u, std::uint32_t(y1) / tileSize);
    const std::uint64_t columns = (tx1 >= 63u ? ~0ull : ((1ull << (tx1 + 1u)) - 1ull)) & ~((1ull << tx0) - 1ull);
    for (std::uint32_t ty = ty0; ty <= ty1; ++ty) {
        const std::uint64_t row = std::uint64_t(tiles[ty * 2u]) | (std::uint64_t(tiles[ty * 2u + 1u]) << 32u);
        if ((row & columns) != 0u) return true;
    }
    return false;
}

bool NativeLlvmPipePlaneCoefficients(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<float, 3u> &values,
        std::array<float, 3u> *plane) {
    const NativePerspectiveProjectedPoint &a = vertices[0u];
    const NativePerspectiveProjectedPoint &b = vertices[1u];
    const NativePerspectiveProjectedPoint &c = vertices[2u];
    const float dx01 = a.interpolationX - b.interpolationX;
    const float dy01 = a.interpolationY - b.interpolationY;
    const float dx20 = c.interpolationX - a.interpolationX;
    const float dy20 = c.interpolationY - a.interpolationY;
    const float area = dx01 * dy20 - dy01 * dx20;
    if (area == 0.0f || !std::isfinite(area)) return false;
    const float inverseArea = 1.0f / area;
    const float dx01InverseArea = dx01 * inverseArea;
    const float dy01InverseArea = dy01 * inverseArea;
    const float dx20InverseArea = dx20 * inverseArea;
    const float dy20InverseArea = dy20 * inverseArea;
    const float delta01 = values[0u] - values[1u];
    const float delta20 = values[2u] - values[0u];
    const float dx = delta01 * dy20InverseArea -
            delta20 * dy01InverseArea;
    const float dy = delta20 * dx01InverseArea -
            delta01 * dx20InverseArea;
    const float originX = a.interpolationX - 0.5f;
    const float originY = a.interpolationY - 0.5f;
    const float originTerm = dx * originX + dy * originY;
    *plane = {values[0u] - originTerm, dx, dy};
    return true;
}

float NativeLlvmPipeEvaluatePlane(
        const std::array<float, 3u> &plane, float sampleX, float sampleY) {
    const float xValue = std::fma(plane[1u], sampleX, plane[0u]);
    return std::fma(plane[2u], sampleY, xValue);
}

float NativeLlvmPipePerspectiveScalarAtTexel(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<float, 3u> &values,
        int texelX, int texelY) {
    std::array<float, 3u> inverseW{};
    std::array<float, 3u> valueOverW{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        inverseW[vertex] = vertices[vertex].inverseW;
        valueOverW[vertex] = values[vertex] * inverseW[vertex];
    }
    std::array<float, 3u> inverseWPlane{};
    std::array<float, 3u> valuePlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices, inverseW, &inverseWPlane) ||
        !NativeLlvmPipePlaneCoefficients(
                vertices, valueOverW, &valuePlane)) {
        return std::numeric_limits<float>::infinity();
    }
    const float sampleX = static_cast<float>(texelX);
    const float sampleY = static_cast<float>(texelY);
    const float interpolatedInverseW = NativeLlvmPipeEvaluatePlane(
            inverseWPlane, sampleX, sampleY);
    if (interpolatedInverseW == 0.0f ||
        !std::isfinite(interpolatedInverseW)) {
        return std::numeric_limits<float>::infinity();
    }
    const float perspectiveW = 1.0f / interpolatedInverseW;
    return NativeLlvmPipeEvaluatePlane(
                   valuePlane, sampleX, sampleY) *
            perspectiveW;
}

float NativeLlvmPipeClippedPerspectiveScalarAtSample(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int coverageTexelX, int coverageTexelY,
        int sampleTexelX, int sampleTexelY,
        std::uint32_t shadowMapSize = 2048u) {
    std::array<NativeClipPoint, 12u> polygon{};
    const std::size_t vertexCount =
            NativeD3DClipPolygon(d3dVertices, &polygon, shadowMapSize);
    for (std::size_t index = 1u; index + 1u < vertexCount; ++index) {
        // Wined3D selects GL's first-vertex convention to reproduce D3D9
        // flat shading. Mesa therefore emits each clipped fan with polygon[0]
        // first. Equivalent rotations produce observably different float
        // attribute planes at alpha-test boundaries.
        const std::array<NativeClipPoint, 3u> fan{{
                polygon[0u], polygon[index], polygon[index + 1u]}};
        std::array<NativeRasterPoint, 12u> raster{};
        std::array<NativePerspectiveProjectedPoint, 3u> projected{};
        std::array<float, 3u> values{};
        for (std::size_t vertex = 0u; vertex < fan.size(); ++vertex) {
            const float inverseW = 1.0f / fan[vertex].w;
            const float windowX = std::fma(
                    fan[vertex].x * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            const float windowY = std::fma(
                    fan[vertex].y * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            raster[vertex] = {
                    NativeLlvmPipeRasterCoordinate(
                            windowX, coverageTexelX),
                    NativeLlvmPipeRasterCoordinate(
                            windowY, coverageTexelY)};
            projected[vertex].inverseW = inverseW;
            projected[vertex].interpolationX = windowX;
            projected[vertex].interpolationY = windowY;
            values[vertex] = fan[vertex].value;
        }
        if (NativeFixedPolygonCoversSample(raster, fan.size())) {
            return NativeLlvmPipePerspectiveScalarAtTexel(
                    projected, values, sampleTexelX, sampleTexelY);
        }
    }
    return std::numeric_limits<float>::infinity();
}

[[maybe_unused]] float NativeLlvmPipeClippedPerspectiveScalarAtTexel(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY) {
    return NativeLlvmPipeClippedPerspectiveScalarAtSample(
            d3dVertices, texelX, texelY, texelX, texelY);
}

float NativeLlvmPipeClippedRasterDepthAtTexel(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY, std::uint32_t shadowMapSize = 2048u) {
    std::array<NativeClipPoint, 12u> polygon{};
    const std::size_t vertexCount = NativeD3DClipPolygon(
            d3dVertices, &polygon, shadowMapSize);
    for (std::size_t index = 1u; index + 1u < vertexCount; ++index) {
        const std::array<NativeClipPoint, 3u> fan{{
                polygon[0u], polygon[index], polygon[index + 1u]}};
        std::array<NativeRasterPoint, 12u> raster{};
        std::array<NativePerspectiveProjectedPoint, 3u> projected{};
        std::array<float, 3u> depth{};
        for (std::size_t vertex = 0u; vertex < fan.size(); ++vertex) {
            const float inverseW = 1.0f / fan[vertex].w;
            const float windowX = std::fma(
                    fan[vertex].x * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            const float windowY = std::fma(
                    fan[vertex].y * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            raster[vertex] = {
                    NativeLlvmPipeRasterCoordinate(windowX, texelX),
                    NativeLlvmPipeRasterCoordinate(windowY, texelY)};
            projected[vertex].interpolationX = windowX;
            projected[vertex].interpolationY = windowY;
            depth[vertex] = std::fma(
                    fan[vertex].z * inverseW, 0.5f, 0.5f);
        }
        if (!NativeFixedPolygonCoversSample(raster, fan.size())) continue;
        std::array<float, 3u> depthPlane{};
        if (!NativeLlvmPipePlaneCoefficients(
                    projected, depth, &depthPlane)) {
            return std::numeric_limits<float>::infinity();
        }
        return NativeLlvmPipeEvaluatePlane(
                depthPlane, static_cast<float>(texelX),
                static_cast<float>(texelY));
    }
    return std::numeric_limits<float>::infinity();
}

using NativeLlvmPipeVec3Planes =
        std::array<std::array<float, 3u>, 3u>;

bool NativeLlvmPipeRectanglePlaneVertices(
        const std::array<Vec2, 6u> &windowVertices,
        const std::array<Vec3, 6u> &firstValues,
        const std::array<Vec3, 6u> &secondValues,
        std::array<std::size_t, 3u> *planeVertices) {
    const auto winding = [&](std::size_t a, std::size_t b,
                             std::size_t c) {
        const float ex = windowVertices[a].x - windowVertices[c].x;
        const float ey = windowVertices[a].y - windowVertices[c].y;
        const float fx = windowVertices[b].x - windowVertices[c].x;
        const float fy = windowVertices[b].y - windowVertices[c].y;
        const float determinant = ex * fy - ey * fx;
        return determinant < 0.0f ? -1 : determinant > 0.0f ? 1 : 0;
    };
    const int firstWinding = winding(0u, 1u, 2u);
    const int secondWinding = winding(3u, 4u, 5u);
    if (firstWinding == 0 || firstWinding != secondWinding) return false;

    // lp_setup_draw_elements tests triangle pairs as rectangles. Its
    // rectangle path first presents both triangles counter-clockwise.
    std::array<std::size_t, 6u> vertices{{0u, 1u, 2u, 3u, 4u, 5u}};
    if (firstWinding > 0) {
        std::swap(vertices[1u], vertices[2u]);
        std::swap(vertices[4u], vertices[5u]);
    }
    const auto samePosition = [&](std::size_t left, std::size_t right) {
        return windowVertices[left].x == windowVertices[right].x &&
                windowVertices[left].y == windowVertices[right].y;
    };

    const std::size_t v0 = vertices[0u];
    const std::size_t v1 = vertices[1u];
    const std::size_t v2 = vertices[2u];
    const std::size_t v3 = vertices[3u];
    const std::size_t v4 = vertices[4u];
    const std::size_t v5 = vertices[5u];
    std::array<std::size_t, 4u> rectangle{};
    if (samePosition(v0, v3)) {
        if (samePosition(v2, v4)) {
            rectangle = {{v5, v0, v1, v2}};
        } else if (samePosition(v1, v5)) {
            rectangle = {{v4, v1, v2, v0}};
        } else {
            return false;
        }
    } else if (samePosition(v0, v5)) {
        if (samePosition(v2, v3)) {
            rectangle = {{v4, v0, v1, v2}};
        } else if (samePosition(v1, v4)) {
            rectangle = {{v3, v1, v2, v0}};
        } else {
            return false;
        }
    } else if (samePosition(v0, v4)) {
        if (samePosition(v2, v5)) {
            rectangle = {{v3, v0, v1, v2}};
        } else if (samePosition(v1, v3)) {
            rectangle = {{v5, v1, v2, v0}};
        } else {
            return false;
        }
    } else if (samePosition(v2, v3) && samePosition(v1, v4)) {
        rectangle = {{v5, v2, v0, v1}};
    } else if (samePosition(v2, v5) && samePosition(v1, v3)) {
        rectangle = {{v4, v2, v0, v1}};
    } else if (samePosition(v2, v4) && samePosition(v1, v5)) {
        rectangle = {{v3, v2, v0, v1}};
    } else {
        return false;
    }

    if (windowVertices[rectangle[0u]].y ==
        windowVertices[rectangle[1u]].y) {
        rectangle = {{rectangle[1u], rectangle[2u], rectangle[3u],
                      rectangle[0u]}};
    }
    if (windowVertices[rectangle[0u]].x !=
                    windowVertices[rectangle[1u]].x ||
        windowVertices[rectangle[2u]].x !=
                    windowVertices[rectangle[3u]].x ||
        windowVertices[rectangle[0u]].y !=
                    windowVertices[rectangle[3u]].y ||
        windowVertices[rectangle[1u]].y !=
                    windowVertices[rectangle[2u]].y) {
        return false;
    }

    const auto coplanar = [&](const std::array<Vec3, 6u> &values) {
        for (unsigned component = 0u; component < 3u; ++component) {
            const auto value = [&](std::size_t vertex) {
                if (component == 0u) return values[vertex].x;
                if (component == 1u) return values[vertex].y;
                return values[vertex].z;
            };
            if (value(rectangle[0u]) - value(rectangle[3u]) !=
                            value(rectangle[1u]) - value(rectangle[2u]) ||
                value(rectangle[0u]) - value(rectangle[1u]) !=
                            value(rectangle[3u]) - value(rectangle[2u])) {
                return false;
            }
        }
        return true;
    };
    if (!coplanar(firstValues) || !coplanar(secondValues)) return false;

    // do_rect_ccw ultimately calls lp_rect_cw(rv0, rv2, rv1). The choice is
    // mathematically equivalent to either source triangle, but its float a0
    // coefficient can differ by one ULP.
    *planeVertices = {{rectangle[0u], rectangle[2u], rectangle[1u]}};
    return true;
}

bool NativeLlvmPipeAffineVec3Planes(
        const std::array<Vec2, 3u> &windowVertices,
        const std::array<Vec3, 3u> &values,
        NativeLlvmPipeVec3Planes *planes) {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        vertices[vertex].interpolationX = windowVertices[vertex].x;
        vertices[vertex].interpolationY = windowVertices[vertex].y;
    }
    for (std::size_t component = 0u; component < planes->size(); ++component) {
        const auto componentValue = [&](std::size_t vertex) {
            if (component == 0u) return values[vertex].x;
            if (component == 1u) return values[vertex].y;
            return values[vertex].z;
        };
        if (!NativeLlvmPipePlaneCoefficients(
                    vertices,
                    {componentValue(0u), componentValue(1u),
                     componentValue(2u)},
                    &(*planes)[component])) {
            return false;
        }
    }
    return true;
}

bool NativeLlvmPipeRectangleAffineVec3Planes(
        const std::array<Vec2, 6u> &windowVertices,
        const std::array<Vec3, 6u> &firstValues,
        const std::array<Vec3, 6u> &secondValues,
        NativeLlvmPipeVec3Planes *firstPlanes,
        NativeLlvmPipeVec3Planes *secondPlanes) {
    std::array<std::size_t, 3u> planeVertices{};
    if (!NativeLlvmPipeRectanglePlaneVertices(
                windowVertices, firstValues, secondValues,
                &planeVertices)) {
        return false;
    }
    std::array<Vec2, 3u> selectedWindow{};
    std::array<Vec3, 3u> selectedFirst{};
    std::array<Vec3, 3u> selectedSecond{};
    for (std::size_t vertex = 0u; vertex < planeVertices.size(); ++vertex) {
        selectedWindow[vertex] = windowVertices[planeVertices[vertex]];
        selectedFirst[vertex] = firstValues[planeVertices[vertex]];
        selectedSecond[vertex] = secondValues[planeVertices[vertex]];
    }
    return NativeLlvmPipeAffineVec3Planes(
                   selectedWindow, selectedFirst, firstPlanes) &&
            NativeLlvmPipeAffineVec3Planes(
                    selectedWindow, selectedSecond, secondPlanes);
}

Vec3 NativeLlvmPipeEvaluateVec3Planes(
        const NativeLlvmPipeVec3Planes &planes,
        int texelX, int texelY) {
    const float sampleX = static_cast<float>(texelX);
    const float sampleY = static_cast<float>(texelY);
    return {
            NativeLlvmPipeEvaluatePlane(planes[0u], sampleX, sampleY),
            NativeLlvmPipeEvaluatePlane(planes[1u], sampleX, sampleY),
            NativeLlvmPipeEvaluatePlane(planes[2u], sampleX, sampleY)};
}

float NativeLlvmPipeD24PolygonOffset(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        float constantDepthBias, float slopeScaleDepthBias) {
    const NativePerspectiveProjectedPoint &a = vertices[0u];
    const NativePerspectiveProjectedPoint &b = vertices[1u];
    const NativePerspectiveProjectedPoint &c = vertices[2u];
    const float dx01 = a.interpolationX - b.interpolationX;
    const float dy01 = a.interpolationY - b.interpolationY;
    const float dz01 = a.depth - b.depth;
    const float dx20 = c.interpolationX - a.interpolationX;
    const float dy20 = c.interpolationY - a.interpolationY;
    const float dz20 = c.depth - a.depth;
    const float area = dx01 * dy20 - dy01 * dx20;
    if (area == 0.0f || !std::isfinite(area)) return constantDepthBias;

    // llvmpipe calculates polygon-offset gradients from the position cross
    // product, independently of its attribute-plane coefficients. Keeping
    // this operation order matters at adjacent D24 samples.
    const float inverseArea = 1.0f / area;
    const float dzdx = std::fabs(
            (dz20 * dy01 - dy20 * dz01) * inverseArea);
    const float dzdy = std::fabs(
            (dx20 * dz01 - dz20 * dx01) * inverseArea);
    const float slopeOffset =
            (dzdx > dzdy ? dzdx : dzdy) * slopeScaleDepthBias;

    // Wine scales D3D's normalized constant bias by 2^24 before calling
    // glPolygonOffset. For a fixed-point target llvmpipe adds half a unit,
    // then converts those units back with the exact D24 MRD.
    constexpr float WineDepthBiasScale = 16777216.0f;
    constexpr double D24Maximum = 16777215.0;
    const float polygonOffsetUnits =
            constantDepthBias * WineDepthBiasScale;
    const float adjustment = polygonOffsetUnits > 0.0f
            ? 0.5f
            : (polygonOffsetUnits < 0.0f ? -0.5f : 0.0f);
    const float unitOffset = static_cast<float>(
            static_cast<double>(polygonOffsetUnits + adjustment) /
            D24Maximum);
    return unitOffset + slopeOffset;
}

std::uint32_t NativeLlvmPipeD24Depth(float depth) {
    constexpr float D24Maximum = 16777215.0f;
    if (!(depth > 0.0f)) return 0u;
    if (depth >= 1.0f) return 0x00ffffffu;
    return static_cast<std::uint32_t>(
            std::nearbyint(depth * D24Maximum));
}

[[maybe_unused]] bool NativeLlvmPipePerspectiveUvAtTexel(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<Vec2, 3u> &vertexUv,
        int texelX, int texelY, Vec2 *uv) {
    const NativePerspectiveProjectedPoint &a = vertices[0u];
    const NativePerspectiveProjectedPoint &b = vertices[1u];
    const NativePerspectiveProjectedPoint &c = vertices[2u];

    const float sampleX = static_cast<float>(texelX);
    const float sampleY = static_cast<float>(texelY);
    std::array<float, 3u> inverseWPlane{};
    std::array<float, 3u> uPlane{};
    std::array<float, 3u> vPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices, {a.inverseW, b.inverseW, c.inverseW},
                &inverseWPlane) ||
        !NativeLlvmPipePlaneCoefficients(
                vertices,
                {vertexUv[0u].x * a.inverseW,
                 vertexUv[1u].x * b.inverseW,
                 vertexUv[2u].x * c.inverseW},
                &uPlane) ||
        !NativeLlvmPipePlaneCoefficients(
                vertices,
                {vertexUv[0u].y * a.inverseW,
                 vertexUv[1u].y * b.inverseW,
                 vertexUv[2u].y * c.inverseW},
                &vPlane)) {
        return false;
    }
    const float inverseW = NativeLlvmPipeEvaluatePlane(
            inverseWPlane, sampleX, sampleY);
    if (inverseW == 0.0f || !std::isfinite(inverseW)) return false;
    const float perspectiveW = 1.0f / inverseW;
    uv->x = NativeLlvmPipeEvaluatePlane(uPlane, sampleX, sampleY) *
            perspectiveW;
    uv->y = NativeLlvmPipeEvaluatePlane(vPlane, sampleX, sampleY) *
            perspectiveW;
    return true;
}

struct PreparedPerspectiveScalar {
    struct Fan {
        std::array<NativeRasterPoint, 3u> raster{};
        std::array<float, 3u> inverseWPlane{};
        std::array<float, 3u> valuePlane{};
        bool valid = false;
    };
    std::array<Fan, 10u> fans{};
    std::size_t count = 0u;
    bool coverage = true;
    bool perspective = true;

    static void PreparePlanes(
            Fan *fan,
            const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
            const std::array<float, 3u> &values, bool perspective) {
        std::array<float, 3u> inverseW{};
        std::array<float, 3u> valueOverW{};
        for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
            inverseW[vertex] = vertices[vertex].inverseW;
            valueOverW[vertex] = values[vertex] * inverseW[vertex];
        }
        fan->valid = (!perspective || NativeLlvmPipePlaneCoefficients(
                                vertices, inverseW, &fan->inverseWPlane)) &&
                NativeLlvmPipePlaneCoefficients(
                        vertices, perspective ? valueOverW : values,
                        &fan->valuePlane);
    }

    void PrepareOriginal(
            const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
            const std::array<float, 3u> &values, bool perspectiveValue) {
        count = 1u;
        coverage = false;
        perspective = perspectiveValue;
        PreparePlanes(&fans[0u], vertices, values, perspective);
    }

    void PrepareClipped(const std::array<NativeClipPoint, 3u> &clip,
                        std::uint32_t size, bool rasterDepth = false) {
        std::array<NativeClipPoint, 12u> polygon{};
        const std::size_t vertices = NativeD3DClipPolygon(clip, &polygon, size);
        count = 0u;
        coverage = true;
        perspective = !rasterDepth;
        for (std::size_t index = 1u; index + 1u < vertices; ++index) {
            const std::array<NativeClipPoint, 3u> fan{{
                    polygon[0u], polygon[index], polygon[index + 1u]}};
            Fan &destination = fans[count++];
            std::array<NativePerspectiveProjectedPoint, 3u> projected{};
            std::array<float, 3u> values{};
            for (std::size_t vertex = 0u; vertex < fan.size(); ++vertex) {
                const float inverseW = 1.0f / fan[vertex].w;
                const float windowX = std::fma(
                        fan[vertex].x * inverseW, size * 0.5f - 1.0f,
                        size * 0.5f);
                const float windowY = std::fma(
                        fan[vertex].y * inverseW, size * 0.5f - 1.0f,
                        size * 0.5f);
                destination.raster[vertex] = {
                        NativeLlvmPipeRasterCoordinate(windowX, 0),
                        NativeLlvmPipeRasterCoordinate(windowY, 0)};
                projected[vertex].inverseW = inverseW;
                projected[vertex].interpolationX = windowX;
                projected[vertex].interpolationY = windowY;
                values[vertex] = rasterDepth
                        ? std::fma(fan[vertex].z * inverseW, 0.5f, 0.5f)
                        : fan[vertex].value;
            }
            PreparePlanes(&destination, projected, values, perspective);
        }
    }

    float Sample(int coverageX, int coverageY, int sampleX, int sampleY) const {
        const NativeRasterPoint sample{
                static_cast<std::int64_t>(coverageX) * 256,
                static_cast<std::int64_t>(coverageY) * 256};
        for (std::size_t index = 0u; index < count; ++index) {
            const Fan &fan = fans[index];
            if (coverage) {
                const std::array<NativeRasterPoint, 12u> polygon{{
                        fan.raster[0u], fan.raster[1u], fan.raster[2u]}};
                if (!NativeFixedPolygonCoversSample(polygon, 3u, sample)) {
                    continue;
                }
            }
            if (!fan.valid) break;
            const float x = static_cast<float>(sampleX);
            const float y = static_cast<float>(sampleY);
            if (!perspective) {
                return NativeLlvmPipeEvaluatePlane(fan.valuePlane, x, y);
            }
            const float inverseW = NativeLlvmPipeEvaluatePlane(
                    fan.inverseWPlane, x, y);
            if (inverseW == 0.0f || !std::isfinite(inverseW)) break;
            const float perspectiveW = 1.0f / inverseW;
            return NativeLlvmPipeEvaluatePlane(fan.valuePlane, x, y) *
                    perspectiveW;
        }
        return std::numeric_limits<float>::infinity();
    }
};

struct PreparedPerspectiveTriangle {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    std::array<NativeClipPoint, 3u> clip{};
    std::array<NativeRasterPoint, 12u> raster{};
    std::size_t rasterCount = 0u;
    PreparedPerspectiveScalar u;
    PreparedPerspectiveScalar v;
    PreparedPerspectiveScalar depth;
    PreparedPerspectiveScalar color;
    bool uvReady = false;
    bool depthReady = false;
    bool colorReady = false;
    bool biasReady = false;
    float bias = 0.0f;

    void Prepare(const TraceTriangle &triangle,
                 const AlphaRasterFootprint &footprint) {
        uvReady = depthReady = colorReady = biasReady = false;
        const NativePerspectiveProjector projector(triangle, footprint);
        vertices[0u] = projector.Project(triangle.a, triangle.nativeLocalA);
        vertices[1u] = projector.Project(
                triangle.a + triangle.edge1,
                triangle.nativeLocalA + triangle.nativeLocalEdge1);
        vertices[2u] = projector.Project(
                triangle.a + triangle.edge2,
                triangle.nativeLocalA + triangle.nativeLocalEdge2);
        for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
            const auto &point = vertices[vertex];
            clip[vertex] = {point.clipX, point.clipY, point.clipZ, point.clipW};
        }
        std::array<NativeClipPoint, 12u> polygon{};
        rasterCount = NativeD3DClipPolygon(clip, &polygon, footprint.shadowMapSize);
        for (std::size_t index = 0u; index < rasterCount; ++index) {
            const float inverseW = 1.0f / polygon[index].w;
            const float size = static_cast<float>(footprint.shadowMapSize);
            const float windowX = std::fma(
                    polygon[index].x * inverseW, size * 0.5f - 1.0f,
                    size * 0.5f);
            const float windowY = std::fma(
                    polygon[index].y * inverseW, size * 0.5f - 1.0f,
                    size * 0.5f);
            raster[index] = {NativeLlvmPipeRasterCoordinate(windowX, 0),
                             NativeLlvmPipeRasterCoordinate(windowY, 0)};
        }
    }

    bool Covers(int x, int y) const {
        return NativeFixedPolygonCoversSample(
                raster, rasterCount,
                {static_cast<std::int64_t>(x) * 256,
                 static_cast<std::int64_t>(y) * 256});
    }
};

class PreparedPerspectiveTriangles {
public:
    PreparedPerspectiveTriangle *Get(
            const TraceTriangle &triangle, const AlphaRasterFootprint &footprint) {
        if (!entries_) entries_ = std::make_unique<Entry[]>(SlotCount);
        const auto projection = reinterpret_cast<std::uintptr_t>(
                footprint.perspectiveProjection);
        const auto source = reinterpret_cast<std::uintptr_t>(&triangle);
        const std::size_t slot = ((projection >> 4u) ^ (projection >> 17u) ^
                (source >> 4u) ^ (source >> 13u)) % SlotCount;
        Entry &entry = entries_[slot];
        if (entry.triangle != &triangle ||
            entry.projection != footprint.perspectiveProjection) {
            entry.prepared.Prepare(triangle, footprint);
            entry.triangle = &triangle;
            entry.projection = footprint.perspectiveProjection;
        }
        return &entry.prepared;
    }

private:
    // Per-worker, per-bake storage only. Collisions recompute the identical
    // setup, and the 64-worker cap bounds total retained storage to 64 MiB.
    static constexpr std::size_t SlotCount = 256u;
    struct Entry {
        const TraceTriangle *triangle = nullptr;
        const void *projection = nullptr;
        PreparedPerspectiveTriangle prepared;
    };
    static_assert(sizeof(Entry) * SlotCount <= 1024u * 1024u);
    std::unique_ptr<Entry[]> entries_;
};

PreparedPerspectiveTriangle *PreparedPerspectiveFor(
        const TraceTriangle &triangle, const AlphaRasterFootprint &footprint) {
    return footprint.preparedPerspective != nullptr
            ? footprint.preparedPerspective->Get(triangle, footprint) : nullptr;
}

bool PerspectiveTriangleUvAtTexel(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int texelX, int texelY, Vec2 *uv) {
    if (auto *prepared = PreparedPerspectiveFor(triangle, footprint)) {
        if (!prepared->uvReady) {
            auto clip = prepared->clip;
            clip[0u].value = triangle.uvA.x;
            clip[1u].value = triangle.uvB.x;
            clip[2u].value = triangle.uvC.x;
            prepared->u.PrepareClipped(clip, footprint.shadowMapSize);
            clip[0u].value = triangle.uvA.y;
            clip[1u].value = triangle.uvB.y;
            clip[2u].value = triangle.uvC.y;
            prepared->v.PrepareClipped(clip, footprint.shadowMapSize);
            prepared->uvReady = true;
        }
        uv->x = prepared->u.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, texelX, texelY);
        uv->y = prepared->v.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, texelX, texelY);
        return std::isfinite(uv->x) && std::isfinite(uv->y);
    }
    const NativePerspectiveProjector projector(triangle, footprint);
    const NativePerspectiveProjectedPoint a =
            projector.Project(triangle.a, triangle.nativeLocalA);
    const NativePerspectiveProjectedPoint b = projector.Project(
            triangle.a + triangle.edge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge1);
    const NativePerspectiveProjectedPoint c = projector.Project(
            triangle.a + triangle.edge2,
            triangle.nativeLocalA + triangle.nativeLocalEdge2);
    // Native runs D3D9 through 32-bit Wine/llvmpipe. Wine applies its half-pixel
    // position fixup in clip space, then llvmpipe constructs float attribute
    // planes relative to the framebuffer origin. Fragment evaluation uses
    // fused multiply-adds before the perspective divide. Recasting a world ray
    // or using mathematical barycentrics loses enough rounding to cross alpha
    // test boundaries.
    std::array<NativeClipPoint, 3u> clip{{
            {a.clipX, a.clipY, a.clipZ, a.clipW, triangle.uvA.x},
            {b.clipX, b.clipY, b.clipZ, b.clipW, triangle.uvB.x},
            {c.clipX, c.clipY, c.clipZ, c.clipW, triangle.uvC.x}}};
    uv->x = NativeLlvmPipeClippedPerspectiveScalarAtSample(
            clip,
            footprint.perspectiveTexelX,
            footprint.perspectiveTexelY,
            texelX, texelY, footprint.shadowMapSize);
    clip[0u].value = triangle.uvA.y;
    clip[1u].value = triangle.uvB.y;
    clip[2u].value = triangle.uvC.y;
    uv->y = NativeLlvmPipeClippedPerspectiveScalarAtSample(
            clip,
            footprint.perspectiveTexelX,
            footprint.perspectiveTexelY,
            texelX, texelY, footprint.shadowMapSize);
    return std::isfinite(uv->x) && std::isfinite(uv->y);
}

float NativePerspectiveRasterDepth(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint) {
    const float depthRange =
            footprint.perspectiveFarZ - footprint.perspectiveNearZ;
    if (!(depthRange > 0.0f)) {
        return std::numeric_limits<float>::infinity();
    }

    if (auto *prepared = PreparedPerspectiveFor(triangle, footprint)) {
        if (!prepared->depthReady) {
            if (NativeD3DTriangleRequiresClipping(
                        prepared->clip, footprint.shadowMapSize)) {
                prepared->depth.PrepareClipped(
                        prepared->clip, footprint.shadowMapSize, true);
            } else {
                const auto &vertices = prepared->vertices;
                prepared->depth.PrepareOriginal(vertices,
                        {vertices[0u].depth, vertices[1u].depth,
                         vertices[2u].depth}, false);
            }
            prepared->depthReady = true;
        }
        return prepared->depth.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, footprint.perspectiveTexelX,
                footprint.perspectiveTexelY);
    }

    // The native D3D9 dp4 instruction rounds each product separately, then
    // accumulates z, w, y, x. A hardware probe using these captured shadow
    // vertices reproduces that order bit-for-bit; ordinary C++ left-to-right
    // accumulation reverses close D24 winners after world-space cancellation.
    const NativePerspectiveProjector projector(triangle, footprint);
    const NativePerspectiveProjectedPoint a =
            projector.Project(triangle.a, triangle.nativeLocalA);
    const NativePerspectiveProjectedPoint b = projector.Project(
            triangle.a + triangle.edge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge1);
    const NativePerspectiveProjectedPoint c = projector.Project(
            triangle.a + triangle.edge2,
            triangle.nativeLocalA + triangle.nativeLocalEdge2);
    // Mesa clips the position before triangle setup. Clip-plane intersections
    // can move the D24 plane enough to change which overlapping caster owns
    // the R32F shadow texel, so the three original vertices are insufficient.
    const std::array<NativeClipPoint, 3u> clip{{
            {a.clipX, a.clipY, a.clipZ, a.clipW},
            {b.clipX, b.clipY, b.clipZ, b.clipW},
            {c.clipX, c.clipY, c.clipZ, c.clipW}}};
    if (NativeD3DTriangleRequiresClipping(clip, footprint.shadowMapSize)) {
        return NativeLlvmPipeClippedRasterDepthAtTexel(
                clip, footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, footprint.shadowMapSize);
    }
    const std::array<NativePerspectiveProjectedPoint, 3u> vertices{{a, b, c}};
    std::array<float, 3u> depthPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices, {a.depth, b.depth, c.depth}, &depthPlane)) {
        return std::numeric_limits<float>::infinity();
    }
    return NativeLlvmPipeEvaluatePlane(
            depthPlane,
            static_cast<float>(footprint.perspectiveTexelX),
            static_cast<float>(footprint.perspectiveTexelY));
}

float NativePerspectiveShadowColorDepthAtSample(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int sampleTexelX, int sampleTexelY) {
    const float depthRange =
            footprint.perspectiveFarZ - footprint.perspectiveNearZ;
    if (!(depthRange > 0.0f)) {
        return std::numeric_limits<float>::infinity();
    }

    auto *prepared = PreparedPerspectiveFor(triangle, footprint);
    if (prepared != nullptr && prepared->colorReady) {
        return prepared->color.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, sampleTexelX, sampleTexelY);
    }

    const NativePerspectiveProjector projector(triangle, footprint);
    const std::array<Vec3, 3u> world{{
            triangle.a,
            triangle.a + triangle.edge1,
            triangle.a + triangle.edge2}};
    const std::array<Vec3, 3u> local{{
            triangle.nativeLocalA,
            triangle.nativeLocalA + triangle.nativeLocalEdge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge2}};
    std::array<NativePerspectiveProjectedPoint, 3u> projected{};
    for (std::size_t vertex = 0u; vertex < projected.size(); ++vertex) {
        projected[vertex] = prepared != nullptr
                ? prepared->vertices[vertex]
                : projector.Project(world[vertex], local[vertex]);
    }

    // The R32F shadow color is not the D24 raster depth. The vertex shader
    // writes normalized view Z to an interpolant, which llvmpipe divides by W
    // through float attribute planes before the pixel shader adds its bias.
    const float inverseDepthRange = 1.0f / depthRange;
    const float depthTranslation =
            -footprint.perspectiveNearZ * inverseDepthRange;
    const NativeShaderRow &viewZ = projector.Rows()[3u];
    const float translatedW = viewZ.w * inverseDepthRange;
    const NativeShaderRow colorDepthRow{
            viewZ.x * inverseDepthRange,
            viewZ.y * inverseDepthRange,
            viewZ.z * inverseDepthRange,
            translatedW + depthTranslation};

    std::array<float, 3u> colorDepth{};
    for (std::size_t vertex = 0u; vertex < colorDepth.size(); ++vertex) {
        colorDepth[vertex] = projector.Transform(
                colorDepthRow, world[vertex], local[vertex]);
    }
    // The depth varying is clipped together with the homogeneous position.
    // Reusing the original triangle's attribute plane is not equivalent at
    // float precision when a caster crosses a clip plane.
    const std::array<NativeClipPoint, 3u> clip{{
            {projected[0u].clipX, projected[0u].clipY,
             projected[0u].clipZ, projected[0u].clipW, colorDepth[0u]},
            {projected[1u].clipX, projected[1u].clipY,
             projected[1u].clipZ, projected[1u].clipW, colorDepth[1u]},
            {projected[2u].clipX, projected[2u].clipY,
             projected[2u].clipZ, projected[2u].clipW, colorDepth[2u]}}};
    if (prepared != nullptr) {
        if (NativeD3DTriangleRequiresClipping(clip, footprint.shadowMapSize)) {
            prepared->color.PrepareClipped(clip, footprint.shadowMapSize);
        } else {
            prepared->color.PrepareOriginal(projected, colorDepth, true);
        }
        prepared->colorReady = true;
        return prepared->color.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, sampleTexelX, sampleTexelY);
    }
    if (NativeD3DTriangleRequiresClipping(clip, footprint.shadowMapSize)) {
        return NativeLlvmPipeClippedPerspectiveScalarAtSample(
                clip, footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, sampleTexelX, sampleTexelY,
                footprint.shadowMapSize);
    }
    return NativeLlvmPipePerspectiveScalarAtTexel(
            projected, colorDepth, sampleTexelX, sampleTexelY);
}

float NativePerspectiveShadowColorDepth(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint) {
    return NativePerspectiveShadowColorDepthAtSample(
            triangle, footprint, footprint.perspectiveTexelX,
            footprint.perspectiveTexelY);
}

float ShadowRasterDepthBias(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint) {
    if (footprint.perspective) {
        if (auto *prepared = PreparedPerspectiveFor(triangle, footprint)) {
            if (!prepared->biasReady) {
                auto unprepared = footprint;
                unprepared.preparedPerspective = nullptr;
                prepared->bias = ShadowRasterDepthBias(triangle, unprepared);
                prepared->biasReady = true;
            }
            return prepared->bias;
        }
        std::array<Vec3, 4u> polygon{{
                triangle.a, triangle.a + triangle.edge1,
                triangle.a + triangle.edge2}};
        std::array<Vec3, 4u> localPolygon{{
                triangle.nativeLocalA,
                triangle.nativeLocalA + triangle.nativeLocalEdge1,
                triangle.nativeLocalA + triangle.nativeLocalEdge2}};
        std::size_t vertexCount = 3u;
        std::array<Vec3, 4u> clipped{};
        std::array<Vec3, 4u> localClipped{};
        std::size_t clippedCount = 0u;
        Vec3 previous = polygon[vertexCount - 1u];
        Vec3 previousLocal = localPolygon[vertexCount - 1u];
        float previousZ = Dot(
                previous - footprint.perspectivePosition,
                footprint.perspectiveDov);
        bool previousInside = previousZ >= footprint.perspectiveNearZ;
        for (std::size_t index = 0u; index < vertexCount; ++index) {
            const Vec3 current = polygon[index];
            const Vec3 currentLocal = localPolygon[index];
            const float currentZ = Dot(
                    current - footprint.perspectivePosition,
                    footprint.perspectiveDov);
            const bool currentInside =
                    currentZ >= footprint.perspectiveNearZ;
            if (previousInside != currentInside) {
                const float interpolation =
                        (previousZ - footprint.perspectiveNearZ) /
                        (previousZ - currentZ);
                clipped[clippedCount] = previous +
                        (current - previous) * interpolation;
                localClipped[clippedCount] = previousLocal +
                        (currentLocal - previousLocal) * interpolation;
                ++clippedCount;
            }
            if (currentInside) {
                clipped[clippedCount] = current;
                localClipped[clippedCount] = currentLocal;
                ++clippedCount;
            }
            previous = current;
            previousLocal = currentLocal;
            previousZ = currentZ;
            previousInside = currentInside;
        }
        polygon = clipped;
        localPolygon = localClipped;
        vertexCount = clippedCount;
        if (vertexCount < 3u) return footprint.constantDepthBias;

        const NativePerspectiveProjector projector(triangle, footprint);
        const NativePerspectiveProjectedPoint a =
                projector.Project(polygon[0u], localPolygon[0u]);
        const NativePerspectiveProjectedPoint b =
                projector.Project(polygon[1u], localPolygon[1u]);
        const NativePerspectiveProjectedPoint c =
                projector.Project(polygon[2u], localPolygon[2u]);
        std::array<float, 3u> depthPlane{};
        if (!NativeLlvmPipePlaneCoefficients(
                    {{a, b, c}}, {a.depth, b.depth, c.depth},
                    &depthPlane)) {
            return footprint.constantDepthBias;
        }
        return NativeLlvmPipeD24PolygonOffset(
                {{a, b, c}}, footprint.constantDepthBias,
                footprint.slopeScaleDepthBias);
    }
    const float x1 = Dot(triangle.edge1, footprint.side) *
            footprint.pixelsPerWorldX;
    const float y1 = Dot(triangle.edge1, footprint.up) *
            footprint.pixelsPerWorldY;
    const float z1 = Dot(triangle.edge1, footprint.depth) *
            footprint.inverseDepthRange;
    const float x2 = Dot(triangle.edge2, footprint.side) *
            footprint.pixelsPerWorldX;
    const float y2 = Dot(triangle.edge2, footprint.up) *
            footprint.pixelsPerWorldY;
    const float z2 = Dot(triangle.edge2, footprint.depth) *
            footprint.inverseDepthRange;
    const float determinant = x1 * y2 - y1 * x2;
    if (std::fabs(determinant) < 1.0e-12f) {
        return footprint.constantDepthBias;
    }
    const float dzdx = (z1 * y2 - y1 * z2) / determinant;
    const float dzdy = (x1 * z2 - z1 * x2) / determinant;
    return footprint.constantDepthBias +
            footprint.slopeScaleDepthBias *
                    std::max(std::fabs(dzdx), std::fabs(dzdy));
}

struct PreparedOrthographicTriangle {
    Vec3 crossDirectionEdge2{};
    float determinant = 0.0f;
    float inverseDeterminant = 0.0f;
    std::array<NativeClipPoint, 3u> clipVertices{};
    std::array<NativeRasterPoint, 12u> rasterPolygon{};
    std::array<NativeRasterEdge, 3u> rasterEdges{};
    std::uint8_t rasterVertexCount = 0u;
    bool hasTriangleRasterEdges = false;
    std::uint16_t minimumTileX = 1u;
    std::uint16_t maximumTileX = 0u;
    std::uint16_t minimumTileY = 1u;
    std::uint16_t maximumTileY = 0u;
    float rasterDepthBias = 0.0f;
    float alphaMipLevel = 0.0f;
    std::uint32_t alphaSamplerIndex = InvalidIndex;
};

void NativePreparedOpaqueDistances4(
        const TraceTriangle &triangle,
        const PreparedOrthographicTriangle &prepared,
        const std::array<const Vec3 *, 4u> &origins,
        std::array<float, 4u> *distances) {
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
    const __m128 fromX = _mm_sub_ps(
            _mm_set_ps(
                    origins[3u]->x, origins[2u]->x,
                    origins[1u]->x, origins[0u]->x),
            _mm_set1_ps(triangle.a.x));
    const __m128 fromY = _mm_sub_ps(
            _mm_set_ps(
                    origins[3u]->y, origins[2u]->y,
                    origins[1u]->y, origins[0u]->y),
            _mm_set1_ps(triangle.a.y));
    const __m128 fromZ = _mm_sub_ps(
            _mm_set_ps(
                    origins[3u]->z, origins[2u]->z,
                    origins[1u]->z, origins[0u]->z),
            _mm_set1_ps(triangle.a.z));
    const __m128 qx = _mm_sub_ps(
            _mm_mul_ps(fromY, _mm_set1_ps(triangle.edge1.z)),
            _mm_mul_ps(fromZ, _mm_set1_ps(triangle.edge1.y)));
    const __m128 qy = _mm_sub_ps(
            _mm_mul_ps(fromZ, _mm_set1_ps(triangle.edge1.x)),
            _mm_mul_ps(fromX, _mm_set1_ps(triangle.edge1.z)));
    const __m128 qz = _mm_sub_ps(
            _mm_mul_ps(fromX, _mm_set1_ps(triangle.edge1.y)),
            _mm_mul_ps(fromY, _mm_set1_ps(triangle.edge1.x)));
    const __m128 xy = _mm_add_ps(
            _mm_mul_ps(qx, _mm_set1_ps(triangle.edge2.x)),
            _mm_mul_ps(qy, _mm_set1_ps(triangle.edge2.y)));
    const __m128 dot = _mm_add_ps(
            xy, _mm_mul_ps(qz, _mm_set1_ps(triangle.edge2.z)));
    const __m128 distance = _mm_add_ps(
            _mm_mul_ps(dot, _mm_set1_ps(prepared.inverseDeterminant)),
            _mm_set1_ps(triangle.shadowDepthOffset));
    _mm_storeu_ps(distances->data(), distance);
#else
    for (std::size_t index = 0u; index < distances->size(); ++index) {
        const Vec3 fromA = *origins[index] - triangle.a;
        const Vec3 q = Cross(fromA, triangle.edge1);
        (*distances)[index] =
                Dot(triangle.edge2, q) * prepared.inverseDeterminant +
                triangle.shadowDepthOffset;
    }
#endif
}

struct PreparedOrthographicProjection {
    static constexpr std::uint32_t TileSize = 4u;
    std::uint32_t tileCount = 2048u / TileSize;
    static constexpr std::size_t TileSampleCount = TileSize * TileSize;
    std::array<NativeShaderRow, 3u> textureRows{};
    AlphaRasterFootprint footprint{};
    std::vector<PreparedOrthographicTriangle> triangles;
    std::vector<PreparedAlphaSampler> alphaSamplers;
    std::vector<std::uint32_t> tileOffsets;
    std::vector<std::uint32_t> tileTriangles;
    mutable std::unique_ptr<std::uint64_t[]> shadowTexelCache;
    mutable std::unique_ptr<std::atomic<std::uint8_t>[]> shadowTileStates;
};

class TriangleBvh {
public:
    // Without nodes (buildNodes false) the BVH only holds the triangles:
    // the GPU bake rasterizes them and never traces rays.
    explicit TriangleBvh(std::vector<TraceTriangle> triangles,
                         bool castersPreFiltered = false, bool buildNodes = true)
            : triangles_(std::move(triangles)),
              castersPreFiltered_(castersPreFiltered) {
        for (const TraceTriangle &triangle : triangles_) {
            maximumShadowDepthOffset_ = std::max(
                    maximumShadowDepthOffset_, triangle.shadowDepthOffset);
        }
        if (!buildNodes) return;
        indices_.resize(triangles_.size());
        std::iota(indices_.begin(), indices_.end(), 0u);
        nodes_.reserve(triangles_.empty() ? 0u : triangles_.size() * 2u);
        if (!triangles_.empty()) root_ = Build(0u, indices_.size());
    }

    const std::vector<TraceTriangle> &Triangles() const { return triangles_; }

    PreparedOrthographicProjection PrepareOrthographicProjection(
            const Vec3 &direction, const AlphaRasterFootprint &footprint,
            bool applyShadowDepthOffset) const {
        PreparedOrthographicProjection prepared;
        prepared.tileCount = footprint.shadowMapSize /
                PreparedOrthographicProjection::TileSize;
        prepared.triangles.resize(triangles_.size());
        for (std::size_t triangleIndex = 0u;
             triangleIndex < triangles_.size(); ++triangleIndex) {
            const TraceTriangle &triangle = triangles_[triangleIndex];
            PreparedOrthographicTriangle &destination =
                    prepared.triangles[triangleIndex];
            destination.crossDirectionEdge2 =
                    Cross(direction, triangle.edge2);
            destination.determinant = Dot(
                    triangle.edge1, destination.crossDirectionEdge2);
            if (triangle.doubleSided
                        ? std::fabs(destination.determinant) < 1.0e-9f
                        : destination.determinant <= 1.0e-9f) {
                continue;
            }
            destination.inverseDeterminant =
                    1.0f / destination.determinant;
            destination.rasterDepthBias =
                    ShadowRasterDepthBias(triangle, footprint);

            NativeShaderRow orthographicX{
                    footprint.orthographicViewX[0u],
                    footprint.orthographicViewX[1u],
                    footprint.orthographicViewX[2u],
                    footprint.orthographicViewX[3u]};
            NativeShaderRow orthographicY{
                    footprint.orthographicViewY[0u],
                    footprint.orthographicViewY[1u],
                    footprint.orthographicViewY[2u],
                    footprint.orthographicViewY[3u]};
            NativeShaderRow orthographicZ{
                    footprint.orthographicViewZ[0u],
                    footprint.orthographicViewZ[1u],
                    footprint.orthographicViewZ[2u],
                    footprint.orthographicViewZ[3u]};
            const NativeShaderRow orthographicViewY = orthographicY;
            if (triangle.hasNativeLocalTransform) {
                orthographicX = NativeFloatComposeShaderRow(
                        triangle.nativeWorldTransform, orthographicX);
                if (!footprint.orthographicExtendedVertical) {
                    orthographicY = NativeFloatComposeShaderRow(
                            triangle.nativeWorldTransform, orthographicY);
                }
                orthographicZ = NativeFloatComposeShaderRow(
                        triangle.nativeWorldTransform, orthographicZ);
            }
            const auto scaleRow = [](NativeShaderRow row, float scale) {
                return NativeShaderRow{
                        row.x * scale, row.y * scale,
                        row.z * scale, row.w * scale};
            };
            orthographicX = scaleRow(
                    orthographicX, footprint.orthographicScaleX);
            if (footprint.orthographicExtendedVertical) {
                const Vec3 row{
                        orthographicViewY.x, orthographicViewY.y,
                        orthographicViewY.z};
                const auto projected = [&](const Vec3 &basis,
                                           float translation,
                                           bool includeOffset) {
                    long double value =
                            static_cast<long double>(basis.x) * row.x;
                    value += static_cast<long double>(basis.y) * row.y;
                    value += static_cast<long double>(basis.z) * row.z;
                    value += translation;
                    value *= footprint.orthographicVerticalScaleY;
                    if (includeOffset) {
                        value += footprint.orthographicVerticalOffsetY;
                    }
                    return static_cast<float>(value);
                };
                if (triangle.hasNativeLocalTransform) {
                    orthographicY = {
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .basisX),
                                      0.0f, false),
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .basisY),
                                      0.0f, false),
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .basisZ),
                                      0.0f, false),
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .translation),
                                      orthographicViewY.w, true)};
                } else {
                    orthographicY = {
                            projected({1.0f, 0.0f, 0.0f}, 0.0f, false),
                            projected({0.0f, 1.0f, 0.0f}, 0.0f, false),
                            projected({0.0f, 0.0f, 1.0f}, 0.0f, false),
                            projected({}, orthographicViewY.w, true)};
                }
            } else {
                orthographicY = scaleRow(
                        orthographicY, footprint.orthographicScaleY);
            }
            orthographicZ = scaleRow(
                    orthographicZ, footprint.orthographicScaleZ);
            orthographicZ.w += footprint.orthographicTranslateZ;
            if (applyShadowDepthOffset) {
                orthographicZ.w += triangle.shadowDepthOffset *
                        footprint.orthographicScaleZ;
            }
            const std::array<Vec3, 3u> rasterVertices{{
                    triangle.a,
                    triangle.a + triangle.edge1,
                    triangle.a + triangle.edge2}};
            const std::array<Vec3, 3u> localRasterVertices{{
                    triangle.nativeLocalA,
                    triangle.nativeLocalA + triangle.nativeLocalEdge1,
                    triangle.nativeLocalA + triangle.nativeLocalEdge2}};
            for (std::size_t vertex = 0u; vertex < 3u; ++vertex) {
                const Vec3 &shaderPoint = triangle.hasNativeLocalTransform
                        ? localRasterVertices[vertex]
                        : rasterVertices[vertex];
                const auto dp4 = [&](const NativeShaderRow &row) {
                    return NativeShaderDp4(
                            shaderPoint, {row.x, row.y, row.z}, row.w);
                };
                destination.clipVertices[vertex] = {
                        dp4(orthographicX), dp4(orthographicY),
                        dp4(orthographicZ), 1.0f};
            }
            std::array<NativeClipPoint, 12u> clippedPolygon{};
            const std::size_t clippedVertexCount = NativeD3DClipPolygon(
                    destination.clipVertices, &clippedPolygon, footprint.shadowMapSize);
            destination.rasterVertexCount = static_cast<std::uint8_t>(
                    clippedVertexCount);
            for (std::size_t vertex = 0u;
                 vertex < clippedVertexCount; ++vertex) {
                const float inverseW = 1.0f / clippedPolygon[vertex].w;
                const float windowX = std::fma(
                        clippedPolygon[vertex].x * inverseW,
                        footprint.shadowMapSize * 0.5f - 1.0f,
                        footprint.shadowMapSize * 0.5f);
                const float windowY = std::fma(
                        clippedPolygon[vertex].y * inverseW,
                        footprint.shadowMapSize * 0.5f - 1.0f,
                        footprint.shadowMapSize * 0.5f);
                destination.rasterPolygon[vertex] = {
                        NativeLlvmPipeRasterCoordinate(windowX, 0),
                        NativeLlvmPipeRasterCoordinate(windowY, 0)};
            }
            if (clippedVertexCount == 3u) {
                destination.hasTriangleRasterEdges =
                        NativePrepareTriangleRasterEdges(
                                destination.rasterPolygon,
                                &destination.rasterEdges);
                if (!destination.hasTriangleRasterEdges) {
                    destination.rasterVertexCount = 0u;
                    continue;
                }
            }
            if (clippedVertexCount >= 3u) {
                std::int64_t minimumX =
                        destination.rasterPolygon[0u].x;
                std::int64_t maximumX = minimumX;
                std::int64_t minimumY =
                        destination.rasterPolygon[0u].y;
                std::int64_t maximumY = minimumY;
                for (std::size_t vertex = 1u;
                     vertex < clippedVertexCount; ++vertex) {
                    minimumX = std::min(
                            minimumX, destination.rasterPolygon[vertex].x);
                    maximumX = std::max(
                            maximumX, destination.rasterPolygon[vertex].x);
                    minimumY = std::min(
                            minimumY, destination.rasterPolygon[vertex].y);
                    maximumY = std::max(
                            maximumY, destination.rasterPolygon[vertex].y);
                }
                const auto floorDiv256 = [](std::int64_t value) {
                    return value >= 0 ? value / 256
                            : -((-value + 255) / 256);
                };
                const auto ceilDiv256 = [](std::int64_t value) {
                    return value >= 0 ? (value + 255) / 256
                            : -((-value) / 256);
                };
                const auto tileCoordinate = [&](std::int64_t pixel) {
                    return static_cast<std::uint16_t>(std::clamp<std::int64_t>(
                            pixel / static_cast<std::int64_t>(
                                            PreparedOrthographicProjection::
                                                    TileSize),
                            0,
                            prepared.tileCount - 1u));
                };
                const std::int64_t minimumPixelX = ceilDiv256(minimumX);
                const std::int64_t maximumPixelX = floorDiv256(maximumX);
                const std::int64_t minimumPixelY = ceilDiv256(minimumY);
                const std::int64_t maximumPixelY = floorDiv256(maximumY);
                if (minimumPixelX <= maximumPixelX &&
                    minimumPixelY <= maximumPixelY) {
                    destination.minimumTileX = tileCoordinate(minimumPixelX);
                    destination.maximumTileX = tileCoordinate(maximumPixelX);
                    destination.minimumTileY = tileCoordinate(minimumPixelY);
                    destination.maximumTileY = tileCoordinate(maximumPixelY);
                }
            }
            if (triangle.alphaTexture != nullptr &&
                triangle.alphaCompare != 6u) {
                const auto powerOfTwo = [](std::uint32_t value) {
                    return value != 0u && (value & (value - 1u)) == 0u;
                };
                const bool alphaPowerOfTwoWrap =
                        triangle.alphaAddress[0u] == 0u &&
                        triangle.alphaAddress[1u] == 0u &&
                        powerOfTwo(triangle.alphaTexture->width) &&
                        powerOfTwo(triangle.alphaTexture->height) &&
                        std::all_of(
                                triangle.alphaTexture->mipLevels.begin(),
                                triangle.alphaTexture->mipLevels.end(),
                                [&](const auto &level) {
                                    return powerOfTwo(level.width) &&
                                            powerOfTwo(level.height);
                                });
                const float x1 = Dot(triangle.edge1, footprint.side) *
                        footprint.pixelsPerWorldX;
                const float y1 = Dot(triangle.edge1, footprint.up) *
                        footprint.pixelsPerWorldY;
                const float x2 = Dot(triangle.edge2, footprint.side) *
                        footprint.pixelsPerWorldX;
                const float y2 = Dot(triangle.edge2, footprint.up) *
                        footprint.pixelsPerWorldY;
                const float screenDeterminant = x1 * y2 - y1 * x2;
                if (std::fabs(screenDeterminant) > 1.0e-12f) {
                    const float inverseScreen = 1.0f / screenDeterminant;
                    const float duDx =
                            (triangle.uvEdge1.x * y2 -
                             y1 * triangle.uvEdge2.x) * inverseScreen;
                    const float dvDx =
                            (triangle.uvEdge1.y * y2 -
                             y1 * triangle.uvEdge2.y) * inverseScreen;
                    const float duDy =
                            (x1 * triangle.uvEdge2.x -
                             triangle.uvEdge1.x * x2) * inverseScreen;
                    const float dvDy =
                            (x1 * triangle.uvEdge2.y -
                             triangle.uvEdge1.y * x2) * inverseScreen;
                    const float textureWidth = static_cast<float>(
                            triangle.alphaTexture->width);
                    const float textureHeight = static_cast<float>(
                            triangle.alphaTexture->height);
                    const float rhoX = std::sqrt(
                            duDx * duDx * textureWidth * textureWidth +
                            dvDx * dvDx * textureHeight * textureHeight);
                    const float rhoY = std::sqrt(
                            duDy * duDy * textureWidth * textureWidth +
                            dvDy * dvDy * textureHeight * textureHeight);
                    destination.alphaMipLevel = NativeHardwareMipLevel(
                            std::max(rhoX, rhoY),
                            std::numeric_limits<float>::max());
                }
                const std::uint32_t maximumLevel =
                        triangle.alphaTexture->mipLevels.empty()
                        ? 0u
                        : static_cast<std::uint32_t>(
                                  triangle.alphaTexture->mipLevels.size() -
                                  1u);
                const float lod = std::clamp(
                        destination.alphaMipLevel +
                                triangle.alphaMipLodBias,
                        0.0f, static_cast<float>(maximumLevel));
                const std::uint32_t alphaLowerLevel =
                        static_cast<std::uint32_t>(std::floor(lod));
                const std::uint32_t alphaUpperLevel = std::min(
                        alphaLowerLevel + 1u, maximumLevel);
                const std::uint8_t alphaMipWeight =
                        static_cast<std::uint8_t>(std::min(
                                255u, static_cast<std::uint32_t>(
                                              (lod - static_cast<float>(
                                                             alphaLowerLevel)) *
                                              256.0f)));
                PreparedAlphaSampler sampler;
                sampler.mipWeight = alphaMipWeight;
                sampler.powerOfTwoWrap = alphaPowerOfTwoWrap;
                sampler.sourceValid =
                        triangle.alphaTexture->width != 0u &&
                        triangle.alphaTexture->height != 0u &&
                        triangle.alphaTexture->rgbaPixels.size() ==
                                static_cast<std::size_t>(
                                        triangle.alphaTexture->width) *
                                        triangle.alphaTexture->height * 4u;
                const auto prepareLevel = [&](std::uint32_t level) {
                    PreparedAlphaLevel result;
                    const bool useMip =
                            level < triangle.alphaTexture->mipLevels.size();
                    result.width = useMip
                            ? triangle.alphaTexture->mipLevels[level].width
                            : triangle.alphaTexture->width;
                    result.height = useMip
                            ? triangle.alphaTexture->mipLevels[level].height
                            : triangle.alphaTexture->height;
                    const auto &pixels = useMip
                            ? triangle.alphaTexture->mipLevels[level]
                                      .rgbaPixels
                            : triangle.alphaTexture->rgbaPixels;
                    if (result.width != 0u && result.height != 0u &&
                        pixels.size() == static_cast<std::size_t>(
                                                 result.width) *
                                        result.height * 4u) {
                        result.pixels = pixels.data();
                    }
                    return result;
                };
                sampler.levels = {{prepareLevel(alphaLowerLevel),
                                   prepareLevel(alphaUpperLevel)}};
                destination.alphaSamplerIndex =
                        static_cast<std::uint32_t>(
                                prepared.alphaSamplers.size());
                prepared.alphaSamplers.push_back(sampler);
            }
        }
        const std::size_t tileTotal =
                prepared.tileCount *
                prepared.tileCount;
        std::vector<std::uint32_t> tileCounts(tileTotal, 0u);
        for (const PreparedOrthographicTriangle &triangle :
             prepared.triangles) {
            if (triangle.minimumTileX > triangle.maximumTileX ||
                triangle.minimumTileY > triangle.maximumTileY) {
                continue;
            }
            for (std::uint32_t tileY = triangle.minimumTileY;
                 tileY <= triangle.maximumTileY; ++tileY) {
                std::uint32_t minimumTileX = triangle.minimumTileX;
                std::uint32_t maximumTileX = triangle.maximumTileX;
                if (triangle.hasTriangleRasterEdges &&
                    !NativeTriangleRasterTileSpan(
                            triangle.rasterEdges, tileY,
                            PreparedOrthographicProjection::TileSize,
                            &minimumTileX, &maximumTileX)) {
                    continue;
                }
                for (std::uint32_t tileX = minimumTileX;
                     tileX <= maximumTileX; ++tileX) {
                    ++tileCounts[tileY *
                            prepared.tileCount +
                            tileX];
                }
            }
        }
        prepared.tileOffsets.resize(tileTotal + 1u, 0u);
        for (std::size_t tile = 0u; tile < tileTotal; ++tile) {
            prepared.tileOffsets[tile + 1u] =
                    prepared.tileOffsets[tile] + tileCounts[tile];
        }
        prepared.tileTriangles.resize(prepared.tileOffsets.back());
        std::vector<std::uint32_t> tileCursors = prepared.tileOffsets;
        for (std::uint32_t triangleIndex = 0u;
             triangleIndex < prepared.triangles.size(); ++triangleIndex) {
            const PreparedOrthographicTriangle &triangle =
                    prepared.triangles[triangleIndex];
            if (triangle.minimumTileX > triangle.maximumTileX ||
                triangle.minimumTileY > triangle.maximumTileY) {
                continue;
            }
            for (std::uint32_t tileY = triangle.minimumTileY;
                 tileY <= triangle.maximumTileY; ++tileY) {
                std::uint32_t minimumTileX = triangle.minimumTileX;
                std::uint32_t maximumTileX = triangle.maximumTileX;
                if (triangle.hasTriangleRasterEdges &&
                    !NativeTriangleRasterTileSpan(
                            triangle.rasterEdges, tileY,
                            PreparedOrthographicProjection::TileSize,
                            &minimumTileX, &maximumTileX)) {
                    continue;
                }
                for (std::uint32_t tileX = minimumTileX;
                     tileX <= maximumTileX; ++tileX) {
                    const std::size_t tile = tileY *
                            prepared.tileCount + tileX;
                    prepared.tileTriangles[tileCursors[tile]++] =
                            triangleIndex;
                }
            }
        }
        const std::size_t ShadowTexelCount =
                static_cast<std::size_t>(footprint.shadowMapSize) * footprint.shadowMapSize;
        prepared.shadowTexelCache =
                std::make_unique<std::uint64_t[]>(ShadowTexelCount);
        const std::size_t ShadowTileCount =
                prepared.tileCount *
                prepared.tileCount;
        prepared.shadowTileStates =
                std::make_unique<std::atomic<std::uint8_t>[]>(
                        ShadowTileCount);
        for (std::size_t tile = 0u; tile < ShadowTileCount; ++tile) {
            prepared.shadowTileStates[tile].store(
                    0u, std::memory_order_relaxed);
        }
        return prepared;
    }

    bool Occluded(const Vec3 &origin, const Vec3 &direction,
                  float minimumDistance, float maximumDistance,
                  std::uint32_t ignoredTriangle,
                  std::uint32_t *hitTriangle = nullptr) const {
        if (root_ == InvalidIndex) return false;
        std::array<std::uint32_t, 128u> stack{};
        std::size_t stackSize = 0u;
        stack[stackSize++] = root_;
        while (stackSize != 0u) {
            const BvhNode &node = nodes_[stack[--stackSize]];
            if (!IntersectBounds(
                        node.bounds, origin, direction,
                        minimumDistance, maximumDistance)) {
                continue;
            }
            if (node.count != 0u) {
                for (std::uint32_t offset = 0u; offset < node.count; ++offset) {
                    const std::uint32_t triangleIndex =
                            indices_[node.first + offset];
                    if (triangleIndex == ignoredTriangle) continue;
                    if (IntersectTriangle(
                                triangles_[triangleIndex], origin, direction,
                                minimumDistance, maximumDistance, nullptr)) {
                        if (hitTriangle != nullptr) *hitTriangle = triangleIndex;
                        return true;
                    }
                }
                continue;
            }
            if (node.left != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.left;
            }
            if (node.right != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.right;
            }
        }
        return false;
    }

    bool NearestIntersection(
            const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            float *hitDistance, std::uint32_t *hitTriangle,
            bool includeRootVpackerCell = true,
            bool vpackerOnly = false,
            const AlphaRasterFootprint *alphaFootprint = nullptr,
            std::uint32_t ignoredInstance = InvalidIndex,
            const sandbox::PhysicsSandboxRenderScene *mipScene = nullptr,
            const std::vector<std::uint32_t> *activeMipLevels = nullptr,
            bool applyShadowDepthOffset = false,
            const PreparedOrthographicProjection *prepared = nullptr) const {
        if (root_ == InvalidIndex) return false;
        float nearest = maximumDistance;
        float nearestRasterDepth = std::numeric_limits<float>::infinity();
        std::uint32_t nearestRasterDepthD24 = 0x00ffffffu;
        std::uint32_t nearestTriangle = InvalidIndex;
        std::array<std::uint32_t, 128u> stack{};
        std::size_t stackSize = 0u;
        stack[stackSize++] = root_;
        Vec3 traversalExpansion{};
        if (alphaFootprint != nullptr) {
            const float pixelWorld = 2.0f * std::max(
                    1.0f / std::max(
                            alphaFootprint->pixelsPerWorldX, 1.0e-6f),
                    1.0f / std::max(
                            alphaFootprint->pixelsPerWorldY, 1.0e-6f));
            traversalExpansion = {pixelWorld, pixelWorld, pixelWorld};
        }
        const float traversalMinimumDistance =
                minimumDistance - (applyShadowDepthOffset
                        ? maximumShadowDepthOffset_ : 0.0f);
        const auto testTriangle = [&](std::uint32_t triangleIndex) {
            if (!castersPreFiltered_) {
                if (!includeRootVpackerCell &&
                    triangles_[triangleIndex].rootVpackerCell) {
                    return;
                }
                if (vpackerOnly
                            ? !triangles_[triangleIndex].vpackerCaster
                            : !triangles_[triangleIndex].staticVisionCaster) {
                    return;
                }
            }
            if (ignoredInstance != InvalidIndex &&
                triangles_[triangleIndex].instanceIndex == ignoredInstance) {
                return;
            }
            // Static VPacker/root filtering does not preselect a perspective
            // light's MIP level. That choice belongs to each projection.
            if (mipScene != nullptr &&
                activeMipLevels != nullptr &&
                triangles_[triangleIndex].instanceIndex <
                        mipScene->instances.size()) {
                const auto &instance = mipScene->instances[
                        triangles_[triangleIndex].instanceIndex];
                for (const auto &binding : instance.mipBindings) {
                    if (binding.selectorIndex >= activeMipLevels->size() ||
                        (*activeMipLevels)[binding.selectorIndex] !=
                                binding.level) {
                        return;
                    }
                }
            }
            float distance = maximumDistance;
            const PreparedOrthographicTriangle *preparedTriangle =
                    prepared != nullptr &&
                            triangleIndex < prepared->triangles.size()
                    ? &prepared->triangles[triangleIndex] : nullptr;
            const bool intersects = IntersectTriangle(
                    triangles_[triangleIndex], origin, direction,
                    minimumDistance,
                    alphaFootprint != nullptr ? maximumDistance : nearest,
                    &distance, alphaFootprint,
                    applyShadowDepthOffset, preparedTriangle);
            if (!intersects) return;
            const float rasterBias = alphaFootprint != nullptr
                    ? preparedTriangle != nullptr
                            ? preparedTriangle->rasterDepthBias
                            : ShadowRasterDepthBias(
                                      triangles_[triangleIndex],
                                      *alphaFootprint)
                    : 0.0f;
            float rasterDepth = distance;
            if (alphaFootprint != nullptr) {
                if (alphaFootprint->perspective) {
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_ANALYTIC_SPOT_DEPTH") !=
                        nullptr) {
                        const float casterZ = distance * Dot(
                                direction,
                                alphaFootprint->perspectiveDov);
                        const float depthRange =
                                alphaFootprint->perspectiveFarZ -
                                alphaFootprint->perspectiveNearZ;
                        rasterDepth = alphaFootprint->perspectiveFarZ *
                                        (casterZ -
                                         alphaFootprint->perspectiveNearZ) /
                                        (depthRange * casterZ) +
                                rasterBias;
                    } else {
                        rasterDepth = NativePerspectiveRasterDepth(
                                              triangles_[triangleIndex],
                                              *alphaFootprint) +
                                rasterBias;
                    }
                } else {
                    rasterDepth = distance *
                                    alphaFootprint->inverseDepthRange +
                            rasterBias;
                }
            }
            const TraceTriangle *nearestCandidate =
                    nearestTriangle != InvalidIndex
                    ? &triangles_[nearestTriangle] : nullptr;
            const bool precedesOnEqualDepth =
                    nearestCandidate != nullptr &&
                    (alphaFootprint != nullptr &&
                             alphaFootprint->perspective
                     ? NativeShadowSubmissionPrecedes(
                               triangles_[triangleIndex],
                               *nearestCandidate, *alphaFootprint)
                     : triangles_[triangleIndex].instanceIndex >
                                       nearestCandidate->instanceIndex ||
                               (triangles_[triangleIndex].instanceIndex ==
                                        nearestCandidate->instanceIndex &&
                                triangles_[triangleIndex]
                                                .sourceTriangleIndex <
                                        nearestCandidate
                                                ->sourceTriangleIndex));
            const std::uint32_t rasterDepthD24 =
                    alphaFootprint != nullptr
                    ? NativeLlvmPipeD24Depth(rasterDepth) : 0u;
            const bool nearer = alphaFootprint != nullptr
                    ? (rasterDepthD24 < nearestRasterDepthD24 ||
                       (rasterDepthD24 == nearestRasterDepthD24 &&
                        precedesOnEqualDepth))
                    : rasterDepth < nearestRasterDepth;
            if (nearer) {
                nearest = distance;
                nearestRasterDepth = rasterDepth;
                nearestRasterDepthD24 = rasterDepthD24;
                nearestTriangle = triangleIndex;
            }
        };
        if (prepared != nullptr && alphaFootprint != nullptr &&
            !alphaFootprint->perspective &&
            !prepared->tileOffsets.empty()) {
            const int texelX = std::clamp(
                    alphaFootprint->orthographicTexelX, 0, static_cast<int>(alphaFootprint->shadowMapSize) - 1);
            const int texelY = std::clamp(
                    alphaFootprint->orthographicTexelY, 0, static_cast<int>(alphaFootprint->shadowMapSize) - 1);
            const std::uint32_t tileX = static_cast<std::uint32_t>(texelX) /
                    PreparedOrthographicProjection::TileSize;
            const std::uint32_t tileY = static_cast<std::uint32_t>(texelY) /
                    PreparedOrthographicProjection::TileSize;
            const std::size_t tile = tileY *
                    prepared->tileCount + tileX;
            for (std::uint32_t offset = prepared->tileOffsets[tile];
                 offset < prepared->tileOffsets[tile + 1u]; ++offset) {
                testTriangle(prepared->tileTriangles[offset]);
            }
            if (nearestTriangle == InvalidIndex) return false;
            if (hitDistance != nullptr) *hitDistance = nearest;
            if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
            return true;
        }
        while (stackSize != 0u) {
            const BvhNode &node = nodes_[stack[--stackSize]];
            Aabb traversalBounds = node.bounds;
            if (alphaFootprint != nullptr) {
                traversalBounds.minimum =
                        traversalBounds.minimum - traversalExpansion;
                traversalBounds.maximum =
                        traversalBounds.maximum + traversalExpansion;
            }
            if (!IntersectBounds(
                        traversalBounds, origin, direction,
                        traversalMinimumDistance,
                        alphaFootprint != nullptr ? maximumDistance : nearest)) {
                continue;
            }
            if (node.count != 0u) {
                for (std::uint32_t offset = 0u; offset < node.count; ++offset) {
                    const std::uint32_t triangleIndex =
                            indices_[node.first + offset];
                    testTriangle(triangleIndex);
                }
                continue;
            }
            if (node.left != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.left;
            }
            if (node.right != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.right;
            }
        }
        if (nearestTriangle == InvalidIndex) return false;
        if (hitDistance != nullptr) *hitDistance = nearest;
        if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
        return true;
    }

    void NearestOrthographicTile(
            const std::array<Vec3, PreparedOrthographicProjection::
                                           TileSampleCount> &origins,
            const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            const std::array<bool, PreparedOrthographicProjection::
                                           TileSampleCount> &active,
            std::uint32_t tileX, std::uint32_t tileY,
            const PreparedOrthographicProjection &prepared,
            std::array<float, PreparedOrthographicProjection::
                                          TileSampleCount> *hitDistances,
            std::array<std::uint32_t, PreparedOrthographicProjection::
                                              TileSampleCount> *hitTriangles)
            const {
        hitDistances->fill(maximumDistance);
        hitTriangles->fill(InvalidIndex);
        std::array<std::uint32_t, PreparedOrthographicProjection::
                                          TileSampleCount>
                nearestRasterDepths{};
        nearestRasterDepths.fill(0x00ffffffu);
        std::array<NativeRasterPoint, PreparedOrthographicProjection::
                                              TileSampleCount>
                rasterSamples{};
        std::uint64_t activeMask = 0u;
        for (std::size_t sample = 0u; sample < active.size(); ++sample) {
            if (active[sample]) {
                activeMask |= std::uint64_t{1u} << sample;
            }
            const std::uint32_t texelX = tileX *
                            PreparedOrthographicProjection::TileSize +
                    static_cast<std::uint32_t>(
                            sample % PreparedOrthographicProjection::TileSize);
            const std::uint32_t texelY = tileY *
                            PreparedOrthographicProjection::TileSize +
                    static_cast<std::uint32_t>(
                            sample / PreparedOrthographicProjection::TileSize);
            rasterSamples[sample] = {
                    static_cast<std::int64_t>(texelX) * 256,
                    static_cast<std::int64_t>(texelY) * 256};
        }

        const std::size_t tile = tileY *
                prepared.tileCount + tileX;
        for (std::uint32_t offset = prepared.tileOffsets[tile];
             offset < prepared.tileOffsets[tile + 1u]; ++offset) {
            const std::uint32_t triangleIndex =
                    prepared.tileTriangles[offset];
            const TraceTriangle &triangle = triangles_[triangleIndex];
            const PreparedOrthographicTriangle &preparedTriangle =
                    prepared.triangles[triangleIndex];
            std::uint64_t coverageMask =
                    NativeFixedPolygonCoverageMask(
                            preparedTriangle.rasterPolygon,
                            preparedTriangle.rasterVertexCount,
                            rasterSamples,
                            PreparedOrthographicProjection::TileSize,
                            preparedTriangle.hasTriangleRasterEdges
                                    ? &preparedTriangle.rasterEdges
                                    : nullptr);
            coverageMask &= activeMask;
            const auto considerHit = [&](std::size_t sample, float distance) {
                if (!(distance > minimumDistance &&
                      distance < maximumDistance)) {
                    return;
                }
                const float rasterDepth =
                        distance * prepared.footprint.inverseDepthRange +
                        preparedTriangle.rasterDepthBias;
                const std::uint32_t previousTriangle =
                        (*hitTriangles)[sample];
                const bool precedesOnEqualDepth =
                        previousTriangle != InvalidIndex &&
                        (triangle.instanceIndex >
                                         triangles_[previousTriangle]
                                                 .instanceIndex ||
                         (triangle.instanceIndex ==
                                          triangles_[previousTriangle]
                                                  .instanceIndex &&
                          triangle.sourceTriangleIndex <
                                  triangles_[previousTriangle]
                                          .sourceTriangleIndex));
                const std::uint32_t rasterDepthD24 =
                        NativeLlvmPipeD24Depth(rasterDepth);
                if (rasterDepthD24 < nearestRasterDepths[sample] ||
                    (rasterDepthD24 == nearestRasterDepths[sample] &&
                     precedesOnEqualDepth)) {
                    (*hitDistances)[sample] = distance;
                    (*hitTriangles)[sample] = triangleIndex;
                    nearestRasterDepths[sample] = rasterDepthD24;
                }
            };
            if (triangle.alphaTexture == nullptr ||
                triangle.alphaCompare == 6u) {
                while (coverageMask != 0u) {
                    std::array<std::size_t, 4u> samples{};
                    std::array<const Vec3 *, 4u> selectedOrigins{};
                    std::size_t count = 0u;
                    while (coverageMask != 0u && count < samples.size()) {
                        samples[count] = static_cast<std::size_t>(
                                __builtin_ctzll(coverageMask));
                        coverageMask &= coverageMask - 1u;
                        selectedOrigins[count] = &origins[samples[count]];
                        ++count;
                    }
                    for (std::size_t fill = count; fill < samples.size();
                         ++fill) {
                        selectedOrigins[fill] = selectedOrigins[0u];
                    }
                    std::array<float, 4u> distances{};
                    NativePreparedOpaqueDistances4(
                            triangle, preparedTriangle, selectedOrigins,
                            &distances);
                    for (std::size_t index = 0u; index < count; ++index) {
                        considerHit(samples[index], distances[index]);
                    }
                }
                continue;
            }
            const PreparedAlphaSampler *alphaSampler =
                    preparedTriangle.alphaSamplerIndex <
                                    prepared.alphaSamplers.size()
                    ? &prepared.alphaSamplers[
                              preparedTriangle.alphaSamplerIndex]
                    : nullptr;
            while (coverageMask != 0u) {
                const std::size_t sample = static_cast<std::size_t>(
                        __builtin_ctzll(coverageMask));
                coverageMask &= coverageMask - 1u;
                float distance = maximumDistance;
                if (IntersectPreparedOrthographicTriangle(
                            triangle, origins[sample], direction,
                            minimumDistance, maximumDistance, &distance,
                            prepared.footprint, preparedTriangle, true,
                            alphaSampler)) {
                    considerHit(sample, distance);
                }
            }
        }
    }

private:
    static float SurfaceArea(const Aabb &bounds) {
        if (!bounds.IsValid()) return 0.0f;
        const Vec3 extent = bounds.maximum - bounds.minimum;
        return 2.0f * (extent.x * extent.y + extent.y * extent.z +
                       extent.z * extent.x);
    }

    std::size_t FindSahSplit(
            std::size_t first, std::size_t count,
            const Aabb &centroids) {
        constexpr std::size_t BinCount = 16u;
        struct Bin {
            Aabb bounds;
            std::size_t count = 0u;
        };
        unsigned bestAxis = 0u;
        std::size_t bestBin = 0u;
        float bestCost = std::numeric_limits<float>::infinity();
        bool found = false;
        const Vec3 extent = centroids.maximum - centroids.minimum;
        for (unsigned axis = 0u; axis < 3u; ++axis) {
            const auto component = [axis](const Vec3 &value) {
                return axis == 0u ? value.x : axis == 1u ? value.y : value.z;
            };
            const float axisExtent = component(extent);
            if (!(axisExtent > 0.0f)) continue;
            const float minimum = component(centroids.minimum);
            const auto binIndex = [&](const TraceTriangle &triangle) {
                const float normalized =
                        (component(triangle.centroid) - minimum) / axisExtent;
                return std::min<std::size_t>(
                        static_cast<std::size_t>(normalized * BinCount),
                        BinCount - 1u);
            };
            std::array<Bin, BinCount> bins{};
            for (std::size_t offset = 0u; offset < count; ++offset) {
                const TraceTriangle &triangle =
                        triangles_[indices_[first + offset]];
                Bin &bin = bins[binIndex(triangle)];
                bin.bounds.Include(triangle.bounds);
                ++bin.count;
            }
            std::array<Aabb, BinCount> leftBounds{};
            std::array<Aabb, BinCount> rightBounds{};
            std::array<std::size_t, BinCount> leftCounts{};
            std::array<std::size_t, BinCount> rightCounts{};
            Aabb accumulatedBounds;
            std::size_t accumulatedCount = 0u;
            for (std::size_t bin = 0u; bin < BinCount; ++bin) {
                if (bins[bin].count != 0u) {
                    accumulatedBounds.Include(bins[bin].bounds);
                }
                accumulatedCount += bins[bin].count;
                leftBounds[bin] = accumulatedBounds;
                leftCounts[bin] = accumulatedCount;
            }
            accumulatedBounds = {};
            accumulatedCount = 0u;
            for (std::size_t bin = BinCount; bin-- > 0u;) {
                if (bins[bin].count != 0u) {
                    accumulatedBounds.Include(bins[bin].bounds);
                }
                accumulatedCount += bins[bin].count;
                rightBounds[bin] = accumulatedBounds;
                rightCounts[bin] = accumulatedCount;
            }
            for (std::size_t bin = 0u; bin + 1u < BinCount; ++bin) {
                if (leftCounts[bin] == 0u || rightCounts[bin + 1u] == 0u) {
                    continue;
                }
                const float cost =
                        SurfaceArea(leftBounds[bin]) * leftCounts[bin] +
                        SurfaceArea(rightBounds[bin + 1u]) *
                                rightCounts[bin + 1u];
                if (cost < bestCost) {
                    bestCost = cost;
                    bestAxis = axis;
                    bestBin = bin;
                    found = true;
                }
            }
        }
        if (!found) return first;

        const auto component = [bestAxis](const Vec3 &value) {
            return bestAxis == 0u ? value.x
                    : bestAxis == 1u ? value.y : value.z;
        };
        const float minimum = component(centroids.minimum);
        const float axisExtent = component(extent);
        const auto middle = std::partition(
                indices_.begin() + static_cast<std::ptrdiff_t>(first),
                indices_.begin() + static_cast<std::ptrdiff_t>(first + count),
                [&](std::uint32_t triangleIndex) {
                    const float normalized =
                            (component(triangles_[triangleIndex].centroid) -
                             minimum) /
                            axisExtent;
                    const std::size_t bin = std::min<std::size_t>(
                            static_cast<std::size_t>(normalized * BinCount),
                            BinCount - 1u);
                    return bin <= bestBin;
                });
        return static_cast<std::size_t>(
                std::distance(indices_.begin(), middle));
    }

    std::uint32_t Build(std::size_t first, std::size_t count) {
        const std::uint32_t nodeIndex =
                static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back({});
        Aabb bounds;
        Aabb centroids;
        for (std::size_t offset = 0u; offset < count; ++offset) {
            const TraceTriangle &triangle =
                    triangles_[indices_[first + offset]];
            bounds.Include(triangle.bounds);
            centroids.Include(triangle.centroid);
        }
        nodes_[nodeIndex].bounds = bounds;
        const std::size_t leafCapacity = castersPreFiltered_ ? 4u : 8u;
        if (count <= leafCapacity) {
            nodes_[nodeIndex].first = static_cast<std::uint32_t>(first);
            nodes_[nodeIndex].count = static_cast<std::uint32_t>(count);
            return nodeIndex;
        }

        std::size_t middle = castersPreFiltered_
                ? FindSahSplit(first, count, centroids)
                : first;
        if (middle == first || middle == first + count) {
            const Vec3 extent = centroids.maximum - centroids.minimum;
            unsigned axis = extent.y > extent.x ? 1u : 0u;
            if ((axis == 0u ? extent.x : extent.y) < extent.z) axis = 2u;
            const auto component = [axis](const Vec3 &value) {
                return axis == 0u ? value.x
                        : axis == 1u ? value.y : value.z;
            };
            middle = first + count / 2u;
            std::nth_element(
                    indices_.begin() + static_cast<std::ptrdiff_t>(first),
                    indices_.begin() + static_cast<std::ptrdiff_t>(middle),
                    indices_.begin() +
                            static_cast<std::ptrdiff_t>(first + count),
                    [&](std::uint32_t lhs, std::uint32_t rhs) {
                        const float a = component(triangles_[lhs].centroid);
                        const float b = component(triangles_[rhs].centroid);
                        return a < b || (a == b && lhs < rhs);
                    });
        }
        const std::size_t leftCount = middle - first;
        nodes_[nodeIndex].left = Build(first, leftCount);
        nodes_[nodeIndex].right = Build(middle, count - leftCount);
        return nodeIndex;
    }

    static bool IntersectBounds(
            const Aabb &bounds, const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance) {
        float nearDistance = minimumDistance;
        float farDistance = maximumDistance;
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
        if (std::fabs(direction.x) >= 1.0e-20f &&
            std::fabs(direction.y) >= 1.0e-20f &&
            std::fabs(direction.z) >= 1.0e-20f) {
            const __m128 packedOrigin =
                    _mm_set_ps(0.0f, origin.z, origin.y, origin.x);
            const __m128 packedDirection =
                    _mm_set_ps(1.0f, direction.z, direction.y, direction.x);
            const __m128 first = _mm_div_ps(
                    _mm_sub_ps(
                            _mm_set_ps(
                                    0.0f, bounds.minimum.z,
                                    bounds.minimum.y, bounds.minimum.x),
                            packedOrigin),
                    packedDirection);
            const __m128 second = _mm_div_ps(
                    _mm_sub_ps(
                            _mm_set_ps(
                                    0.0f, bounds.maximum.z,
                                    bounds.maximum.y, bounds.maximum.x),
                            packedOrigin),
                    packedDirection);
            alignas(16) std::array<float, 4u> firstDistances{};
            alignas(16) std::array<float, 4u> secondDistances{};
            _mm_store_ps(firstDistances.data(), first);
            _mm_store_ps(secondDistances.data(), second);
            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                float firstDistance = firstDistances[axis];
                float secondDistance = secondDistances[axis];
                if (firstDistance > secondDistance) {
                    std::swap(firstDistance, secondDistance);
                }
                nearDistance = std::max(nearDistance, firstDistance);
                farDistance = std::min(farDistance, secondDistance);
                if (nearDistance > farDistance) return false;
            }
            return true;
        }
#endif
        const auto axis = [&](float lower, float upper,
                              float rayOrigin, float rayDirection) {
            if (std::fabs(rayDirection) < 1.0e-20f) {
                return rayOrigin >= lower && rayOrigin <= upper;
            }
            float first = (lower - rayOrigin) / rayDirection;
            float second = (upper - rayOrigin) / rayDirection;
            if (first > second) std::swap(first, second);
            nearDistance = std::max(nearDistance, first);
            farDistance = std::min(farDistance, second);
            return nearDistance <= farDistance;
        };
        return axis(bounds.minimum.x, bounds.maximum.x,
                    origin.x, direction.x) &&
                axis(bounds.minimum.y, bounds.maximum.y,
                     origin.y, direction.y) &&
                axis(bounds.minimum.z, bounds.maximum.z,
                     origin.z, direction.z);
    }

    static bool IntersectPreparedOrthographicTriangle(
            const TraceTriangle &triangle,
            const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            float *hitDistance,
            const AlphaRasterFootprint &alphaFootprint,
            const PreparedOrthographicTriangle &prepared,
            bool rasterCoverageKnown,
            const PreparedAlphaSampler *alphaSampler = nullptr) {
        const float determinant = prepared.determinant;
        if (!rasterCoverageKnown) {
            if (triangle.doubleSided) {
                if (std::fabs(determinant) < 1.0e-9f) return false;
            } else {
                if (determinant <= 1.0e-9f) return false;
            }
        }
        const float inverse = prepared.inverseDeterminant;
        const Vec3 fromA = origin - triangle.a;
        const float u = Dot(fromA, prepared.crossDirectionEdge2) * inverse;
        const Vec3 q = Cross(fromA, triangle.edge1);
        const float v = Dot(direction, q) * inverse;
        if (!rasterCoverageKnown) {
            const NativeRasterPoint sample{
                    static_cast<std::int64_t>(
                            alphaFootprint.orthographicTexelX) * 256,
                    static_cast<std::int64_t>(
                            alphaFootprint.orthographicTexelY) * 256};
            if (!NativeFixedPolygonCoversSample(
                        prepared.rasterPolygon,
                        prepared.rasterVertexCount, sample)) {
                return false;
            }
        }
        const float distance = Dot(triangle.edge2, q) * inverse +
                triangle.shadowDepthOffset;
        if (!NativeShadowRasterDistanceAccepted(
                    &alphaFootprint, distance,
                    minimumDistance, maximumDistance)) {
            return false;
        }
        if (triangle.alphaTexture != nullptr &&
            triangle.alphaCompare != 6u) {
            const Vec2 uv{
                    triangle.uvA.x + triangle.uvEdge1.x * u +
                            triangle.uvEdge2.x * v,
                    triangle.uvA.y + triangle.uvEdge1.y * u +
                            triangle.uvEdge2.y * v};
            const float alpha = alphaSampler != nullptr
                    ? SamplePreparedAlpha(
                              *alphaSampler, uv, triangle.alphaAddress)
                    : SampleAlpha(
                              *triangle.alphaTexture, uv,
                              prepared.alphaMipLevel +
                                      triangle.alphaMipLodBias,
                              triangle.alphaAddress);
            if (!NativeAlphaComparePasses(
                        alpha, triangle.alphaReference,
                        triangle.alphaCompare)) {
                return false;
            }
        }
        if (hitDistance != nullptr) *hitDistance = distance;
        return true;
    }

    static bool IntersectTriangle(
            const TraceTriangle &triangle,
            const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            float *hitDistance,
            const AlphaRasterFootprint *alphaFootprint = nullptr,
            bool applyShadowDepthOffset = false,
            const PreparedOrthographicTriangle *prepared = nullptr) {
        if (prepared != nullptr && alphaFootprint != nullptr &&
            !alphaFootprint->perspective && applyShadowDepthOffset) {
            return IntersectPreparedOrthographicTriangle(
                    triangle, origin, direction,
                    minimumDistance, maximumDistance, hitDistance,
                    *alphaFootprint, *prepared, false);
        }
        const Vec3 p = prepared != nullptr
                ? prepared->crossDirectionEdge2
                : Cross(direction, triangle.edge2);
        const float determinant = prepared != nullptr
                ? prepared->determinant : Dot(triangle.edge1, p);
        // PackLightMap's forced-shadow draw uses the source shader's
        // double-sided state. RenderVisual_PrepareVisualShader selects the
        // forced-shadow double-sided wrapper from CPlugShader::SRequirement
        // bit 10 (native CPlugShader+0x1c), not from the adjacent archived
        // shader-state dword. The BVH shadow-map ray travels along the native
        // camera DOV (from the light into the scene). With that convention,
        // PackLightMap's D3DCULL_CW state keeps the positive
        // Moller-Trumbore determinant. Double-sided shaders use D3DCULL_NONE.
        if (triangle.doubleSided) {
            if (std::fabs(determinant) < 1.0e-9f) return false;
        } else {
            if (determinant <= 1.0e-9f) return false;
        }
        const float inverse = prepared != nullptr
                ? prepared->inverseDeterminant : 1.0f / determinant;
        const Vec3 fromA = origin - triangle.a;
        const float u = Dot(fromA, p) * inverse;
        const Vec3 q = Cross(fromA, triangle.edge1);
        const float v = Dot(direction, q) * inverse;
        const float w = 1.0f - u - v;
        if (alphaFootprint == nullptr) {
            if (u < 0.0f || v < 0.0f || w < 0.0f) return false;
        } else {
            if (prepared != nullptr) {
                const NativeRasterPoint sample{
                        static_cast<std::int64_t>(
                                alphaFootprint->orthographicTexelX) * 256,
                        static_cast<std::int64_t>(
                                alphaFootprint->orthographicTexelY) * 256};
                if (!NativeFixedPolygonCoversSample(
                            prepared->rasterPolygon,
                            prepared->rasterVertexCount, sample)) {
                    return false;
                }
            } else if (alphaFootprint->perspective &&
                       alphaFootprint->preparedPerspective != nullptr) {
                if (!PreparedPerspectiveFor(triangle, *alphaFootprint)->Covers(
                            alphaFootprint->perspectiveTexelX,
                            alphaFootprint->perspectiveTexelY)) {
                    return false;
                }
            } else {
            const Vec3 b = triangle.a + triangle.edge1;
            const Vec3 c = triangle.a + triangle.edge2;
            constexpr double OrthographicSubpixelScale = 256.0;
            const std::optional<NativePerspectiveProjector>
                    perspectiveProjector = alphaFootprint->perspective
                    ? std::optional<NativePerspectiveProjector>(
                              std::in_place, triangle, *alphaFootprint)
                    : std::nullopt;
            NativeShaderRow orthographicX{};
            NativeShaderRow orthographicY{};
            NativeShaderRow orthographicZ{};
            if (alphaFootprint->orthographicShaderProjection) {
                orthographicX = {
                        alphaFootprint->orthographicViewX[0u],
                        alphaFootprint->orthographicViewX[1u],
                        alphaFootprint->orthographicViewX[2u],
                        alphaFootprint->orthographicViewX[3u]};
                orthographicY = {
                        alphaFootprint->orthographicViewY[0u],
                        alphaFootprint->orthographicViewY[1u],
                        alphaFootprint->orthographicViewY[2u],
                        alphaFootprint->orthographicViewY[3u]};
                orthographicZ = {
                        alphaFootprint->orthographicViewZ[0u],
                        alphaFootprint->orthographicViewZ[1u],
                        alphaFootprint->orthographicViewZ[2u],
                        alphaFootprint->orthographicViewZ[3u]};
                const NativeShaderRow orthographicViewY = orthographicY;
                if (triangle.hasNativeLocalTransform) {
                    orthographicX = NativeFloatComposeShaderRow(
                            triangle.nativeWorldTransform, orthographicX);
                    if (!alphaFootprint->orthographicExtendedVertical) {
                        orthographicY = NativeFloatComposeShaderRow(
                                triangle.nativeWorldTransform, orthographicY);
                    }
                    orthographicZ = NativeFloatComposeShaderRow(
                            triangle.nativeWorldTransform, orthographicZ);
                }
                const auto scaleRow = [](NativeShaderRow row, float scale) {
                    return NativeShaderRow{
                            row.x * scale, row.y * scale,
                            row.z * scale, row.w * scale};
                };
                orthographicX = scaleRow(
                        orthographicX, alphaFootprint->orthographicScaleX);
                if (alphaFootprint->orthographicExtendedVertical) {
                    const Vec3 row{
                            orthographicViewY.x, orthographicViewY.y,
                            orthographicViewY.z};
                    const auto projected = [&](const Vec3 &basis,
                                               float translation,
                                               bool includeOffset) {
                        long double value =
                                static_cast<long double>(basis.x) * row.x;
                        value += static_cast<long double>(basis.y) * row.y;
                        value += static_cast<long double>(basis.z) * row.z;
                        value += translation;
                        value *= alphaFootprint->orthographicVerticalScaleY;
                        if (includeOffset) {
                            value += alphaFootprint->
                                    orthographicVerticalOffsetY;
                        }
                        return static_cast<float>(value);
                    };
                    if (triangle.hasNativeLocalTransform) {
                        orthographicY = {
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .basisX),
                                          0.0f, false),
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .basisY),
                                          0.0f, false),
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .basisZ),
                                          0.0f, false),
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .translation),
                                          orthographicViewY.w, true)};
                    } else {
                        orthographicY = {
                                projected({1.0f, 0.0f, 0.0f}, 0.0f, false),
                                projected({0.0f, 1.0f, 0.0f}, 0.0f, false),
                                projected({0.0f, 0.0f, 1.0f}, 0.0f, false),
                                projected({}, orthographicViewY.w, true)};
                    }
                } else {
                    orthographicY = scaleRow(
                            orthographicY,
                            alphaFootprint->orthographicScaleY);
                }
                orthographicZ = scaleRow(
                        orthographicZ,
                        alphaFootprint->orthographicScaleZ);
                orthographicZ.w +=
                        alphaFootprint->orthographicTranslateZ;
                if (applyShadowDepthOffset) {
                    orthographicZ.w += triangle.shadowDepthOffset *
                            alphaFootprint->orthographicScaleZ;
                }
            }
            const std::array<Vec3, 3u> rasterVertices{{triangle.a, b, c}};
            const std::array<Vec3, 3u> localRasterVertices{{
                    triangle.nativeLocalA,
                    triangle.nativeLocalA + triangle.nativeLocalEdge1,
                    triangle.nativeLocalA + triangle.nativeLocalEdge2}};
            const bool shaderProjection =
                    alphaFootprint->perspective ||
                    alphaFootprint->orthographicShaderProjection;
            bool rasterCovered = false;
            if (shaderProjection) {
                std::array<NativeClipPoint, 3u> clipVertices{};
                for (std::size_t index = 0u; index < 3u; ++index) {
                    if (alphaFootprint->perspective) {
                        const NativePerspectiveProjectedPoint projected =
                                perspectiveProjector->Project(
                                        rasterVertices[index],
                                        localRasterVertices[index]);
                        clipVertices[index] = {
                                projected.clipX, projected.clipY,
                                projected.clipZ, projected.clipW};
                    } else {
                        const Vec3 &shaderPoint =
                                triangle.hasNativeLocalTransform
                                ? localRasterVertices[index]
                                : rasterVertices[index];
                        const auto dp4 = [&](const NativeShaderRow &row) {
                            return NativeShaderDp4(
                                    shaderPoint,
                                    {row.x, row.y, row.z}, row.w);
                        };
                        clipVertices[index] = {
                                dp4(orthographicX), dp4(orthographicY),
                                dp4(orthographicZ), 1.0f};
                    }
                }
                const int texelX = alphaFootprint->perspective
                        ? alphaFootprint->perspectiveTexelX
                        : alphaFootprint->orthographicTexelX;
                const int texelY = alphaFootprint->perspective
                        ? alphaFootprint->perspectiveTexelY
                        : alphaFootprint->orthographicTexelY;
                rasterCovered = NativeD3DClipRasterCovers(
                        clipVertices, texelX, texelY, alphaFootprint->shadowMapSize);
            } else {
                std::array<NativeRasterPoint, 12u> rasterPolygon{};
                for (std::size_t index = 0u; index < 3u; ++index) {
                    const Vec3 relative = rasterVertices[index] - origin;
                    rasterPolygon[index] = {
                            static_cast<std::int64_t>(std::nearbyint(
                                    -static_cast<double>(Dot(
                                             relative,
                                             alphaFootprint->side)) *
                                    alphaFootprint->pixelsPerWorldX *
                                    OrthographicSubpixelScale)),
                            static_cast<std::int64_t>(std::nearbyint(
                                    -static_cast<double>(Dot(
                                             relative,
                                             alphaFootprint->up)) *
                                    alphaFootprint->pixelsPerWorldY *
                                    OrthographicSubpixelScale))};
                }
                rasterCovered = NativeFixedPolygonCoversSample(
                        rasterPolygon, 3u);
            }
            if (!rasterCovered) return false;
            }
        }
        const float distance = Dot(triangle.edge2, q) * inverse +
                (applyShadowDepthOffset ? triangle.shadowDepthOffset : 0.0f);
        // Perspective clip-space coverage already enforces the near and far
        // planes. Reapplying an analytic center-ray interval test rejects
        // native fragments along snapped clip edges, where fixed-point raster
        // coverage and the unsnapped ray differ by a few ULPs.
        if (!NativeShadowRasterDistanceAccepted(
                    alphaFootprint, distance,
                    minimumDistance, maximumDistance)) {
            return false;
        }
        if (triangle.alphaTexture != nullptr && triangle.alphaCompare != 6u) {
            Vec2 uv{
                    triangle.uvA.x + triangle.uvEdge1.x * u +
                            triangle.uvEdge2.x * v,
                    triangle.uvA.y + triangle.uvEdge1.y * u +
                            triangle.uvEdge2.y * v};
            float mipLevel = 0.0f;
            PerspectiveTextureDerivatives perspectiveDerivatives;
            if (alphaFootprint != nullptr) {
                const float textureWidth = static_cast<float>(
                        triangle.alphaTexture->width);
                const float textureHeight = static_cast<float>(
                        triangle.alphaTexture->height);
                if (alphaFootprint->perspective) {
                    if (!PerspectiveTriangleUvAtTexel(
                                triangle, *alphaFootprint,
                                alphaFootprint->perspectiveTexelX,
                                alphaFootprint->perspectiveTexelY, &uv)) {
                        return false;
                    }
                    perspectiveDerivatives =
                            PerspectiveTriangleUvDerivatives(
                                    triangle, *alphaFootprint, uv);
                    mipLevel = PerspectiveTriangleMipLevel(
                            perspectiveDerivatives, textureWidth, textureHeight);
                } else if (prepared != nullptr) {
                    mipLevel = prepared->alphaMipLevel;
                } else {
                    const float x1 =
                            Dot(triangle.edge1, alphaFootprint->side) *
                            alphaFootprint->pixelsPerWorldX;
                    const float y1 =
                            Dot(triangle.edge1, alphaFootprint->up) *
                            alphaFootprint->pixelsPerWorldY;
                    const float x2 =
                            Dot(triangle.edge2, alphaFootprint->side) *
                            alphaFootprint->pixelsPerWorldX;
                    const float y2 =
                            Dot(triangle.edge2, alphaFootprint->up) *
                            alphaFootprint->pixelsPerWorldY;
                    const float screenDeterminant = x1 * y2 - y1 * x2;
                    if (std::fabs(screenDeterminant) > 1.0e-12f) {
                        const float inverseScreen = 1.0f / screenDeterminant;
                        const float duDx =
                                (triangle.uvEdge1.x * y2 -
                                 y1 * triangle.uvEdge2.x) * inverseScreen;
                        const float dvDx =
                                (triangle.uvEdge1.y * y2 -
                                 y1 * triangle.uvEdge2.y) * inverseScreen;
                        const float duDy =
                                (x1 * triangle.uvEdge2.x -
                                 triangle.uvEdge1.x * x2) * inverseScreen;
                        const float dvDy =
                                (x1 * triangle.uvEdge2.y -
                                 triangle.uvEdge1.y * x2) * inverseScreen;
                        const float rhoX = std::sqrt(
                                duDx * duDx * textureWidth * textureWidth +
                                dvDx * dvDx * textureHeight * textureHeight);
                        const float rhoY = std::sqrt(
                                duDy * duDy * textureWidth * textureWidth +
                                dvDy * dvDy * textureHeight * textureHeight);
                        mipLevel = NativeHardwareMipLevel(
                                std::max(rhoX, rhoY),
                                std::numeric_limits<float>::max());
                    }
                }
            }
            const bool anisotropic = alphaFootprint != nullptr &&
                            alphaFootprint->perspective &&
                            triangle.alphaAnisotropic;
            const float alpha = anisotropic ? SampleAnisotropicAlpha(
                              *triangle.alphaTexture, uv,
                              perspectiveDerivatives,
                              triangle.alphaAddress,
                              triangle.alphaMipLodBias)
                    : SampleAlpha(
                              *triangle.alphaTexture, uv,
                              mipLevel + triangle.alphaMipLodBias,
                              triangle.alphaAddress);
            const bool alphaPass = NativeAlphaComparePasses(
                    alpha, triangle.alphaReference,
                    triangle.alphaCompare);
            if (!alphaPass) {
                return false;
            }
        }
        if (hitDistance != nullptr) *hitDistance = distance;
        return true;
    }

    std::vector<TraceTriangle> triangles_;
    std::vector<std::uint32_t> indices_;
    std::vector<BvhNode> nodes_;
    std::uint32_t root_ = InvalidIndex;
    float maximumShadowDepthOffset_ = 0.0f;
    bool castersPreFiltered_ = false;
};

std::vector<TraceTriangle> NativeActiveShadowTriangles(
        const std::vector<TraceTriangle> &triangles,
        const sandbox::PhysicsSandboxRenderScene &scene,
        bool vpackerOnly, bool includeRootVpackerCell, bool highestDetailOnly) {
    std::vector<TraceTriangle> active;
    active.reserve(triangles.size());
    for (const TraceTriangle &triangle : triangles) {
        if (!includeRootVpackerCell && triangle.rootVpackerCell) continue;
        if (vpackerOnly ? !triangle.vpackerCaster
                        : !triangle.staticVisionCaster) continue;
        if (vpackerOnly && highestDetailOnly &&
            triangle.instanceIndex < scene.instances.size()) {
            const auto &instance = scene.instances[triangle.instanceIndex];
            const bool highestDetail = std::all_of(
                    instance.mipBindings.begin(), instance.mipBindings.end(),
                    [&](const auto &binding) {
                        return binding.selectorIndex <
                                       scene.mipSelectors.size() &&
                                binding.level == 0u;
                    });
            if (!highestDetail) continue;
        }
        active.push_back(triangle);
    }
    return active;
}

struct GpuCasterGroup {
    const TraceTriangle *triangle = nullptr;
    std::uint32_t first = 0u;
    std::uint32_t count = 0u;
    Aabb bounds;
};

struct GpuCasterGeometry {
    std::vector<LightMapBakePasses::Vertex> vertices;
    std::vector<LightMapBakePasses::CasterTriangle> triangles;
    std::vector<GpuCasterGroup> groups;
};

GpuCasterGeometry BuildGpuCasterGeometry(const TriangleBvh &bvh, bool orthographic, bool meshCasters) {
    GpuCasterGeometry geometry;
    if (meshCasters) {
        // One group per instance; the GPU builds the triangles from the mesh.
        for (const auto &triangle : bvh.Triangles()) {
            geometry.groups.push_back({&triangle, 0u, 0u, triangle.drawBounds});
        }
        std::sort(geometry.groups.begin(), geometry.groups.end(), [&](const auto &a, const auto &b) {
            return orthographic ? a.triangle->instanceIndex > b.triangle->instanceIndex
                                : a.triangle->instanceIndex < b.triangle->instanceIndex;
        });
        return geometry;
    }
    std::vector<const TraceTriangle *> sourceOrder;
    sourceOrder.reserve(bvh.Triangles().size());
    for (const auto &triangle : bvh.Triangles()) sourceOrder.push_back(&triangle);
    // BVH order is spatial, whereas equal D24 values retain the authored
    // primitive order (and descending instance order for orthographic draws).
    std::sort(sourceOrder.begin(), sourceOrder.end(), [&](const auto *a, const auto *b) {
        if (a->instanceIndex != b->instanceIndex)
            return orthographic ? a->instanceIndex > b->instanceIndex : a->instanceIndex < b->instanceIndex;
        return a->sourceTriangleIndex < b->sourceTriangleIndex;
    });
    geometry.vertices.reserve(sourceOrder.size() * 3u);
    if (orthographic) geometry.triangles.reserve(sourceOrder.size());
    for (const auto *source : sourceOrder) {
        const auto &triangle = *source;
        if (geometry.groups.empty() || geometry.groups.back().triangle->instanceIndex != triangle.instanceIndex)
            geometry.groups.push_back({&triangle, static_cast<std::uint32_t>(geometry.vertices.size()), 0u, {}});
        const Vec3 a = triangle.hasNativeLocalTransform ? triangle.nativeLocalA : triangle.a;
        const Vec3 b = triangle.hasNativeLocalTransform
                ? triangle.nativeLocalA + triangle.nativeLocalEdge1 : triangle.a + triangle.edge1;
        const Vec3 c = triangle.hasNativeLocalTransform
                ? triangle.nativeLocalA + triangle.nativeLocalEdge2 : triangle.a + triangle.edge2;
        geometry.vertices.push_back({{a.x, a.y, a.z}, {triangle.uvA.x, triangle.uvA.y}});
        geometry.vertices.push_back({{b.x, b.y, b.z}, {triangle.uvB.x, triangle.uvB.y}});
        geometry.vertices.push_back({{c.x, c.y, c.z}, {triangle.uvC.x, triangle.uvC.y}});
        auto &group = geometry.groups.back();
        group.count += 3u;
        group.bounds.Include(a);
        group.bounds.Include(b);
        group.bounds.Include(c);
        if (orthographic) {
            geometry.triangles.push_back({{triangle.a.x, triangle.a.y, triangle.a.z},
                    {triangle.edge1.x, triangle.edge1.y, triangle.edge1.z},
                    {triangle.edge2.x, triangle.edge2.y, triangle.edge2.z},
                    {triangle.uvA.x, triangle.uvA.y}, {triangle.uvEdge1.x, triangle.uvEdge1.y},
                    {triangle.uvEdge2.x, triangle.uvEdge2.y}, triangle.shadowDepthOffset});
        }
    }
    return geometry;
}

LightMapBakePasses::ShadowDraw GpuCasterDraw(const GpuCasterGroup &group,
        const sandbox::PhysicsSandboxRenderScene *meshScene = nullptr) {
    const auto &triangle = *group.triangle;
    LightMapBakePasses::ShadowDraw draw;
    draw.first = group.first;
    draw.count = group.count;
    if (meshScene != nullptr) {
        const auto &instance = meshScene->instances[triangle.instanceIndex];
        draw.mesh = &meshScene->meshes[instance.meshIndex];
        const auto &t = instance.worldTransform;
        draw.transform = {t.basisX.x, t.basisX.y, t.basisX.z, t.basisY.x, t.basisY.y, t.basisY.z,
                          t.basisZ.x, t.basisZ.y, t.basisZ.z, t.translation.x, t.translation.y, t.translation.z};
        draw.uvIndex = triangle.alphaUvIndex;
        draw.depthOffset = triangle.shadowDepthOffset;
        draw.localTransform = triangle.hasNativeLocalTransform;
        draw.count = triangle.meshTriangles;
        draw.casterId = triangle.instanceIndex;
    }
    draw.alpha = triangle.alphaTexture;
    draw.alphaCompare = triangle.alphaCompare;
    draw.alphaReference = static_cast<float>(triangle.alphaReference) / 255.0f;
    draw.address = triangle.alphaAddress;
    draw.lodBias = triangle.alphaMipLodBias;
    draw.anisotropic = triangle.alphaAnisotropic;
    draw.doubleSided = triangle.doubleSided;
    return draw;
}

struct TexelRecord {
    Vec3 position;
    Vec3 normal;
    Vec3 directPosition;
    Vec3 directNormal;
    std::uint32_t sourceTriangle = InvalidIndex;
    std::uint32_t chart = InvalidIndex;
};

// Any FOREVERVIEWER_LIGHTMAP_TRACE_* diagnostic: those read the CPU
// raster's per-texel records.
bool LightMapTraceRequested() {
#ifdef _WIN32
    char **const variables = _environ;
#else
    char **const variables = environ;
#endif
    for (char **entry = variables; entry != nullptr && *entry != nullptr; ++entry) {
        if (std::strncmp(*entry, "FOREVERVIEWER_LIGHTMAP_TRACE_", 29u) == 0) return true;
    }
    return false;
}

// The receivers a GPU raster left on the device as CPU records: the
// winner per texel and, for RGB maps, the overlap lists in the order the
// CPU raster builds them.
template <typename Overlap>
bool ReadGpuReceiverRecords(LightMapBakePasses &passes, std::size_t texelCount, std::vector<TexelRecord> *records,
                            std::vector<Overlap> *overlaps, std::vector<std::uint32_t> *heads,
                            std::string *diagnostic) {
    std::vector<LightMapBakePasses::Receiver> receivers;
    std::vector<std::uint32_t> charts, overlapEnds;
    std::vector<LightMapBakePasses::RasterFragment> fragments;
    if (!passes.ReadRasterReceivers(&receivers, &charts, &overlapEnds, &fragments, diagnostic)) return false;
    const auto toVec3 = [](const std::array<float, 3u> &v) { return Vec3{v[0], v[1], v[2]}; };
    const auto record = [&](const LightMapBakePasses::Receiver &r, std::uint32_t chart) {
        TexelRecord value;
        value.position = toVec3(r.position);
        value.normal = toVec3(r.normal);
        value.directPosition = toVec3(r.directPosition);
        value.directNormal = toVec3(r.directNormal);
        value.chart = chart;
        return value;
    };
    records->assign(texelCount, TexelRecord{});
    overlaps->clear();
    if (!overlapEnds.empty()) heads->assign(texelCount, InvalidIndex);
    for (std::size_t index = 0u; index < receivers.size(); ++index) {
        const auto &r = receivers[index];
        if (r.pixel >= texelCount) {
            SetDiagnostic(diagnostic, "GPU receiver is outside the atlas");
            return false;
        }
        (*records)[r.pixel] = record(r, charts[index]);
        if (overlapEnds.empty()) continue;
        const std::uint32_t begin = index == 0u ? 0u : overlapEnds[index - 1u];
        if (begin > overlapEnds[index] || overlapEnds[index] > fragments.size()) {
            SetDiagnostic(diagnostic, "GPU receiver overlap list is invalid");
            return false;
        }
        for (std::uint32_t overlap = begin; overlap < overlapEnds[index]; ++overlap) {
            const auto &fragment = fragments[overlap];
            overlaps->push_back({record(fragment.receiver, fragment.chart), (*heads)[r.pixel]});
            (*heads)[r.pixel] = static_cast<std::uint32_t>(overlaps->size() - 1u);
        }
    }
    return true;
}

// Compares a GPU receiver raster with the CPU raster bit for bit
// (FOREVERVIEWER_LIGHTMAP_RECEIVER_CHECK).
template <typename Overlap>
bool CheckGpuReceivers(LightMapBakePasses &passes, const std::vector<TexelRecord> &records,
                       const std::vector<Overlap> &overlaps, const std::vector<std::uint32_t> &heads,
                       std::uint32_t atlasSize, std::string *diagnostic) {
    std::vector<TexelRecord> gpuRecords;
    std::vector<Overlap> gpuOverlaps;
    std::vector<std::uint32_t> gpuHeads;
    if (!ReadGpuReceiverRecords(passes, records.size(), &gpuRecords, &gpuOverlaps, &gpuHeads, diagnostic))
        return false;
    const auto same = [](const Vec3 &a, const Vec3 &b) {
        return std::memcmp(&a.x, &b.x, 4u) == 0 && std::memcmp(&a.y, &b.y, 4u) == 0 &&
                std::memcmp(&a.z, &b.z, 4u) == 0;
    };
    std::size_t cpuCovered = 0u, gpuCovered = 0u, coverage = 0u, chart = 0u, values = 0u;
    std::size_t cpuFragments = 0u, gpuFragments = 0u, listLength = 0u, listValues = 0u, printed = 0u;
    const auto compare = [&](const TexelRecord &cpu, const TexelRecord &gpu, std::size_t texel, const char *what) {
        const bool equal = same(cpu.position, gpu.position) && same(cpu.normal, gpu.normal) &&
                same(cpu.directPosition, gpu.directPosition) && same(cpu.directNormal, gpu.directNormal);
        if (!equal && printed++ < 8u) {
            std::fprintf(stderr,
                         "receiver check %s texel=%zu,%zu chart=%u cpu pos=%a,%a,%a nrm=%a,%a,%a "
                         "gpu pos=%a,%a,%a nrm=%a,%a,%a direct=%d%d\n",
                         what, texel % atlasSize, texel / atlasSize, cpu.chart, cpu.position.x, cpu.position.y,
                         cpu.position.z, cpu.normal.x, cpu.normal.y, cpu.normal.z, gpu.position.x, gpu.position.y,
                         gpu.position.z, gpu.normal.x, gpu.normal.y, gpu.normal.z,
                         same(cpu.directPosition, gpu.directPosition) ? 1 : 0,
                         same(cpu.directNormal, gpu.directNormal) ? 1 : 0);
        }
        return equal;
    };
    for (std::size_t texel = 0u; texel < records.size(); ++texel) {
        const TexelRecord &cpu = records[texel];
        const TexelRecord &gpu = gpuRecords[texel];
        const bool cpuHas = cpu.chart != InvalidIndex, gpuHas = gpu.chart != InvalidIndex;
        cpuCovered += cpuHas ? 1u : 0u;
        gpuCovered += gpuHas ? 1u : 0u;
        if (cpuHas != gpuHas) {
            ++coverage;
            continue;
        }
        if (!cpuHas) continue;
        if (cpu.chart != gpu.chart) ++chart;
        else if (!compare(cpu, gpu, texel, "winner")) ++values;
        if (heads.empty() && gpuHeads.empty()) continue;
        std::uint32_t c = heads.empty() ? InvalidIndex : heads[texel];
        std::uint32_t g = gpuHeads.empty() ? InvalidIndex : gpuHeads[texel];
        bool lengthDiffers = false;
        while (c != InvalidIndex || g != InvalidIndex) {
            if (c == InvalidIndex || g == InvalidIndex) {
                lengthDiffers = true;
                cpuFragments += c != InvalidIndex ? 1u : 0u;
                gpuFragments += g != InvalidIndex ? 1u : 0u;
                if (c != InvalidIndex) c = overlaps[c].next;
                if (g != InvalidIndex) g = gpuOverlaps[g].next;
                continue;
            }
            ++cpuFragments;
            ++gpuFragments;
            const TexelRecord &a = overlaps[c].record, &b = gpuOverlaps[g].record;
            if (a.chart != b.chart || !compare(a, b, texel, "overlap")) ++listValues;
            c = overlaps[c].next;
            g = gpuOverlaps[g].next;
        }
        if (lengthDiffers) ++listLength;
    }
    std::fprintf(stderr,
                 "receiver check covered cpu=%zu gpu=%zu coverage-differ=%zu chart-differ=%zu value-differ=%zu "
                 "overlaps cpu=%zu gpu=%zu length-differ=%zu overlap-differ=%zu\n",
                 cpuCovered, gpuCovered, coverage, chart, values, cpuFragments, gpuFragments, listLength, listValues);
    return true;
}

bool NativeRasterCoversTexel(
        const std::array<Vec2, 3u> &triangle, int x, int y) {
    struct Point {
        std::int64_t x;
        std::int64_t y;
    };
    static constexpr double SubpixelScale = 256.0;
    const auto fixed = [](double value) {
        return static_cast<std::int64_t>(std::nearbyint(
                value * SubpixelScale));
    };
    const std::array<Point, 3u> vertices{{
            {fixed(triangle[0].x), fixed(triangle[0].y)},
            {fixed(triangle[1].x), fixed(triangle[1].y)},
            {fixed(triangle[2].x), fixed(triangle[2].y)}}};
    const Point sample{
            fixed(static_cast<double>(x) + 0.5),
            fixed(static_cast<double>(y) + 0.5)};
    const auto orient = [](const Point &a, const Point &b, const Point &p) {
        return (b.x - a.x) * (p.y - a.y) -
                (b.y - a.y) * (p.x - a.x);
    };
    const std::int64_t area = orient(vertices[0], vertices[1], vertices[2]);
    if (area == 0) return false;
    const bool positive = area > 0;
    const auto coveredByEdge = [&](const Point &from, const Point &to) {
        const Point &edgeFrom = positive ? from : to;
        const Point &edgeTo = positive ? to : from;
        const std::int64_t value = orient(edgeFrom, edgeTo, sample);
        if (value < 0) return false;
        if (value > 0) return true;
        const std::int64_t dx = edgeTo.x - edgeFrom.x;
        const std::int64_t dy = edgeTo.y - edgeFrom.y;
        return dy < 0 || (dy == 0 && dx > 0);
    };
    return coveredByEdge(vertices[1], vertices[2]) &&
            coveredByEdge(vertices[2], vertices[0]) &&
            coveredByEdge(vertices[0], vertices[1]);
}

std::vector<Vec3> UniformSphereSamples(std::uint32_t count) {
    std::vector<Vec3> samples;
    samples.reserve(count);
    // Native obtains a fixed, approximately uniform full-sphere point set
    // from CPlugPointsInSphereOpt.  A full-sphere sequence is important here:
    // CHmsPackLightMap::RenderLightAmbientDome accumulates it with total
    // weight 4, while the light shader contributes max(N.D, 0).
    constexpr float GoldenRatioConjugate = 0.6180339887498948482f;
    for (std::uint32_t index = 0u; index < count; ++index) {
        const float y = 1.0f - 2.0f *
                (static_cast<float>(index) + 0.5f) /
                        static_cast<float>(count);
        const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float phase = 2.0f * Pi * std::fmod(
                static_cast<float>(index) * GoldenRatioConjugate, 1.0f);
        samples.push_back({radius * std::cos(phase), y,
                           radius * std::sin(phase)});
    }
    return samples;
}

void NativeSetDovFrame(const Vec3 &direction, Vec3 *side, Vec3 *up) {
    // GmMat3::SetDOV(dov, 0) starts from world +Y and only falls back to
    // +X when the first cross product is below flt_D1A840 (1e-5).
    Vec3 helper{0.0f, 1.0f, 0.0f};
    // SetDOV crosses the unnormalized input first, then normalizes that
    // transverse vector and the input independently. Normalizing the DOV
    // before the cross changes a transverse component by one ULP at spot
    // shadow texel boundaries.
    Vec3 nativeSide = Cross(direction, helper);
    if (Dot(nativeSide, nativeSide) < 1.0e-5f) {
        helper = {1.0f, 0.0f, 0.0f};
        nativeSide = Cross(direction, helper);
    }
    *side = NativeX87Normalize(nativeSide);
    const Vec3 dov = NativeX87Normalize(direction);
    *up = Cross(dov, *side);
}

struct NativeShadowProjection {
    std::uint32_t shadowMapSize = 2048u;
    Vec3 center;
    Vec3 side;
    Vec3 up;
    Vec3 dov;
    float halfX = 1.0f;
    float halfY = 1.0f;
    float nearZ = -1.0f;
    float farZ = 1.0f;
    float inverseDepthRange = 0.5f;
    float receiverDepthBias = 0.0f;
    long double verticalRasterScaleY = 1.0L;
    long double verticalRasterOffsetY = 0.0L;
    bool hasVerticalRasterProjection = false;
};

AlphaRasterFootprint NativeOrthographicShadowFootprint(
        const NativeShadowProjection &projection, int texelX, int texelY) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    AlphaRasterFootprint footprint{
            projection.side, projection.up, projection.dov,
            (ShadowMapSize - 2.0f) / (2.0f * projection.halfX),
            (ShadowMapSize - 2.0f) / (2.0f * projection.halfY),
            projection.inverseDepthRange,
            0.000009999999747378752f,
            0.69999998807907104f};
    footprint.shadowMapSize = projection.shadowMapSize;
    const Vec3 inverseCenter = projection.center * -1.0f;
    const auto viewRow = [&](const Vec3 &axis) {
        return std::array<float, 4u>{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(inverseCenter, axis, 0.0f)};
    };
    footprint.orthographicViewX = viewRow(projection.side);
    footprint.orthographicViewY = viewRow(projection.up);
    footprint.orthographicViewZ = viewRow(projection.dov);
    footprint.orthographicScaleX = -1.0f / projection.halfX;
    footprint.orthographicScaleY = 1.0f / projection.halfY;
    footprint.orthographicScaleZ = projection.inverseDepthRange;
    footprint.orthographicTranslateZ =
            -projection.nearZ * projection.inverseDepthRange;
    footprint.orthographicVerticalScaleY =
            projection.verticalRasterScaleY;
    footprint.orthographicVerticalOffsetY =
            projection.verticalRasterOffsetY;
    footprint.orthographicExtendedVertical =
            projection.hasVerticalRasterProjection;
    footprint.orthographicTexelX = texelX;
    footprint.orthographicTexelY = texelY;
    footprint.orthographicShaderProjection = true;
    return footprint;
}

LightMapBakePasses::ShadowDraw GpuOrthographicCasterDraw(
        const GpuCasterGroup &group, const AlphaRasterFootprint &footprint,
        const sandbox::PhysicsSandboxRenderScene *meshScene = nullptr) {
    auto draw = GpuCasterDraw(group, meshScene);
    const auto &triangle = *group.triangle;
    const auto row = [](const std::array<float, 4u> &values) {
        return NativeShaderRow{values[0u], values[1u], values[2u], values[3u]};
    };
    const auto values = [](const NativeShaderRow &r) {
        return std::array<float, 4u>{r.x, r.y, r.z, r.w};
    };
    const auto scale = [](const NativeShaderRow &r, float s) {
        return NativeShaderRow{r.x * s, r.y * s, r.z * s, r.w * s};
    };
    NativeShaderRow x = row(footprint.orthographicViewX);
    NativeShaderRow y = row(footprint.orthographicViewY);
    NativeShaderRow z = row(footprint.orthographicViewZ);
    const NativeShaderRow worldY = y;
    if (triangle.hasNativeLocalTransform) {
        x = NativeFloatComposeShaderRow(triangle.nativeWorldTransform, x);
        y = NativeFloatComposeShaderRow(triangle.nativeWorldTransform, y);
        z = NativeFloatComposeShaderRow(triangle.nativeWorldTransform, z);
    }
    x = scale(x, footprint.orthographicScaleX);
    y = scale(y, footprint.orthographicScaleY);
    draw.colorYRow = values(y);
    if (footprint.orthographicExtendedVertical) {
        const auto projected = [&](const Vec3 &basis, float translation, bool offset) {
            long double value = static_cast<long double>(basis.x) * worldY.x;
            value += static_cast<long double>(basis.y) * worldY.y;
            value += static_cast<long double>(basis.z) * worldY.z;
            value += translation;
            value *= footprint.orthographicVerticalScaleY;
            if (offset) value += footprint.orthographicVerticalOffsetY;
            return static_cast<float>(value);
        };
        if (triangle.hasNativeLocalTransform) {
            y = {projected(ToVec3(triangle.nativeWorldTransform.basisX), 0.0f, false),
                 projected(ToVec3(triangle.nativeWorldTransform.basisY), 0.0f, false),
                 projected(ToVec3(triangle.nativeWorldTransform.basisZ), 0.0f, false),
                 projected(ToVec3(triangle.nativeWorldTransform.translation), worldY.w, true)};
        } else {
            y = {projected({1.0f, 0.0f, 0.0f}, 0.0f, false),
                 projected({0.0f, 1.0f, 0.0f}, 0.0f, false),
                 projected({0.0f, 0.0f, 1.0f}, 0.0f, false),
                 projected({}, worldY.w, true)};
        }
    }
    z = scale(z, footprint.orthographicScaleZ);
    z.w += footprint.orthographicTranslateZ;
    z.w += triangle.shadowDepthOffset * footprint.orthographicScaleZ;
    draw.rows[0u] = values(x);
    draw.rows[1u] = values(y);
    draw.rows[2u] = values(z);
    draw.rows[3u] = {0.0f, 0.0f, 0.0f, 1.0f};
    draw.rows[4u] = values(z);
    draw.clockwise = Dot(Cross(footprint.side, footprint.up), footprint.depth) > 0.0f;
    return draw;
}

NativeShadowProjection BuildNativeShadowProjection(
        const NativeAlignedBox &worldBounds, const Vec3 &nativeDov,
        const NativeAlignedBox *fallbackCasterBounds = nullptr,
        std::uint32_t shadowMapSize = 2048u) {
    // CHmsPackLightMap::RenderLightDir/RenderLightAmbientDome copy the HQ-tree
    // world box into CPlugVolumeShadow. Shadow_ComputeWorldPrVolume centers
    // the shadow camera on that box, uses GmMat3::SetDOV(light DOV), transforms
    // the aligned box into light space. PackLightMap's private forced shadow
    // volume has flag 8 set; for its directional lights (including the
    // synthetic ambient-dome light) Shadow_ComputeWorldPrVolume extends the
    // far plane by 5 world units, then expands every frustum edge by
    // abs(edge)*1e-4.
    constexpr float DirectionalFarExtension = 5.0f;
    constexpr float FrustumExpansion = 0.00009999999747378752f;

    NativeShadowProjection result;
    result.shadowMapSize = shadowMapSize;
    result.center = worldBounds.center;
    const Vec3 worldHalfExtent = worldBounds.half;
    result.dov = Normalize(nativeDov);
    NativeSetDovFrame(result.dov, &result.side, &result.up);
    // Shadow_ComputeWorldPrVolume installs SetDOV's forward row with the
    // opposite transverse pair.  The 180-degree rotation is geometrically
    // equivalent away from raster edges, but it determines which shared
    // fixed-point edges satisfy D3D9's top-left fill convention.
    result.side = result.side * -1.0f;
    result.up = result.up * -1.0f;

    const auto transformedHalfExtent = [&](const Vec3 &axis) {
        // GmBoxAligned::SetMult evaluates the Y contribution before X.
        // Direct3D leaves x87 in 24-bit precision, so the addition order is
        // observable in the final orthographic projection scale.
        float value = std::fabs(axis.y) * worldHalfExtent.y;
        value += std::fabs(axis.x) * worldHalfExtent.x;
        value += std::fabs(axis.z) * worldHalfExtent.z;
        return value;
    };
    float halfX = transformedHalfExtent(result.side);
    float halfY = transformedHalfExtent(result.up);
    const float halfZ = transformedHalfExtent(result.dov);
    halfX = std::max(halfX, 1.0e-6f);
    halfY = std::max(halfY, 1.0e-6f);

    float minimumX = -halfX;
    float maximumX = halfX;
    float minimumY = -halfY;
    float maximumY = halfY;
    float minimumZ = -halfZ;
    float maximumZ = halfZ + DirectionalFarExtension;
    minimumX -= std::fabs(minimumX) * FrustumExpansion;
    maximumX += std::fabs(maximumX) * FrustumExpansion;
    minimumY -= std::fabs(minimumY) * FrustumExpansion;
    maximumY += std::fabs(maximumY) * FrustumExpansion;
    minimumZ -= std::fabs(minimumZ) * FrustumExpansion;
    maximumZ += std::fabs(maximumZ) * FrustumExpansion;

    const float width = maximumX - minimumX;
    const float height = maximumY - minimumY;
    result.halfX = std::max(width * 0.5f, 1.0e-6f);
    result.halfY = std::max(height * 0.5f, 1.0e-6f);
    if (result.up.x == 0.0f && result.up.z == 0.0f) {
        const float translation = NativeFloatTransformComponent(
                result.center * -1.0f, result.up, 0.0f);
        float minimum = std::numeric_limits<float>::infinity();
        float maximum = -std::numeric_limits<float>::infinity();
        for (unsigned corner = 0u; corner < 8u; ++corner) {
            const Vec3 point{
                    (corner & 1u) != 0u
                            ? worldBounds.center.x + worldBounds.half.x
                            : worldBounds.center.x - worldBounds.half.x,
                    (corner & 2u) != 0u
                            ? worldBounds.center.y + worldBounds.half.y
                            : worldBounds.center.y - worldBounds.half.y,
                    (corner & 4u) != 0u
                            ? worldBounds.center.z + worldBounds.half.z
                            : worldBounds.center.z - worldBounds.half.z};
            const float projected = NativeFloatTransformComponent(
                    point, result.up, translation);
            minimum = std::min(minimum, projected);
            maximum = std::max(maximum, projected);
        }
        // GmBoxAligned::SetMult retains its centered x87 result until the
        // orthographic matrix consumes it. For the exactly vertical SetDOV
        // frame both reconstructed endpoints land one binary32 step above
        // separately transformed and spilled corners.
        minimum = std::nextafter(
                minimum, std::numeric_limits<float>::infinity());
        maximum = std::nextafter(
                maximum, std::numeric_limits<float>::infinity());
        const long double expandedMinimum =
                static_cast<long double>(minimum) -
                std::fabs(static_cast<long double>(minimum)) *
                        FrustumExpansion;
        const long double expandedMaximum =
                static_cast<long double>(maximum) +
                std::fabs(static_cast<long double>(maximum)) *
                        FrustumExpansion;
        const long double height = expandedMaximum - expandedMinimum;
        result.verticalRasterScaleY = 2.0L / height;
        result.verticalRasterOffsetY =
                -(expandedMaximum + expandedMinimum) / height;
        result.hasVerticalRasterProjection = true;
    }
    result.nearZ = minimumZ;
    result.farZ = maximumZ;
    if (fallbackCasterBounds != nullptr && fallbackCasterBounds->IsValid()) {
        const Vec3 fallbackCenter = fallbackCasterBounds->center;
        const Vec3 fallbackHalfExtent = fallbackCasterBounds->half;
        const float viewZTranslation = NativeFloatTransformComponent(
                result.center * -1.0f, result.dov, 0.0f);
        const float fallbackCenterZ = NativeFloatTransformComponent(
                fallbackCenter, result.dov, viewZTranslation);
        const float fallbackHalfZ = NativeFloatTransformComponent(
                fallbackHalfExtent,
                {std::fabs(result.dov.x), std::fabs(result.dov.y),
                 std::fabs(result.dov.z)},
                0.0f);
        // Shadow_RenderCaster's StaticVision fallback expands only the near
        // plane to the minimum projected collision-corpus bound. The far
        // plane and XY framing remain those of PackLightMap's HQ-tree box.
        result.nearZ = std::min(
                result.nearZ, fallbackCenterZ - fallbackHalfZ);
    }
    const float depthRange = std::max(result.farZ - result.nearZ, 1.0e-6f);
    result.inverseDepthRange = 1.0f / depthRange;

    // Shadow_ComputeDepthRangeAndBias keeps GbxVisualToCameraZ01Custom itself
    // unbiased, but WorldPw01Shadow is a different matrix.  Its Z translation
    // is -v30 where, for PackLightMap's resolved color shadow target,
    //
    //   v23 = (2 / depthRange) /
    //         min(abs(orthoProjectionX), abs(orthoProjectionY))
    //   v30 = 2 * (DepthBias * 7) / (width + height) * v23.
    //
    // PackLightMap constructs its private CHmsShadowGroup with DepthBias=0.3.
    // This receiver-side term is distinct from both the caster color's
    // SlopeInMip addition and D3DRS_DEPTHBIAS used by the raster depth test.
    const float ShadowMapSize = static_cast<float>(shadowMapSize);
    constexpr float PackLightMapDepthBias = 0.30000001192092896f;
    constexpr float NativeDepthBiasScale = 7.0f;
    const float minimumProjectionScale = std::min(
            1.0f / result.halfX, 1.0f / result.halfY);
    const float v23 = 2.0f * result.inverseDepthRange /
            std::max(minimumProjectionScale, 1.0e-12f);
    result.receiverDepthBias =
            2.0f * (PackLightMapDepthBias * NativeDepthBiasScale) /
            (ShadowMapSize + ShadowMapSize) * v23;
    return result;
}

Vec3 NativeShadowLightSpace(
        const NativeShadowProjection &projection, const Vec3 &world) {
    const Vec3 relative = world - projection.center;
    return {Dot(projection.side, relative), Dot(projection.up, relative),
            Dot(projection.dov, relative)};
}

float NativeOrthographicShadowColorDepth(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, int texelX, int texelY,
        std::array<float, 3u> *outputDepthPlane = nullptr) {
    const Vec3 inverseCenter = projection.center * -1.0f;
    const auto viewRow = [&](const Vec3 &axis) {
        return NativeShaderRow{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(
                        inverseCenter, axis, 0.0f)};
    };
    const auto scaledRow = [](const NativeShaderRow &row, float scale) {
        return NativeShaderRow{
                row.x * scale, row.y * scale,
                row.z * scale, row.w * scale};
    };
    NativeShaderRow viewX = viewRow(projection.side);
    NativeShaderRow viewY = viewRow(projection.up);
    NativeShaderRow viewZ = viewRow(projection.dov);
    if (triangle.hasNativeLocalTransform) {
        // Native composes the object transform into the view matrix before
        // applying the orthographic projection. Scaling an already-composed
        // object-to-clip row is algebraically equivalent but not bit exact.
        viewX = NativeFloatComposeShaderRow(
                triangle.nativeWorldTransform, viewX);
        viewY = NativeFloatComposeShaderRow(
                triangle.nativeWorldTransform, viewY);
        viewZ = NativeFloatComposeShaderRow(
                triangle.nativeWorldTransform, viewZ);
    }
    NativeShaderRow clipX = scaledRow(
            viewX, -1.0f / projection.halfX);
    NativeShaderRow clipY = scaledRow(
            viewY, 1.0f / projection.halfY);
    NativeShaderRow clipZ = scaledRow(
            viewZ, projection.inverseDepthRange);
    clipZ.w += -projection.nearZ * projection.inverseDepthRange;
    clipZ.w += triangle.shadowDepthOffset * projection.inverseDepthRange;
    NativeShaderRow clipW{0.0f, 0.0f, 0.0f, 1.0f};
    const std::array<Vec3, 3u> world{{
            triangle.a,
            triangle.a + triangle.edge1,
            triangle.a + triangle.edge2}};
    const std::array<Vec3, 3u> local{{
            triangle.nativeLocalA,
            triangle.nativeLocalA + triangle.nativeLocalEdge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge2}};
    std::array<NativePerspectiveProjectedPoint, 3u> projected{};
    std::array<float, 3u> colorDepth{};
    for (std::size_t vertex = 0u; vertex < projected.size(); ++vertex) {
        const Vec3 &point = triangle.hasNativeLocalTransform
                ? local[vertex]
                : world[vertex];
        const auto dp4 = [&](const NativeShaderRow &row) {
            return NativeShaderDp4(
                    point, {row.x, row.y, row.z}, row.w);
        };
        const float x = dp4(clipX);
        const float y = dp4(clipY);
        const float z = dp4(clipZ);
        const float w = dp4(clipW);
        projected[vertex] = NativeLlvmPipeProjectedPoint(
                x, y, z, w, projection.shadowMapSize);
        colorDepth[vertex] = NativeShaderDp4(
                point, {clipZ.x, clipZ.y, clipZ.z}, clipZ.w);
    }
    std::array<float, 3u> depthPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                projected, colorDepth, &depthPlane)) {
        return std::numeric_limits<float>::infinity();
    }
    if (outputDepthPlane != nullptr) *outputDepthPlane = depthPlane;
    return NativeLlvmPipeEvaluatePlane(
            depthPlane, static_cast<float>(texelX),
            static_cast<float>(texelY));
}

std::array<NativeShaderRow, 3u> NativeOrthographicShadowTextureRows(
        const NativeShadowProjection &projection) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const float BiasScale =
            (ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float BiasTranslate = 0.5f + 0.5f / ShadowMapSize;
    const Vec3 inverseCenter = projection.center * -1.0f;
    const auto viewRow = [&](const Vec3 &axis) {
        return NativeShaderRow{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(
                        inverseCenter, axis, 0.0f)};
    };
    const auto scaledRow = [](const NativeShaderRow &row, float scale) {
        return NativeShaderRow{
                row.x * scale, row.y * scale,
                row.z * scale, row.w * scale};
    };
    const auto textureRow = [BiasTranslate](const NativeShaderRow &row, float scale) {
        return NativeShaderRow{
                row.x * scale, row.y * scale, row.z * scale,
                row.w * scale + BiasTranslate};
    };
    // Native combines the projection and texture-bias scales before applying
    // them to the view rows. The grouping matters at texel boundaries.
    const float textureScaleX =
            (-1.0f / projection.halfX) * BiasScale;
    const float textureScaleY =
            (1.0f / projection.halfY) * -BiasScale;
    NativeShaderRow projectedZ = scaledRow(
            viewRow(projection.dov), projection.inverseDepthRange);
    projectedZ.w +=
            (-projection.nearZ * projection.inverseDepthRange) -
            projection.receiverDepthBias;
    return {{textureRow(viewRow(projection.side), textureScaleX),
             textureRow(viewRow(projection.up), textureScaleY), projectedZ}};
}

Vec2 NativeShadowTexturePixel(
        const NativeShadowProjection &projection, const Vec3 &world) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const auto rows = NativeOrthographicShadowTextureRows(projection);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(world, {row.x, row.y, row.z}, row.w);
    };
    return {dp4(rows[0u]) * ShadowMapSize,
            dp4(rows[1u]) * ShadowMapSize};
}

bool NativeShadowTriangleMayCoverReceiverSample(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, const Vec3 &receiverPosition) {
    const Vec2 receiverPixel = NativeShadowTexturePixel(
            projection, receiverPosition);
    const float sampleX = std::floor(receiverPixel.x) + 0.5f;
    const float sampleY = std::floor(receiverPixel.y) + 0.5f;
    const Vec2 p0 = NativeShadowTexturePixel(projection, triangle.a);
    const Vec2 p1 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge1);
    const Vec2 p2 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge2);

    // Diagnostic-only conservative cull. Any triangle hit by the point-sampled
    // shadow ray must contain the shadow texel center inside its projected
    // vertex AABB. Keep one extra texel on every side so this remains safe for
    // the optional linear-shadow diagnostic and raster edge conventions.
    constexpr float PixelPadding = 1.0f;
    const float minimumX = std::min({p0.x, p1.x, p2.x}) - PixelPadding;
    const float maximumX = std::max({p0.x, p1.x, p2.x}) + PixelPadding;
    const float minimumY = std::min({p0.y, p1.y, p2.y}) - PixelPadding;
    const float maximumY = std::max({p0.y, p1.y, p2.y}) + PixelPadding;
    if (sampleX < minimumX || sampleX > maximumX ||
        sampleY < minimumY || sampleY > maximumY) {
        return false;
    }

    const Vec3 l0 = NativeShadowLightSpace(projection, triangle.a);
    const Vec3 l1 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge1);
    const Vec3 l2 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge2);
    const float minimumZ = std::min({l0.z, l1.z, l2.z});
    const float maximumZ = std::max({l0.z, l1.z, l2.z});
    return maximumZ >= projection.nearZ && minimumZ <= projection.farZ;
}

float NativeShadowProjectedEdgeMarginPixels(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, const Vec3 &receiverPosition) {
    const Vec2 p0 = NativeShadowTexturePixel(projection, triangle.a);
    const Vec2 p1 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge1);
    const Vec2 p2 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge2);
    const Vec2 receiverPixel = NativeShadowTexturePixel(
            projection, receiverPosition);
    const Vec2 sample{
            std::floor(receiverPixel.x) + 0.5f,
            std::floor(receiverPixel.y) + 0.5f};
    const auto lineDistance = [&sample](const Vec2 &a, const Vec2 &b) {
        const float ex = b.x - a.x;
        const float ey = b.y - a.y;
        const float length = std::sqrt(ex * ex + ey * ey);
        if (!(length > 1.0e-12f)) {
            return std::numeric_limits<float>::infinity();
        }
        return std::fabs(ex * (sample.y - a.y) -
                         ey * (sample.x - a.x)) / length;
    };
    return std::min({lineDistance(p0, p1), lineDistance(p1, p2),
                     lineDistance(p2, p0)});
}

float NativeSlopeMipLevelValue(unsigned level) {
    // CVisionViewportDx9::BitmapStdInitAll creates SlopeInMip as a 2048x1
    // D3DFMT_L16 texture with 12 mip levels. Mip zero is 0; mip n>0 is
    // filled with the raw 16-bit pattern 0xffff >> (12-n-1). L16 sampling
    // converts those patterns to unsigned-normalized values. A native device
    // capture confirms format 81 (L16), rather than R16F as previously
    // assumed.
    return NativeShadowSlopeMipValue(level);
}

float NativeHardwareMipLevel(float rho, float maximumLevel) {
    if (!(rho > 1.0f)) return 0.0f;
    int exponent = 0;
    const float mantissa = std::frexp(rho, &exponent) * 2.0f;
    const float squaredMantissa = mantissa * mantissa;
    // The NVIDIA texture unit used by the native D3D9 path approximates
    // log2 from the squared normalized footprint. A controlled L16 mip
    // probe gives these two exact parabolas, joined at sqrt(2).
    const float fractionalLod = squaredMantissa < 2.0f
            ? 0.5f * (squaredMantissa - 1.0f)
            : 0.25f * squaredMantissa;
    return std::clamp(
            static_cast<float>(exponent - 1) + fractionalLod,
            0.0f, maximumLevel);
}

float NativeSlopeMipSampleAtLod(float lod) {
    const unsigned lower = static_cast<unsigned>(std::floor(lod));
    const unsigned upper = std::min(lower + 1u, 11u);
    const float fraction = lod - static_cast<float>(lower);
    const float lowerValue = NativeSlopeMipLevelValue(lower);
    const float upperValue = NativeSlopeMipLevelValue(upper);
    return std::fma(fraction, upperValue - lowerValue, lowerValue);
}

float NativeSlopeMipSample(float rho) {
    return NativeSlopeMipSampleAtLod(
            NativeHardwareMipLevel(rho, 11.0f));
}

float NativeSlopeMipLevelFromSquaredFootprint(float squaredFootprint) {
    if (!(squaredFootprint > 1.0f)) return 0.0f;
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &squaredFootprint, sizeof(bits));
    const int exponent = static_cast<int>((bits >> 23u) & 0xffu) - 128;
    bits = (bits & 0x007fffffu) | 0x3f800000u;
    float mantissa = 0.0f;
    std::memcpy(&mantissa, &bits, sizeof(mantissa));
    return std::clamp(
            (static_cast<float>(exponent) + mantissa) * 0.5f,
            0.0f, 11.0f);
}

float NativeSlopeMipSampleFromQuad(
        float depth00, float depth10, float depth01) {
    static constexpr float SlopeTextureWidth = 2048.0f;
    static constexpr float SlopeTextureHeight = 1.0f;
    constexpr float ShadowBiasConstSlopeY = 1.0499999523162842f;
    // llvmpipe first evaluates t0.x for every helper lane, multiplies each
    // coordinate by c0.y, and only then subtracts adjacent lanes. Its sampler
    // computes the squared footprint directly and derives the approximate LOD
    // from those bits; taking a rounded sqrt and squaring it again moves rare
    // perspective-shadow boundaries by one or two R32F ULPs.
    const float coordinate00 = depth00 * ShadowBiasConstSlopeY;
    const float coordinate10 = depth10 * ShadowBiasConstSlopeY;
    const float coordinate01 = depth01 * ShadowBiasConstSlopeY;
    const float derivativeX = coordinate10 - coordinate00;
    const float derivativeY = coordinate01 - coordinate00;
    const auto squaredFootprint = [](float derivative) {
        const float x = derivative * SlopeTextureWidth;
        const float y = derivative * SlopeTextureHeight;
        return x * x + y * y;
    };
    const float lod = NativeSlopeMipLevelFromSquaredFootprint(
            std::max(squaredFootprint(derivativeX),
                     squaredFootprint(derivativeY)));
    return NativeSlopeMipSampleAtLod(lod);
}

float NativeOrthographicShadowSlopeBias(
        const std::array<float, 3u> &depthPlane, int texelX, int texelY) {
    const int quadX = texelX & ~1;
    const int quadY = texelY & ~1;
    const auto depthAt = [&](int x, int y) {
        return NativeLlvmPipeEvaluatePlane(
                depthPlane, static_cast<float>(x), static_cast<float>(y));
    };
    return NativeSlopeMipSampleFromQuad(
            depthAt(quadX, quadY), depthAt(quadX + 1, quadY),
            depthAt(quadX, quadY + 1));
}

std::uint32_t NativeSpotSampleGridSide(std::uint32_t requestedCount) {
    // Compute2dPoints_Spot keeps sqrt(count) in x87 precision, adds 0.5,
    // converts with the default round-to-nearest mode, then forces the
    // result odd. In particular, the shipped request of 25 becomes 7x7.
    const auto roundedRoot = static_cast<std::uint32_t>(std::nearbyint(
            std::sqrt(static_cast<float>(requestedCount)) + 0.5));
    return 2u * (roundedRoot / 2u) + 1u;
}

Vec3 NativeSpotSamplePosition(
        const sandbox::PhysicsSandboxRenderLight &light,
        std::uint32_t side, std::uint32_t x, std::uint32_t y) {
    if (side <= 1u) return ToVec3(light.position);

    const std::int32_t center = static_cast<std::int32_t>(side - 1u) / 2;
    // RenderLightSpotMulti spills 2 / (side - 1), then the image-radius
    // product. GmVec3::SetMult returns the rotated vector before adding the
    // transform translation, so both stages round to binary32.
    const float normalizedStep = static_cast<float>(
            2.0L / static_cast<long double>(side - 1u));
    const float step = static_cast<float>(
            static_cast<long double>(normalizedStep) * light.imageRadius);
    const float sampleX = static_cast<float>(
            static_cast<long double>(
                    static_cast<std::int32_t>(x) - center) *
            step);
    const float sampleY = static_cast<float>(
            static_cast<long double>(
                    static_cast<std::int32_t>(y) - center) *
            step);
    const Vec3 sample{sampleX, sampleY, 0.0f};
    const Vec3 basisX = ToVec3(light.worldTransform.basisX);
    const Vec3 basisY = ToVec3(light.worldTransform.basisY);
    const Vec3 basisZ = ToVec3(light.worldTransform.basisZ);
    const Vec3 position = ToVec3(light.worldTransform.translation);
    return {
            NativeFloatTransformComponent(
                    sample, {basisX.x, basisY.x, basisZ.x}, position.x),
            NativeFloatTransformComponent(
                    sample, {basisX.y, basisY.y, basisZ.y}, position.y),
            NativeFloatTransformComponent(
                    sample, {basisX.z, basisY.z, basisZ.z}, position.z)};
}

float NativeShadowCasterSlopeBias(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle) {
    static constexpr float SlopeTextureWidth = 2048.0f;
    static constexpr float SlopeTextureHeight = 1.0f;
    const float ShadowMapWidth = static_cast<float>(projection.shadowMapSize);
    const float ShadowMapHeight = static_cast<float>(projection.shadowMapSize);
    const float ShadowViewportWidth = ShadowMapWidth - 2.0f;
    const float ShadowViewportHeight = ShadowMapHeight - 2.0f;

    const Vec3 p0 = NativeShadowLightSpace(projection, triangle.a);
    const Vec3 p1 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge1);
    const Vec3 p2 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge2);
    const float dx1 = p1.x - p0.x;
    const float dy1 = p1.y - p0.y;
    const float dz1 = p1.z - p0.z;
    const float dx2 = p2.x - p0.x;
    const float dy2 = p2.y - p0.y;
    const float dz2 = p2.z - p0.z;
    const float determinant = dx1 * dy2 - dy1 * dx2;
    if (std::fabs(determinant) < 1.0e-12f) return 0.0f;
    const float dzdx = (dz1 * dy2 - dy1 * dz2) / determinant;
    const float dzdy = (dx1 * dz2 - dz1 * dx2) / determinant;

    // StdGpuV shadow mode writes TcDepth as normalized orthographic camera Z.
    // The forced shadow viewport is inset to 2046x2046, so these are the
    // screen-pixel derivatives of that normalized depth.
    const float depthDx = dzdx *
            (2.0f * projection.halfX / ShadowViewportWidth) *
            projection.inverseDepthRange;
    const float depthDy = dzdy *
            (2.0f * projection.halfY / ShadowViewportHeight) *
            projection.inverseDepthRange;

    // StdGpuP shadow mode samples:
    //   tex2D(MapSlopeInMip, TcDepth.x * GbxShadowBiasConstSlope.y)
    // GPU load id 125 is ShadowBiasConstSlope. During shadow casting the
    // viewport points at the active CPlugVolumeShadow, whose CHmsShadowGroup
    // supplies (depthBias, slopeBias * 1.5, 0, 1). PackLightMap sets the
    // group to (0.3, 0.7), hence the exact coordinate multiplier below.
    constexpr float ShadowBiasConstSlopeY = 1.0499999523162842f;
    const float coordinateDx = depthDx * ShadowBiasConstSlopeY;
    const float coordinateDy = depthDy * ShadowBiasConstSlopeY;
    const float rhoX = std::hypot(
            coordinateDx * SlopeTextureWidth,
            coordinateDx * SlopeTextureHeight);
    const float rhoY = std::hypot(
            coordinateDy * SlopeTextureWidth,
            coordinateDy * SlopeTextureHeight);
    const float rho = std::max(rhoX, rhoY);
    // Bitmap-default filter mode 2 resolves to linear min/mag and linear
    // mip interpolation for StdShader 16's SlopeInMip sampler.
    return NativeSlopeMipSample(rho);
}

float NativeShadowSampleDepth(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int texelX, int texelY, bool includeRootVpackerCell,
        bool includeCasterSlopeBias, bool vpackerOnly,
        std::uint32_t ignoredInstance, float rasterPixelCenter,
        const sandbox::PhysicsSandboxRenderScene *mipScene,
        const std::vector<std::uint32_t> *activeMipLevels,
        std::uint32_t *hitTriangle,
        const PreparedOrthographicProjection *prepared = nullptr) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    static const bool diagnosticFullRasterProjection = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") != nullptr;
    const float textureScale = diagnosticFullRasterProjection
            ? -0.5f
            : -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float textureTranslate = diagnosticFullRasterProjection
            ? 0.5f
            : 0.5f / ShadowMapSize + 0.5f;
    const float depthRange = projection.farZ - projection.nearZ;
    texelX = std::clamp(texelX, 0, static_cast<int>(projection.shadowMapSize) - 1);
    texelY = std::clamp(texelY, 0, static_cast<int>(projection.shadowMapSize) - 1);
    if (!diagnosticFullRasterProjection &&
        (texelX == 0 || texelX == static_cast<int>(projection.shadowMapSize) - 1 ||
         texelY == 0 || texelY == static_cast<int>(projection.shadowMapSize) - 1)) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float sampleU =
            (static_cast<float>(texelX) + rasterPixelCenter) / ShadowMapSize;
    const float sampleV =
            (static_cast<float>(texelY) + rasterPixelCenter) / ShadowMapSize;
    const float sampleNdcX =
            (sampleU - textureTranslate) / textureScale;
    const float sampleNdcY =
            (sampleV - textureTranslate) / textureScale;
    const float sampleLightX = sampleNdcX * projection.halfX;
    const float sampleLightY = sampleNdcY * projection.halfY;
    const Vec3 rayOrigin = projection.center +
            projection.side * sampleLightX +
            projection.up * sampleLightY +
            projection.dov * projection.nearZ;

    float hitDistance = depthRange;
    std::uint32_t nearestTriangle = InvalidIndex;
    float depth = 1.0f;
    AlphaRasterFootprint alphaFootprint = prepared != nullptr
            ? prepared->footprint
            : NativeOrthographicShadowFootprint(projection, texelX, texelY);
    alphaFootprint.orthographicTexelX = texelX;
    alphaFootprint.orthographicTexelY = texelY;
    if (bvh.NearestIntersection(
                rayOrigin, projection.dov, 0.0f, depthRange,
                &hitDistance, &nearestTriangle,
                includeRootVpackerCell, vpackerOnly, &alphaFootprint,
                ignoredInstance, mipScene, activeMipLevels, true,
                prepared)) {
        std::array<float, 3u> colorDepthPlane{};
        const float interpolatedDepth = NativeOrthographicShadowColorDepth(
                projection, bvh.Triangles()[nearestTriangle],
                texelX, texelY, &colorDepthPlane);
        const float casterDepth = std::clamp(
                std::isfinite(interpolatedDepth)
                        ? interpolatedDepth
                        : hitDistance * projection.inverseDepthRange,
                0.0f, 1.0f);
        const float slopeBias = includeCasterSlopeBias
                ? std::isfinite(interpolatedDepth)
                        ? NativeOrthographicShadowSlopeBias(
                                  colorDepthPlane, texelX, texelY)
                        : NativeShadowCasterSlopeBias(
                                  projection,
                                  bvh.Triangles()[nearestTriangle])
                : 0.0f;
        // Native's forced shadow pixel shader writes
        //   TcDepth + tex2D(MapSlopeInMip, ...).r
        // into the shadow render texture's color channel.  The D24
        // surface is only the raster depth-test surface and therefore
        // must not quantize the value later sampled as MapShadow.x.
        const float colorDepth = std::min(1.0f, casterDepth + slopeBias);
        // A native device capture confirms that PackLightMap's forced shadow
        // color target resolves to D3DFMT_R32F. Preserve the pixel shader's
        // float result; the independent D24 surface only selects the winner.
        depth = colorDepth;
    }
    if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
    return depth;
}

void NativeShadowSampleDepthTile(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int tileX, int tileY, bool includeCasterSlopeBias,
        float rasterPixelCenter,
        const PreparedOrthographicProjection &prepared,
        std::array<float, PreparedOrthographicProjection::
                                  TileSampleCount> *depths,
        std::array<std::uint32_t, PreparedOrthographicProjection::
                                          TileSampleCount> *hitTriangles) {
    static_assert(PreparedOrthographicProjection::TileSampleCount <= 64u);
    constexpr int TileSize = static_cast<int>(
            PreparedOrthographicProjection::TileSize);
    constexpr std::size_t TileSampleCount =
            PreparedOrthographicProjection::TileSampleCount;
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const float TextureScale =
            -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float TextureTranslate =
            0.5f / ShadowMapSize + 0.5f;
    const float depthRange = projection.farZ - projection.nearZ;
    std::array<Vec3, TileSampleCount> origins{};
    std::array<bool, TileSampleCount> active{};
    depths->fill(1.0f);
    hitTriangles->fill(InvalidIndex);
    for (std::size_t sample = 0u; sample < active.size(); ++sample) {
        const int texelX = tileX * TileSize +
                static_cast<int>(sample % TileSize);
        const int texelY = tileY * TileSize +
                static_cast<int>(sample / TileSize);
        if (texelX == 0 || texelX == static_cast<int>(projection.shadowMapSize) - 1 ||
            texelY == 0 || texelY == static_cast<int>(projection.shadowMapSize) - 1) {
            continue;
        }
        const float sampleU =
                (static_cast<float>(texelX) + rasterPixelCenter) /
                ShadowMapSize;
        const float sampleV =
                (static_cast<float>(texelY) + rasterPixelCenter) /
                ShadowMapSize;
        const float sampleNdcX =
                (sampleU - TextureTranslate) / TextureScale;
        const float sampleNdcY =
                (sampleV - TextureTranslate) / TextureScale;
        const float sampleLightX = sampleNdcX * projection.halfX;
        const float sampleLightY = sampleNdcY * projection.halfY;
        origins[sample] = projection.center +
                projection.side * sampleLightX +
                projection.up * sampleLightY +
                projection.dov * projection.nearZ;
        active[sample] = true;
    }

    std::array<float, TileSampleCount> hitDistances{};
    bvh.NearestOrthographicTile(
            origins, projection.dov, 0.0f, depthRange,
            active, static_cast<std::uint32_t>(tileX),
            static_cast<std::uint32_t>(tileY), prepared,
            &hitDistances, hitTriangles);
    std::array<std::array<float, 3u>, TileSampleCount> colorDepthPlanes{};
    std::array<bool, TileSampleCount> colorDepthPlaneValid{};
    for (std::size_t sample = 0u; sample < active.size(); ++sample) {
        const std::uint32_t nearestTriangle = (*hitTriangles)[sample];
        if (!active[sample] || nearestTriangle == InvalidIndex) continue;
        const int texelX = tileX * TileSize +
                static_cast<int>(sample % TileSize);
        const int texelY = tileY * TileSize +
                static_cast<int>(sample / TileSize);
        std::array<float, 3u> &colorDepthPlane = colorDepthPlanes[sample];
        float interpolatedDepth = std::numeric_limits<float>::infinity();
        for (std::size_t previous = 0u; previous < sample; ++previous) {
            if ((*hitTriangles)[previous] == nearestTriangle &&
                colorDepthPlaneValid[previous]) {
                colorDepthPlane = colorDepthPlanes[previous];
                interpolatedDepth = NativeLlvmPipeEvaluatePlane(
                        colorDepthPlane, static_cast<float>(texelX),
                        static_cast<float>(texelY));
                break;
            }
        }
        if (!std::isfinite(interpolatedDepth)) {
            interpolatedDepth = NativeOrthographicShadowColorDepth(
                    projection, bvh.Triangles()[nearestTriangle],
                    texelX, texelY, &colorDepthPlane);
        }
        colorDepthPlaneValid[sample] = std::isfinite(interpolatedDepth);
        const float casterDepth = std::clamp(
                std::isfinite(interpolatedDepth)
                        ? interpolatedDepth
                        : hitDistances[sample] *
                                projection.inverseDepthRange,
                0.0f, 1.0f);
        const float slopeBias = includeCasterSlopeBias
                ? std::isfinite(interpolatedDepth)
                        ? NativeOrthographicShadowSlopeBias(
                                  colorDepthPlane, texelX, texelY)
                        : NativeShadowCasterSlopeBias(
                                  projection,
                                  bvh.Triangles()[nearestTriangle])
                : 0.0f;
        (*depths)[sample] = std::min(1.0f, casterDepth + slopeBias);
    }
}

void NativeShadowPopulateCachedTile(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int tileX, int tileY, bool includeCasterSlopeBias,
        float rasterPixelCenter,
        const PreparedOrthographicProjection &prepared) {
    constexpr std::uint8_t Computing = 1u;
    constexpr std::uint8_t Computed = 2u;
    std::atomic<std::uint8_t> &state = prepared.shadowTileStates[
            static_cast<std::size_t>(tileY) *
                    prepared.tileCount + tileX];
    std::uint8_t status = state.load(std::memory_order_acquire);
    if (status == 0u && state.compare_exchange_strong(
                                status, Computing,
                                std::memory_order_acq_rel,
                                std::memory_order_acquire)) {
        std::array<float, PreparedOrthographicProjection::TileSampleCount>
                tileDepths{};
        std::array<std::uint32_t,
                   PreparedOrthographicProjection::TileSampleCount>
                tileHits{};
        NativeShadowSampleDepthTile(
                bvh, projection, tileX, tileY, includeCasterSlopeBias,
                rasterPixelCenter, prepared, &tileDepths, &tileHits);
        for (std::size_t sample = 0u; sample < tileDepths.size(); ++sample) {
            std::uint32_t depthBits = 0u;
            std::memcpy(&depthBits, &tileDepths[sample], sizeof(depthBits));
            const std::uint32_t encodedHit =
                    tileHits[sample] == InvalidIndex
                    ? 0u : tileHits[sample] + 1u;
            const std::size_t x = static_cast<std::size_t>(tileX) *
                            PreparedOrthographicProjection::TileSize +
                    (sample % PreparedOrthographicProjection::TileSize);
            const std::size_t y = static_cast<std::size_t>(tileY) *
                            PreparedOrthographicProjection::TileSize +
                    (sample / PreparedOrthographicProjection::TileSize);
            prepared.shadowTexelCache[y * projection.shadowMapSize + x] =
                    (static_cast<std::uint64_t>(encodedHit) << 32u) |
                    depthBits;
        }
        state.store(Computed, std::memory_order_release);
        return;
    }
    while (status != Computed) {
        std::this_thread::yield();
        status = state.load(std::memory_order_acquire);
    }
}

struct NativePreparedShadowQuery {
    int cacheX = 0;
    int cacheY = 0;
    float receiverDepth = 0.0f;
};

void NativeProjectPreparedShadowQueries4(
        const std::array<const Vec3 *, 4u> &positions,
        const std::array<NativeShaderRow, 3u> &rows,
        std::array<NativePreparedShadowQuery, 4u> *queries,
        std::uint32_t shadowMapSize = 2048u) {
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
    const __m128 x = _mm_set_ps(
            positions[3u]->x, positions[2u]->x,
            positions[1u]->x, positions[0u]->x);
    const __m128 y = _mm_set_ps(
            positions[3u]->y, positions[2u]->y,
            positions[1u]->y, positions[0u]->y);
    const __m128 z = _mm_set_ps(
            positions[3u]->z, positions[2u]->z,
            positions[1u]->z, positions[0u]->z);
    const auto dp4 = [&](const NativeShaderRow &row) {
        const __m128 zAndW = _mm_add_ps(
                _mm_mul_ps(z, _mm_set1_ps(row.z)),
                _mm_set1_ps(row.w));
        const __m128 zWy = _mm_add_ps(
                zAndW, _mm_mul_ps(y, _mm_set1_ps(row.y)));
        return _mm_add_ps(zWy, _mm_mul_ps(x, _mm_set1_ps(row.x)));
    };
    const auto floorToInt = [](__m128 value) {
        const __m128i truncated = _mm_cvttps_epi32(value);
        const __m128 truncatedFloat = _mm_cvtepi32_ps(truncated);
        const __m128 below = _mm_cmplt_ps(value, truncatedFloat);
        return _mm_sub_epi32(
                truncated, _mm_and_si128(
                                   _mm_castps_si128(below),
                                   _mm_set1_epi32(1)));
    };
    const __m128 scale = _mm_set1_ps(static_cast<float>(shadowMapSize));
    alignas(16) std::array<std::int32_t, 4u> texelX{};
    alignas(16) std::array<std::int32_t, 4u> texelY{};
    alignas(16) std::array<float, 4u> receiverDepth{};
    _mm_store_si128(
            reinterpret_cast<__m128i *>(texelX.data()),
            floorToInt(_mm_mul_ps(dp4(rows[0u]), scale)));
    _mm_store_si128(
            reinterpret_cast<__m128i *>(texelY.data()),
            floorToInt(_mm_mul_ps(dp4(rows[1u]), scale)));
    _mm_store_ps(receiverDepth.data(), dp4(rows[2u]));
    for (std::size_t index = 0u; index < queries->size(); ++index) {
        (*queries)[index] = {
                std::clamp(texelX[index], 0, static_cast<int>(shadowMapSize) - 1),
                std::clamp(texelY[index], 0, static_cast<int>(shadowMapSize) - 1),
                receiverDepth[index]};
    }
#else
    for (std::size_t index = 0u; index < queries->size(); ++index) {
        const Vec3 &position = *positions[index];
        const auto dp4 = [&](const NativeShaderRow &row) {
            return NativeShaderDp4(
                    position, {row.x, row.y, row.z}, row.w);
        };
        (*queries)[index] = {
                std::clamp(static_cast<int>(std::floor(
                                   dp4(rows[0u]) * shadowMapSize)),
                           0, static_cast<int>(shadowMapSize) - 1),
                std::clamp(static_cast<int>(std::floor(
                                   dp4(rows[1u]) * shadowMapSize)),
                           0, static_cast<int>(shadowMapSize) - 1),
                dp4(rows[2u])};
    }
#endif
}

inline bool NativeShadowVisiblePreparedQuery(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const NativePreparedShadowQuery &query,
        const PreparedOrthographicProjection &prepared,
        std::size_t *lastReadyTile) {
    const int tileX = query.cacheX /
            static_cast<int>(PreparedOrthographicProjection::TileSize);
    const int tileY = query.cacheY /
            static_cast<int>(PreparedOrthographicProjection::TileSize);
    const std::size_t tile = static_cast<std::size_t>(tileY) *
            prepared.tileCount + tileX;
    if (*lastReadyTile != tile) {
        if (prepared.shadowTileStates[tile].load(
                    std::memory_order_acquire) != 2u) {
            NativeShadowPopulateCachedTile(
                    bvh, projection, tileX, tileY, true, 0.5f, prepared);
        }
        *lastReadyTile = tile;
    }
    const std::uint64_t packed = prepared.shadowTexelCache[
            static_cast<std::size_t>(query.cacheY) * projection.shadowMapSize + query.cacheX];
    const std::uint32_t depthBits = static_cast<std::uint32_t>(packed);
    float shadowDepth = 1.0f;
    std::memcpy(&shadowDepth, &depthBits, sizeof(shadowDepth));
    return query.receiverDepth < shadowDepth;
}

inline bool NativeShadowVisiblePrepared(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const Vec3 &receiverPosition,
        const PreparedOrthographicProjection &prepared,
        std::size_t *lastReadyTile) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(
                receiverPosition, {row.x, row.y, row.z}, row.w);
    };
    const int cacheX = std::clamp(
            static_cast<int>(std::floor(
                    dp4(prepared.textureRows[0u]) * ShadowMapSize)),
            0, static_cast<int>(projection.shadowMapSize) - 1);
    const int cacheY = std::clamp(
            static_cast<int>(std::floor(
                    dp4(prepared.textureRows[1u]) * ShadowMapSize)),
            0, static_cast<int>(projection.shadowMapSize) - 1);
    return NativeShadowVisiblePreparedQuery(
            bvh, projection,
            {cacheX, cacheY, dp4(prepared.textureRows[2u])},
            prepared, lastReadyTile);
}

bool NativeShadowVisible(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const Vec3 &receiverPosition, std::uint32_t *hitTriangle = nullptr,
        bool includeRootVpackerCell = true,
        int diagnosticTexelOffsetX = 0,
        int diagnosticTexelOffsetY = 0,
        bool diagnosticIncludeCasterSlopeBias = true,
        bool vpackerOnly = false,
        std::uint32_t ignoredInstance = InvalidIndex,
        float diagnosticRasterPixelCenter = 0.5f,
        const sandbox::PhysicsSandboxRenderScene *mipScene = nullptr,
        const std::vector<std::uint32_t> *activeMipLevels = nullptr,
        const PreparedOrthographicProjection *prepared = nullptr) {
    static const bool noShadow =
            std::getenv("FOREVERVIEWER_LIGHTMAP_NO_SHADOW") != nullptr;
    static const bool fullRasterProjection = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") != nullptr;
    if (noShadow) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return true;
    }
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    // Shadow_ComputeDepthRangeAndBias builds WorldPw01Shadow with the same
    // one-pixel-border mapping used by the shadow render target: scale the
    // projected XY range to width/height-2 and translate by half a texel.
    // Native folds that bias into the world-to-shadow rows before the pixel
    // shader's dp4. Re-evaluating the equivalent light-space divisions moves
    // receivers that lie exactly on a texel boundary to the adjacent sample.
    std::array<NativeShaderRow, 3u> fallbackTextureRows{};
    const std::array<NativeShaderRow, 3u> *textureRowsPointer =
            prepared != nullptr ? &prepared->textureRows : nullptr;
    if (textureRowsPointer == nullptr) {
        fallbackTextureRows = NativeOrthographicShadowTextureRows(projection);
        textureRowsPointer = &fallbackTextureRows;
    }
    const auto &textureRows = *textureRowsPointer;
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(
                receiverPosition, {row.x, row.y, row.z}, row.w);
    };
    const float u = dp4(textureRows[0u]);
    const float v = dp4(textureRows[1u]);

    // CHmsPackLightMap::InitBitmapsAndRaster explicitly sets the forced
    // shadow render texture's default filter to 0 (point). The slope-in-mip
    // texture is the distinct resource configured with filter 2.
    std::uint32_t diagnosticHit = InvalidIndex;
    const int texelX = static_cast<int>(std::floor(u * ShadowMapSize)) +
            diagnosticTexelOffsetX;
    const int texelY = static_cast<int>(std::floor(v * ShadowMapSize)) +
            diagnosticTexelOffsetY;
    const auto sampleDepth = [&]() {
        return NativeShadowSampleDepth(
                bvh, projection, texelX, texelY,
                includeRootVpackerCell, diagnosticIncludeCasterSlopeBias,
                vpackerOnly, ignoredInstance, diagnosticRasterPixelCenter,
                mipScene, activeMipLevels, &diagnosticHit, prepared);
    };
    float shadowDepth = 1.0f;
    const bool cacheable = prepared != nullptr &&
            prepared->shadowTexelCache != nullptr &&
            prepared->shadowTileStates != nullptr &&
            !fullRasterProjection &&
            ignoredInstance == InvalidIndex &&
            diagnosticTexelOffsetX == 0 && diagnosticTexelOffsetY == 0 &&
            diagnosticRasterPixelCenter == 0.5f;
    if (cacheable) {
        const int cacheX = std::clamp(texelX, 0, static_cast<int>(projection.shadowMapSize) - 1);
        const int cacheY = std::clamp(texelY, 0, static_cast<int>(projection.shadowMapSize) - 1);
        const int tileX = cacheX /
                static_cast<int>(PreparedOrthographicProjection::TileSize);
        const int tileY = cacheY /
                static_cast<int>(PreparedOrthographicProjection::TileSize);
        std::atomic<std::uint8_t> &state = prepared->shadowTileStates[
                static_cast<std::size_t>(tileY) *
                        prepared->tileCount + tileX];
        if (state.load(std::memory_order_acquire) != 2u) {
            NativeShadowPopulateCachedTile(
                    bvh, projection, tileX, tileY,
                    diagnosticIncludeCasterSlopeBias,
                    diagnosticRasterPixelCenter, *prepared);
        }
        const std::uint64_t packed = prepared->shadowTexelCache[
                static_cast<std::size_t>(cacheY) * projection.shadowMapSize + cacheX];
        const std::uint32_t depthBits = static_cast<std::uint32_t>(packed);
        std::memcpy(&shadowDepth, &depthBits, sizeof(shadowDepth));
        const std::uint32_t encodedHit = static_cast<std::uint32_t>(
                packed >> 32u);
        diagnosticHit = encodedHit == 0u
                ? InvalidIndex : encodedHit - 1u;
    } else {
        shadowDepth = sampleDepth();
    }
    if (hitTriangle != nullptr) *hitTriangle = diagnosticHit;
    const float receiverDepth = dp4(textureRows[2u]);
    // Lights.Phlsl.Inc.txt: return _TcShadow.z < tex2Dproj(MapShadow,...).x.
    return receiverDepth < shadowDepth;
}

class NativeShadowDepthCache {
public:
    template <typename Compute>
    float Sample(std::uint32_t key, const Compute &compute) const {
        std::call_once(initialized_, [&]() {
            entries_ = std::make_unique<std::atomic<std::uint64_t>[]>(SlotCount);
            for (std::size_t i = 0; i < SlotCount; ++i)
                entries_[i].store(0u, std::memory_order_relaxed);
        });
        const auto tag = key + 1u;
        auto &entry = entries_[key & (SlotCount - 1u)];
        const auto value = entry.load(std::memory_order_relaxed);
        std::uint32_t bits = static_cast<std::uint32_t>(value);
        if (static_cast<std::uint32_t>(value >> 32u) != tag) {
            const float depth = compute();
            std::memcpy(&bits, &depth, sizeof(bits));
            entry.store((static_cast<std::uint64_t>(tag) << 32u) | bits,
                        std::memory_order_relaxed);
        }
        float depth;
        std::memcpy(&depth, &bits, sizeof(depth));
        return depth;
    }

private:
    // Bounded direct mapping avoids retaining a full 8k image for every local
    // sample. Collisions only recompute; the atomic tag/depth pair cannot tear.
    static constexpr std::size_t SlotCount = 32768u;
    mutable std::once_flag initialized_;
    mutable std::unique_ptr<std::atomic<std::uint64_t>[]> entries_;
};

struct NativeSpotShadowProjection {
    std::uint32_t shadowMapSize = 2048u;
    Vec3 position;
    Vec3 side;
    Vec3 up;
    Vec3 dov;
    float leftSlope = -1.0f;
    float rightSlope = 1.0f;
    float bottomSlope = -1.0f;
    float topSlope = 1.0f;
    float nearZ = 0.0f;
    float farZ = 1.0f;
    float inverseDepthRange = 1.0f;
    float receiverDepthBias = 0.0f;
    bool valid = false;
    std::shared_ptr<NativeShadowDepthCache> depthCache;
};

NativeAlignedBox NativeSpotLightBounds(
        const Vec3 &position, const Vec3 &direction,
        float outerCosine, float radius) {
    const auto bounds = NativeWorldSpotRegistrationBounds(
            {{position.x, position.y, position.z}},
            {{direction.x, direction.y, direction.z}}, outerCosine, radius);
    return {{bounds[0], bounds[1], bounds[2]}, {bounds[3], bounds[4], bounds[5]}};
}

bool NativeSpotConeIntersectsSphere(
        const Vec3 &position, const Vec3 &direction,
        float outerCosine, float radius,
        const Vec3 &center, float sphereRadius) {
    const float cosine = std::clamp(outerCosine, -1.0f, 1.0f);
    const float sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
    const Vec3 delta = center - position;
    const float distanceSquared = LengthSquared(delta);
    if (!(sine > 0.0f)) {
        return cosine > 0.0f && Dot(delta, direction) >= 0.0f &&
                distanceSquared <=
                        (radius + sphereRadius) * (radius + sphereRadius);
    }

    // Exact positive-cosine branch of
    // GmSphereCapCone3_Cull_Sphere::IsInterSphere3. Every archived local
    // spot used by the light-map baker takes this branch, but retaining the
    // cap checks matters for objects behind the light and beyond its radius.
    if (cosine > 0.0f) {
        const Vec3 expanded =
                delta + direction * (sphereRadius / sine);
        const float expandedAxial = Dot(direction, expanded);
        if (!(expandedAxial > 0.0f) ||
            LengthSquared(expanded) * cosine * cosine >
                    expandedAxial * expandedAxial) {
            return false;
        }
        const float axial = Dot(delta, direction);
        const float behind = -axial;
        if (behind > 0.0f &&
            behind * behind >= sine * sine * distanceSquared) {
            return sphereRadius * sphereRadius >= distanceSquared;
        }
        const float cappedRadius = radius + sphereRadius;
        return distanceSquared <= cappedRadius * cappedRadius;
    }

    // The native negative-cosine path represents cones wider than a
    // hemisphere. It is not present in the shipped static-light archives;
    // use the same conservative capped-sphere test should custom content
    // supply one.
    return distanceSquared <=
            (radius + sphereRadius) * (radius + sphereRadius);
}

struct NativeVpackerCullObject {
    Aabb bounds;
    Aabb packingGeometryBounds;
    Vec3 center{};
    Vec3 halfExtents{};
    Vec3 planeNormal{};
    float planeDistance = 0.0f;
    std::uint32_t shaderVisibleId = 1u;
    std::uint32_t packingShaderIndex = InvalidIndex;
    std::uint32_t vertexCount = 0u;
    std::uint32_t triangleIndexCount = 0u;
    std::uint32_t packingMode = 0u;
    std::uint32_t packedShadowCount = 1u;
    std::vector<std::uint32_t> sourceInstanceIndices;
    std::vector<std::size_t> sourceRegistrations;
    std::size_t nonMipSourceInstanceCount = 0u;
    bool contributesToShadowBounds = true;
    bool packable = false;
    std::uint32_t packingMeshIndex = InvalidIndex;
    NativeVisualTransform::Pose packingWorld{};
    std::optional<NativeVisualTransform::Pose> packingLocation;
    std::optional<std::size_t> packingIdentityRegistration;
    std::optional<std::uint32_t> packingShaderFlags;
    NativeAlignedBox packingLocalBounds;
};

Aabb NativeVpackerVertexBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::uint32_t meshIndex, const NativeVisualTransform::Pose &pose) {
    Aabb result;
    if (meshIndex >= scene.meshes.size()) return result;
    for (const auto &vertex : scene.meshes[meshIndex].vertices) {
        const auto point = NativeRenderTransformPoint(
                {{vertex.position.x, vertex.position.y, vertex.position.z}}, pose);
        result.Include(Vec3{point[0], point[1], point[2]});
    }
    return result;
}

void NativeVpackerUpdateLocatedBounds(NativeVpackerCullObject &object) {
    const auto &box = object.packingLocalBounds;
    const auto world = NativeRenderTransformBox(
            {{box.center.x, box.center.y, box.center.z,
              box.half.x, box.half.y, box.half.z}}, *object.packingLocation);
    object.center = {world[0], world[1], world[2]};
    object.halfExtents = {world[3], world[4], world[5]};
    object.bounds = NativeAlignedBox{object.center, object.halfExtents}.ToAabb();
    object.packingGeometryBounds = object.bounds;
}

struct NativeVpackerCullCell {
    Aabb bounds;
    std::vector<NativeVpackerCullObject> packed;
    std::vector<NativeVpackerCullObject> ordinary;
    std::vector<NativeVpackerCullObject> mipTrees;
};

struct NativeVpackerCullScene {
    std::vector<NativeVpackerCullCell> cells;
};

using NativeVpackerCellKey = std::array<std::uint32_t, 4u>;

NativeAlignedBox NativeVpackerObjectBounds(
        const sandbox::PhysicsSandboxVpackerObject &object) {
    if (object.hasAlignedBounds) {
        return {ToVec3(object.boundsCenter),
                ToVec3(object.boundsHalfExtents)};
    }
    return NativeAlignedBox::FromMinMax(
            ToVec3(object.boundsMin), ToVec3(object.boundsMax));
}

NativeAlignedBox NativeVpackerPlacementBounds(
        const sandbox::PhysicsSandboxVpackerObject &object) {
    if (!object.hasPackingBounds) return NativeVpackerObjectBounds(object);
    if (object.hasAlignedPackingBounds) {
        return {ToVec3(object.packingBoundsCenter),
                ToVec3(object.packingBoundsHalfExtents)};
    }
    return NativeAlignedBox::FromMinMax(
            ToVec3(object.packingBoundsMin),
            ToVec3(object.packingBoundsMax));
}

NativeVpackerMipRefreshRecord NativeVpackerMipRecord(
        std::uint32_t selectorIndex, const NativeAlignedBox &bounds) {
    return {selectorIndex,
            {bounds.center.x, bounds.center.y, bounds.center.z},
            {bounds.half.x, bounds.half.y, bounds.half.z}};
}

NativeVpackerCellKey NativeVpackerCellForBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeAlignedBox &objectBounds) {
    if (!scene.hasVpackerBounds) return {1u, 0u, 0u, 0u};

    const Vec3 center = objectBounds.center;
    const Vec3 halfExtents = objectBounds.half;
    const NativeAlignedBox grid = NativeAlignedBox::FromMinMax(
            ToVec3(scene.vpackerBoundsMin),
            ToVec3(scene.vpackerBoundsMax));
    const Vec3 gridMinimum = grid.MinimumCorner();
    const Vec3 gridHalfExtents = grid.half;
    const unsigned levelX = scene.vpackerLevelX;
    const unsigned levelY = scene.vpackerLevelY;
    const unsigned levelZ = scene.vpackerLevelZ;
    const unsigned levelCount = std::max({levelX, levelY, levelZ}) + 1u;
    const float finestHalfX = gridHalfExtents.x /
            static_cast<float>(1u << levelX);
    const float finestHalfY = gridHalfExtents.y /
            static_cast<float>(1u << levelY);
    const float finestHalfZ = gridHalfExtents.z /
            static_cast<float>(1u << levelZ);
    const float ratioX = (1.0f / finestHalfX) * halfExtents.x;
    const float ratioY = (1.0f / finestHalfY) * halfExtents.y;
    const float ratioZ = (1.0f / finestHalfZ) * halfExtents.z;
    const float ratio = std::max({ratioX, ratioY, ratioZ});
    unsigned levelIndex = 0u;
    if (ratio >= 1.0f) {
        static const float NativeInverseLn2 =
                1.0f / static_cast<float>(std::log(2.0));
        const float logarithm = static_cast<float>(
                std::log(static_cast<double>(ratio)));
        const float logarithmBase2 = logarithm * NativeInverseLn2;
        const float roundedLevel = logarithmBase2 + 0.5f;
        levelIndex = static_cast<unsigned>(std::nearbyint(roundedLevel));
    }
    if (levelIndex >= levelCount) return {1u, 0u, 0u, 0u};

    const unsigned countX = std::max(1u, (1u << levelX) >> levelIndex);
    const unsigned countY = std::max(1u, (1u << levelY) >> levelIndex);
    const unsigned countZ = std::max(1u, (1u << levelZ) >> levelIndex);
    const auto cellIndex = [](float coordinate, float minimum,
                              float halfExtent, unsigned count) {
        const float cellWidth = 2.0f * halfExtent;
        const float inverseCellSize =
                static_cast<float>(count) / cellWidth;
        const float delta = coordinate - minimum;
        const float product = inverseCellSize * delta;
        const float index = product - 0.5f;
        // TMUF uses x87 FISTP under its default round-to-nearest mode. This
        // intentionally sends centers just outside the loose-octree box to
        // the root cell instead of truncating them into an edge cell.
        return static_cast<int>(std::nearbyint(index));
    };
    const int x = cellIndex(center.x, gridMinimum.x,
                            gridHalfExtents.x, countX);
    const int y = cellIndex(center.y, gridMinimum.y,
                            gridHalfExtents.y, countY);
    const int z = cellIndex(center.z, gridMinimum.z,
                            gridHalfExtents.z, countZ);
    if (x < 0 || y < 0 || z < 0 || x >= static_cast<int>(countX) ||
        y >= static_cast<int>(countY) || z >= static_cast<int>(countZ)) {
        return {1u, 0u, 0u, 0u};
    }
    return {levelIndex + 2u, static_cast<std::uint32_t>(x),
            static_cast<std::uint32_t>(y),
            static_cast<std::uint32_t>(z)};
}

NativeVpackerCellKey NativeVpackerCellForObject(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxVpackerObject &object) {
    return NativeVpackerCellForBounds(
            scene, NativeVpackerPlacementBounds(object));
}

NativeAlignedBox NativeVpackerLightBounds(
        const sandbox::PhysicsSandboxRenderLight &light) {
    float radius = 0.0f;
    if ((light.flags & 1u) != 0u && light.radius > radius) radius = light.radius;
    if ((light.flags & 8u) != 0u && light.specularRadius > radius) radius = light.specularRadius;
    if ((light.flags & 4u) != 0u && light.shadowRadius > radius) radius = light.shadowRadius;
    const Vec3 position = ToVec3(light.position);
    return light.type == sandbox::PhysicsSandboxRenderLightType::Spot
            ? NativeSpotLightBounds(position, ToVec3(light.worldTransform.basisZ), light.outerCosine, radius)
            : NativeAlignedBox{position, {radius, radius, radius}};
}

std::optional<NativeWorldGridBounds> BuildNativeVpackerGridBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::unordered_set<std::uint32_t> &linkedMipSelectors) {
    struct Event {
        std::uint64_t sequence;
        std::uint32_t component;
        std::uint64_t corpus;
        std::uint64_t order;
        bool remove;
        bool direct;
        bool parentMip;
        NativeVpackerCellKey key;
        NativeWorldGridBox bounds;
        std::uint16_t visibilityFlags;
        bool light = false;
        bool spot = false;
        std::uint32_t lightIndex = 0u;
    };
    std::vector<Event> events;
    const bool history = !scene.vpackerHistory.empty();
    std::set<NativeVpackerCellKey> lightCells;
    for (const auto &light : scene.lights) {
        if (scene.hasVpackerLightHistory) break;
        if (!light.visible || light.dynamicVehicle ||
            (light.nightOnly && !scene.nightLightsEnabled) ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        const auto key = NativeVpackerCellForBounds(scene, NativeVpackerLightBounds(light));
        // AddNewLight can materialize an intermediate ancestor and change
        // union order. Finest/outside light cells have no such descendants.
        if (key[0] > 2u) return std::nullopt;
        lightCells.insert(key);
    }
    const auto count = history ? scene.vpackerHistory.size() : scene.vpackerObjects.size();
    for (std::size_t index = 0; index < count; ++index) {
        const auto *registration = history ? &scene.vpackerHistory[index] : nullptr;
        const auto &object = registration ? registration->object : scene.vpackerObjects[index];
        NativeAlignedBox bounds = NativeVpackerPlacementBounds(object);
        if (object.mipRecord) {
            if (object.hasNativeMipRecord) {
                if (!object.directMipRecord) continue;
                bounds = {ToVec3(object.mipRecordBoundsCenter),
                          ToVec3(object.mipRecordBoundsHalfExtents)};
            } else {
                // Older synthetic scenes can resolve live records, but a
                // retired selector's identity/bounds must not be guessed.
                if (registration && registration->removed) return std::nullopt;
                if (linkedMipSelectors.count(object.mipSelectorIndex)) continue;
                if (object.mipSelectorIndex >= scene.mipSelectors.size()) return std::nullopt;
                const auto &selector = scene.mipSelectors[object.mipSelectorIndex];
                if (!selector.hasAlignedBounds) return std::nullopt;
                bounds = {ToVec3(selector.boundsCenter), ToVec3(selector.boundsHalfExtents)};
            }
        }
        const auto key = NativeVpackerCellForBounds(scene, bounds);
        Event event{registration ? registration->added : 0u,
                registration ? registration->componentOrder : 0u,
                registration ? registration->corpusOrder : 0u, index, false,
                object.mipRecord, !object.incrementsPackedShadowCount, key,
                {{bounds.center.x, bounds.center.y, bounds.center.z,
                  bounds.half.x, bounds.half.y, bounds.half.z}},
                static_cast<std::uint16_t>(object.shaderVisibleId)};
        events.push_back(event);
        if (registration && registration->removed && !object.mipRecord) {
            event.sequence = *registration->removed;
            event.component = 0u;
            event.corpus = 0u;
            event.order = registration->removalOrder;
            event.remove = true;
            events.push_back(event);
        }
    }
    if (scene.hasVpackerLightHistory) {
        for (std::size_t index = 0u; index < scene.vpackerLightHistory.size(); ++index) {
            const auto &registration = scene.vpackerLightHistory[index];
            const auto &light = registration.light;
            if (!light.visible || light.dynamicVehicle ||
                (light.nightOnly && !scene.nightLightsEnabled) ||
                light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
            const auto bounds = NativeVpackerLightBounds(light);
            Event event{registration.added, registration.componentOrder, registration.corpusOrder,
                    index, false, false, false, NativeVpackerCellForBounds(scene, bounds),
                    {{bounds.center.x, bounds.center.y, bounds.center.z,
                      bounds.half.x, bounds.half.y, bounds.half.z}}, 0u, true,
                    light.type == sandbox::PhysicsSandboxRenderLightType::Spot,
                    static_cast<std::uint32_t>(index)};
            events.push_back(event);
            if (registration.removed) {
                event.sequence = *registration.removed;
                event.component = 0u;
                event.corpus = 0u;
                event.remove = true;
                events.push_back(event);
            }
        }
    }
    std::stable_sort(events.begin(), events.end(), [](const auto &a, const auto &b) {
        return std::tie(a.sequence, a.component, a.corpus, a.light, a.direct, a.order) <
                std::tie(b.sequence, b.component, b.corpus, b.light, b.direct, b.order);
    });
    NativeWorldGridBounds result(
            std::array<std::uint32_t, 3>{scene.vpackerLevelX, scene.vpackerLevelY, scene.vpackerLevelZ});
    for (const auto &event : events) {
        if (event.light) {
            if (event.remove) result.RemoveLight(event.key, event.lightIndex, event.spot);
            else result.AddLight(event.key, event.bounds, event.lightIndex, event.spot);
            continue;
        }
        if (event.remove) {
            const auto *cell = result.Find(event.key);
            // A light can keep the last physical member's cell alive. Do not
            // guess that lifetime without a transported light event stream.
            if (cell && cell->physicalCount == 1u && lightCells.count(event.key))
                return std::nullopt;
            result.RemoveObject(event.key);
        }
        else if (event.direct) result.AddDirectMip(event.key, event.bounds);
        else result.AddObject(event.key, event.bounds, event.parentMip, event.visibilityFlags);
    }
    return result;
}

bool NativeVpackerPlanesMatch(const NativeVpackerCullObject &left,
                              const NativeVpackerCullObject &right) {
    return Dot(left.planeNormal, right.planeNormal) >= 0.99000001f &&
            std::fabs(left.planeDistance - right.planeDistance) <= 0.1f;
}

bool NativeVpackerObjectsCanMerge(const NativeVpackerCullObject &left,
                                  const NativeVpackerCullObject &right) {
    return left.packable && right.packable &&
            left.packingShaderIndex != InvalidIndex &&
            left.packingShaderIndex == right.packingShaderIndex &&
            (right.packingMode != 2u ||
             NativeVpackerPlanesMatch(left, right));
}

NativeVpackerCullScene BuildNativeVpackerCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    NativeVpackerCullScene result;
    std::map<NativeVpackerCellKey, std::size_t> cellIndices;
    struct Event {
        std::uint64_t sequence;
        std::uint32_t component;
        std::uint64_t order;
        std::size_t registration;
        bool remove;
    };
    std::vector<Event> events;
    const bool hasHistory = !scene.vpackerHistory.empty();
    if (hasHistory) {
        for (std::size_t i = 0u; i < scene.vpackerHistory.size(); ++i) {
            const auto &registration = scene.vpackerHistory[i];
            events.push_back({registration.added, registration.componentOrder, i, i, false});
            if (registration.removed) {
                events.push_back({*registration.removed, 0u,
                                  registration.removalOrder, i, true});
            }
        }
        std::stable_sort(events.begin(), events.end(), [](const auto &a, const auto &b) {
            return std::tie(a.sequence, a.component, a.order) <
                    std::tie(b.sequence, b.component, b.order);
        });
    } else {
        for (std::size_t i = 0u; i < scene.vpackerObjects.size(); ++i) {
            events.push_back({i, 0u, i, i, false});
        }
    }
    for (const auto &event : events) {
        const auto *registration = hasHistory
                ? &scene.vpackerHistory[event.registration] : nullptr;
        const auto &source = registration != nullptr
                ? registration->object : scene.vpackerObjects[event.registration];
        const NativeVpackerCellKey key =
                NativeVpackerCellForObject(scene, source);
        const auto [entry, inserted] = cellIndices.try_emplace(
                key, result.cells.size());
        if (inserted) result.cells.emplace_back();
        NativeVpackerCullCell &cell = result.cells[entry->second];
        if (event.remove) {
            const auto contains = [&](const NativeVpackerCullObject &object) {
                return std::find(object.sourceRegistrations.begin(),
                                 object.sourceRegistrations.end(), event.registration) !=
                        object.sourceRegistrations.end();
            };
            const auto removeWhole = [&](auto &objects) {
                const auto found = std::find_if(objects.begin(), objects.end(), contains);
                if (found == objects.end()) return false;
                *found = std::move(objects.back());
                objects.pop_back();
                return true;
            };
            if (source.mipRecord) {
                removeWhole(cell.mipTrees);
                continue;
            }
            const auto packed = std::find_if(cell.packed.begin(), cell.packed.end(), contains);
            if (packed == cell.packed.end()) {
                removeWhole(cell.ordinary);
                continue;
            }
            // Vtable +0xcc is GetTriangleIndexsCount(nullptr), not an index
            // pointer. Native tests both counts, including empty sources.
            if (packed->vertexCount == source.packingVertexCount &&
                packed->triangleIndexCount == source.packingTriangleIndexCount) {
                removeWhole(cell.packed);
                continue;
            }
            // SubObject/SubMerge retain the packed visual and its accumulated
            // bounds after partial removal, including a surviving singleton.
            packed->vertexCount -= source.packingVertexCount;
            packed->triangleIndexCount -= source.packingTriangleIndexCount;
            packed->packedShadowCount -= source.incrementsPackedShadowCount ? 1u : 0u;
            packed->sourceRegistrations.erase(std::find(
                    packed->sourceRegistrations.begin(), packed->sourceRegistrations.end(),
                    event.registration));
            for (const auto instance : registration->sourceInstanceIndices) {
                const auto found = std::find(packed->sourceInstanceIndices.begin(),
                                            packed->sourceInstanceIndices.end(), instance);
                if (found != packed->sourceInstanceIndices.end()) {
                    if (source.incrementsPackedShadowCount) --packed->nonMipSourceInstanceCount;
                    packed->sourceInstanceIndices.erase(found);
                }
            }
            continue;
        }

        NativeVpackerCullObject object;
        object.sourceRegistrations.push_back(event.registration);
        object.bounds = {ToVec3(source.boundsMin), ToVec3(source.boundsMax)};
        object.packingGeometryBounds = object.bounds;
        if (source.hasAlignedBounds) {
            object.center = ToVec3(source.boundsCenter);
            object.halfExtents = ToVec3(source.boundsHalfExtents);
        } else {
            object.center = (object.bounds.minimum + object.bounds.maximum) *
                    0.5f;
            object.halfExtents =
                    (object.bounds.maximum - object.bounds.minimum) * 0.5f;
        }
        object.planeNormal = {source.packingPlaneY.x,
                              source.packingPlaneY.y,
                              source.packingPlaneY.z};
        object.planeDistance = source.packingPlaneY.w;
        object.shaderVisibleId = source.shaderVisibleId;
        object.packingShaderIndex = source.packingShaderIndex;
        object.packingShaderFlags = source.packingShaderFlags;
        object.vertexCount = source.packingVertexCount;
        object.triangleIndexCount = source.packingTriangleIndexCount;
        object.packingMode = source.packingMode;
        object.packedShadowCount =
                source.incrementsPackedShadowCount ? 1u : 0u;
        if (registration != nullptr) {
            object.sourceInstanceIndices = registration->sourceInstanceIndices;
        } else if (source.mipRecord &&
            source.mipSelectorIndex != InvalidIndex) {
            for (std::uint32_t instanceIndex = 0u;
                 instanceIndex < scene.instances.size(); ++instanceIndex) {
                const auto &instance = scene.instances[instanceIndex];
                if (std::any_of(
                            instance.mipBindings.begin(),
                            instance.mipBindings.end(),
                            [&](const auto &binding) {
                                return binding.selectorIndex ==
                                                source.mipSelectorIndex &&
                                        binding.level == 0u;
                            })) {
                    object.sourceInstanceIndices.push_back(instanceIndex);
                }
            }
        } else if (source.sourceInstanceIndex < scene.instances.size()) {
            object.sourceInstanceIndices.push_back(
                    source.sourceInstanceIndex);
        }
        if (source.incrementsPackedShadowCount) {
            object.nonMipSourceInstanceCount =
                    object.sourceInstanceIndices.size();
        }
        object.contributesToShadowBounds =
                source.contributesToShadowBounds;
        if (const char *trace = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CULL_RECEIVER_INSTANCE")) {
            const auto index = static_cast<std::size_t>(std::strtoul(trace, nullptr, 10));
            if (index < scene.instances.size()) {
                const auto &instance = scene.instances[index];
                const bool related = std::find(object.sourceInstanceIndices.begin(),
                        object.sourceInstanceIndices.end(), index) != object.sourceInstanceIndices.end() ||
                        (source.mipRecord && std::any_of(instance.mipBindings.begin(),
                        instance.mipBindings.end(), [&](const auto &binding) {
                            return binding.selectorIndex == source.mipSelectorIndex && binding.level == 0u;
                        }));
                if (related) {
                    std::fprintf(stderr, "standalone receiver cull object instance=%zu source=%u mip=%u selector=%u flags=%x contributes=%u count=%u includes=%u bounds=%g,%g,%g:%g,%g,%g\n",
                        index, source.sourceInstanceIndex, source.mipRecord, source.mipSelectorIndex,
                        object.shaderVisibleId, object.contributesToShadowBounds, object.packedShadowCount,
                        std::find(object.sourceInstanceIndices.begin(), object.sourceInstanceIndices.end(), index) != object.sourceInstanceIndices.end(),
                        object.bounds.minimum.x, object.bounds.minimum.y, object.bounds.minimum.z,
                        object.bounds.maximum.x, object.bounds.maximum.y, object.bounds.maximum.z);
                }
            }
        }
        object.packable = source.packable &&
                (source.packingMode == 0u || source.packingMode == 2u) &&
                key[0] >= 2u;
        const auto *instance = source.sourceInstanceIndex < scene.instances.size()
                ? &scene.instances[source.sourceInstanceIndex] : nullptr;
        const auto meshIndex = registration != nullptr ? registration->meshIndex
                : instance != nullptr ? instance->meshIndex : InvalidIndex;
        if (object.packable && meshIndex < scene.meshes.size()) {
                const auto &mesh = scene.meshes[meshIndex];
                const auto &world = registration != nullptr
                        ? registration->worldTransform : instance->worldTransform;
                const std::array<float, 12u> nativeWorld{{
                        world.basisX.x, world.basisY.x, world.basisZ.x,
                        world.basisX.y, world.basisY.y, world.basisZ.y,
                        world.basisX.z, world.basisY.z, world.basisZ.z,
                        world.translation.x, world.translation.y,
                        world.translation.z}};
                if (!mesh.sprite && !mesh.hasPosition1 && !mesh.vertices.empty()) {
                    object.packingMeshIndex = meshIndex;
                    object.packingWorld = nativeWorld;
                }
                // SetMerge/AddMerge use CPU point transforms, not raster DP4.
                const Aabb vertexBounds = NativeVpackerVertexBounds(
                        scene, meshIndex, nativeWorld);
                if (vertexBounds.IsValid()) {
                    object.packingGeometryBounds = vertexBounds;
                }
        }
        cell.bounds.Include(object.bounds);

        if (source.mipRecord) {
            cell.mipTrees.push_back(std::move(object));
            continue;
        }
        if (object.packable) {
            auto packed = std::find_if(
                    cell.packed.begin(), cell.packed.end(),
                    [&](const NativeVpackerCullObject &candidate) {
                        return NativeVpackerObjectsCanMerge(candidate, object);
                    });
            if (packed != cell.packed.end()) {
                // AddObject (005594c0) commits to the first shader/plane
                // match. Its 0xffff overflow branch jumps directly to the
                // ordinary list instead of looking for another merge peer.
                if (packed->vertexCount + object.vertexCount > 0xffffu) {
                    cell.ordinary.push_back(std::move(object));
                    continue;
                }
                if (packed->packingLocation && object.packingMeshIndex != InvalidIndex) {
                    const auto relative = NativeVisualTransform::Compose(
                            object.packingWorld,
                            NativeCameraView::Inverse(*packed->packingLocation));
                    Aabb geometryBounds = packed->packingLocalBounds.ToAabb();
                    geometryBounds.Include(NativeVpackerVertexBounds(
                            scene, object.packingMeshIndex, relative));
                    packed->packingLocalBounds = NativeAlignedBox::FromAabb(geometryBounds);
                    NativeVpackerUpdateLocatedBounds(*packed);
                } else {
                    Aabb geometryBounds = packed->bounds;
                    geometryBounds.Include(object.packingGeometryBounds);
                    const NativeAlignedBox aligned =
                            NativeAlignedBox::FromAabb(geometryBounds);
                    packed->center = aligned.center;
                    packed->halfExtents = aligned.half;
                    packed->bounds = aligned.ToAabb();
                    packed->packingGeometryBounds = packed->bounds;
                    packed->packingLocation.reset();
                }
                packed->vertexCount += object.vertexCount;
                packed->triangleIndexCount += object.triangleIndexCount;
                packed->sourceRegistrations.insert(packed->sourceRegistrations.end(),
                        object.sourceRegistrations.begin(), object.sourceRegistrations.end());
                packed->packedShadowCount += object.packedShadowCount;
                // AddObject (00559db5) inserts non-MIP sources before the
                // MIP tail. Count transported instances separately because
                // synthetic or unresolved objects need not have one.
                packed->sourceInstanceIndices.insert(
                        object.packedShadowCount != 0u
                                ? packed->sourceInstanceIndices.begin() +
                                          packed->nonMipSourceInstanceCount
                                : packed->sourceInstanceIndices.end(),
                        object.sourceInstanceIndices.begin(),
                        object.sourceInstanceIndices.end());
                packed->nonMipSourceInstanceCount +=
                        object.nonMipSourceInstanceCount;
                packed->contributesToShadowBounds =
                        packed->contributesToShadowBounds ||
                        object.contributesToShadowBounds;
                continue;
            }
            auto ordinary = std::find_if(
                    cell.ordinary.begin(), cell.ordinary.end(),
                    [&](const NativeVpackerCullObject &candidate) {
                        return NativeVpackerObjectsCanMerge(candidate, object);
                    });
            if (ordinary != cell.ordinary.end()) {
                NativeVpackerCullObject merged = *ordinary;
                // AddNewPacked (00558ff0) receives the incoming shader.
                merged.packingShaderFlags = object.packingShaderFlags;
                Aabb geometryBounds = merged.packingGeometryBounds;
                geometryBounds.Include(object.packingGeometryBounds);
                const NativeAlignedBox aligned =
                        NativeAlignedBox::FromAabb(geometryBounds);
                merged.center = aligned.center;
                merged.halfExtents = aligned.half;
                merged.bounds = aligned.ToAabb();
                merged.packingGeometryBounds = merged.bounds;
                if (object.packingMode == 2u &&
                    ordinary->packingMeshIndex != InvalidIndex &&
                    object.packingMeshIndex != InvalidIndex) {
                    // AddObject (005594c0) retains the incoming source's frame.
                    // SetMerge builds local vertices; UpdateBBoxAndFaceCull
                    // transforms that stored box only after the merge.
                    merged.packingLocation = object.packingWorld;
                    merged.packingIdentityRegistration = event.registration;
                    const auto relative = NativeVisualTransform::Compose(
                            ordinary->packingWorld,
                            NativeCameraView::Inverse(object.packingWorld));
                    const NativeVisualTransform::Pose identity{{
                            1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
                    Aabb localBounds = NativeVpackerVertexBounds(
                            scene, ordinary->packingMeshIndex, relative);
                    const Aabb addedBounds = NativeVpackerVertexBounds(
                            scene, object.packingMeshIndex, identity);
                    if (ordinary->packedShadowCount == 0u) {
                        Aabb orderedBounds = addedBounds;
                        orderedBounds.Include(localBounds);
                        localBounds = orderedBounds;
                    } else {
                        localBounds.Include(addedBounds);
                    }
                    merged.packingLocalBounds = NativeAlignedBox::FromAabb(localBounds);
                    merged.planeNormal = object.planeNormal;
                    merged.planeDistance = object.planeDistance;
                    NativeVpackerUpdateLocatedBounds(merged);
                }
                merged.vertexCount += object.vertexCount;
                merged.triangleIndexCount += object.triangleIndexCount;
                merged.sourceRegistrations.insert(merged.sourceRegistrations.end(),
                        object.sourceRegistrations.begin(), object.sourceRegistrations.end());
                // The initial pair (0055a07c) puts the existing source in
                // slot 1 if it has a MIP parent, even when both sources do.
                merged.sourceInstanceIndices.insert(
                        merged.packedShadowCount == 0u
                                ? merged.sourceInstanceIndices.begin()
                                : merged.sourceInstanceIndices.end(),
                        object.sourceInstanceIndices.begin(),
                        object.sourceInstanceIndices.end());
                merged.packedShadowCount += object.packedShadowCount;
                merged.nonMipSourceInstanceCount +=
                        object.nonMipSourceInstanceCount;
                merged.contributesToShadowBounds =
                        merged.contributesToShadowBounds ||
                        object.contributesToShadowBounds;
                *ordinary = std::move(cell.ordinary.back());
                cell.ordinary.pop_back();
                cell.packed.push_back(std::move(merged));
                continue;
            }
        }
        cell.ordinary.push_back(std::move(object));
    }
    return result;
}

NativeAlignedBox NativeAllTreesHqShadowBounds(
        const NativeVpackerCullScene &scene,
        std::uint64_t *includedObjectCount = nullptr) {
    NativeAlignedBox result;
    const auto includeObjects = [&](const auto &objects,
                                    bool requirePackedShadowCount) {
        for (const NativeVpackerCullObject &object : objects) {
            if ((requirePackedShadowCount && object.packedShadowCount == 0u) ||
                !object.contributesToShadowBounds ||
                (object.shaderVisibleId & 0x1318u) != 0x1000u) {
                continue;
            }
            result.Include(NativeAlignedBox{
                    object.center, object.halfExtents});
            if (includedObjectCount != nullptr) ++*includedObjectCount;
        }
    };
    for (const NativeVpackerCullCell &cell : scene.cells) {
        // CullOrAllTreeHqCell visits the material-packed objects first, then
        // ordinary AddTree objects, then the quality-0 AddTreeMip records.
        // GmBoxAligned::Union recenters after every object, so preserving
        // this traversal order is observable at float boundaries.
        includeObjects(cell.packed, true);
        includeObjects(cell.ordinary, false);
        includeObjects(cell.mipTrees, false);
    }
    return result;
}

std::unordered_set<std::uint32_t> NativeVpackerPackedInstances(
        const NativeVpackerCullScene &scene) {
    std::unordered_set<std::uint32_t> result;
    for (const auto &cell : scene.cells) {
        for (const auto &object : cell.packed) {
            result.insert(object.sourceInstanceIndices.begin(),
                          object.sourceInstanceIndices.end());
        }
    }
    return result;
}

NativeAlignedBox NativeSpotReceiverBounds(
        const NativeVpackerCullScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const Vec3 &samplePosition,
        std::unordered_set<std::uint32_t> *receiverInstances,
        NativeAlignedBox *accumulatedBounds = nullptr,
        std::unordered_set<const NativeVpackerCullObject *> *
                accumulatedObjects = nullptr) {
    NativeAlignedBox bounds;
    const Vec3 direction = Normalize(ToVec3(light.direction));
    const char *traceIndex = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CULL_RECEIVER_INSTANCE");
    const char *traceSource = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CULL_LIGHT_SOURCE");
    const auto traceInstance = traceIndex ? std::strtoul(traceIndex, nullptr, 10) : InvalidIndex;
    const bool trace = traceIndex && (!traceSource || light.sourcePath.find(traceSource) != std::string::npos);
    for (const auto &cell : scene.cells) {
        if (!cell.bounds.IsValid()) continue;
        const Vec3 cellCenter =
                (cell.bounds.minimum + cell.bounds.maximum) * 0.5f;
        const float cellRadius = Length(
                (cell.bounds.maximum - cell.bounds.minimum) * 0.5f);
        const bool cellIntersects = NativeSpotConeIntersectsSphere(
                    samplePosition, direction, light.outerCosine,
                    light.radius, cellCenter, cellRadius);
        if (trace) {
            const auto traceObjects = [&](const auto &objects, const char *kind) {
                for (const auto &object : objects) {
                    if (std::find(object.sourceInstanceIndices.begin(), object.sourceInstanceIndices.end(), traceInstance) == object.sourceInstanceIndices.end()) continue;
                    const bool objectIntersects = NativeSpotConeIntersectsSphere(samplePosition,
                            direction, light.outerCosine, light.radius, object.center, Length(object.halfExtents));
                    std::fprintf(stderr, "standalone receiver cull query instance=%lu source=%s sample=%g,%g,%g kind=%s cell=%u object=%u flags=%x contributes=%u count=%u\n",
                            traceInstance, light.sourcePath.c_str(), samplePosition.x, samplePosition.y, samplePosition.z,
                            kind, cellIntersects, objectIntersects, object.shaderVisibleId,
                            object.contributesToShadowBounds, object.packedShadowCount);
                }
            };
            traceObjects(cell.packed, "packed");
            traceObjects(cell.ordinary, "ordinary");
            traceObjects(cell.mipTrees, "mip");
        }
        if (!cellIntersects) {
            continue;
        }
        const auto include = [&](const NativeVpackerCullObject &object,
                                 bool usesPackedShadowCount) {
            if ((usesPackedShadowCount && object.packedShadowCount == 0u) ||
                !object.contributesToShadowBounds ||
                (object.shaderVisibleId & 0x1318u) != 0x1000u) {
                return;
            }
            const float sphereRadius = Length(object.halfExtents);
            const bool intersects = NativeSpotConeIntersectsSphere(
                    samplePosition, direction, light.outerCosine,
                    light.radius, object.center, sphereRadius);
            if (intersects) {
                bounds.Include(object.bounds);
                const bool newlyAccumulated = accumulatedObjects == nullptr ||
                        accumulatedObjects->insert(&object).second;
                if (accumulatedBounds != nullptr && newlyAccumulated) {
                    accumulatedBounds->Include(object.bounds);
                }
                if (receiverInstances != nullptr) {
                    for (const std::uint32_t instanceIndex :
                         object.sourceInstanceIndices) {
                        receiverInstances->insert(instanceIndex);
                    }
                }
            }
        };
        for (const auto &object : cell.packed) {
            include(object, true);
        }
        for (const auto &object : cell.ordinary) {
            include(object, true);
        }
        for (const auto &object : cell.mipTrees) {
            include(object, false);
        }
    }
    return bounds;
}

bool NativePreservedSpotAxes(
        const sandbox::PhysicsSandboxRenderLight &light,
        Vec3 *side, Vec3 *up) {
    const Vec3 authoredSide = ToVec3(light.worldTransform.basisX);
    const Vec3 authoredUp = ToVec3(light.worldTransform.basisY);
    if (!(LengthSquared(authoredSide) > 1.0e-12f) ||
        !(LengthSquared(authoredUp) > 1.0e-12f)) {
        return false;
    }
    *side = authoredSide;
    *up = authoredUp;
    return true;
}

Vec3 NativePreservedSpotDov(
        const sandbox::PhysicsSandboxRenderLight &light) {
    const Vec3 authoredDov = ToVec3(light.worldTransform.basisZ);
    return LengthSquared(authoredDov) > 1.0e-12f
            ? authoredDov
            : Normalize(ToVec3(light.direction));
}

bool NativeSpotRayDirection(
        const Vec3 &side, const Vec3 &up, const Vec3 &dov,
        float sampleX, float sampleY, Vec3 *direction) {
    const Vec3 dualX = Cross(up, dov);
    const Vec3 dualY = Cross(dov, side);
    const Vec3 dualZ = Cross(side, up);
    const float determinant = Dot(side, dualX);
    if (std::fabs(determinant) < 1.0e-12f) return false;
    const Vec3 ray =
            (dualX * sampleX + dualY * sampleY + dualZ) / determinant;
    if (!(LengthSquared(ray) > 1.0e-12f)) return false;
    *direction = Normalize(ray);
    return Dot(dov, *direction) > 0.0f;
}

float NativeMsvcSpotTangent(float cosine) {
    // The game passes the archived binary32 cosine through its statically
    // linked _CIacos and _CItan implementations, rounding between calls.
    return CItan(CIacos(cosine));
}

std::array<float, 2u> NativeAlignedPerspectiveDepthRange(
        const NativeAlignedBox &bounds, const Vec3 &position,
        const Vec3 &dov) {
    constexpr float FrustumExpansion = 0.00009999999747378752f;
    const float viewZTranslation = NativeFloatTransformComponent(
            position * -1.0f, dov, 0.0f);
    const float centerZ = NativeFloatTransformComponent(
            bounds.center, dov, viewZTranslation);
    const Vec3 absoluteDov{
            std::fabs(dov.x), std::fabs(dov.y), std::fabs(dov.z)};
    const float halfZ = NativeFloatTransformComponent(
            bounds.half, absoluteDov, 0.0f);
    float minimumZ = centerZ - halfZ;
    float maximumZ = std::max(
            centerZ + halfZ, 9.999999747378752e-6f);
    minimumZ = std::max(minimumZ, maximumZ * FrustumExpansion);
    return {
            minimumZ - std::fabs(minimumZ) * FrustumExpansion,
            maximumZ + std::fabs(maximumZ) * FrustumExpansion};
}

struct NativeAlignedPerspectiveFit {
    float leftSlope = 0.0f;
    float rightSlope = 0.0f;
    float bottomSlope = 0.0f;
    float topSlope = 0.0f;
    float minimumZ = 0.0f;
    float maximumZ = 0.0f;
};

NativeAlignedPerspectiveFit NativeFitAlignedPerspectiveBounds(
        const NativeAlignedBox &bounds, const Vec3 &position,
        const Vec3 &side, const Vec3 &up, const Vec3 &dov) {
    const Vec3 inversePosition = position * -1.0f;
    const std::array<Vec3, 3u> axes{{side, up, dov}};
    std::array<float, 3u> transformedCenter{};
    for (std::size_t axis = 0u; axis < axes.size(); ++axis) {
        const float translation = NativeFloatTransformComponent(
                inversePosition, axes[axis], 0.0f);
        transformedCenter[axis] = NativeFloatTransformComponent(
                bounds.center, axes[axis], translation);
    }

    // GmFrustum::Set(GmBoxOriented) visits these signs in this order. The
    // box center is transformed once, then each signed half-axis is added in
    // camera space. Forming world-space min/max corners first loses the
    // native single-precision cancellation at nearly centered spot volumes.
    constexpr std::array<std::array<float, 3u>, 8u> CornerSigns{{
            {{1.0f, 1.0f, 1.0f}},
            {{-1.0f, 1.0f, 1.0f}},
            {{1.0f, -1.0f, 1.0f}},
            {{-1.0f, -1.0f, 1.0f}},
            {{1.0f, 1.0f, -1.0f}},
            {{-1.0f, 1.0f, -1.0f}},
            {{1.0f, -1.0f, -1.0f}},
            {{-1.0f, -1.0f, -1.0f}},
    }};
    const auto transformedCorner = [&](std::size_t corner) {
        const Vec3 signedHalf{
                bounds.half.x * CornerSigns[corner][0u],
                bounds.half.y * CornerSigns[corner][1u],
                bounds.half.z * CornerSigns[corner][2u]};
        return std::array<float, 3u>{
                NativeFloatTransformComponent(
                        signedHalf, side, transformedCenter[0u]),
                NativeFloatTransformComponent(
                        signedHalf, up, transformedCenter[1u]),
                NativeFloatTransformComponent(
                        signedHalf, dov, transformedCenter[2u])};
    };

    const std::array<float, 3u> first = transformedCorner(0u);
    NativeAlignedPerspectiveFit fit;
    fit.leftSlope = fit.rightSlope = first[0u] / first[2u];
    fit.bottomSlope = fit.topSlope = first[1u] / first[2u];
    fit.minimumZ = fit.maximumZ = first[2u];
    for (std::size_t corner = 1u; corner < CornerSigns.size(); ++corner) {
        const std::array<float, 3u> point = transformedCorner(corner);
        fit.minimumZ = std::min(fit.minimumZ, point[2u]);
        fit.maximumZ = std::max(fit.maximumZ, point[2u]);
        const float inverseZ = 1.0f / point[2u];
        const float x = inverseZ * point[0u];
        const float y = inverseZ * point[1u];
        fit.leftSlope = std::min(fit.leftSlope, x);
        fit.rightSlope = std::max(fit.rightSlope, x);
        fit.bottomSlope = std::min(fit.bottomSlope, y);
        fit.topSlope = std::max(fit.topSlope, y);
    }
    return fit;
}

NativeSpotShadowProjection BuildNativeSpotShadowProjection(
        const sandbox::PhysicsSandboxRenderLight &light,
        const Vec3 &samplePosition,
        const NativeAlignedBox &receiverBounds,
        std::uint32_t shadowMapSize = 2048u) {
    constexpr float FrustumExpansion = 0.00009999999747378752f;
    const float ShadowMapSize = static_cast<float>(shadowMapSize);
    constexpr float PackLightMapDepthBias = 0.30000001192092896f;
    constexpr float NativeDepthBiasScale = 7.0f;

    NativeSpotShadowProjection result;
    result.shadowMapSize = shadowMapSize;
    result.position = samplePosition;
    const float cosine = std::clamp(light.outerCosine, 1.0e-6f, 1.0f);
    NativeAlignedBox bounds = NativeSpotLightBounds(
            samplePosition, Normalize(ToVec3(light.direction)), cosine,
            light.radius);
    if (!bounds.Intersect(receiverBounds)) return result;

    const Vec3 center = bounds.center;
    const Vec3 half = bounds.half;
    const float halfLength = Length(half);
    if (!(halfLength > 0.0f)) return result;
    const float proximity =
            (Length(center - samplePosition) - halfLength) / halfLength;
    const bool preserveLightCone = proximity <= 0.05000000074505806f;
    if (preserveLightCone) {
        // ShadowLightSpot refuses close spots wider than this threshold.
        if (!(light.outerCosine > 0.4990000128746033f)) return result;
        result.dov = std::getenv(
                             "FOREVERVIEWER_LIGHTMAP_TRACE_NORMALIZED_SPOT_DOV") !=
                        nullptr
                ? Normalize(ToVec3(light.direction))
                : NativePreservedSpotDov(light);
        // Flag 0x800 preserves the archived light location. Its transverse
        // rows and DOV survive independently, including the small length and
        // orthogonality errors introduced by native matrix composition. The
        // projected-texture matrix applies its own negative half-scale, so
        // these axes are not pre-flipped.
        if (!NativePreservedSpotAxes(light, &result.side, &result.up)) {
            NativeSetDovFrame(result.dov, &result.side, &result.up);
        }
        const float tangent = NativeMsvcSpotTangent(cosine);
        if (!(tangent > 0.0f)) return result;
        result.leftSlope = -tangent;
        result.rightSlope = tangent;
        result.bottomSlope = -tangent;
        result.topSlope = tangent;
    } else {
        // Without volume flag 0x800, Shadow_ComputeFrustumLocation looks at
        // the clipped receiver-box center and GmFrustum::Set fits all eight
        // transformed corners in homogeneous X/Z and Y/Z.
        const Vec3 fitDirection = center - samplePosition;
        result.dov = NativeX87Normalize(fitDirection);
        NativeSetDovFrame(fitDirection, &result.side, &result.up);
        // Shadow_ComputeFrustumLocation keeps SetDOV's forward row but uses
        // the opposite transverse pair when it installs the fitted camera.
        // This 180-degree rotation matters for asymmetric receiver volumes:
        // it swaps and negates both fitted slope intervals.
        result.side = result.side * -1.0f;
        result.up = result.up * -1.0f;
        result.leftSlope = std::numeric_limits<float>::max();
        result.rightSlope = -std::numeric_limits<float>::max();
        result.bottomSlope = std::numeric_limits<float>::max();
        result.topSlope = -std::numeric_limits<float>::max();
    }

    float minimumZ = std::numeric_limits<float>::max();
    float maximumZ = -std::numeric_limits<float>::max();
    if (preserveLightCone) {
        const std::array<float, 2u> depthRange =
                NativeAlignedPerspectiveDepthRange(
                        bounds, samplePosition, result.dov);
        result.nearZ = depthRange[0u];
        result.farZ = depthRange[1u];
    } else {
        const NativeAlignedPerspectiveFit fit =
                NativeFitAlignedPerspectiveBounds(
                        bounds, samplePosition, result.side, result.up,
                        result.dov);
        result.leftSlope = fit.leftSlope;
        result.rightSlope = fit.rightSlope;
        result.bottomSlope = fit.bottomSlope;
        result.topSlope = fit.topSlope;
        minimumZ = fit.minimumZ;
        maximumZ = fit.maximumZ;
    }
    if (!(result.rightSlope > result.leftSlope) ||
        !(result.topSlope > result.bottomSlope)) {
        return result;
    }
    result.leftSlope -= std::fabs(result.leftSlope) * FrustumExpansion;
    result.rightSlope += std::fabs(result.rightSlope) * FrustumExpansion;
    result.bottomSlope -= std::fabs(result.bottomSlope) * FrustumExpansion;
    result.topSlope += std::fabs(result.topSlope) * FrustumExpansion;
    if (!preserveLightCone) {
        maximumZ = std::max(maximumZ, 9.999999747378752e-6f);
        minimumZ = std::max(minimumZ, maximumZ * FrustumExpansion);
        result.nearZ =
                minimumZ - std::fabs(minimumZ) * FrustumExpansion;
        result.farZ =
                maximumZ + std::fabs(maximumZ) * FrustumExpansion;
    }
    if (!(result.farZ > result.nearZ)) return result;
    result.inverseDepthRange = 1.0f / (result.farZ - result.nearZ);
    const float projectionScale = std::min(
            2.0f / (result.rightSlope - result.leftSlope),
            2.0f / (result.topSlope - result.bottomSlope));
    const float depthScale = 2.0f * result.inverseDepthRange /
            std::max(projectionScale, 1.0e-12f);
    result.receiverDepthBias =
            2.0f * (PackLightMapDepthBias * NativeDepthBiasScale) /
            (ShadowMapSize + ShadowMapSize) * depthScale;
    result.valid = true;
    result.depthCache = std::make_shared<NativeShadowDepthCache>();
    return result;
}

float NativeSpotShadowCasterSlopeBias(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint, int texelX, int texelY) {
    const auto depthAtTexel = [&](int x, int y, float *depth) {
        // Pixel-shader derivatives use all four quad lanes, including helper
        // lanes outside the clipped primitive. Select the clipped fan with the
        // covered fragment, then extrapolate that same attribute plane at the
        // other lane coordinates.
        *depth = NativePerspectiveShadowColorDepthAtSample(
                triangle, footprint, x, y);
        return std::isfinite(*depth);
    };
    const int quadX = texelX & ~1;
    const int quadY = texelY & ~1;
    float depth00 = 0.0f;
    float depth10 = 0.0f;
    float depth01 = 0.0f;
    if (!depthAtTexel(quadX, quadY, &depth00) ||
        !depthAtTexel(quadX + 1, quadY, &depth10) ||
        !depthAtTexel(quadX, quadY + 1, &depth01)) {
        return 0.0f;
    }
    return NativeSlopeMipSampleFromQuad(depth00, depth10, depth01);
}

[[maybe_unused]] float NativePerspectiveReceiverDepth(
        float receiverZ, float nearZ, float inverseDepthRange,
        float receiverDepthBias) {
    // Shadow_ComputeDepthRangeAndBias composes its bias matrix with a
    // perspective projection. The bias therefore multiplies homogeneous W
    // (the light-space Z), unlike the constant offset of an orthographic
    // directional projection.
    return (receiverZ - nearZ) * inverseDepthRange -
            receiverDepthBias * receiverZ;
}

float NativeSpotReceiverShaderDepth(
        const NativeSpotShadowProjection &projection,
        const Vec3 &receiverPosition) {
    const NativeShaderRow viewZ{
            projection.dov.x, projection.dov.y, projection.dov.z,
            NativeFloatTransformComponent(
                    projection.position * -1.0f, projection.dov, 0.0f)};
    const float depthScale =
            projection.inverseDepthRange - projection.receiverDepthBias;
    const float depthTranslation =
            -projection.nearZ * projection.inverseDepthRange;
    const NativeShaderRow depthRow{
            viewZ.x * depthScale,
            viewZ.y * depthScale,
            viewZ.z * depthScale,
            viewZ.w * depthScale + depthTranslation};
    return NativeShaderDp4(
            receiverPosition,
            {depthRow.x, depthRow.y, depthRow.z}, depthRow.w);
}

bool NativeShadowViewportContains(int x, int y, std::uint32_t shadowMapSize = 2048u) {
    const int last = static_cast<int>(shadowMapSize) - 1;
    return x > 0 && x < last && y > 0 && y < last;
}

float NativeSpotShadowSampleDepth(
        const TriangleBvh &bvh,
        const NativeSpotShadowProjection &projection,
        int texelX, int texelY,
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<std::uint32_t> &activeMipLevels,
        std::uint32_t ignoredInstance = InvalidIndex,
        std::uint32_t *hitTriangle = nullptr,
        PreparedPerspectiveTriangles *preparedTriangles = nullptr) {
    if (!projection.valid) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const float TextureScale =
            -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float TextureTranslate = 0.5f / ShadowMapSize + 0.5f;
    texelX = std::clamp(texelX, 0, static_cast<int>(projection.shadowMapSize) - 1);
    texelY = std::clamp(texelY, 0, static_cast<int>(projection.shadowMapSize) - 1);
    // ShadowLight renders with a one-texel inset, leaving the
    // one-texel clamp border at the clear depth.
    if (!NativeShadowViewportContains(texelX, texelY, projection.shadowMapSize)) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float sampleU =
            (static_cast<float>(texelX) + 0.5f) / ShadowMapSize;
    const float sampleV =
            (static_cast<float>(texelY) + 0.5f) / ShadowMapSize;
    const float sampleNdcX =
            (sampleU - TextureTranslate) / TextureScale;
    const float sampleNdcY =
            (sampleV - TextureTranslate) / TextureScale;
    const float sampleX =
            0.5f * (sampleNdcX *
                            (projection.rightSlope - projection.leftSlope) +
                    projection.rightSlope + projection.leftSlope);
    const float sampleY =
            0.5f * (sampleNdcY *
                            (projection.topSlope - projection.bottomSlope) +
                    projection.topSlope + projection.bottomSlope);
    Vec3 rayDirection{};
    if (!NativeSpotRayDirection(
                projection.side, projection.up, projection.dov,
                sampleX, sampleY, &rayDirection)) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float forward = Dot(projection.dov, rayDirection);
    if (!(forward > 0.0f)) return true;

    float hitDistance = projection.farZ / forward;
    std::uint32_t nearestTriangle = InvalidIndex;
    float shadowDepth = 1.0f;
    AlphaRasterFootprint rasterFootprint;
    rasterFootprint.shadowMapSize = projection.shadowMapSize;
    rasterFootprint.side = projection.side;
    rasterFootprint.up = projection.up;
    rasterFootprint.depth = projection.dov;
    const float representativeDepth =
            std::max((projection.nearZ + projection.farZ) * 0.5f, 1.0e-6f);
    rasterFootprint.pixelsPerWorldX =
            (ShadowMapSize - 2.0f) /
            ((projection.rightSlope - projection.leftSlope) *
             representativeDepth);
    rasterFootprint.pixelsPerWorldY =
            (ShadowMapSize - 2.0f) /
            ((projection.topSlope - projection.bottomSlope) *
             representativeDepth);
    rasterFootprint.perspective = true;
    rasterFootprint.perspectivePosition = projection.position;
    rasterFootprint.perspectiveDov = projection.dov;
    rasterFootprint.perspectiveNearZ = projection.nearZ;
    rasterFootprint.perspectiveFarZ = projection.farZ;
    rasterFootprint.constantDepthBias = 0.000009999999747378752f;
    rasterFootprint.slopeScaleDepthBias = 0.69999998807907104f;
    rasterFootprint.perspectiveLeftSlope = projection.leftSlope;
    rasterFootprint.perspectiveRightSlope = projection.rightSlope;
    rasterFootprint.perspectiveBottomSlope = projection.bottomSlope;
    rasterFootprint.perspectiveTopSlope = projection.topSlope;
    rasterFootprint.perspectiveTexelX = texelX;
    rasterFootprint.perspectiveTexelY = texelY;
    rasterFootprint.preparedPerspective = preparedTriangles;
    rasterFootprint.perspectiveProjection = &projection;
    if (bvh.NearestIntersection(
                projection.position, rayDirection,
                projection.nearZ / forward,
                projection.farZ / forward,
                &hitDistance, &nearestTriangle, false, true,
                &rasterFootprint,
                ignoredInstance, &scene, &activeMipLevels, false)) {
        const float slopeBias = NativeSpotShadowCasterSlopeBias(
                bvh.Triangles()[nearestTriangle], rasterFootprint,
                texelX, texelY);
        const float colorDepth = NativePerspectiveShadowColorDepth(
                bvh.Triangles()[nearestTriangle], rasterFootprint);
        if (hitTriangle != nullptr && std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_SPOT_DEPTH_COMPONENTS")) {
            const auto &hit = bvh.Triangles()[nearestTriangle];
            std::fprintf(stderr, "standalone spot depth components texel=%d,%d light=%.9g,%.9g,%.9g near=%.9g far=%.9g instance=%u raw=%.9g slope=%.9g world=%.9g,%.9g,%.9g:%.9g,%.9g,%.9g:%.9g,%.9g,%.9g\n",
                    texelX, texelY, projection.position.x, projection.position.y, projection.position.z,
                    projection.nearZ, projection.farZ, hit.instanceIndex, colorDepth, slopeBias,
                    hit.a.x, hit.a.y, hit.a.z, (hit.a + hit.edge1).x, (hit.a + hit.edge1).y, (hit.a + hit.edge1).z,
                    (hit.a + hit.edge2).x, (hit.a + hit.edge2).y, (hit.a + hit.edge2).z);
        }
        shadowDepth = std::min(
                1.0f, colorDepth + slopeBias);
    }
    if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
    return shadowDepth;
}

bool NativeSpotShadowVisible(
        const TriangleBvh &bvh,
        const NativeSpotShadowProjection &projection,
        const Vec3 &receiverPosition,
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<std::uint32_t> &activeMipLevels,
        std::uint32_t ignoredInstance = InvalidIndex,
        std::uint32_t *hitTriangle = nullptr,
        float *receiverDepthOut = nullptr,
        float *shadowDepthOut = nullptr,
        int *texelXOut = nullptr,
        int *texelYOut = nullptr,
        PreparedPerspectiveTriangles *preparedTriangles = nullptr) {
    if (!projection.valid) return true;
    const Vec3 relative = receiverPosition - projection.position;
    const float receiverZ = Dot(projection.dov, relative);
    if (!(receiverZ > 0.0f)) return true;
    AlphaRasterFootprint footprint;
    footprint.shadowMapSize = projection.shadowMapSize;
    footprint.side = projection.side;
    footprint.up = projection.up;
    footprint.perspectiveDov = projection.dov;
    footprint.perspective = true;
    footprint.perspectivePosition = projection.position;
    footprint.perspectiveLeftSlope = projection.leftSlope;
    footprint.perspectiveRightSlope = projection.rightSlope;
    footprint.perspectiveBottomSlope = projection.bottomSlope;
    footprint.perspectiveTopSlope = projection.topSlope;
    footprint.perspectiveNearZ = projection.nearZ;
    footprint.perspectiveFarZ = projection.farZ;
    const std::array<float, 2u> texturePixel =
            NativePerspectiveShadowTexturePixel(
                    receiverPosition, footprint);
    const int texelX = static_cast<int>(std::floor(texturePixel[0u]));
    const int texelY = static_cast<int>(std::floor(texturePixel[1u]));
    const auto sampleDepth = [&]() {
        return NativeSpotShadowSampleDepth(
                bvh, projection, texelX, texelY, scene, activeMipLevels,
                ignoredInstance, hitTriangle, preparedTriangles);
    };
    static const bool disableCache =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DISABLE_SPOT_CACHE") != nullptr;
    const bool cacheable = projection.depthCache &&
            ignoredInstance == InvalidIndex && hitTriangle == nullptr &&
            !disableCache;
    const auto last = static_cast<int>(projection.shadowMapSize) - 1;
    const std::uint32_t key = static_cast<std::uint32_t>(std::clamp(texelY, 0, last)) *
                    projection.shadowMapSize +
            static_cast<std::uint32_t>(std::clamp(texelX, 0, last));
    const float shadowDepth = cacheable
            ? projection.depthCache->Sample(key, sampleDepth) : sampleDepth();
    // WorldPw01Shadow composes the depth projection and receiver bias into
    // one shader constant. Evaluate the resulting dp4 directly: expanding it
    // back into light-space Z changes exact shadow-map equality cases.
    const float receiverDepth = NativeSpotReceiverShaderDepth(
            projection, receiverPosition);
    if (receiverDepthOut != nullptr) *receiverDepthOut = receiverDepth;
    if (shadowDepthOut != nullptr) *shadowDepthOut = shadowDepth;
    if (texelXOut != nullptr) *texelXOut = texelX;
    if (texelYOut != nullptr) *texelYOut = texelY;
    return receiverDepth < shadowDepth;
}

std::vector<std::uint32_t> NativeSpotShadowMipLevels(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeSpotShadowProjection &projection) {
    std::vector<std::uint32_t> levels(scene.mipSelectors.size(), 0u);
    const float frustumHalfHeight =
            (projection.topSlope - projection.bottomSlope) * 0.5f;
    for (std::size_t selectorIndex = 0u;
         selectorIndex < scene.mipSelectors.size(); ++selectorIndex) {
        const auto &selector = scene.mipSelectors[selectorIndex];
        if (!selector.hasBounds || selector.levelFarDistances.size() <= 1u) {
            continue;
        }
        const Vec3 minimum = ToVec3(selector.boundsMin);
        const Vec3 maximum = ToVec3(selector.boundsMax);
        const Vec3 center = selector.hasAlignedBounds
                ? ToVec3(selector.boundsCenter)
                : (minimum + maximum) * 0.5f;
        const Vec3 half = selector.hasAlignedBounds
                ? ToVec3(selector.boundsHalfExtents)
                : (maximum - minimum) * 0.5f;
        const float centerDepth = Dot(
                center - projection.position, projection.dov);
        // AddTreeMip stores the aligned box as a bounding sphere for
        // CellAreAllMipLow. The native quality test subtracts that sphere's
        // radius, rather than the box's support radius along the view DOV.
        const float radius = Length(half);
        const float minimumDepth =
                centerDepth - radius - projection.nearZ;
        levels[selectorIndex] = SelectPlugTreeVisualMipLevel(
                selector.levelFarDistances, minimumDepth, 1.0f,
                frustumHalfHeight);
    }
    return levels;
}

std::vector<Vec3> NativeDirectionalConeSamples(
        const Vec3 &sourceDirection, std::uint32_t requestedCount,
        float halfAngleDegrees,
        const std::vector<std::array<float, 3u>> &sphereSamples,
        std::uint32_t sphereMaximumCount) {
    // The viewer stores the direction from the scene toward the source.
    // CMotionManagerWeathers installs the opposite vector as the native
    // directional-light DOV, and CHmsCorpusLight::GetDirection returns it.
    const Vec3 nativeDov = Normalize(sourceDirection * -1.0f);
    if (requestedCount <= 3u || halfAngleDegrees < 0.01f) {
        return {sourceDirection};
    }

    const float angleRadians = halfAngleDegrees * Pi / 180.0f;
    const float capFraction = (1.0f - std::cos(angleRadians)) * 0.5f;
    const std::uint32_t requestedSphereCount = capFraction > 0.0f
            ? static_cast<std::uint32_t>(
                    static_cast<float>(requestedCount) / capFraction)
            : 0u;
    if (halfAngleDegrees > 19.5f && requestedSphereCount != 0u &&
        static_cast<float>(sphereMaximumCount) * 0.5f >
                static_cast<float>(requestedSphereCount) &&
        static_cast<float>(sphereSamples.size()) * capFraction > 4.001f) {
        const float minimumDot = std::cos(angleRadians);
        std::vector<Vec3> capSamples;
        capSamples.reserve(sphereSamples.size());
        for (const auto &sample : sphereSamples) {
            const Vec3 point{sample[0], sample[1], sample[2]};
            if (Dot(point, nativeDov) >= minimumDot) {
                capSamples.push_back(point * -1.0f);
            }
        }
        if (!capSamples.empty()) return capSamples;
    }

    // Exact fallback in CHmsPackLightMap::ComputeSpherePoints_Dir. Requested
    // 64 yields a 9x9 disk containing 69 actual samples; RenderAccumBegin
    // normalizes by that actual buffer count.
    // The native FISTP runs with truncation before FILD/sqrt. Keeping the
    // fractional disk area changes every noncentral sample's cone angle.
    const auto diskArea = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(
                    static_cast<double>(requestedCount) * 4.0 /
                    static_cast<double>(Pi)));
    const float diameter = std::sqrt(static_cast<float>(diskArea));
    const float step = 2.0f / diameter;
    int roundedDiameter = static_cast<int>(
            std::nearbyint(diameter + 0.5f));
    int gridSide = 2 * ((roundedDiameter + 1) / 2) + 3;
    while (gridSide >= 3 && (gridSide - 1) * (step * 0.5f) > 1.0f) {
        gridSide -= 2;
    }
    const int half = (gridSide - 1) / 2;
    const float sinAngle = std::sin(angleRadians);
    Vec3 side;
    Vec3 up;
    NativeSetDovFrame(nativeDov, &side, &up);
    // The saved light frame uses SetDOVandUpV's up x DOV transverse axis,
    // opposite the shadow-camera helper's DOV x up convention.
    side = side * -1.0f;
    up = up * -1.0f;
    std::vector<Vec3> samples;
    samples.reserve(static_cast<std::size_t>(gridSide * gridSide));
    for (int iy = -half; iy <= half; ++iy) {
        for (int ix = -half; ix <= half; ++ix) {
            const float x = static_cast<float>(ix) * step;
            const float y = static_cast<float>(iy) * step;
            const float radiusSquared = x * x + y * y;
            if (radiusSquared > 1.0f) continue;
            const float localX = x * sinAngle;
            const float localY = y * sinAngle;
            const float localZ = std::sqrt(std::max(
                    0.0f, 1.0f - sinAngle * (radiusSquared * sinAngle)));
            // ComputeSpherePoints_Dir multiplies the local disk point by
            // the GmMat3::SetDOV matrix, whose native SetLine layout makes
            // this side*x + up*y + DOV*z.  The shader consumes the DOV,
            // while the CPU baker traces toward the source, hence the final
            // negation and no extra normalization pass.
            const Vec3 nativeSample{
                    (up.x * localY + side.x * localX) + nativeDov.x * localZ,
                    (up.y * localY + side.y * localX) + nativeDov.y * localZ,
                    (side.z * localX + up.z * localY) + nativeDov.z * localZ};
            samples.push_back(nativeSample * -1.0f);
        }
    }
    return samples.empty() ? std::vector<Vec3>{sourceDirection} : samples;
}

std::vector<std::uint32_t> NativeShadowMipLevels(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeShadowProjection &projection) {
    std::vector<std::uint32_t> levels(scene.mipSelectors.size(), 0u);
    for (std::size_t selectorIndex = 0u;
         selectorIndex < scene.mipSelectors.size(); ++selectorIndex) {
        const auto &selector = scene.mipSelectors[selectorIndex];
        if (!selector.hasBounds || selector.levelFarDistances.size() <= 1u) {
            continue;
        }
        const Vec3 minimum = ToVec3(selector.boundsMin);
        const Vec3 maximum = ToVec3(selector.boundsMax);
        const Vec3 center = selector.hasAlignedBounds
                ? ToVec3(selector.boundsCenter)
                : (minimum + maximum) * 0.5f;
        const Vec3 half = selector.hasAlignedBounds
                ? ToVec3(selector.boundsHalfExtents)
                : (maximum - minimum) * 0.5f;
        const float centerDepth = Dot(
                center - projection.center, projection.dov);
        const float radius = Length(half);
        // CellAreAllMipLow projects the nearest point of each MIP box into
        // the current shadow-camera depth before SetQualityFromMinZ.
        const float minimumDepth =
                centerDepth - radius - projection.nearZ;
        levels[selectorIndex] = SelectPlugTreeVisualMipLevel(
                selector.levelFarDistances, minimumDepth, 1.0f);
    }
    return levels;
}

std::uint8_t ToByte(float value) {
    return static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::lround(value * 255.0f)), 0, 255));
}

std::uint32_t NativeRoundUnormUnits(float value, std::uint32_t maximum) {
    unsigned width = 0u;
    if (maximum == 255u) {
        width = 8u;
    } else if (maximum == 65535u) {
        width = 16u;
    } else {
        return static_cast<std::uint32_t>(std::clamp(
                std::lround(std::clamp(value, 0.0f, 1.0f) *
                            static_cast<float>(maximum)),
                0l, static_cast<long>(maximum)));
    }
    // lp_build_clamped_float_to_unsigned_norm places the rounded UNORM value
    // directly in the low mantissa bits. Keep the multiply and add as two
    // binary32 operations, matching llvmpipe's LLVM sequence.
    const float scale = static_cast<float>(maximum) /
            static_cast<float>(maximum + 1u);
    const float scaled = std::clamp(value, 0.0f, 1.0f) * scale;
    const float biased = scaled +
            static_cast<float>(1u << (23u - width));
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &biased, sizeof(bits));
    return bits & maximum;
}

float QuantizeAccumulationUnorm16(float value) {
    // CDx9TextureKeeper::FindBestTextureFormat handles bitmap usage 22
    // specially. For a two-component GenRender image it tries D3DFMT_G16R16
    // (34) first, before G16R16F and G32R32F. PackLightMap's two ping-pong
    // accumulation bitmaps use exactly that usage and format-2 layout, so each
    // sample is stored as two 16-bit UNORM components before MapAccum reads it
    // on the next pass.
    // llvmpipe's mantissa conversion rounds exact ties to even. This is
    // observable when an accumulated light sample lands on an exact half.
    constexpr std::uint32_t Maximum = 65535u;
    // Texture fetch uses lp_build_unsigned_norm_to_float: convert the stored
    // integer to float, then multiply by one pre-rounded reciprocal. A float
    // division differs by one ULP at later accumulation boundaries.
    constexpr float InverseMaximum = 1.0f / static_cast<float>(Maximum);
    return static_cast<float>(NativeRoundUnormUnits(value, Maximum)) *
            InverseMaximum;
}

template <std::size_t Size>
float NativeLlvmPipePolynomial(
        float value, const std::array<float, Size> &coefficients) {
    const float squared = value * value;
    float even = 0.0f;
    float odd = 0.0f;
    bool hasEven = false;
    bool hasOdd = false;
    for (std::size_t index = Size; index-- > 0u;) {
        if (index % 2u == 0u) {
            even = hasEven
                    ? std::fma(squared, even, coefficients[index])
                    : coefficients[index];
            hasEven = true;
        } else {
            odd = hasOdd
                    ? std::fma(squared, odd, coefficients[index])
                    : coefficients[index];
            hasOdd = true;
        }
    }
    return hasOdd ? std::fma(odd, value, even) : even;
}

float NativeLlvmPipePowOne(float value) {
    if (value == 0.0f) return 0.0f;
    constexpr std::array<float, 5u> Log2Coefficients{{
            2.88539009343309178325f,
            0.961791550404184197881f,
            0.577440339438736392009f,
            0.403343858251329912514f,
            0.406718052498846252698f}};
    constexpr std::array<float, 6u> Exp2Coefficients{{
            1.0f,
            0.693153073200168932794f,
            0.240153617044375388211f,
            0.0558263180532956664775f,
            0.00898934009049466391101f,
            0.00187757667519147912699f}};
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    const float logarithmExponent = static_cast<float>(
            static_cast<int>((bits >> 23u) & 0xffu) - 127);
    bits = (bits & 0x007fffffu) | 0x3f800000u;
    float mantissa = 0.0f;
    std::memcpy(&mantissa, &bits, sizeof(mantissa));
    const float y = (mantissa - 1.0f) / (mantissa + 1.0f);
    const float z = y * y;
    const float logarithm = std::fma(
            y, NativeLlvmPipePolynomial(z, Log2Coefficients),
            logarithmExponent);
    const int integerPart = static_cast<int>(std::floor(logarithm));
    const float fractionalPart = logarithm -
            static_cast<float>(integerPart);
    const std::uint32_t exponentBits = static_cast<std::uint32_t>(
            integerPart + 127) << 23u;
    float exponent = 0.0f;
    std::memcpy(&exponent, &exponentBits, sizeof(exponent));
    return exponent * NativeLlvmPipePolynomial(
            fractionalPart, Exp2Coefficients);
}

float NativeMapAccumSource(float accumulation, float color) {
    constexpr float Unorm16Scale = 1.0f / 65535.0f;
    const std::uint32_t units = NativeRoundUnormUnits(
            accumulation, 65535u);
    const float sampled = static_cast<float>(units) * Unorm16Scale;
    // MapAccum's ps_2_0 shader executes POW even though its exponent is one.
    // llvmpipe's log2/exp2 polynomial can move exact half-byte results to
    // either side of the A8 conversion threshold.
    return NativeLlvmPipePowOne(sampled) * color;
}

float NativeAdditiveA8Blend(float destination, float source) {
    // The RGB local-light pass renders its contribution into an A8R8G8B8
    // target with ONE/ONE blending. llvmpipe converts the source to the target
    // UNORM precision before the integer additive blend. Its mantissa-based
    // conversion is reproduced by NativeRoundUnormUnits.
    const std::uint32_t destinationByte = ToByte(destination);
    const std::uint32_t sourceByte = NativeRoundUnormUnits(source, 255u);
    return static_cast<float>(std::min(255u, destinationByte + sourceByte)) /
            255.0f;
}

float NativeLocalLightAccumulationStep(
        float accumulation, float value, float sampleScale,
        bool directA8Render) {
    const float result = accumulation + value * sampleScale;
    return directA8Render ? result : QuantizeAccumulationUnorm16(result);
}

float NativeLocalLightShaderDot(const Vec3 &a, const Vec3 &b) {
    // llvmpipe's ps_2_0 DP3 reduction adds Y and Z before X. This differs
    // from source-order scalar evaluation and is observable at G16 rounding
    // boundaries when all three interpolated normal components are nonzero.
    const float yz = a.y * b.y + a.z * b.z;
    return yz + a.x * b.x;
}

float NativeLocalLightDistanceSquared(const Vec3 &toLight) {
    // The distance DP3 reduces Y and Z before adding X. At float precision
    // this differs from source-order scalar evaluation and an FMA.
    const float yz = toLight.y * toLight.y + toLight.z * toLight.z;
    return yz + toLight.x * toLight.x;
}

float NativeLocalLightConeDot(const Vec3 &a, const Vec3 &b) {
    // The cone DP3 has the same Y/Z/X reduction as the distance DP3 in both
    // native light shaders. Their normal DP3 remains X/Z/Y.
    const float yz = a.y * b.y + a.z * b.z;
    return yz + a.x * b.x;
}

Vec3 NativeLocalLightIncoming(
        const Vec3 &toLight, float distanceSquared) {
    // The ps_2_0 light shader executes rsq followed by mul. Dividing each
    // component by the rounded distance differs by one ULP at some G16
    // accumulation thresholds.
    const float inverseDistance = 1.0f / std::sqrt(distanceSquared);
    return toLight * inverseDistance;
}

[[maybe_unused]] Vec3 NativeLocalLightIncoming(const Vec3 &toLight) {
    return NativeLocalLightIncoming(
            toLight, NativeLocalLightDistanceSquared(toLight));
}

struct NativeLocalLightShaderResult {
    float distanceSquared = 0.0f;
    float lambert = 0.0f;
    float attenuation = 0.0f;
    float cone = 1.0f;
    float lambertAttenuation = 0.0f;
    float value = 0.0f;
};

NativeLocalLightShaderResult NativeLocalLightShader(
        const Vec3 &toLight, const Vec3 &normal, const Vec3 &direction,
        float radius, float innerCosine, float outerCosine, bool spot) {
    NativeLocalLightShaderResult result;
    result.distanceSquared = NativeLocalLightDistanceSquared(toLight);
    const Vec3 incoming = NativeLocalLightIncoming(
            toLight, result.distanceSquared);
    result.lambert = std::max(
            0.0f, NativeLocalLightShaderDot(normal, incoming));
    const float inverseRadiusSquared = 1.0f / (radius * radius);
    const float radialFalloff =
            result.distanceSquared * -inverseRadiusSquared;
    result.attenuation = std::max(
            radialFalloff + 1.0f, 0.0f);
    result.lambertAttenuation = result.lambert * result.attenuation;
    result.value = result.lambertAttenuation;
    if (spot) {
        const Vec3 inverseDirection = direction * -1.0f;
        const float coneDot =
                NativeLocalLightConeDot(incoming, inverseDirection);
        const float coneRange = innerCosine - outerCosine;
        result.cone = coneRange > 0.0f
                ? std::clamp((coneDot - outerCosine) *
                                     (1.0f / coneRange),
                             0.0f, 1.0f)
                : (coneDot >= outerCosine ? 1.0f : 0.0f);
        result.value *= result.cone;
    }
    return result;
}

float NativeDirectLocalLightSource(
        const NativeLocalLightShaderResult &shader, float color) {
    // The single-sample shader multiplies diffuse attenuation by the light
    // color before applying the cone. Reassociating these products crosses
    // A8 conversion thresholds for some spot lights.
    return (shader.lambertAttenuation * color) * shader.cone;
}

void DilateFourNeighbours(
        std::uint32_t size, std::uint32_t passCount,
        std::vector<std::uint8_t> *pixels, std::uint64_t *dilatedCount) {
    std::uint64_t count = 0u;
    for (std::uint32_t pass = 0u; pass < passCount; ++pass) {
        const std::vector<std::uint8_t> source = *pixels;
        const auto valid = [&](std::uint32_t index) {
            return source[static_cast<std::size_t>(index) * 4u + 3u] != 0u;
        };
        std::uint64_t passCountFilled = 0u;
        for (std::uint32_t y = 0u; y < size; ++y) {
            for (std::uint32_t x = 0u; x < size; ++x) {
                const std::uint32_t index = y * size + x;
                if (valid(index)) continue;
                std::array<std::uint32_t, 4u> neighbours{};
                std::size_t neighbourCount = 0u;
                if (x > 0u && valid(index - 1u))
                    neighbours[neighbourCount++] = index - 1u;
                if (x + 1u < size && valid(index + 1u))
                    neighbours[neighbourCount++] = index + 1u;
                if (y > 0u && valid(index - size))
                    neighbours[neighbourCount++] = index - size;
                if (y + 1u < size && valid(index + size))
                    neighbours[neighbourCount++] = index + size;
                if (neighbourCount == 0u) continue;

                // StdShader 36 (TexRender_Gutter) is applied once per requested
                // gutter texel. An empty center is replaced from its covered
                // four-neighbour samples and becomes coverage for the next pass.
                std::array<unsigned, 3u> color{};
                for (std::size_t neighbour = 0u; neighbour < neighbourCount;
                     ++neighbour) {
                    const std::size_t sourceOffset =
                            static_cast<std::size_t>(neighbours[neighbour]) * 4u;
                    for (std::size_t channel = 0u; channel < color.size();
                         ++channel) {
                        color[channel] += source[sourceOffset + channel];
                    }
                }
                const std::size_t destination =
                        static_cast<std::size_t>(index) * 4u;
                // Integer nearest-half-down models the archived four-neighbour
                // average. Stock GPU UNORM arithmetic still differs by one
                // channel unit at sparse ties; do not fit a rounding bias.
                const auto average = [neighbourCount](unsigned sum) {
                    return (sum + (neighbourCount - 1u) / 2u) /
                           neighbourCount;
                };
                for (std::size_t channel = 0u; channel < color.size();
                     ++channel) {
                    (*pixels)[destination + channel] =
                            static_cast<std::uint8_t>(average(color[channel]));
                }
                (*pixels)[destination + 3u] = 255u;
                ++passCountFilled;
            }
        }
        count += passCountFilled;
        if (passCountFilled == 0u) break;
    }
    if (dilatedCount != nullptr) *dilatedCount = count;
}

} // namespace

#if defined(FOREVERVIEWER_STANDALONE_LIGHTMAP_TESTING)
std::array<float, 6u> StandaloneLightMapProjectionMipFilteringForTesting() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.instances.resize(2u);
    scene.mipSelectors.resize(1u);
    std::vector<TraceTriangle> source;
    for (std::uint32_t level = 0u; level < 2u; ++level) {
        scene.instances[level].mipBindings.push_back({0u, level});
        TraceTriangle triangle;
        triangle.a = {-1.0f, -1.0f, 3.0f + 3.0f * level};
        triangle.edge1 = {2.0f, 0.0f, 0.0f};
        triangle.edge2 = {0.0f, 2.0f, 0.0f};
        triangle.bounds.Include(triangle.a);
        triangle.bounds.Include(triangle.a + triangle.edge1);
        triangle.bounds.Include(triangle.a + triangle.edge2);
        triangle.centroid = triangle.a + (triangle.edge1 + triangle.edge2) / 3.0f;
        triangle.instanceIndex = level;
        triangle.vpackerCaster = true;
        triangle.staticVisionCaster = true;
        triangle.doubleSided = true;
        source.push_back(triangle);
    }
    const auto hq = NativeActiveShadowTriangles(source, scene, true, true, true);
    const auto perspective = NativeActiveShadowTriangles(source, scene, true, true, false);
    std::array<float, 6u> result{static_cast<float>(hq.size()), static_cast<float>(perspective.size())};
    for (std::size_t prefiltered = 0u; prefiltered < 2u; ++prefiltered) {
        const TriangleBvh bvh(perspective, prefiltered != 0u);
        for (std::uint32_t level = 0u; level < 2u; ++level) {
            const std::vector<std::uint32_t> levels{level};
            float distance = -1.0f;
            std::uint32_t hit = InvalidIndex;
            bvh.NearestIntersection({-0.25f, -0.25f, 0.0f}, {0.0f, 0.0f, 1.0f},
                    0.0f, 10.0f, &distance, &hit, true, true, nullptr, InvalidIndex, &scene, &levels);
            result[2u + prefiltered * 2u + level] = distance;
        }
    }
    return result;
}

std::vector<std::uint32_t> StandaloneLightMapDepthCacheForTesting(
        const std::vector<std::array<std::uint32_t, 2u>> &samples,
        std::uint32_t threadCount, std::uint64_t *computed) {
    NativeShadowDepthCache cache;
    std::vector<std::uint32_t> result(samples.size());
    std::atomic<std::size_t> next{0u};
    std::atomic<std::uint64_t> count{0u};
    const auto worker = [&]() {
        for (;;) {
            const auto index = next.fetch_add(1u);
            if (index >= samples.size()) break;
            const float depth = cache.Sample(samples[index][0], [&]() {
                count.fetch_add(1u);
                float value;
                std::memcpy(&value, &samples[index][1], sizeof(value));
                return value;
            });
            std::memcpy(&result[index], &depth, sizeof(depth));
        }
    };
    ParallelExecutor executor(threadCount);
    executor.Run(worker);
    if (computed) *computed = count.load();
    return result;
}

std::vector<std::array<float, 3u>> StandaloneLightMapDirectionalSamplesForTesting(
        const std::array<float, 3u> &source, std::uint32_t count, float halfAngle) {
    const auto samples = NativeDirectionalConeSamples(
            Normalize({source[0], source[1], source[2]}), count, halfAngle, {}, 0u);
    std::vector<std::array<float, 3u>> result;
    for (const auto &sample : samples) result.push_back({sample.x, sample.y, sample.z});
    return result;
}

std::uint32_t StandaloneLightMapBiasedShadowWinnerForTesting(
        const std::vector<
                std::array<std::array<float, 3u>, 3u>> &positions,
        float *rawDistance) {
    std::vector<TraceTriangle> triangles;
    triangles.reserve(positions.size());
    for (std::size_t index = 0u; index < positions.size(); ++index) {
        const auto point = [&](std::size_t vertex) {
            return Vec3{positions[index][vertex][0u],
                        positions[index][vertex][1u],
                        positions[index][vertex][2u]};
        };
        TraceTriangle triangle;
        triangle.a = point(0u);
        triangle.edge1 = point(1u) - triangle.a;
        triangle.edge2 = point(2u) - triangle.a;
        triangle.bounds.Include(triangle.a);
        triangle.bounds.Include(triangle.a + triangle.edge1);
        triangle.bounds.Include(triangle.a + triangle.edge2);
        triangle.centroid = triangle.a +
                (triangle.edge1 + triangle.edge2) / 3.0f;
        triangle.instanceIndex = static_cast<std::uint32_t>(index);
        triangle.staticVisionCaster = true;
        triangle.doubleSided = true;
        triangles.push_back(triangle);
    }
    TriangleBvh bvh(std::move(triangles));
    const AlphaRasterFootprint footprint{
            {1.0f, 0.0f, 0.0f},
            {0.0f, 1.0f, 0.0f},
            {0.0f, 0.0f, 1.0f},
            1.0f,
            1.0f,
            1.0f,
            0.000009999999747378752f,
            0.69999998807907104f};
    std::uint32_t winner = InvalidIndex;
    float distance = 1.0f;
    if (!bvh.NearestIntersection(
                {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
                0.0f, 1.0f, &distance, &winner,
                true, false, &footprint)) {
        return InvalidIndex;
    }
    if (rawDistance != nullptr) *rawDistance = distance;
    return winner;
}

std::uint32_t StandaloneLightMapPerspectiveShadowWinnerForTesting(
        const std::vector<
                std::array<std::array<float, 3u>, 3u>> &positions,
        float nearZ, float farZ, int x, int y, float *rawDistance) {
    std::vector<TraceTriangle> triangles;
    triangles.reserve(positions.size());
    for (std::size_t index = 0u; index < positions.size(); ++index) {
        const auto point = [&](std::size_t vertex) {
            return Vec3{positions[index][vertex][0u],
                        positions[index][vertex][1u],
                        positions[index][vertex][2u]};
        };
        TraceTriangle triangle;
        triangle.a = point(0u);
        triangle.edge1 = point(1u) - triangle.a;
        triangle.edge2 = point(2u) - triangle.a;
        triangle.bounds.Include(triangle.a);
        triangle.bounds.Include(triangle.a + triangle.edge1);
        triangle.bounds.Include(triangle.a + triangle.edge2);
        triangle.centroid = triangle.a +
                (triangle.edge1 + triangle.edge2) / 3.0f;
        triangle.instanceIndex = static_cast<std::uint32_t>(index);
        triangle.staticVisionCaster = true;
        triangle.doubleSided = true;
        triangles.push_back(triangle);
    }
    TriangleBvh bvh(std::move(triangles));
    constexpr float ShadowMapSize = 2048.0f;
    constexpr float TextureScale =
            -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    constexpr float TextureTranslate = 0.5f / ShadowMapSize + 0.5f;
    const float sampleU = (static_cast<float>(x) + 0.5f) / ShadowMapSize;
    const float sampleV = (static_cast<float>(y) + 0.5f) / ShadowMapSize;
    const float sampleX = (sampleU - TextureTranslate) / TextureScale;
    const float sampleY = (sampleV - TextureTranslate) / TextureScale;
    Vec3 direction{};
    if (!NativeSpotRayDirection(
                {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                {0.0f, 0.0f, 1.0f}, sampleX, sampleY, &direction)) {
        return InvalidIndex;
    }
    AlphaRasterFootprint footprint;
    footprint.side = {1.0f, 0.0f, 0.0f};
    footprint.up = {0.0f, 1.0f, 0.0f};
    footprint.depth = {0.0f, 0.0f, 1.0f};
    footprint.inverseDepthRange = 1.0f / (farZ - nearZ);
    footprint.constantDepthBias = 0.000009999999747378752f;
    footprint.slopeScaleDepthBias = 0.69999998807907104f;
    footprint.perspective = true;
    footprint.perspectiveDov = {0.0f, 0.0f, 1.0f};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -1.0f;
    footprint.perspectiveRightSlope = 1.0f;
    footprint.perspectiveBottomSlope = -1.0f;
    footprint.perspectiveTopSlope = 1.0f;
    footprint.perspectiveNearZ = 0.001f;
    footprint.perspectiveFarZ = 1000.0f;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    std::uint32_t winner = InvalidIndex;
    float distance = farZ;
    if (!bvh.NearestIntersection(
                {0.0f, 0.0f, 0.0f}, direction,
                nearZ, farZ, &distance, &winner,
                true, false, &footprint)) {
        return InvalidIndex;
    }
    if (rawDistance != nullptr) *rawDistance = distance;
    return winner;
}

bool StandaloneLightMapRasterCoversForTesting(
        const std::array<std::array<float, 2u>, 3u> &triangle,
        int x, int y) {
    return NativeRasterCoversTexel(
            {{{triangle[0][0], triangle[0][1]},
              {triangle[1][0], triangle[1][1]},
              {triangle[2][0], triangle[2][1]}}},
            x, y);
}

bool StandaloneLightMapD3DClipRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clipVertices{};
    for (std::size_t vertex = 0u; vertex < clipVertices.size(); ++vertex) {
        const Vec3 point{
                triangle[vertex][0u], triangle[vertex][1u],
                triangle[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        clipVertices[vertex] = {
                dp4(0u), dp4(1u), dp4(2u), dp4(3u)};
    }
    return NativeD3DClipRasterCovers(clipVertices, x, y);
}

bool StandaloneLightMapShadowRasterDistanceAcceptedForTesting(
        bool perspective, float distance,
        float minimumDistance, float maximumDistance) {
    AlphaRasterFootprint footprint;
    footprint.perspective = perspective;
    return NativeShadowRasterDistanceAccepted(
            &footprint, distance, minimumDistance, maximumDistance);
}

bool StandaloneLightMapDirectionalRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &dov,
        float halfX, float halfY, float nearZ, float farZ,
        int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    triangle.bounds.Include(triangle.a);
    triangle.bounds.Include(triangle.a + triangle.edge1);
    triangle.bounds.Include(triangle.a + triangle.edge2);
    triangle.centroid = triangle.a +
            (triangle.edge1 + triangle.edge2) / 3.0f;
    triangle.instanceIndex = 0u;
    triangle.sourceTriangleIndex = 0u;
    triangle.vpackerCaster = true;
    triangle.staticVisionCaster = true;

    NativeShadowProjection projection;
    projection.center = {center[0u], center[1u], center[2u]};
    projection.dov = Normalize({dov[0u], dov[1u], dov[2u]});
    NativeSetDovFrame(projection.dov, &projection.side, &projection.up);
    projection.side = projection.side * -1.0f;
    projection.up = projection.up * -1.0f;
    projection.halfX = halfX;
    projection.halfY = halfY;
    projection.nearZ = nearZ;
    projection.farZ = farZ;
    projection.inverseDepthRange = 1.0f / (farZ - nearZ);

    TriangleBvh bvh({triangle});
    std::uint32_t hit = InvalidIndex;
    NativeShadowSampleDepth(
            bvh, projection, x, y, true, false, true,
            InvalidIndex, 0.5f, nullptr, nullptr, &hit);
    return hit != InvalidIndex;
}

std::uint32_t StandaloneLightMapSpotMipLevelForTesting(
        const std::vector<float> &farDistances, float minimumDepth,
        float bottomSlope, float topSlope) {
    return SelectPlugTreeVisualMipLevel(
            farDistances, minimumDepth, 1.0f,
            (topSlope - bottomSlope) * 0.5f);
}

std::uint32_t StandaloneLightMapSpotMipLevelFromAlignedBoundsForTesting(
        const std::vector<float> &farDistances, float centerDepth,
        const std::array<float, 3u> &halfExtents, float nearZ,
        float bottomSlope, float topSlope) {
    const float radius = Length(
            {halfExtents[0u], halfExtents[1u], halfExtents[2u]});
    return StandaloneLightMapSpotMipLevelForTesting(
            farDistances, centerDepth - radius - nearZ,
            bottomSlope, topSlope);
}

std::uint8_t StandaloneLightMapSampleAlphaForTesting(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const std::array<float, 2u> &uv,
        float mipLevel) {
    return static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::nearbyint(
                    SampleWrappedAlpha(texture, {uv[0u], uv[1u]}, mipLevel))),
            0, 255));
}

std::uint8_t StandaloneLightMapSampleAddressedAlphaForTesting(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const std::array<float, 2u> &uv, float mipLevel,
        const std::array<unsigned, 2u> &address) {
    return static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::nearbyint(
                    SampleAlpha(
                            texture, {uv[0u], uv[1u]},
                            mipLevel, address))),
            0, 255));
}

float StandaloneLightMapAnisotropicAlphaForTesting(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const std::array<float, 2u> &uv,
        const std::array<float, 2u> &derivativeX,
        const std::array<float, 2u> &derivativeY) {
    PerspectiveTextureDerivatives derivatives;
    derivatives.x = {derivativeX[0u], derivativeX[1u]};
    derivatives.y = {derivativeY[0u], derivativeY[1u]};
    derivatives.valid = true;
    return SampleWrappedAnisotropicAlpha(
            texture, {uv[0u], uv[1u]}, derivatives);
}

std::uint32_t StandaloneLightMapSpotSampleGridSideForTesting(
        std::uint32_t requestedCount) {
    return NativeSpotSampleGridSide(requestedCount);
}

std::array<float, 3u> StandaloneLightMapSpotSamplePositionForTesting(
        const sandbox::PhysicsSandboxRenderLight &light,
        std::uint32_t side, std::uint32_t x, std::uint32_t y) {
    const Vec3 position = NativeSpotSamplePosition(light, side, x, y);
    return {position.x, position.y, position.z};
}

float StandaloneLightMapSlopeMipLevelForTesting(unsigned level) {
    return NativeSlopeMipLevelValue(level);
}

float StandaloneLightMapSlopeMipSampleForTesting(float rho) {
    return NativeSlopeMipSample(rho);
}

float StandaloneLightMapSlopeMipSampleFromQuadForTesting(
        float depth00, float depth10, float depth01) {
    return NativeSlopeMipSampleFromQuad(depth00, depth10, depth01);
}

float StandaloneLightMapLocalLightAccumulationForTesting(
        float value, std::uint32_t sampleCount) {
    return NativeLocalLightAccumulationStep(
            0.0f, value, 1.0f / static_cast<float>(sampleCount),
            sampleCount == 1u);
}

float StandaloneLightMapAccumulationUnorm16ForTesting(float value) {
    return QuantizeAccumulationUnorm16(value);
}

std::array<float, 3u> StandaloneLightMapRgbAmbientCubeForTesting(
        const std::array<std::vector<StandaloneLightMapCubeLevel>, 6u> &faces,
        const std::array<float, 3u> &direction) {
    const auto color = SampleRgbAmbientCube(faces, {direction[0u], direction[1u], direction[2u]});
    return {color.x, color.y, color.z};
}

std::uint8_t StandaloneLightMapAdditiveA8ForTesting(
        std::uint8_t destination, float source) {
    return ToByte(NativeAdditiveA8Blend(
            static_cast<float>(destination) / 255.0f, source));
}

std::uint8_t StandaloneLightMapMapAccumA8ForTesting(
        std::uint8_t destination, std::uint16_t accumulation, float color) {
    const float accumulationValue =
            static_cast<float>(accumulation) / 65535.0f;
    return ToByte(NativeAdditiveA8Blend(
            static_cast<float>(destination) / 255.0f,
            NativeMapAccumSource(accumulationValue, color)));
}

std::array<float, 3u> StandaloneLightMapLocalLightIncomingForTesting(
        const std::array<float, 3u> &toLight) {
    const Vec3 incoming = NativeLocalLightIncoming(
            {toLight[0u], toLight[1u], toLight[2u]});
    return {incoming.x, incoming.y, incoming.z};
}

float StandaloneLightMapLocalLightValueForTesting(
        const std::array<float, 3u> &toLight,
        const std::array<float, 3u> &normal,
        const std::array<float, 3u> &direction,
        float radius, float innerCosine, float outerCosine) {
    return NativeLocalLightShader(
                   {toLight[0u], toLight[1u], toLight[2u]},
                   {normal[0u], normal[1u], normal[2u]},
                   {direction[0u], direction[1u], direction[2u]},
                   radius, innerCosine, outerCosine, true)
            .value;
}

float StandaloneLightMapDirectLocalLightSourceForTesting(
        const std::array<float, 3u> &toLight,
        const std::array<float, 3u> &normal,
        const std::array<float, 3u> &direction,
        float radius, float innerCosine, float outerCosine, float color) {
    const NativeLocalLightShaderResult shader = NativeLocalLightShader(
            {toLight[0u], toLight[1u], toLight[2u]},
            {normal[0u], normal[1u], normal[2u]},
            {direction[0u], direction[1u], direction[2u]},
            radius, innerCosine, outerCosine, true);
    return NativeDirectLocalLightSource(shader, color);
}

float StandaloneLightMapOrthographicSlopeBiasForTesting(
        const std::array<float, 3u> &depthPlane, int texelX, int texelY) {
    return NativeOrthographicShadowSlopeBias(depthPlane, texelX, texelY);
}

std::array<std::array<float, 4u>, 3u>
StandaloneLightMapOrthographicTextureRowsForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float halfX, float halfY, float nearZ,
        float inverseDepthRange, float receiverDepthBias) {
    NativeShadowProjection projection;
    projection.center = {center[0u], center[1u], center[2u]};
    projection.side = {side[0u], side[1u], side[2u]};
    projection.up = {up[0u], up[1u], up[2u]};
    projection.dov = {dov[0u], dov[1u], dov[2u]};
    projection.halfX = halfX;
    projection.halfY = halfY;
    projection.nearZ = nearZ;
    projection.inverseDepthRange = inverseDepthRange;
    projection.receiverDepthBias = receiverDepthBias;
    const auto rows = NativeOrthographicShadowTextureRows(projection);
    std::array<std::array<float, 4u>, 3u> result{};
    for (std::size_t index = 0u; index < rows.size(); ++index) {
        result[index] = {
                rows[index].x, rows[index].y,
                rows[index].z, rows[index].w};
    }
    return result;
}

float StandaloneLightMapPerspectiveReceiverDepthForTesting(
        float receiverZ, float nearZ, float inverseDepthRange,
        float receiverDepthBias) {
    return NativePerspectiveReceiverDepth(
            receiverZ, nearZ, inverseDepthRange, receiverDepthBias);
}

float StandaloneLightMapSpotReceiverShaderDepthForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &dov,
        float nearZ, float inverseDepthRange, float receiverDepthBias) {
    NativeSpotShadowProjection projection;
    projection.position = {position[0u], position[1u], position[2u]};
    projection.dov = {dov[0u], dov[1u], dov[2u]};
    projection.nearZ = nearZ;
    projection.inverseDepthRange = inverseDepthRange;
    projection.receiverDepthBias = receiverDepthBias;
    return NativeSpotReceiverShaderDepth(
            projection, {receiver[0u], receiver[1u], receiver[2u]});
}

bool StandaloneLightMapShadowViewportContainsForTesting(int x, int y) {
    return NativeShadowViewportContains(x, y);
}

std::array<std::array<float, 3u>, 2u>
StandaloneLightMapPreservedSpotAxesForTesting(
        const sandbox::PhysicsSandboxRenderLight &light) {
    Vec3 side{};
    Vec3 up{};
    if (!NativePreservedSpotAxes(light, &side, &up)) return {};
    return {{{side.x, side.y, side.z}, {up.x, up.y, up.z}}};
}

std::array<float, 2u> StandaloneLightMapSpotRaySlopesForTesting(
        const sandbox::PhysicsSandboxRenderLight &light,
        const std::array<float, 3u> &dovValues,
        float sampleX, float sampleY) {
    Vec3 side{};
    Vec3 up{};
    Vec3 direction{};
    const Vec3 dov{dovValues[0u], dovValues[1u], dovValues[2u]};
    if (!NativePreservedSpotAxes(light, &side, &up) ||
        !NativeSpotRayDirection(
                side, up, dov, sampleX, sampleY, &direction)) {
        return {};
    }
    const float forward = Dot(dov, direction);
    return {{Dot(side, direction) / forward,
             Dot(up, direction) / forward}};
}

std::vector<std::uint32_t>
StandaloneLightMapSpotReceiverInstancesForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const std::array<float, 3u> &samplePosition) {
    const NativeVpackerCullScene cullScene =
            BuildNativeVpackerCullScene(scene);
    std::unordered_set<std::uint32_t> instances;
    NativeSpotReceiverBounds(
            cullScene, light,
            {samplePosition[0], samplePosition[1], samplePosition[2]},
            &instances);
    std::vector<std::uint32_t> result(instances.begin(), instances.end());
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<std::array<float, 6u>>
StandaloneLightMapAccumulatedSpotReceiverBoundsForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const std::vector<std::array<float, 3u>> &samplePositions) {
    const NativeVpackerCullScene cullScene =
            BuildNativeVpackerCullScene(scene);
    NativeAlignedBox accumulatedBounds;
    std::unordered_set<const NativeVpackerCullObject *> accumulatedObjects;
    std::vector<std::array<float, 6u>> result;
    result.reserve(samplePositions.size());
    for (const auto &samplePosition : samplePositions) {
        NativeSpotReceiverBounds(
                cullScene, light,
                {samplePosition[0u], samplePosition[1u],
                 samplePosition[2u]},
                nullptr, &accumulatedBounds, &accumulatedObjects);
        result.push_back({
                accumulatedBounds.center.x, accumulatedBounds.center.y,
                accumulatedBounds.center.z, accumulatedBounds.half.x,
                accumulatedBounds.half.y, accumulatedBounds.half.z});
    }
    return result;
}

std::array<float, 6u> StandaloneLightMapVpackerShadowBoundsForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    const NativeAlignedBox bounds = NativeAllTreesHqShadowBounds(
            BuildNativeVpackerCullScene(scene));
    return {bounds.center.x, bounds.center.y, bounds.center.z,
            bounds.half.x, bounds.half.y, bounds.half.z};
}

std::vector<std::uint32_t>
StandaloneLightMapPackedReceiverInstancesForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    return NativeVpackerPackedInstanceIndices(scene);
}

std::vector<std::array<float, 6u>>
StandaloneLightMapPackedBoundsForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    const NativeVpackerCullScene cullScene =
            BuildNativeVpackerCullScene(scene);
    std::vector<std::array<float, 6u>> result;
    for (const auto &cell : cullScene.cells) {
        for (const auto &object : cell.packed) {
            result.push_back({object.center.x, object.center.y,
                              object.center.z, object.halfExtents.x,
                              object.halfExtents.y,
                              object.halfExtents.z});
        }
    }
    return result;
}

bool StandaloneLightMapPerspectiveRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        float nearZ, float farZ, int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    triangle.bounds.Include(triangle.a);
    triangle.bounds.Include(triangle.a + triangle.edge1);
    triangle.bounds.Include(triangle.a + triangle.edge2);
    triangle.centroid = triangle.a +
            (triangle.edge1 + triangle.edge2) / 3.0f;
    triangle.doubleSided = true;
    triangle.vpackerCaster = true;
    TriangleBvh bvh({triangle});

    NativeSpotShadowProjection projection;
    projection.side = {1.0f, 0.0f, 0.0f};
    projection.up = {0.0f, 1.0f, 0.0f};
    projection.dov = {0.0f, 0.0f, 1.0f};
    projection.leftSlope = -1.0f;
    projection.rightSlope = 1.0f;
    projection.bottomSlope = -1.0f;
    projection.topSlope = 1.0f;
    projection.nearZ = nearZ;
    projection.farZ = farZ;
    projection.inverseDepthRange = 1.0f / (farZ - nearZ);
    projection.valid = farZ > nearZ;
    sandbox::PhysicsSandboxRenderScene scene;
    std::uint32_t hit = InvalidIndex;
    NativeSpotShadowSampleDepth(
            bvh, projection, x, y, scene, {}, InvalidIndex, &hit);
    return hit != InvalidIndex;
}

std::array<float, 2u> StandaloneLightMapLlvmPipePerspectiveUvForTesting(
        const std::array<std::array<float, 3u>, 3u> &clipPositions,
        const std::array<std::array<float, 2u>, 3u> &uvValues,
        int x, int y) {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    std::array<Vec2, 3u> uv{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        const float clipX = clipPositions[vertex][0u];
        const float clipY = clipPositions[vertex][1u];
        const float clipW = clipPositions[vertex][2u];
        const float inverseW = 1.0f / clipW;
        const std::array<float, 2u> interpolationPosition =
                NativeLlvmPipeWindowPosition(clipX, clipY, clipW);
        vertices[vertex] = {
                0.0f, 0.0f, 0.0f, inverseW,
                interpolationPosition[0u], interpolationPosition[1u],
                clipX, clipY, 0.0f, clipW};
        uv[vertex] = {uvValues[vertex][0u], uvValues[vertex][1u]};
    }
    Vec2 result{};
    if (!NativeLlvmPipePerspectiveUvAtTexel(vertices, uv, x, y, &result)) {
        return {};
    }
    return {{result.x, result.y}};
}

std::array<float, 3u> StandaloneLightMapLlvmPipeAffineVec3ForTesting(
        const std::array<std::array<float, 2u>, 3u> &windowVertices,
        const std::array<std::array<float, 3u>, 3u> &values,
        int x, int y) {
    std::array<Vec2, 3u> nativeWindow{};
    std::array<Vec3, 3u> nativeValues{};
    for (std::size_t vertex = 0u; vertex < nativeWindow.size(); ++vertex) {
        nativeWindow[vertex] = {
                windowVertices[vertex][0u], windowVertices[vertex][1u]};
        nativeValues[vertex] = {
                values[vertex][0u], values[vertex][1u],
                values[vertex][2u]};
    }
    NativeLlvmPipeVec3Planes planes{};
    if (!NativeLlvmPipeAffineVec3Planes(
                nativeWindow, nativeValues, &planes)) {
        return {};
    }
    const Vec3 result = NativeLlvmPipeEvaluateVec3Planes(planes, x, y);
    return {{result.x, result.y, result.z}};
}

std::array<float, 3u> StandaloneLightMapLlvmPipeRectangleAffineVec3ForTesting(
        const std::array<std::array<float, 2u>, 6u> &windowVertices,
        const std::array<std::array<float, 3u>, 6u> &values,
        int x, int y) {
    std::array<Vec2, 6u> nativeWindow{};
    std::array<Vec3, 6u> nativeValues{};
    for (std::size_t vertex = 0u; vertex < nativeWindow.size(); ++vertex) {
        nativeWindow[vertex] = {
                windowVertices[vertex][0u], windowVertices[vertex][1u]};
        nativeValues[vertex] = {
                values[vertex][0u], values[vertex][1u], values[vertex][2u]};
    }
    NativeLlvmPipeVec3Planes planes{};
    NativeLlvmPipeVec3Planes duplicatePlanes{};
    if (!NativeLlvmPipeRectangleAffineVec3Planes(
                nativeWindow, nativeValues, nativeValues,
                &planes, &duplicatePlanes)) {
        return {};
    }
    const Vec3 result = NativeLlvmPipeEvaluateVec3Planes(planes, x, y);
    return {{result.x, result.y, result.z}};
}

std::array<float, 2u> StandaloneLightMapRasterPositionForTesting(
        const std::array<float, 2u> &sourceUv,
        const std::array<float, 4u> &mapping, float atlasSize,
        bool preconvertMultiBlock) {
    const Vec2 result = NativeLightMapRasterPosition(
            {sourceUv[0u], sourceUv[1u]}, mapping, atlasSize,
            preconvertMultiBlock);
    return {{result.x, result.y}};
}

std::array<float, 3u> StandaloneLightMapRasterVertexNormalForTesting(
        const std::array<float, 3u> &normal, std::uint32_t compression) {
    const Vec3 result = NativeRasterVertexNormal(
            {normal[0u], normal[1u], normal[2u]}, compression);
    return {{result.x, result.y, result.z}};
}

std::uint32_t StandaloneLightMapLlvmPipeBiasedD24ForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        int x, int y) {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        const Vec3 point{
                positions[vertex][0u], positions[vertex][1u],
                positions[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        vertices[vertex] = NativeLlvmPipeProjectedPoint(
                dp4(0u), dp4(1u), dp4(2u), dp4(3u));
    }
    std::array<float, 3u> depthPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices,
                {vertices[0u].depth, vertices[1u].depth,
                 vertices[2u].depth},
                &depthPlane)) {
        return 0x00ffffffu;
    }
    const float depth = NativeLlvmPipeEvaluatePlane(
                                depthPlane, static_cast<float>(x),
                                static_cast<float>(y)) +
            NativeLlvmPipeD24PolygonOffset(
                    vertices, 0.000009999999747378752f,
                    0.69999998807907104f);
    return NativeLlvmPipeD24Depth(depth);
}

bool StandaloneLightMapGpuShadowCullingForTesting() {
    std::uint32_t state = 0x7c9a184du;
    const auto random = [&]() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8u) * (1.0f / 16777216.0f);
    };
    std::size_t rejected = 0u;
    for (const auto size : {64u, 2048u, 8192u}) {
        for (unsigned iteration = 0u; iteration < 16384u; ++iteration) {
            const Vec3 center{random() * 4096.0f - 2048.0f,
                    random() * 4096.0f - 2048.0f, random() * 2048.0f - 32.0f};
            const float extent = random() * 64.0f;
            std::array<Vec3, 3u> points{};
            Aabb bounds;
            for (auto &point : points) {
                point = center + Vec3{(random() - 0.5f) * extent,
                        (random() - 0.5f) * extent, (random() - 0.5f) * extent};
                bounds.Include(point);
            }
            const std::array<NativeShaderRow, 4u> rows{{
                    {random() * 4.0f - 2.0f, random() - 0.5f, random() - 0.5f, random() * 512.0f},
                    {random() - 0.5f, random() * 4.0f - 2.0f, random() - 0.5f, random() * 512.0f},
                    {0.0f, 0.0f, 1.0001f, -0.1f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
            if (GpuShadowBoundsMayIntersect(bounds, rows, size)) continue;
            ++rejected;
            std::array<NativeClipPoint, 3u> clip{};
            for (unsigned vertex = 0u; vertex < 3u; ++vertex) {
                const auto dp4 = [&](unsigned row) {
                    return NativeShaderDp4(points[vertex],
                            {rows[row].x, rows[row].y, rows[row].z}, rows[row].w);
                };
                clip[vertex] = {dp4(0u), dp4(1u), dp4(2u), dp4(3u)};
            }
            std::array<NativeClipPoint, 12u> polygon{};
            if (NativeD3DClipPolygon(clip, &polygon, size) >= 3u) return false;
        }
    }
    Aabb bounds;
    bounds.Include(Vec3{0.0f, 0.0f, 0.0f});
    auto nonfinite = std::array<NativeShaderRow, 4u>{};
    nonfinite[0u].x = std::numeric_limits<float>::quiet_NaN();
    return rejected > 10000u && GpuShadowBoundsMayIntersect(bounds, nonfinite, 2048u);
}

bool StandaloneLightMapPreparedPerspectiveIdentityForTesting() {
    constexpr std::array<std::array<Vec3, 3u>, 8u> fixtures{{
            {{{-2.0f, -2.0f, 2.0f}, {2.0f, -2.0f, 2.0f}, {0.0f, 2.0f, 2.0f}}},
            {{{-8.0f, -2.0f, 0.0001f}, {2.0f, -2.0f, 2.0f}, {0.0f, 5.0f, 2.0f}}},
            {{{-2.0f, -2.0f, 2.0f}, {2.0f, -2.0f, 2000.0f}, {0.0f, 2.0f, 2.0f}}},
            {{{-4.0f, -8.0f, -1.0f}, {4.0f, -2.0f, 3.0f}, {0.0f, 8.0f, 3.0f}}},
            {{{-0.5f, -0.5f, 1.0f}, {0.5f, -0.5f, 1.0f}, {0.0f, 0.5f, 1.0f}}},
            {{{-1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f}}},
            {{{-2.0f, -2.0f, -2.0f}, {2.0f, -2.0f, -2.0f}, {0.0f, 2.0f, -2.0f}}},
            {{{-0x1.000002p+0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
              {0.0f, 0x1.fffffep-1f, 1.0f}}}}};
    const auto same = [](float left, float right) {
        return std::memcmp(&left, &right, sizeof(float)) == 0;
    };
    for (const std::uint32_t size : {64u, 2048u, 8192u}) {
        for (const bool local : {false, true}) {
            AlphaRasterFootprint footprint;
            footprint.perspective = true;
            footprint.shadowMapSize = size;
            footprint.side = {1.0f, 0.0f, 0.0f};
            footprint.up = {0.0f, 1.0f, 0.0f};
            footprint.perspectiveDov = {0.0f, 0.0f, 1.0f};
            footprint.perspectiveNearZ = 0.001f;
            footprint.perspectiveFarZ = 1000.0f;
            footprint.perspectiveLeftSlope = footprint.perspectiveBottomSlope = -1.0f;
            footprint.perspectiveRightSlope = footprint.perspectiveTopSlope = 1.0f;
            footprint.constantDepthBias = 0.000009999999747378752f;
            footprint.slopeScaleDepthBias = 0.69999998807907104f;
            if (local) {
                footprint.perspectivePosition = {512.03125f, -32.0f, 64.0f};
                footprint.side = {0.0f, 0.0f, -1.0f};
                footprint.perspectiveDov = {1.0f, 0.0f, 0.0f};
            }
            // More triangles than slots exercises replacement as well as hits.
            std::vector<TraceTriangle> triangles(520u);
            for (std::size_t index = 0u; index < triangles.size(); ++index) {
                auto &triangle = triangles[index];
                const auto &points = fixtures[index % fixtures.size()];
                triangle.a = triangle.nativeLocalA = points[0u];
                triangle.edge1 = triangle.nativeLocalEdge1 = points[1u] - points[0u];
                triangle.edge2 = triangle.nativeLocalEdge2 = points[2u] - points[0u];
                triangle.uvA = {-0.125f, 0.75f};
                triangle.uvB = {2.03125f, -1.125f};
                triangle.uvC = {0.5625f, 3.25f};
                triangle.hasNativeLocalTransform = local;
                if (local) {
                    triangle.nativeWorldTransform.basisX = {0.0f, 0.0f, -1.0f};
                    triangle.nativeWorldTransform.basisY = {0.0f, 1.0f, 0.0f};
                    triangle.nativeWorldTransform.basisZ = {1.0f, 0.0f, 0.0f};
                    triangle.nativeWorldTransform.translation = {512.03125f, -32.0f, 64.0f};
                    triangle.a = {triangle.nativeLocalA.z + 512.03125f,
                            triangle.nativeLocalA.y - 32.0f,
                            -triangle.nativeLocalA.x + 64.0f};
                    triangle.edge1 = {triangle.nativeLocalEdge1.z,
                            triangle.nativeLocalEdge1.y, -triangle.nativeLocalEdge1.x};
                    triangle.edge2 = {triangle.nativeLocalEdge2.z,
                            triangle.nativeLocalEdge2.y, -triangle.nativeLocalEdge2.x};
                }
            }
            PreparedPerspectiveTriangles storage;
            auto otherProjection = footprint;
            otherProjection.perspectivePosition.x += 0.25f;
            otherProjection.perspectiveNearZ = 0.125f;
            otherProjection.perspectiveFarZ = 3.0f;
            otherProjection.perspectiveLeftSlope = -0.75f;
            otherProjection.perspectiveTopSlope = 1.25f;
            const std::array<int, 7u> texels{{0, 1, static_cast<int>(size / 4u),
                    static_cast<int>(size / 2u), static_cast<int>(3u * size / 4u),
                    static_cast<int>(size) - 2, static_cast<int>(size) - 1}};
            for (std::size_t pass = 0u; pass < 2u; ++pass) {
                for (std::size_t index = 0u; index < triangles.size(); ++index) {
                    const auto &triangle = triangles[pass == 0u
                            ? index : triangles.size() - 1u - index];
                    for (const int x : texels) {
                        for (const int y : texels) {
                            footprint.perspectiveTexelX = x;
                            footprint.perspectiveTexelY = y;
                            auto prepared = footprint;
                            prepared.preparedPerspective = &storage;
                            prepared.perspectiveProjection = &footprint;
                            auto *setup = PreparedPerspectiveFor(triangle, prepared);
                            const bool coverage = NativeD3DClipRasterCovers(
                                    setup->clip, x, y, size);
                            if (coverage != setup->Covers(x, y) ||
                                !same(NativePerspectiveRasterDepth(triangle, footprint),
                                      NativePerspectiveRasterDepth(triangle, prepared)) ||
                                !same(ShadowRasterDepthBias(triangle, footprint),
                                      ShadowRasterDepthBias(triangle, prepared))) {
                                return false;
                            }
                            for (const auto &sample : std::array<std::array<int, 2u>, 4u>{{
                                         {{x, y}}, {{x & ~1, y & ~1}},
                                         {{(x & ~1) + 1, y & ~1}},
                                         {{x & ~1, (y & ~1) + 1}}}}) {
                                Vec2 expected{}, actual{};
                                const bool expectedValid = PerspectiveTriangleUvAtTexel(
                                        triangle, footprint, sample[0u], sample[1u], &expected);
                                const bool actualValid = PerspectiveTriangleUvAtTexel(
                                        triangle, prepared, sample[0u], sample[1u], &actual);
                                if (expectedValid != actualValid || !same(expected.x, actual.x) ||
                                    !same(expected.y, actual.y)) return false;
                                if (!same(NativePerspectiveShadowColorDepthAtSample(
                                                  triangle, footprint, sample[0u], sample[1u]),
                                          NativePerspectiveShadowColorDepthAtSample(
                                                  triangle, prepared, sample[0u], sample[1u]))) {
                                    return false;
                                }
                            }
                            otherProjection.perspectiveTexelX = x;
                            otherProjection.perspectiveTexelY = y;
                            auto otherPrepared = otherProjection;
                            otherPrepared.preparedPerspective = &storage;
                            otherPrepared.perspectiveProjection = &otherProjection;
                            Vec2 expected{}, actual{};
                            const bool expectedValid = PerspectiveTriangleUvAtTexel(
                                    triangle, otherProjection, x, y, &expected);
                            const bool actualValid = PerspectiveTriangleUvAtTexel(
                                    triangle, otherPrepared, x, y, &actual);
                            if (expectedValid != actualValid || !same(expected.x, actual.x) ||
                                !same(expected.y, actual.y) ||
                                !same(NativePerspectiveRasterDepth(triangle, otherProjection),
                                      NativePerspectiveRasterDepth(triangle, otherPrepared)) ||
                                !same(NativePerspectiveShadowColorDepth(triangle, otherProjection),
                                      NativePerspectiveShadowColorDepth(triangle, otherPrepared))) {
                                return false;
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}

float StandaloneLightMapPerspectiveMipLevelForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<std::array<float, 2u>, 3u> &uv,
        std::uint32_t textureWidth, std::uint32_t textureHeight,
        int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    triangle.uvA = {uv[0u][0u], uv[0u][1u]};
    triangle.uvB = {uv[1u][0u], uv[1u][1u]};
    triangle.uvC = {uv[2u][0u], uv[2u][1u]};
    triangle.uvEdge1 = {
            uv[1u][0u] - uv[0u][0u],
            uv[1u][1u] - uv[0u][1u]};
    triangle.uvEdge2 = {
            uv[2u][0u] - uv[0u][0u],
            uv[2u][1u] - uv[0u][1u]};
    AlphaRasterFootprint footprint;
    footprint.side = {1.0f, 0.0f, 0.0f};
    footprint.up = {0.0f, 1.0f, 0.0f};
    footprint.perspectiveDov = {0.0f, 0.0f, 1.0f};
    footprint.perspective = true;
    footprint.perspectivePosition = {};
    footprint.perspectiveLeftSlope = -1.0f;
    footprint.perspectiveRightSlope = 1.0f;
    footprint.perspectiveBottomSlope = -1.0f;
    footprint.perspectiveTopSlope = 1.0f;
    footprint.perspectiveNearZ = 0.001f;
    footprint.perspectiveFarZ = 1000.0f;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    Vec2 centerUv{};
    if (!PerspectiveTriangleUvAtTexel(
                triangle, footprint, x, y, &centerUv)) {
        return 0.0f;
    }
    return PerspectiveTriangleMipLevel(
            PerspectiveTriangleUvDerivatives(triangle, footprint, centerUv),
            static_cast<float>(textureWidth),
            static_cast<float>(textureHeight));
}

float StandaloneLightMapPerspectiveRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspective = true;
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    return NativePerspectiveRasterDepth(triangle, footprint);
}

float StandaloneLightMapPerspectiveBiasedRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspective = true;
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.constantDepthBias = 0.000009999999747378752f;
    footprint.slopeScaleDepthBias = 0.69999998807907104f;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    return NativePerspectiveRasterDepth(triangle, footprint) +
            ShadowRasterDepthBias(triangle, footprint);
}

float StandaloneLightMapPerspectiveTransformedRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &localPositions,
        const sandbox::PhysicsSandboxTransform &transform,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto localPoint = [&](std::size_t vertex) {
        return Vec3{localPositions[vertex][0u], localPositions[vertex][1u],
                    localPositions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.nativeLocalA = localPoint(0u);
    triangle.nativeLocalEdge1 = localPoint(1u) - triangle.nativeLocalA;
    triangle.nativeLocalEdge2 = localPoint(2u) - triangle.nativeLocalA;
    triangle.nativeWorldTransform = transform;
    triangle.hasNativeLocalTransform = true;
    triangle.a = TransformPoint(transform, triangle.nativeLocalA);
    const Vec3 worldB = TransformPoint(transform, localPoint(1u));
    const Vec3 worldC = TransformPoint(transform, localPoint(2u));
    triangle.edge1 = worldB - triangle.a;
    triangle.edge2 = worldC - triangle.a;
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspective = true;
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    return NativePerspectiveRasterDepth(triangle, footprint);
}

float StandaloneLightMapPerspectiveShadowColorDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        float nearZ, float farZ, int x, int y) {
    std::array<NativeShaderRow, 4u> rows{};
    for (std::size_t row = 0u; row < rows.size(); ++row) {
        rows[row] = {
                shaderRows[row][0u], shaderRows[row][1u],
                shaderRows[row][2u], shaderRows[row][3u]};
    }
    const float inverseDepthRange = 1.0f / (farZ - nearZ);
    const float depthTranslation = -nearZ * inverseDepthRange;
    const float translatedW = rows[3u].w * inverseDepthRange;
    const NativeShaderRow colorDepthRow{
            rows[3u].x * inverseDepthRange,
            rows[3u].y * inverseDepthRange,
            rows[3u].z * inverseDepthRange,
            translatedW + depthTranslation};
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        const Vec3 point{
                localTriangle[vertex][0u], localTriangle[vertex][1u],
                localTriangle[vertex][2u]};
        const auto dp4 = [&](const NativeShaderRow &row) {
            return NativeShaderDp4(
                    point, {row.x, row.y, row.z}, row.w);
        };
        clip[vertex] = {
                dp4(rows[0u]), dp4(rows[1u]),
                dp4(rows[2u]), dp4(rows[3u]),
                dp4(colorDepthRow)};
    }
    return NativeLlvmPipeClippedPerspectiveScalarAtTexel(clip, x, y);
}

float StandaloneLightMapClippedPerspectiveShadowWithSlopeForTesting(
        const std::array<std::array<float, 5u>, 3u> &clipVertices,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        clip[vertex] = {
                clipVertices[vertex][0u], clipVertices[vertex][1u],
                clipVertices[vertex][2u], clipVertices[vertex][3u],
                clipVertices[vertex][4u]};
    }
    const auto depthAt = [&](int sampleX, int sampleY) {
        return NativeLlvmPipeClippedPerspectiveScalarAtSample(
                clip, x, y, sampleX, sampleY);
    };
    const int quadX = x & ~1;
    const int quadY = y & ~1;
    const float depth00 = depthAt(quadX, quadY);
    const float depth10 = depthAt(quadX + 1, quadY);
    const float depth01 = depthAt(quadX, quadY + 1);
    return depthAt(x, y) +
            NativeSlopeMipSampleFromQuad(depth00, depth10, depth01);
}

float StandaloneLightMapClippedPerspectiveScalarForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 5u> &shaderRows,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        const Vec3 point{
                localTriangle[vertex][0u], localTriangle[vertex][1u],
                localTriangle[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        clip[vertex] = {
                dp4(0u), dp4(1u), dp4(2u), dp4(3u), dp4(4u)};
    }
    return NativeLlvmPipeClippedPerspectiveScalarAtTexel(clip, x, y);
}

std::array<float, 2u>
StandaloneLightMapClippedPerspectiveUvForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        const std::array<std::array<float, 2u>, 3u> &vertexUv,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        const Vec3 point{
                localTriangle[vertex][0u], localTriangle[vertex][1u],
                localTriangle[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        clip[vertex] = {
                dp4(0u), dp4(1u), dp4(2u), dp4(3u),
                vertexUv[vertex][0u]};
    }
    const float u = NativeLlvmPipeClippedPerspectiveScalarAtTexel(
            clip, x, y);
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        clip[vertex].value = vertexUv[vertex][1u];
    }
    const float v = NativeLlvmPipeClippedPerspectiveScalarAtTexel(
            clip, x, y);
    return {{u, v}};
}

bool StandaloneLightMapPerspectiveTransformedRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &localPositions,
        const sandbox::PhysicsSandboxTransform &transform,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto localPoint = [&](std::size_t vertex) {
        return Vec3{localPositions[vertex][0u], localPositions[vertex][1u],
                    localPositions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.nativeLocalA = localPoint(0u);
    triangle.nativeLocalEdge1 = localPoint(1u) - triangle.nativeLocalA;
    triangle.nativeLocalEdge2 = localPoint(2u) - triangle.nativeLocalA;
    triangle.nativeWorldTransform = transform;
    triangle.hasNativeLocalTransform = true;
    triangle.a = TransformPoint(transform, triangle.nativeLocalA);
    const Vec3 worldB = TransformPoint(transform, localPoint(1u));
    const Vec3 worldC = TransformPoint(transform, localPoint(2u));
    triangle.edge1 = worldB - triangle.a;
    triangle.edge2 = worldC - triangle.a;
    triangle.bounds.Include(triangle.a);
    triangle.bounds.Include(worldB);
    triangle.bounds.Include(worldC);
    triangle.centroid = triangle.a +
            (triangle.edge1 + triangle.edge2) / 3.0f;
    triangle.doubleSided = true;
    triangle.vpackerCaster = true;
    TriangleBvh bvh({triangle});

    NativeSpotShadowProjection projection;
    projection.position = {position[0u], position[1u], position[2u]};
    projection.side = {side[0u], side[1u], side[2u]};
    projection.up = {up[0u], up[1u], up[2u]};
    projection.dov = {dov[0u], dov[1u], dov[2u]};
    projection.leftSlope = -slope;
    projection.rightSlope = slope;
    projection.bottomSlope = -slope;
    projection.topSlope = slope;
    projection.nearZ = nearZ;
    projection.farZ = farZ;
    projection.inverseDepthRange = 1.0f / (farZ - nearZ);
    projection.valid = farZ > nearZ;
    sandbox::PhysicsSandboxRenderScene scene;
    std::uint32_t hit = InvalidIndex;
    NativeSpotShadowSampleDepth(
            bvh, projection, x, y, scene, {}, InvalidIndex, &hit);
    return hit != InvalidIndex;
}

std::array<std::array<float, 4u>, 4u>
StandaloneLightMapPerspectiveShaderRowsForTesting(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ) {
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    const auto rows = NativePerspectiveShaderRows(footprint);
    std::array<std::array<float, 4u>, 4u> result{};
    for (std::size_t row = 0u; row < rows.size(); ++row) {
        result[row] = {
                rows[row].x, rows[row].y, rows[row].z, rows[row].w};
    }
    return result;
}

std::array<float, 2u>
StandaloneLightMapPerspectiveShadowTexturePixelForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<std::array<float, 4u>, 4u> &projectionRows,
        std::uint32_t shadowMapSize) {
    std::array<NativeShaderRow, 4u> rows{};
    for (std::size_t row = 0u; row < rows.size(); ++row) {
        rows[row] = {
                projectionRows[row][0u], projectionRows[row][1u],
                projectionRows[row][2u], projectionRows[row][3u]};
    }
    return NativePerspectiveShadowTexturePixel(
            {receiver[0u], receiver[1u], receiver[2u]}, rows, shadowMapSize);
}

std::array<float, 2u>
StandaloneLightMapPerspectiveNativeTexturePixelForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov, float slope) {
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    return NativePerspectiveShadowTexturePixel(
            {receiver[0u], receiver[1u], receiver[2u]}, footprint);
}

std::array<float, 2u> StandaloneLightMapAlignedSpotDepthRangeForTesting(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &dov,
        const std::array<float, 3u> &lightCenter,
        const std::array<float, 3u> &lightHalf,
        const std::array<float, 3u> &receiverCenter,
        const std::array<float, 3u> &receiverHalf) {
    NativeAlignedBox bounds{
            {lightCenter[0u], lightCenter[1u], lightCenter[2u]},
            {lightHalf[0u], lightHalf[1u], lightHalf[2u]}};
    const NativeAlignedBox receiver{
            {receiverCenter[0u], receiverCenter[1u], receiverCenter[2u]},
            {receiverHalf[0u], receiverHalf[1u], receiverHalf[2u]}};
    if (!bounds.Intersect(receiver)) {
        return {0.0f, 0.0f};
    }
    return NativeAlignedPerspectiveDepthRange(
            bounds,
            {position[0u], position[1u], position[2u]},
            {dov[0u], dov[1u], dov[2u]});
}

float StandaloneLightMapNativeShadowSortDistanceForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov) {
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    return NativeShadowSortDistanceSquared(
            {center[0u], center[1u], center[2u]}, footprint);
}

float StandaloneLightMapNativeSpotTangentForTesting(float cosine) {
    return NativeMsvcSpotTangent(cosine);
}

std::array<float, 3u> StandaloneLightMapPreservedSpotDovForTesting(
        const sandbox::PhysicsSandboxRenderLight &light) {
    const Vec3 dov = NativePreservedSpotDov(light);
    return {dov.x, dov.y, dov.z};
}

std::array<float, 3u> StandaloneLightMapNativeNormalizeForTesting(
        const std::array<float, 3u> &value) {
    const Vec3 normalized = NativeX87Normalize(
            {value[0u], value[1u], value[2u]});
    return {normalized.x, normalized.y, normalized.z};
}

std::array<float, 9u> StandaloneLightMapNativeDovFrameForTesting(
        const std::array<float, 3u> &value) {
    const Vec3 direction{value[0u], value[1u], value[2u]};
    Vec3 side{};
    Vec3 up{};
    NativeSetDovFrame(direction, &side, &up);
    const Vec3 dov = NativeX87Normalize(direction);
    return {side.x, side.y, side.z,
            up.x, up.y, up.z,
            dov.x, dov.y, dov.z};
}

std::array<float, 6u> StandaloneLightMapAlignedPerspectiveFitForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &half,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov) {
    const NativeAlignedPerspectiveFit fit =
            NativeFitAlignedPerspectiveBounds(
                    {{center[0u], center[1u], center[2u]},
                     {half[0u], half[1u], half[2u]}},
                    {position[0u], position[1u], position[2u]},
                    {side[0u], side[1u], side[2u]},
                    {up[0u], up[1u], up[2u]},
                    {dov[0u], dov[1u], dov[2u]});
    return {fit.leftSlope, fit.rightSlope,
            fit.bottomSlope, fit.topSlope,
            fit.minimumZ, fit.maximumZ};
}
#endif

std::vector<std::uint32_t> NativeVpackerPackedInstanceIndices(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    const auto instances = NativeVpackerPackedInstances(
            BuildNativeVpackerCullScene(scene));
    std::vector<std::uint32_t> result(instances.begin(), instances.end());
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<NativeVpackerPackedPrelightGroup> NativeVpackerPackedPrelightGroups(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    std::vector<NativeVpackerPackedPrelightGroup> result;
    for (const auto &cell : BuildNativeVpackerCullScene(scene).cells) {
        for (const auto &object : cell.packed) {
            NativeVpackerPackedPrelightGroup group{
                    {object.center.x, object.center.y, object.center.z},
                    {object.halfExtents.x, object.halfExtents.y,
                     object.halfExtents.z},
                    object.sourceInstanceIndices, object.vertexCount,
                    object.packingMode, std::nullopt};
            if (object.packingLocation && object.packingIdentityRegistration) {
                NativeVpackerPackedFrame frame{*object.packingLocation,
                        std::vector<NativeVisualTransform::Pose>(object.sourceInstanceIndices.size())};
                std::vector<bool> filled(object.sourceInstanceIndices.size(), false);
                const auto inverse = NativeCameraView::Inverse(frame.location);
                bool complete = true;
                for (const auto registrationIndex : object.sourceRegistrations) {
                    const auto *registration = scene.vpackerHistory.empty() ? nullptr
                            : &scene.vpackerHistory[registrationIndex];
                    const auto &source = registration ? registration->object
                            : scene.vpackerObjects[registrationIndex];
                    const auto instanceIndex = registration && registration->sourceInstanceIndices.size() == 1u
                            ? registration->sourceInstanceIndices.front() : source.sourceInstanceIndex;
                    if ((registration && registration->sourceInstanceIndices.size() != 1u) ||
                        instanceIndex >= scene.instances.size()) {
                        complete = false;
                        break;
                    }
                    const auto &instance = scene.instances[instanceIndex];
                    const auto meshIndex = registration ? registration->meshIndex : instance.meshIndex;
                    const auto member = std::find(object.sourceInstanceIndices.begin(),
                            object.sourceInstanceIndices.end(), instanceIndex);
                    if (meshIndex >= scene.meshes.size() || meshIndex != instance.meshIndex ||
                        member == object.sourceInstanceIndices.end()) {
                        complete = false;
                        break;
                    }
                    const auto &mesh = scene.meshes[meshIndex];
                    const auto index = static_cast<std::size_t>(member - object.sourceInstanceIndices.begin());
                    if (filled[index] || mesh.sprite || mesh.hasPosition1 ||
                        mesh.vertices.size() != source.packingVertexCount) {
                        complete = false;
                        break;
                    }
                    filled[index] = true;
                    // The initial incoming source uses location slot zero,
                    // even when inverse(frame) * frame would not be identity.
                    if (registrationIndex == *object.packingIdentityRegistration) {
                        frame.sourceTransforms[index] = {{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
                    } else {
                        const auto &world = registration ? registration->worldTransform : instance.worldTransform;
                        const NativeVisualTransform::Pose pose{{
                                world.basisX.x, world.basisY.x, world.basisZ.x,
                                world.basisX.y, world.basisY.y, world.basisZ.y,
                                world.basisX.z, world.basisY.z, world.basisZ.z,
                                world.translation.x, world.translation.y, world.translation.z}};
                        frame.sourceTransforms[index] = NativeVisualTransform::Compose(pose, inverse);
                    }
                }
                if (complete && std::all_of(filled.begin(), filled.end(), [](bool value) { return value; })) {
                    group.frame = std::move(frame);
                }
            }
            result.push_back(std::move(group));
        }
    }
    return result;
}

std::vector<NativeVpackerMipRefreshCell>
BuildNativeVpackerMipRefreshCells(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    struct CellState {
        NativeAlignedBox bounds;
        NativeVpackerMipRefreshCell output;
    };

    std::unordered_set<std::uint32_t> transportedMipSelectors;
    for (const auto &object : scene.vpackerObjects) {
        if (object.mipRecord && object.mipSelectorIndex != InvalidIndex) {
            transportedMipSelectors.insert(object.mipSelectorIndex);
        }
    }

    std::vector<std::optional<std::uint32_t>> registeredSelectors(
            scene.vpackerObjects.size());
    std::vector<bool> uncertainRegistrations(
            scene.vpackerObjects.size(), false);
    std::unordered_set<std::uint32_t> linkedMipSelectors;
    bool hasUncertainPhysicalRegistration = false;
    for (std::size_t index = 0u;
         index < scene.vpackerObjects.size(); ++index) {
        const auto &object = scene.vpackerObjects[index];
        if (object.mipRecord || object.incrementsPackedShadowCount) continue;
        // Physical members transport AddTree's parentMip (+0x60) directly.
        // Instance bindings remain a fallback for older synthetic tests.
        if (object.mipSelectorIndex != InvalidIndex) {
            if (object.mipSelectorIndex < scene.mipSelectors.size()) {
                registeredSelectors[index] = object.mipSelectorIndex;
                linkedMipSelectors.insert(object.mipSelectorIndex);
            } else {
                uncertainRegistrations[index] = true;
                hasUncertainPhysicalRegistration = true;
            }
            continue;
        }
        if (object.sourceInstanceIndex >= scene.instances.size()) {
            uncertainRegistrations[index] = true;
            hasUncertainPhysicalRegistration = true;
            continue;
        }
        for (const auto &binding :
             scene.instances[object.sourceInstanceIndex].mipBindings) {
            if (!transportedMipSelectors.count(binding.selectorIndex)) {
                continue;
            }
            if (registeredSelectors[index].has_value() &&
                *registeredSelectors[index] != binding.selectorIndex) {
                uncertainRegistrations[index] = true;
                registeredSelectors[index].reset();
                break;
            }
            registeredSelectors[index] = binding.selectorIndex;
        }
        if (!registeredSelectors[index].has_value() ||
            *registeredSelectors[index] >= scene.mipSelectors.size()) {
            uncertainRegistrations[index] = true;
            hasUncertainPhysicalRegistration = true;
            registeredSelectors[index].reset();
            continue;
        }
        linkedMipSelectors.insert(*registeredSelectors[index]);
    }

    std::vector<CellState> states;
    std::map<NativeVpackerCellKey, std::size_t> cellIndices;
    for (std::size_t index = 0u;
         index < scene.vpackerObjects.size(); ++index) {
        const auto &object = scene.vpackerObjects[index];
        if (object.mipRecord) {
            if (linkedMipSelectors.count(object.mipSelectorIndex)) continue;
            const bool hasExactDirectBounds =
                    object.mipSelectorIndex < scene.mipSelectors.size() &&
                    scene.mipSelectors[object.mipSelectorIndex]
                            .hasAlignedBounds;
            const NativeAlignedBox directBounds = hasExactDirectBounds
                    ? NativeAlignedBox{
                            ToVec3(scene.mipSelectors[object.mipSelectorIndex]
                                           .boundsCenter),
                            ToVec3(scene.mipSelectors[object.mipSelectorIndex]
                                           .boundsHalfExtents)}
                    : NativeVpackerObjectBounds(object);
            const NativeVpackerCellKey key =
                    NativeVpackerCellForBounds(scene, directBounds);
            const auto [entry, inserted] =
                    cellIndices.try_emplace(key, states.size());
            if (inserted) states.emplace_back();
            CellState &cell = states[entry->second];
            cell.output.key = key;
            if (hasUncertainPhysicalRegistration ||
                !object.hasAlignedBounds ||
                object.mipSelectorIndex >= scene.mipSelectors.size()) {
                cell.output.supported = false;
                continue;
            }
            const auto &selector =
                    scene.mipSelectors[object.mipSelectorIndex];
            if (!selector.hasAlignedBounds) {
                cell.output.supported = false;
                continue;
            }
            // AddNewSolid's empty-low-tree branch calls AddTreeMip directly
            // with the transformed MIP box: there is no preceding AddObject.
            cell.bounds.Include(directBounds);
            if (selector.levelFarDistances.size() < 2u) {
                cell.output.supported = false;
                continue;
            }
            cell.output.lowMipThreshold = std::max(
                    cell.output.lowMipThreshold,
                    selector.levelFarDistances[
                            selector.levelFarDistances.size() - 2u]);
            cell.output.records.push_back(NativeVpackerMipRecord(
                    object.mipSelectorIndex, directBounds));
            cell.output.selectorIndices.push_back(object.mipSelectorIndex);
            continue;
        }

        const NativeVpackerCellKey key =
                NativeVpackerCellForObject(scene, object);
        const auto [entry, inserted] =
                cellIndices.try_emplace(key, states.size());
        if (inserted) states.emplace_back();
        CellState &cell = states[entry->second];
        cell.output.key = key;
        const NativeAlignedBox placement =
                NativeVpackerPlacementBounds(object);
        cell.bounds.Include(placement);
        if (uncertainRegistrations[index]) {
            cell.output.supported = false;
            continue;
        }
        if (!registeredSelectors[index].has_value()) continue;

        // AddTreeMip unions before looking for a duplicate located record.
        cell.bounds.Include(placement);
        const std::uint32_t selectorIndex = *registeredSelectors[index];
        const auto &selector = scene.mipSelectors[selectorIndex];
        if (selector.levelFarDistances.size() < 2u) {
            cell.output.supported = false;
            continue;
        }
        cell.output.lowMipThreshold = std::max(
                cell.output.lowMipThreshold,
                selector.levelFarDistances[
                        selector.levelFarDistances.size() - 2u]);
        if (std::find(cell.output.selectorIndices.begin(),
                      cell.output.selectorIndices.end(), selectorIndex) ==
            cell.output.selectorIndices.end()) {
            cell.output.records.push_back(
                    NativeVpackerMipRecord(selectorIndex, placement));
            cell.output.selectorIndices.push_back(selectorIndex);
        }
    }

    std::unordered_map<std::uint32_t, std::size_t> selectorCells;
    for (std::size_t cellIndex = 0u; cellIndex < states.size(); ++cellIndex) {
        for (const std::uint32_t selectorIndex :
             states[cellIndex].output.selectorIndices) {
            const auto [entry, inserted] =
                    selectorCells.try_emplace(selectorIndex, cellIndex);
            if (!inserted && entry->second != cellIndex) {
                states[entry->second].output.supported = false;
                states[cellIndex].output.supported = false;
            }
        }
    }

    std::vector<NativeVpackerMipRefreshCell> result;
    result.reserve(states.size());
    const auto nativeBounds = BuildNativeVpackerGridBounds(scene, linkedMipSelectors);
    for (CellState &state : states) {
        if (nativeBounds) {
            const auto *cell = nativeBounds->Find(state.output.key);
            if (cell && cell->objects) {
                state.bounds = {{cell->bounds[0], cell->bounds[1], cell->bounds[2]},
                                {cell->bounds[3], cell->bounds[4], cell->bounds[5]}};
                state.output.hasNativeBounds = true;
            }
        }
        state.output.center = {state.bounds.center.x,
                               state.bounds.center.y,
                               state.bounds.center.z};
        state.output.halfExtents = {state.bounds.half.x,
                                    state.bounds.half.y,
                                    state.bounds.half.z};
        result.push_back(std::move(state.output));
    }
    return result;
}

std::optional<NativeWorldMipRuntime> BuildNativeVpackerWorldMipRuntime(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeWorldCullScene &grid, const std::vector<NativeVpackerMipRefreshCell> &cells) {
    NativeWorldMipRuntime result;
    result.mips.cells.resize(grid.cells.size());
    result.selectors.resize(scene.mipSelectors.size());
    result.registered.resize(scene.mipSelectors.size(), false);
    std::vector<bool> assigned(grid.cells.size() + 1u, false);
    for (const auto &cell : cells) {
        if (!cell.supported || !cell.hasNativeBounds) return std::nullopt;
        const NativeWorldCullCell *bounds = grid.outsideCell ? &*grid.outsideCell : nullptr;
        std::size_t index = grid.cells.size();
        if (cell.key[0] != 1u) {
            if (cell.key[0] < 2u || cell.key[0] - 2u >= grid.levels.size()) return std::nullopt;
            const auto &level = grid.levels[cell.key[0] - 2u];
            index = static_cast<std::size_t>(level.firstCell) + cell.key[1] +
                    static_cast<std::size_t>(cell.key[2]) * level.rowStride +
                    static_cast<std::size_t>(cell.key[3]) * level.layerStride;
            if (index >= grid.cells.size()) return std::nullopt;
            bounds = &grid.cells[index];
        }
        if (!bounds || bounds->kind != NativeWorldCullCell::Kind::Objects || assigned[index])
            return std::nullopt;
        assigned[index] = true;
        const NativeWorldCullBox box{{cell.center[0], cell.center[1], cell.center[2],
                cell.halfExtents[0], cell.halfExtents[1], cell.halfExtents[2]}};
        if (bounds->bounds != box || bounds->radius != NativeWorldObjectBoundsRadius(box))
            return std::nullopt;
        auto &target = index == grid.cells.size() ? result.mips.outside : result.mips.cells[index];
        target.center = cell.center;
        target.radius = bounds->radius;
        target.lowMipThreshold = cell.lowMipThreshold;
        for (const auto &record : cell.records) {
            const auto selectorIndex = record.selectorIndex;
            if (selectorIndex >= result.selectors.size() || result.registered[selectorIndex])
                return std::nullopt;
            const auto &far = scene.mipSelectors[selectorIndex].levelFarDistances;
            if (far.size() != 2u || !std::isfinite(far[0]) || far[0] <= 0.0f) return std::nullopt;
            result.registered[selectorIndex] = true;
            auto &selector = result.selectors[selectorIndex];
            // SetDistributionFromFarZs (0086b1b0), two-child branch. Child
            // ordinals are local handles; no game pointers are synthesized.
            selector.children = {0u, 1u};
            selector.distribution = {0u};
            selector.distributionStart = far[0];
            selector.inverseDistributionSpan = 100000.0f;
            const NativeWorldCullBox recordBox{{record.center[0], record.center[1], record.center[2],
                    record.halfExtents[0], record.halfExtents[1], record.halfExtents[2]}};
            target.records.push_back({selectorIndex, 0u, 0u, record.center,
                    NativeWorldObjectBoundsRadius(recordBox)});
        }
    }
    // Unwritten quality/depth are placeholders, not native initial state.
    // CollectNativeWorldMipFrame never uses them for a submitted decision.
    return result;
}

std::optional<NativeWorldCullScene> BuildNativeVpackerWorldCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    if (!scene.hasVpackerBounds) return std::nullopt;
    const auto exact = [](const sandbox::PhysicsSandboxVpackerObject &object) {
        return object.mipRecord ? object.hasNativeMipRecord :
                object.hasAlignedBounds && (!object.hasPackingBounds || object.hasAlignedPackingBounds);
    };
    // Legacy synthetic metadata is sufficient for the older MIP helper, but
    // must not silently become an exact full-scene visibility input.
    if (scene.vpackerHistory.empty()) {
        for (const auto &object : scene.vpackerObjects)
            if (!exact(object)) return std::nullopt;
    } else {
        for (const auto &registration : scene.vpackerHistory)
            if (!exact(registration.object)) return std::nullopt;
    }
    const auto grid = BuildNativeVpackerGridBounds(scene, {});
    if (!grid) return std::nullopt;
    for (const auto &light : scene.lights) {
        if (scene.hasVpackerLightHistory) break;
        if (!light.visible || light.dynamicVehicle ||
            (light.nightOnly && !scene.nightLightsEnabled) ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        const auto *cell = grid->Find(NativeVpackerCellForBounds(scene, NativeVpackerLightBounds(light)));
        // Light-only allocation is not in the object event stream. Existing
        // finest/outside physical cells already include all visibility state.
        if (!cell || !cell->objects || !cell->physicalCount) return std::nullopt;
    }
    const auto bounds = NativeAlignedBox::FromMinMax(
            ToVec3(scene.vpackerBoundsMin), ToVec3(scene.vpackerBoundsMax));
    return grid->MakeCullScene({{bounds.center.x, bounds.center.y, bounds.center.z,
                                bounds.half.x, bounds.half.y, bounds.half.z}});
}

std::optional<NativeWorldPlaneCullScene> BuildNativeVpackerWorldPlaneCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    auto grid = BuildNativeVpackerWorldCullScene(scene);
    if (!grid) return std::nullopt;
    NativeWorldPlaneCullScene result;
    result.grid = std::move(*grid);
    result.cells.resize(result.grid.cells.size());
    result.instanceCount = scene.instances.size();
    const auto ordinarySplitsForMesh = [&](std::uint32_t meshIndex) -> std::optional<NativeWorldSplitRange> {
        if (meshIndex >= scene.meshes.size()) return std::nullopt;
        const auto &mesh = scene.meshes[meshIndex];
        if (mesh.subVisualCount != 1u || !mesh.nativeVertexPrelightSplitCount ||
                *mesh.nativeVertexPrelightSplitCount != mesh.nativeVisualSplits.size()) return std::nullopt;
        return NativeWorldInitialVisualSplits(*mesh.nativeVertexPrelightSplitCount);
    };
    if (!scene.vpackerHistory.empty()) {
        struct CasterCorpus {
            std::optional<std::uint8_t> count;
            bool outside = false;
            bool inside = false;
        };
        std::map<std::tuple<std::uint64_t, std::uint32_t, std::uint64_t>, CasterCorpus> corpuses;
        bool complete = true;
        for (const auto &entry : scene.vpackerHistory) {
            // Direct AddTreeMip has no AddTree physical result to fold.
            if (entry.object.mipRecord) continue;
            if (!entry.shadowTexCastedCount) { complete = false; break; }
            auto &corpus = corpuses[{entry.added, entry.componentOrder, entry.corpusOrder}];
            if (corpus.count && corpus.count != entry.shadowTexCastedCount) {
                complete = false;
                break;
            }
            corpus.count = entry.shadowTexCastedCount;
            const auto key = NativeVpackerCellForObject(scene, entry.object);
            if (key[0] == 1u) corpus.outside = true;
            else corpus.inside = true;
        }
        if (complete) {
            result.shadowCasterStates = {{3u, 3u}};
            for (const auto &[key, corpus] : corpuses) {
                NativeWorldShadowCasterStateAdd((*result.shadowCasterStates)[0], *corpus.count);
                if (corpus.inside && !corpus.outside)
                    NativeWorldShadowCasterStateAdd((*result.shadowCasterStates)[1], *corpus.count);
            }
        }
    }
    for (const auto &cell : BuildNativeVpackerCullScene(scene).cells) {
        for (const auto *objects : {&cell.packed, &cell.ordinary}) {
            for (const auto &object : *objects) {
                if (object.sourceRegistrations.empty()) return std::nullopt;
                const auto registration = object.sourceRegistrations.front();
                const auto &source = scene.vpackerHistory.empty()
                        ? scene.vpackerObjects[registration]
                        : scene.vpackerHistory[registration].object;
                const auto key = NativeVpackerCellForObject(scene, source);
                auto *destination = &result.outside;
                if (key[0] != 1u) {
                    if (key[0] < 2u || key[0] - 2u >= result.grid.levels.size())
                        return std::nullopt;
                    const auto &level = result.grid.levels[key[0] - 2u];
                    const auto index = level.firstCell + key[1] +
                            key[2] * level.rowStride + key[3] * level.layerStride;
                    if (index >= result.cells.size() || result.grid.cells[index].kind !=
                            NativeWorldCullCell::Kind::Objects) return std::nullopt;
                    destination = &result.cells[index];
                } else if (!result.grid.outsideCell || result.grid.outsideCell->kind !=
                            NativeWorldCullCell::Kind::Objects) {
                    return std::nullopt;
                }
                const NativeWorldCullBox bounds{{
                        object.center.x, object.center.y, object.center.z,
                        object.halfExtents.x, object.halfExtents.y, object.halfExtents.z}};
                const float radius = NativeWorldObjectBoundsRadius(bounds);
                if (!std::all_of(bounds.begin(), bounds.end(),
                            [](float value) { return std::isfinite(value); }) ||
                    bounds[3] < 0.0f || bounds[4] < 0.0f || bounds[5] < 0.0f ||
                    !std::isfinite(radius) ||
                    std::any_of(object.sourceInstanceIndices.begin(), object.sourceInstanceIndices.end(),
                            [&](std::uint32_t index) { return index >= scene.instances.size(); }))
                    return std::nullopt;
                std::optional<NativeWorldObjectVisual> visual;
                std::optional<NativeWorldSplitRange> ordinarySplits;
                std::optional<NativeWorldPackedMipBinding> ordinaryMipBinding;
                bool nativeFaceCullDisabled = false;
                if (objects == &cell.packed) {
                    // Pack creates a new visual, then SetMerge copies vertex,
                    // index and split data without copying/computing +76 cones.
                    nativeFaceCullDisabled = true;
                    if (object.packingMode == 0u) {
                        visual = NativeWorldObjectVisual{{bounds[0], bounds[1], bounds[2]}, std::nullopt};
                    } else if (object.packingMode == 2u && object.packingLocation) {
                        const auto &center = object.packingLocalBounds.center;
                        visual = NativeWorldObjectVisual{{center.x, center.y, center.z},
                                *object.packingLocation};
                    }
                } else {
                    const auto *history = scene.vpackerHistory.empty()
                            ? nullptr : &scene.vpackerHistory[registration];
                    const auto *instance = source.sourceInstanceIndex < scene.instances.size()
                            ? &scene.instances[source.sourceInstanceIndex] : nullptr;
                    const auto meshIndex = history ? history->meshIndex
                            : instance ? instance->meshIndex : InvalidIndex;
                    const auto *world = history ? &history->worldTransform
                            : instance ? &instance->worldTransform : nullptr;
                    ordinarySplits = ordinarySplitsForMesh(meshIndex);
                    if (source.mipSelectorIndex < scene.mipSelectors.size()) {
                        const auto count = scene.mipSelectors[source.mipSelectorIndex].levelFarDistances.size();
                        if (count != 0u) ordinaryMipBinding = NativeWorldPackedMipBinding{
                                source.mipSelectorIndex, static_cast<std::uint32_t>(count - 1u)};
                    } else if (source.mipSelectorIndex == UINT32_MAX && source.incrementsPackedShadowCount) {
                        ordinaryMipBinding = NativeWorldPackedMipBinding{};
                    }
                    nativeFaceCullDisabled = meshIndex < scene.meshes.size() &&
                            scene.meshes[meshIndex].nativeFaceCullDisabled;
                    if (world && meshIndex < scene.meshes.size() && scene.meshes[meshIndex].boundsCenter) {
                        const auto &center = *scene.meshes[meshIndex].boundsCenter;
                        visual = NativeWorldObjectVisual{{center.x, center.y, center.z},
                                std::array<float, 12>{{world->basisX.x, world->basisY.x, world->basisZ.x,
                                  world->basisX.y, world->basisY.y, world->basisZ.y,
                                  world->basisX.z, world->basisY.z, world->basisZ.z,
                                  world->translation.x, world->translation.y, world->translation.z}}};
                    }
                }
                std::optional<NativeWorldPackedSubmission> submission;
                if (objects == &cell.packed) {
                    const auto buildSubmission = [&]() -> std::optional<NativeWorldPackedSubmission> {
                        const auto count = object.sourceInstanceIndices.size();
                        if (count > UINT16_MAX || object.sourceRegistrations.size() != count ||
                                object.nonMipSourceInstanceCount > count ||
                                object.packedShadowCount != object.nonMipSourceInstanceCount) return std::nullopt;
                        NativeWorldPackedSubmission value;
                        value.nonMipSplitCount = static_cast<std::uint32_t>(object.nonMipSourceInstanceCount);
                        value.splitMips.resize(count);
                        std::vector<bool> filled(count, false);
                        std::uint64_t vertices = 0u, indices = 0u;
                        for (const auto registrationIndex : object.sourceRegistrations) {
                            const auto *history = scene.vpackerHistory.empty() ? nullptr
                                    : &scene.vpackerHistory[registrationIndex];
                            const auto &member = history ? history->object : scene.vpackerObjects[registrationIndex];
                            if (history && history->sourceInstanceIndices.size() != 1u) return std::nullopt;
                            const auto instanceIndex = history ? history->sourceInstanceIndices.front()
                                    : member.sourceInstanceIndex;
                            const auto found = std::find(object.sourceInstanceIndices.begin(),
                                    object.sourceInstanceIndices.end(), instanceIndex);
                            if (instanceIndex >= scene.instances.size() || found == object.sourceInstanceIndices.end())
                                return std::nullopt;
                            const auto slot = static_cast<std::size_t>(found - object.sourceInstanceIndices.begin());
                            if (filled[slot]) return std::nullopt;
                            filled[slot] = true;
                            const auto &instance = scene.instances[instanceIndex];
                            const auto meshIndex = history ? history->meshIndex : instance.meshIndex;
                            if (meshIndex >= scene.meshes.size() || meshIndex != instance.meshIndex) return std::nullopt;
                            const auto &mesh = scene.meshes[meshIndex];
                            const std::uint64_t nativeVertices = member.packingVertexCount;
                            const std::uint64_t nativeIndices = member.packingTriangleIndexCount;
                            // Sprite registrations count native points, before
                            // MeshIndex expands each point into a viewer quad.
                            if (mesh.sprite) {
                                if (nativeIndices != 0u || mesh.vertices.size() != nativeVertices * 4u ||
                                        mesh.indices.size() != nativeVertices * 6u) return std::nullopt;
                            } else if (mesh.vertices.size() != nativeVertices ||
                                    mesh.indices.size() != nativeIndices) return std::nullopt;
                            vertices += nativeVertices;
                            indices += nativeIndices;
                            const bool nonMip = member.incrementsPackedShadowCount;
                            if (nonMip != (slot < value.nonMipSplitCount) ||
                                    nonMip != (member.mipSelectorIndex == UINT32_MAX)) return std::nullopt;
                            if (!nonMip) {
                                if (member.mipSelectorIndex >= scene.mipSelectors.size()) return std::nullopt;
                                const auto levels = scene.mipSelectors[member.mipSelectorIndex].levelFarDistances.size();
                                if (levels == 0u) return std::nullopt;
                                value.splitMips[slot] = {member.mipSelectorIndex, static_cast<std::uint32_t>(levels - 1u)};
                            }
                        }
                        if (vertices != object.vertexCount || indices != object.triangleIndexCount ||
                                !std::all_of(filled.begin(), filled.end(), [](bool value) { return value; })) return std::nullopt;
                        return value;
                    };
                    submission = buildSubmission();
                }
                destination->push_back({bounds, radius, object.sourceInstanceIndices, visual,
                        std::move(submission), ordinarySplits, nativeFaceCullDisabled, ordinaryMipBinding,
                        object.packingShaderFlags, objects == &cell.packed});
            }
        }
    }
    const auto visualPose = [](const sandbox::PhysicsSandboxTransform &pose) {
        return std::array<float, 12>{{pose.basisX.x, pose.basisY.x, pose.basisZ.x,
            pose.basisX.y, pose.basisY.y, pose.basisZ.y,
            pose.basisX.z, pose.basisY.z, pose.basisZ.z,
            pose.translation.x, pose.translation.y, pose.translation.z}};
    };
    std::unordered_map<std::uint32_t, std::vector<NativeWorldHighMipVisual>> highMipSelectors;
    for (std::uint32_t index = 0u; index < scene.instances.size(); ++index) {
        const auto &instance = scene.instances[index];
        // Plain descendants retain RenderTree preorder and their camera
        // stack. Nested selectors or incomplete tree paths remain guarded.
        if (!instance.staticVisionCorpus || (!instance.highMipLeaf && !instance.highMipVisualPose) ||
            instance.mipBindings.size() != 1u || instance.meshIndex >= scene.meshes.size()) continue;
        const auto &binding = instance.mipBindings.front();
        const auto &mesh = scene.meshes[instance.meshIndex];
        if (binding.selectorIndex >= scene.mipSelectors.size() || !mesh.boundsCenter) continue;
        const auto levelCount = scene.mipSelectors[binding.selectorIndex].levelFarDistances.size();
        if (levelCount < 2u || binding.level >= levelCount - 1u) continue;
        const auto &center = *mesh.boundsCenter;
        NativeWorldPlaneCullObject object;
        object.sourceInstanceIndices = {index};
        object.ordinarySplits = ordinarySplitsForMesh(instance.meshIndex);
        object.visual = NativeWorldObjectVisual{{center.x, center.y, center.z},
                visualPose(instance.highMipVisualPose ? instance.highMipVisualPose->parentTransform
                        : instance.worldTransform)};
        if (instance.highMipVisualPose) {
            object.visual->localTransforms.reserve(instance.highMipVisualPose->localTransforms.size());
            for (const auto &local : instance.highMipVisualPose->localTransforms)
                object.visual->localTransforms.push_back(visualPose(local));
        }
        highMipSelectors[binding.selectorIndex].push_back({binding.selectorIndex, binding.level, object});
    }
    result.highMipCells.resize(result.cells.size());
    for (const auto &cell : BuildNativeVpackerMipRefreshCells(scene)) {
        if (!cell.supported || !cell.hasNativeBounds) continue;
        auto *destination = &result.highMipOutside;
        const auto &key = cell.key;
        if (key[0] != 1u) {
            if (key[0] < 2u || key[0] - 2u >= result.grid.levels.size()) continue;
            const auto &level = result.grid.levels[key[0] - 2u];
            const auto index = level.firstCell + key[1] +
                    key[2] * level.rowStride + key[3] * level.layerStride;
            if (index >= result.cells.size() || result.grid.cells[index].kind !=
                    NativeWorldCullCell::Kind::Objects) continue;
            destination = &result.highMipCells[index];
        } else if (!result.grid.outsideCell || result.grid.outsideCell->kind !=
                NativeWorldCullCell::Kind::Objects) continue;
        for (const auto &record : cell.records) {
            const auto found = highMipSelectors.find(record.selectorIndex);
            if (found != highMipSelectors.end())
                destination->insert(destination->end(), found->second.begin(), found->second.end());
        }
    }
    return result;
}

std::vector<std::uint32_t> NativeVpackerPrelightInstanceCells(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<NativeVpackerMipRefreshCell> &cells) {
    std::vector<std::uint32_t> result(scene.instances.size(), InvalidIndex);
    std::vector<bool> ambiguous(scene.instances.size(), false);
    std::map<NativeVpackerCellKey, std::uint32_t> cellIndices;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> selectorCells;
    for (std::uint32_t index = 0u; index < cells.size(); ++index) {
        cellIndices.emplace(cells[index].key, index);
        for (const auto selector : cells[index].selectorIndices)
            selectorCells[selector].push_back(index);
    }
    const auto assign = [&](std::uint32_t instance, std::uint32_t cell) {
        if (instance >= result.size()) return;
        if (!cells[cell].supported ||
            (result[instance] != InvalidIndex && result[instance] != cell))
            ambiguous[instance] = true;
        result[instance] = cell;
    };
    // Packed and ordinary physical members use the AddObject cell. The
    // renderer must retain packed geometry's separate world-space handling.
    for (const auto &object : scene.vpackerObjects) {
        if (object.mipRecord) continue;
        const auto found = cellIndices.find(NativeVpackerCellForObject(scene, object));
        if (found != cellIndices.end()) assign(object.sourceInstanceIndex, found->second);
    }
    for (std::uint32_t index = 0u; index < scene.instances.size(); ++index) {
        for (const auto &binding : scene.instances[index].mipBindings) {
            if (binding.selectorIndex >= scene.mipSelectors.size()) continue;
            const auto &selector = scene.mipSelectors[binding.selectorIndex];
            // Cell::PrecalcLighting (0x561fa0) visits every TreeMip level
            // except the last, whose physical members were registered above.
            if (binding.level >= selector.levelFarDistances.size() ||
                binding.level + 1u >= selector.levelFarDistances.size()) continue;
            const auto found = selectorCells.find(binding.selectorIndex);
            if (found != selectorCells.end())
                for (const auto cell : found->second) assign(index, cell);
        }
    }
    for (std::size_t index = 0u; index < result.size(); ++index)
        if (ambiguous[index]) result[index] = InvalidIndex;
    return result;
}

std::optional<NativeWorldLightGatherTree> BuildNativeVpackerLightTree(
        const sandbox::PhysicsSandboxRenderScene &scene, bool isNight) {
    NativeWorldLightGatherTree tree;
    if (scene.hasVpackerBounds) {
        const std::array<unsigned, 3u> levels{{
                scene.vpackerLevelX, scene.vpackerLevelY, scene.vpackerLevelZ}};
        std::uint32_t offset = 0u;
        for (unsigned index = 0u; index <= std::max({levels[0], levels[1], levels[2]}); ++index) {
            NativeWorldLightGatherLevel level;
            level.offset = offset;
            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                level.counts[axis] = 1u << (levels[axis] > index ? levels[axis] - index : 0u);
                level.childShifts[axis] = levels[axis] > index ? 1u : 0u;
            }
            offset += level.counts[0] * level.counts[1] * level.counts[2];
            tree.levels.push_back(level);
        }
        tree.cells.resize(offset);
    }
    const auto cellAt = [&](const NativeVpackerCellKey &key) -> NativeWorldLightGatherCell & {
        if (key[0] == 1u) return tree.overflow;
        const auto &level = tree.levels[key[0] - 2u];
        return tree.cells[level.offset + key[1] +
                level.counts[0] * (key[2] + key[3] * level.counts[1])];
    };
    const auto parents = [&](NativeVpackerCellKey key, const auto &visit) {
        if (key[0] == 1u) return;
        for (std::size_t index = key[0] - 2u; index + 1u < tree.levels.size(); ++index) {
            for (std::size_t axis = 0u; axis < 3u; ++axis)
                key[axis + 1u] >>= tree.levels[index].childShifts[axis];
            ++key[0];
            visit(cellAt(key));
        }
    };
    for (const auto &cell : BuildNativeVpackerMipRefreshCells(scene)) {
        if (!cell.supported) return std::nullopt;
        cellAt(cell.key).state = 2u;
        parents(cell.key, [](auto &parent) {
            if (parent.state == 0u) parent.state = 1u;
        });
    }
    if (!scene.hasVpackerLightHistory && isNight == scene.nightLightsEnabled) {
        if (const auto native = BuildNativeVpackerWorldCullScene(scene)) {
            assert(tree.cells.size() == native->cells.size());
            for (std::size_t index = 0u; index < tree.cells.size(); ++index)
                tree.cells[index].state = static_cast<std::uint32_t>(native->cells[index].kind);
            tree.overflow.state = native->outsideCell ? 2u : 0u;
        }
    }
    tree.lights.resize(scene.lights.size());
    if (scene.hasVpackerLightHistory && isNight == scene.nightLightsEnabled) {
        const auto grid = BuildNativeVpackerGridBounds(scene, {});
        if (!grid) return std::nullopt;
        bool valid = true;
        const auto copyCell = [&](NativeWorldLightGatherCell &to, const NativeVpackerCellKey &key) {
            to = NativeWorldLightGatherCell{};
            const auto *cell = grid->Find(key);
            if (!cell) return;
            to.state = cell->objects ? 2u : 1u;
            if (!cell->objects) return;
            to.lightBounds = cell->lightBounds;
            const auto copyLights = [&](const auto &from, auto &destination) {
                for (const auto id : from) {
                    const auto index = scene.vpackerLightHistory[id].sourceLightIndex;
                    if (index >= scene.lights.size()) valid = false;
                    else destination.push_back(index);
                }
            };
            copyLights(cell->ballLights, to.balls);
            copyLights(cell->spotLights, to.spots);
        };
        for (std::uint32_t index = 0u; index < tree.levels.size(); ++index) {
            const auto &level = tree.levels[index];
            for (std::uint32_t z = 0u; z < level.counts[2]; ++z)
                for (std::uint32_t y = 0u; y < level.counts[1]; ++y)
                    for (std::uint32_t x = 0u; x < level.counts[0]; ++x) {
                        const NativeVpackerCellKey key{{index + 2u, x, y, z}};
                        copyCell(cellAt(key), key);
                    }
        }
        copyCell(tree.overflow, {{1u, 0u, 0u, 0u}});
        if (!valid) return std::nullopt;
        for (std::size_t index = 0u; index < scene.lights.size(); ++index) {
            const auto &light = scene.lights[index];
            tree.lights[index] = {{light.position.x, light.position.y, light.position.z},
                                  {{light.radius, light.specularRadius, light.shadowRadius, light.imageRadius}},
                                  light.flags};
        }
        return tree;
    }
    for (std::uint32_t index = 0u; index < scene.lights.size(); ++index) {
        const auto &light = scene.lights[index];
        if (!light.visible || light.dynamicVehicle || (light.nightOnly && !isNight) ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        const NativeAlignedBox bounds = NativeVpackerLightBounds(light);
        const auto key = NativeVpackerCellForBounds(scene, bounds);
        auto &cell = cellAt(key);
        const std::array<float, 6u> registrationBounds{{
                bounds.center.x, bounds.center.y, bounds.center.z,
                bounds.half.x, bounds.half.y, bounds.half.z}};
        if (cell.state < 2u) {
            cell.lightBounds = registrationBounds;
            if (key[0] > 2u) {
                cell.lightBounds = NativeWorldChildLightBounds(
                        tree, cell.lightBounds, key[0] - 2u, {{key[1], key[2], key[3]}});
            }
        }
        cell.state = 2u;
        (light.type == sandbox::PhysicsSandboxRenderLightType::Spot ? cell.spots : cell.balls).push_back(index);
        NativeUnionWorldLightBounds(&cell.lightBounds, registrationBounds);
        const auto aggregate = cell.lightBounds;
        parents(key, [&](auto &parent) {
            if (parent.state == 0u) parent.state = 1u;
            else if (parent.state >= 2u) NativeUnionWorldLightBounds(&parent.lightBounds, aggregate);
        });
        tree.lights[index] = {{light.position.x, light.position.y, light.position.z},
                              {{light.radius, light.specularRadius, light.shadowRadius, light.imageRadius}},
                              light.flags};
    }
    return tree;
}

namespace {

// Calls fresh(cell) for each cell whose selectors CellAreAllMipLow refreshes.
template <typename Fresh>
void ForFreshVpackerMipCells(const std::vector<NativeVpackerMipRefreshCell> &cells,
                             const std::array<float, 4u> &nativeNearPlane, float projectionFactor,
                             float scaleZ, const Fresh &fresh) {
    for (const NativeVpackerMipRefreshCell &cell : cells) {
        if (!cell.supported || cell.lowMipThreshold == 0.0f) {
            continue;
        }
        const Vec3 center{cell.center[0u], cell.center[1u], cell.center[2u]};
        const Vec3 half{cell.halfExtents[0u], cell.halfExtents[1u],
                        cell.halfExtents[2u]};
        const float squaredY = half.y * half.y;
        const float squaredX = half.x * half.x;
        const float squaredZ = half.z * half.z;
        const float squaredRadius = (squaredY + squaredX) + squaredZ;
        const float radius = std::sqrt(squaredRadius);
        float planeDistance = nativeNearPlane[1u] * center.y;
        planeDistance += nativeNearPlane[0u] * center.x;
        planeDistance += nativeNearPlane[2u] * center.z;
        planeDistance += nativeNearPlane[3u];
        const float minimumDepth = -planeDistance - radius;
        const float projectionScale = projectionFactor * scaleZ;
        const float scaledDepth = minimumDepth * projectionScale;
        if (cell.lowMipThreshold <= scaledDepth) continue;
        fresh(cell);
    }
}

}  // namespace

void NativeVpackerMarkFreshMipSelectors(
        const std::vector<NativeVpackerMipRefreshCell> &cells,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ, std::vector<std::uint8_t> &fresh) {
    ForFreshVpackerMipCells(cells, nativeNearPlane, projectionFactor, scaleZ,
                            [&](const NativeVpackerMipRefreshCell &cell) {
        for (const std::uint32_t index : cell.selectorIndices) {
            if (index < fresh.size()) fresh[index] = 1u;
        }
    });
}

std::vector<std::uint32_t> NativeVpackerFreshMipSelectorIndices(
        const std::vector<NativeVpackerMipRefreshCell> &cells,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ) {
    std::vector<std::uint32_t> result;
    ForFreshVpackerMipCells(cells, nativeNearPlane, projectionFactor, scaleZ,
                            [&](const NativeVpackerMipRefreshCell &cell) {
        result.insert(result.end(), cell.selectorIndices.begin(),
                      cell.selectorIndices.end());
    });
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

std::vector<std::uint32_t> NativeVpackerFreshMipSelectorIndices(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ) {
    return NativeVpackerFreshMipSelectorIndices(
            BuildNativeVpackerMipRefreshCells(scene), nativeNearPlane,
            projectionFactor, scaleZ);
}

std::uint32_t StandaloneLightMapAmbientSampleCount(
        std::uint32_t lightMapCompute) {
    // Native packed Stadium caches record LAmbQ=256 independent of the atlas
    // display-quality selector.  lightMapCompute only decides whether the
    // standalone path is enabled here.
    return lightMapCompute == 0u ? 0u : 256u;
}

std::vector<std::array<float, 4u>> BuildPreLightMappings(
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::uint32_t atlasSize) {
    struct Group {
        std::vector<std::size_t> instanceIndices;
        std::string key;
        std::string blockName;
        std::string descriptorPath;
        std::string sceneObjectId;
        sandbox::PhysicsSandboxScenePurpose purpose =
                sandbox::PhysicsSandboxScenePurpose::Generated;
        glm::vec3 boundsMin{std::numeric_limits<float>::max()};
        glm::vec3 boundsMax{std::numeric_limits<float>::lowest()};
        glm::vec3 boundsCenter{};
        glm::vec3 boundsHalfExtents{};
        std::uint32_t blockCount = 1u;
        std::uint32_t archivedBlockCount = 0u;
        bool packedGeometry = false;
        float maximumU = 0.0f;
        float maximumV = 0.0f;
    };
    std::vector<Group> groups;
    std::unordered_map<std::string, std::size_t> groupIndices;
    for (const auto &corpus : scene.preLightCorpuses) {
        if (corpus.lightMapBlockCount == 0u) continue;
        const std::string key = "c:" + std::to_string(corpus.identity);
        const std::size_t groupIndex = groups.size();
        groupIndices.emplace(key, groupIndex);
        groups.emplace_back();
        Group &group = groups.back();
        group.key = key;
        group.blockName = corpus.provenance.blockName;
        group.descriptorPath = corpus.provenance.descriptorPath;
        group.sceneObjectId = corpus.provenance.sceneObjectId;
        // BlockAdd replaces only a one-block Warp corpus with the reserved
        // rectangle. A name alone does not make an ordinary span packed.
        group.packedGeometry = group.sceneObjectId == "Warp" &&
                corpus.lightMapBlockCount == 1u;
        group.purpose = corpus.purpose;
        group.boundsMin = {corpus.boundsMin.x, corpus.boundsMin.y,
                           corpus.boundsMin.z};
        group.boundsMax = {corpus.boundsMax.x, corpus.boundsMax.y,
                           corpus.boundsMax.z};
        if (corpus.hasAlignedBounds) {
            group.boundsCenter = {
                    corpus.boundsCenter.x,
                    corpus.boundsCenter.y,
                    corpus.boundsCenter.z};
            group.boundsHalfExtents = {
                    corpus.boundsHalfExtents.x,
                    corpus.boundsHalfExtents.y,
                    corpus.boundsHalfExtents.z};
        } else {
            group.boundsCenter = (group.boundsMin + group.boundsMax) * 0.5f;
            group.boundsHalfExtents =
                    (group.boundsMax - group.boundsMin) * 0.5f;
        }
        group.blockCount = corpus.lightMapBlockCount;
        group.archivedBlockCount = corpus.lightMapBlockCount;
    }
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        const auto found = groupIndices.find(
                "c:" + std::to_string(instance.corpusIdentity));
        if (found == groupIndices.end()) {
            continue;
        }
        Group &group = groups[found->second];
        group.instanceIndices.push_back(instanceIndex);
        if (instance.meshIndex >= scene.meshes.size()) {
            continue;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        if (!mesh.hasUv2) {
            continue;
        }
        for (const auto &vertex : mesh.vertices) {
            group.maximumU = std::max(group.maximumU, vertex.uv2.x);
            group.maximumV = std::max(group.maximumV, vertex.uv2.y);
        }
    }

    std::vector<std::array<float, 4u>> result(scene.instances.size());
    if (groups.empty() || atlasSize == 0u) {
        return result;
    }
    std::vector<std::size_t> order;
    order.reserve(groups.size());
    for (std::size_t index = 0u; index < groups.size(); ++index) {
        if (!groups[index].packedGeometry) {
            order.push_back(index);
        }
    }
    const auto stableSort = [&](auto coordinate) {
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t lhs, std::size_t rhs) {
            return coordinate(groups[lhs]) < coordinate(groups[rhs]);
        });
    };
    // UpdateMapping performs six stable radix sorts over GmBoxAligned in
    // storage order: half extents first, then center. The last center-Z pass
    // is therefore the dominant key.
    stableSort([&](const Group &group) { return group.boundsHalfExtents.x; });
    stableSort([&](const Group &group) { return group.boundsHalfExtents.y; });
    stableSort([&](const Group &group) { return group.boundsHalfExtents.z; });
    stableSort([&](const Group &group) { return group.boundsCenter.x; });
    stableSort([&](const Group &group) { return group.boundsCenter.y; });
    stableSort([&](const Group &group) { return group.boundsCenter.z; });

    std::uint32_t totalBlocks = 0u;
    for (const Group &group : groups) {
        if (!group.packedGeometry) {
            totalBlocks += group.blockCount;
        }
    }
    // The decoration's solid is named "Warp" in TMUF. BlockAdd replaces its
    // single ordinary light-map span with the cache's packed-geometry area.
    // These are the native D67614/D67618 cache globals.
    constexpr std::uint32_t packedGeometryWidth = 6u;
    constexpr std::uint32_t packedGeometryHeight = 10u;
    constexpr std::uint32_t packedGeometryBlocks =
            packedGeometryWidth * packedGeometryHeight;
    const auto packedCount = static_cast<std::uint32_t>(std::count_if(
            groups.begin(), groups.end(), [](const Group &group) {
                return group.packedGeometry;
            }));
    totalBlocks += packedGeometryBlocks * packedCount;
    // CHmsPackLightMapAlloc::Reset rounds sqrt(blockCount) to obtain the
    // column count, starts one row shorter, then grows until every block fits.
    const auto root = static_cast<std::uint32_t>(std::nearbyint(
            std::sqrt(static_cast<double>(totalBlocks)) + 0.5));
    const std::uint32_t columnCount = root;
    std::uint32_t rowCount = root > 0u ? root - 1u : 0u;
    while (columnCount * rowCount < totalBlocks) {
        ++rowCount;
    }
    if (columnCount == 0u || rowCount == 0u) {
        return result;
    }
    // UpdateMapping passes a footprint only when exactly one packed corpus
    // exists. Reject inconsistent producer inputs before partition indexing;
    // enlarging the native grid would silently move every other UV island.
    if (packedCount > 1u || (packedCount == 1u &&
            (packedGeometryWidth > columnCount || packedGeometryHeight > rowCount))) {
        return {};
    }
    // CHmsPackLightMapAlloc::Reset (TMUF 0x55b2a0) aligns to 1 <<
    // GetMipMapLevelCount (0x55b230): 2 + floor(log2(size)) - 11 above 2048.
    // PC3's 8192 atlas therefore needs 16-pixel, not 4-pixel partitions.
    const std::uint32_t alignment = 1u << NativeLightMapMipLevelCount(atlasSize);
    // Reset's x87 integer store obeys round-to-nearest.
    const auto makePartitions = [=](std::uint32_t count) {
        std::vector<std::uint32_t> starts(count);
        std::vector<std::uint32_t> widths(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            const float unaligned = static_cast<float>(index) /
                    static_cast<float>(count) * static_cast<float>(atlasSize) /
                    static_cast<float>(alignment);
            starts[index] = alignment * static_cast<std::uint32_t>(
                    std::nearbyint(unaligned));
            if (index != 0u) {
                widths[index - 1u] = starts[index] - starts[index - 1u];
            }
        }
        widths.back() = atlasSize - starts.back();
        return std::make_pair(std::move(starts), std::move(widths));
    };
    auto columns = makePartitions(columnCount);
    auto rows = makePartitions(rowCount);
    for (Group &group : groups) {
        if (!group.packedGeometry) {
            continue;
        }
        std::uint32_t packedWidth = 0u;
        std::uint32_t packedHeight = 0u;
        for (std::uint32_t x = 0u; x < packedGeometryWidth; ++x) {
            packedWidth += columns.second[x];
        }
        for (std::uint32_t y = 0u; y < packedGeometryHeight; ++y) {
            packedHeight += rows.second[y];
        }
        const std::array<float, 4u> mapping{
                static_cast<float>(packedWidth - 2u) /
                        static_cast<float>(atlasSize),
                static_cast<float>(packedHeight - 2u) /
                        static_cast<float>(atlasSize),
                1.0f / atlasSize,
                1.0f / atlasSize};
        for (std::size_t instanceIndex : group.instanceIndices) {
            result[instanceIndex] = mapping;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "prelight packed key=%s id=%s count=%u area=%ux%u "
                         "mapping=%g,%g,%g,%g\n",
                         group.key.c_str(), group.sceneObjectId.c_str(),
                         packedGeometryBlocks,
                         packedGeometryWidth, packedGeometryHeight,
                         mapping[0], mapping[1], mapping[2], mapping[3]);
        }
    }
    struct FreeBlock {
        std::uint32_t x;
        std::uint32_t y;
        std::uint32_t length;
    };
    std::vector<FreeBlock> freeBlocks;
    const auto addFreeBlock = [&](std::uint32_t x, std::uint32_t y,
                                  std::uint32_t length) {
        if (length == 0u) return;
        for (FreeBlock &block : freeBlocks) {
            if (block.y != y) continue;
            if (block.x == x + length) {
                block.x = x;
                block.length += length;
                return;
            }
            if (block.x + block.length == x) {
                block.length += length;
                return;
            }
        }
        freeBlocks.push_back({x, y, length});
    };
    const std::uint32_t reservedWidth = packedCount == 1u ? packedGeometryWidth : 0u;
    const std::uint32_t reservedHeight = packedCount == 1u ? packedGeometryHeight : 0u;
    std::uint32_t cursorX = reservedWidth;
    std::uint32_t cursorY = 0u;
    const auto beginNextRow = [&]() {
        ++cursorY;
        cursorX = cursorY < reservedHeight ? reservedWidth : 0u;
    };
    for (std::size_t groupIndex : order) {
        Group &group = groups[groupIndex];
        std::uint32_t x = 0u;
        std::uint32_t y = 0u;
        std::size_t bestFree = freeBlocks.size();
        std::uint32_t bestLength = std::numeric_limits<std::uint32_t>::max();
        for (std::size_t index = 0u; index < freeBlocks.size(); ++index) {
            if (group.blockCount <= freeBlocks[index].length &&
                freeBlocks[index].length < bestLength) {
                bestFree = index;
                bestLength = freeBlocks[index].length;
            }
        }
        if (bestFree != freeBlocks.size()) {
            x = freeBlocks[bestFree].x;
            y = freeBlocks[bestFree].y;
            freeBlocks[bestFree].x += group.blockCount;
            freeBlocks[bestFree].length -= group.blockCount;
            if (freeBlocks[bestFree].length == 0u) {
                freeBlocks[bestFree] = freeBlocks.back();
                freeBlocks.pop_back();
            }
        } else {
            if (cursorX + group.blockCount > columnCount) {
                addFreeBlock(cursorX, cursorY, columnCount - cursorX);
                beginNextRow();
            }
            if (cursorY >= rowCount || group.blockCount > columnCount) {
                continue;
            }
            x = cursorX;
            y = cursorY;
            cursorX += group.blockCount;
            if (cursorX >= columnCount) {
                beginNextRow();
            }
        }
        std::uint32_t packedWidth = 0u;
        for (std::uint32_t column = 0u; column < group.blockCount; ++column) {
            packedWidth += columns.second[x + column];
        }
        const std::array<float, 4u> mapping{
                static_cast<float>(packedWidth - 2u) /
                        static_cast<float>(atlasSize * group.blockCount),
                static_cast<float>(rows.second[y] - 2u) / atlasSize,
                static_cast<float>(columns.first[x] + 1u) / atlasSize,
                static_cast<float>(rows.first[y] + 1u) / atlasSize};
        for (std::size_t instanceIndex : group.instanceIndices) {
            result[instanceIndex] = mapping;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            const bool hasInstance = !group.instanceIndices.empty();
            const std::size_t firstIndex = hasInstance
                    ? group.instanceIndices.front()
                    : std::numeric_limits<std::size_t>::max();
            const glm::vec3 diagnosticPosition = hasInstance
                    ? glm::vec3(
                              scene.instances[firstIndex]
                                      .worldTransform.translation.x,
                              scene.instances[firstIndex]
                                      .worldTransform.translation.y,
                              scene.instances[firstIndex]
                                      .worldTransform.translation.z)
                    : group.boundsCenter;
            std::fprintf(
                    stderr,
                    "prelight group key=%s block=%s descriptor=%s purpose=%u "
                    "count=%u archived=%u "
                    "maxUv=%g,%g cell=%u,%u "
                    "bounds=%g,%g,%g:%g,%g,%g first=%zu "
                    "position=%g,%g,%g mapping=%g,%g,%g,%g\n",
                    group.key.c_str(), group.blockName.c_str(),
                    group.descriptorPath.c_str(),
                    static_cast<unsigned>(group.purpose),
                    group.blockCount, group.archivedBlockCount,
                    group.maximumU, group.maximumV, x, y,
                    group.boundsMin.x, group.boundsMin.y, group.boundsMin.z,
                    group.boundsMax.x, group.boundsMax.y, group.boundsMax.z,
                    firstIndex,
                    diagnosticPosition.x,
                    diagnosticPosition.y,
                    diagnosticPosition.z,
                    mapping[0], mapping[1], mapping[2], mapping[3]);
        }
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "prelight pack groups=%zu blocks=%u ordinary=%u "
                     "packed=%ux%u grid=%ux%u atlas=%u\n",
                     groups.size(), totalBlocks,
                     totalBlocks - packedGeometryBlocks * packedCount,
                     reservedWidth, reservedHeight,
                     columnCount, rowCount, atlasSize);
    }
    return result;
}


bool BakeStandaloneLightMap(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const StandaloneLightMapBakeOptions &options,
        StandaloneLightMapBakeResult *result,
        std::string *diagnostic) {
    const auto bakeStart = std::chrono::steady_clock::now();
    const bool profileStages = std::getenv("FV_LOAD_PROFILE") != nullptr;
    auto stageClock = bakeStart;
    const auto stage = [&](const char *name) {
        if (!profileStages) return;
        const auto now = std::chrono::steady_clock::now();
        std::fprintf(stderr, "bake-stage %s %.3fs\n", name, std::chrono::duration<double>(now - stageClock).count());
        stageClock = now;
    };
    if (result == nullptr || options.atlasSize == 0u ||
        options.shadowMapSize < 4u || options.shadowMapSize > 8192u ||
        options.shadowMapSize % PreparedOrthographicProjection::TileSize != 0u ||
        StandaloneLightMapAmbientSampleCount(options.lightMapCompute) == 0u) {
        SetDiagnostic(diagnostic, "standalone light-map request is invalid");
        return false;
    }
    if (options.atlasSize > 8192u) {
        SetDiagnostic(diagnostic, "standalone light-map atlas exceeds 8192");
        return false;
    }

    if (const char *traceCaster =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CASTER_INSTANCE")) {
        char *end = nullptr;
        const unsigned long parsed = std::strtoul(traceCaster, &end, 10);
        if (end != traceCaster && *end == '\0' &&
            parsed < scene.instances.size()) {
            const std::size_t instanceIndex = static_cast<std::size_t>(parsed);
            const auto &instance = scene.instances[instanceIndex];
            if (instance.materialIndex < scene.materials.size()) {
                const auto &material = scene.materials[instance.materialIndex];
                std::fprintf(
                        stderr,
                        "standalone lightmap caster instance=%zu "
                        "staticWorld=%u staticVision=%u shaderWord=%04x "
                        "vpackerWord=%04x shaderFlags=%08x req=%08x castsShadows=%u "
                        "vpacker=%u hasBox=%u shadowTex=%u/%u corpus=%llu "
                        "lod=%u far=%g mips=%zu treeBox=%g,%g,%g:%g,%g,%g "
                        "zoneBox=%g,%g,%g:%g,%g,%g levels=%u,%u,%u "
                        "block=%s object=%s material=%s\n",
                        instanceIndex,
                        StaticWorldInstance(instance) ? 1u : 0u,
                        instance.staticVisionCorpus ? 1u : 0u,
                        material.shaderVisibleId & 0xffffu,
                        instance.vpackerShaderVisibleId & 0xffffu,
                        material.shaderFlags,
                        material.shaderRequirementFlags,
                        instance.castsShadows ? 1u : 0u,
                        NativeVpackerTreeMaterial(material) ? 1u : 0u,
                        instance.hasVpackerTreeBounds ? 1u : 0u,
                        instance.shadowTexCastedCount,
                        instance.shadowTexCastedEnabled ? 1u : 0u,
                        static_cast<unsigned long long>(instance.corpusIdentity),
                        instance.lodLevel, instance.lodFarDistance,
                        instance.mipBindings.size(),
                        instance.vpackerTreeBoundsMin.x,
                        instance.vpackerTreeBoundsMin.y,
                        instance.vpackerTreeBoundsMin.z,
                        instance.vpackerTreeBoundsMax.x,
                        instance.vpackerTreeBoundsMax.y,
                        instance.vpackerTreeBoundsMax.z,
                        scene.vpackerBoundsMin.x, scene.vpackerBoundsMin.y,
                        scene.vpackerBoundsMin.z, scene.vpackerBoundsMax.x,
                        scene.vpackerBoundsMax.y, scene.vpackerBoundsMax.z,
                        scene.vpackerLevelX, scene.vpackerLevelY,
                        scene.vpackerLevelZ,
                        instance.provenance.blockName.c_str(),
                        instance.provenance.sceneObjectId.c_str(),
                        material.sourcePath.c_str());
                for (std::size_t bitmapIndex = 0u;
                     bitmapIndex < material.bitmaps.size(); ++bitmapIndex) {
                    const auto &bitmap = material.bitmaps[bitmapIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster bitmap=%zu sampler=%s "
                            "path=%s texture=%d uv=%u generated=%08x "
                            "flags=%08x/%08x\n",
                            bitmapIndex, bitmap.samplerName.c_str(),
                            bitmap.sourcePath.c_str(),
                            bitmap.textureIndex.has_value()
                                    ? static_cast<int>(*bitmap.textureIndex)
                                    : -1,
                            bitmap.textureCoordinateIndex.value_or(0u),
                            bitmap.generatedUv.value_or(0u),
                            bitmap.archivedSamplerFlags,
                            bitmap.archivedFlags50);
                }
                for (std::size_t otherIndex = 0;
                     otherIndex < scene.instances.size(); ++otherIndex) {
                    const auto &other = scene.instances[otherIndex];
                    if (other.corpusIdentity != instance.corpusIdentity) {
                        continue;
                    }
                    const auto &otherMesh = scene.meshes[other.meshIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster corpusObject "
                            "instance=%zu shadowTex=%u/%u registered=%u "
                            "treeBox=%u visible=%u casts=%u static=%u lod=%u "
                            "far=%g mips=%zu mesh=%u "
                            "vertices=%zu triangles=%zu material=%s "
                            "box=%g,%g,%g:%g,%g,%g block=%s object=%s\n",
                            otherIndex, other.shadowTexCastedCount,
                            other.shadowTexCastedEnabled ? 1u : 0u,
                            other.vpackerRegisteredObject ? 1u : 0u,
                            other.hasVpackerTreeBounds ? 1u : 0u,
                            other.visible ? 1u : 0u,
                            other.castsShadows ? 1u : 0u,
                            other.staticVisionCorpus ? 1u : 0u,
                            other.lodLevel, other.lodFarDistance,
                            other.mipBindings.size(), other.meshIndex,
                            otherMesh.vertices.size(),
                            otherMesh.indices.size() / 3u,
                            other.materialIndex < scene.materials.size()
                                    ? scene.materials[other.materialIndex]
                                              .sourcePath.c_str()
                                    : "<none>",
                            other.vpackerTreeBoundsMin.x,
                            other.vpackerTreeBoundsMin.y,
                            other.vpackerTreeBoundsMin.z,
                            other.vpackerTreeBoundsMax.x,
                            other.vpackerTreeBoundsMax.y,
                            other.vpackerTreeBoundsMax.z,
                            other.provenance.blockName.c_str(),
                            other.provenance.sceneObjectId.c_str());
                    for (const auto &binding : other.mipBindings) {
                        std::fprintf(
                                stderr,
                                "standalone lightmap caster corpusBinding "
                                "instance=%zu selector=%u level=%u\n",
                                otherIndex, binding.selectorIndex,
                                binding.level);
                    }
                    constexpr std::array<Vec3, 3u> diagnosticNativeTriangle{{
                            {183.99265f, 33.47744f, 671.60236f},
                            {183.99263f, 37.72599f, 672.74072f},
                            {182.36676f, 38.14677f, 671.17041f}}};
                    std::array<float, 3u> closestVertexDistanceSquared{
                            std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max()};
                    std::array<Vec3, 3u> closestVertices{};
                    for (const auto &vertex : otherMesh.vertices) {
                        const Vec3 world = TransformPoint(
                                other.worldTransform,
                                ToVec3(vertex.position));
                        for (std::size_t target = 0u; target < 3u; ++target) {
                            const Vec3 delta =
                                    world - diagnosticNativeTriangle[target];
                            const float distanceSquared = Dot(delta, delta);
                            if (distanceSquared <
                                closestVertexDistanceSquared[target]) {
                                closestVertexDistanceSquared[target] =
                                        distanceSquared;
                                closestVertices[target] = world;
                            }
                        }
                    }
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster corpusClosest "
                            "instance=%zu a=%g@%g,%g,%g b=%g@%g,%g,%g "
                            "c=%g@%g,%g,%g\n",
                            otherIndex,
                            std::sqrt(closestVertexDistanceSquared[0]),
                            closestVertices[0].x, closestVertices[0].y,
                            closestVertices[0].z,
                            std::sqrt(closestVertexDistanceSquared[1]),
                            closestVertices[1].x, closestVertices[1].y,
                            closestVertices[1].z,
                            std::sqrt(closestVertexDistanceSquared[2]),
                            closestVertices[2].x, closestVertices[2].y,
                            closestVertices[2].z);
                }
                constexpr std::array<Vec3, 3u> diagnosticNativeTriangle{{
                        {183.99265f, 33.47744f, 671.60236f},
                        {183.99263f, 37.72599f, 672.74072f},
                        {182.36676f, 38.14677f, 671.17041f}}};
                constexpr std::array<std::array<std::size_t, 3u>, 6u>
                        diagnosticPermutations{{
                                {{0u, 1u, 2u}}, {{0u, 2u, 1u}},
                                {{1u, 0u, 2u}}, {{1u, 2u, 0u}},
                                {{2u, 0u, 1u}}, {{2u, 1u, 0u}}}};
                for (std::size_t candidateIndex = 0u;
                     candidateIndex < scene.instances.size();
                     ++candidateIndex) {
                    const auto &candidate = scene.instances[candidateIndex];
                    if (candidate.meshIndex >= scene.meshes.size()) continue;
                    const auto &mesh = scene.meshes[candidate.meshIndex];
                    for (std::size_t triangle = 0u;
                         triangle + 2u < mesh.indices.size(); triangle += 3u) {
                        std::array<Vec3, 3u> world{};
                        bool valid = true;
                        for (std::size_t corner = 0u; corner < 3u; ++corner) {
                            const std::uint32_t vertexIndex =
                                    mesh.indices[triangle + corner];
                            if (vertexIndex >= mesh.vertices.size()) {
                                valid = false;
                                break;
                            }
                            world[corner] = TransformPoint(
                                    candidate.worldTransform,
                                    ToVec3(mesh.vertices[vertexIndex].position));
                        }
                        if (!valid) continue;
                        float best = std::numeric_limits<float>::max();
                        for (const auto &permutation : diagnosticPermutations) {
                            float error = 0.0f;
                            for (std::size_t corner = 0u; corner < 3u;
                                 ++corner) {
                                const Vec3 delta = world[corner] -
                                        diagnosticNativeTriangle[
                                                permutation[corner]];
                                error += Dot(delta, delta);
                            }
                            best = std::min(best, error);
                        }
                        if (best > 1.0e-6f) continue;
                        const auto &candidateMaterial =
                                candidate.materialIndex < scene.materials.size()
                                ? scene.materials[candidate.materialIndex]
                                : sandbox::PhysicsSandboxRenderMaterial{};
                        std::fprintf(
                                stderr,
                                "standalone lightmap caster exactTriangle "
                                "instance=%zu triangle=%zu error=%g "
                                "corpus=%llu visible=%u casts=%u registered=%u "
                                "treeBox=%u lod=%u material=%s block=%s\n",
                                candidateIndex, triangle / 3u, best,
                                static_cast<unsigned long long>(
                                        candidate.corpusIdentity),
                                candidate.visible ? 1u : 0u,
                                candidate.castsShadows ? 1u : 0u,
                                candidate.vpackerRegisteredObject ? 1u : 0u,
                                candidate.hasVpackerTreeBounds ? 1u : 0u,
                                candidate.lodLevel,
                                candidateMaterial.sourcePath.c_str(),
                                candidate.provenance.blockName.c_str());
                    }
                }
                for (const auto &binding : instance.mipBindings) {
                    if (binding.selectorIndex >= scene.mipSelectors.size()) {
                        continue;
                    }
                    const auto &selector =
                            scene.mipSelectors[binding.selectorIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster mip selector=%u "
                            "level=%u bounds=%g,%g,%g:%g,%g,%g far=",
                            binding.selectorIndex, binding.level,
                            selector.boundsMin.x, selector.boundsMin.y,
                            selector.boundsMin.z, selector.boundsMax.x,
                            selector.boundsMax.y, selector.boundsMax.z);
                    for (const float farDistance :
                         selector.levelFarDistances) {
                        std::fprintf(stderr, "%g,", farDistance);
                    }
                    std::fprintf(stderr, "\n");
                }
                for (std::size_t bitmapIndex = 0u;
                     bitmapIndex < material.bitmaps.size(); ++bitmapIndex) {
                    const auto &bitmap = material.bitmaps[bitmapIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster bitmap instance=%zu "
                            "index=%zu sampler=%s generated=%08x texcoord=%u "
                            "texture=%u fileGen=%u source=%s\n",
                            instanceIndex, bitmapIndex,
                            bitmap.samplerName.c_str(),
                            bitmap.generatedUv.value_or(0u),
                            bitmap.textureCoordinateIndex.value_or(0u),
                            bitmap.textureIndex.value_or(InvalidIndex),
                            bitmap.fileGenKind.value_or(InvalidIndex),
                            bitmap.sourcePath.c_str());
                }
                for (std::size_t passIndex = 0u;
                     passIndex < material.shaderPasses.size(); ++passIndex) {
                    const auto &program =
                            material.shaderPasses[passIndex].pixelProgram;
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster pixel instance=%zu "
                            "pass=%zu source=%s\n%.*s\n",
                            instanceIndex, passIndex,
                            program.selectedPath.c_str(),
                            static_cast<int>(program.source.size()),
                            program.source.c_str());
                }
            } else {
                std::fprintf(stderr,
                             "standalone lightmap caster instance=%zu "
                             "invalidMaterial=%u\n",
                             instanceIndex, instance.materialIndex);
            }
            SetDiagnostic(diagnostic,
                          "standalone light-map caster instance traced");
            return false;
        }
    }

    // A cancelled bake (options.cancel) stops its workers between chunks.
    const auto bakeCancelled = [&options]() {
        return options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed);
    };
    StandaloneLightMapBakeResult output;
    output.instanceMappings = BuildPreLightMappings(scene, options.atlasSize);
    if (output.instanceMappings.size() != scene.instances.size()) {
        SetDiagnostic(diagnostic, "standalone light-map packed footprint exceeds native allocation grid");
        return false;
    }
    const std::size_t texelCount =
            static_cast<std::size_t>(options.atlasSize) * options.atlasSize;
    // Per-texel CPU receiver records (CPU raster only; a GPU raster keeps
    // its receivers on the device).
    std::vector<TexelRecord> records;
    struct OverlappingRgbReceiver {
        TexelRecord record;
        std::uint32_t next = InvalidIndex;
    };
    std::vector<OverlappingRgbReceiver> overlappingRgbReceivers;
    std::vector<std::uint32_t> overlappingRgbReceiverHeads;
    if (!options.ambientDirectionalAsRedGreen) {
        overlappingRgbReceiverHeads.assign(texelCount, InvalidIndex);
    }

    stage("start");
    const auto rasterStart = std::chrono::steady_clock::now();
    std::vector<TraceTriangle> traceTriangles;
    std::vector<std::vector<std::uint32_t>> sourceTriangleIds(
            scene.instances.size());
    Aabb vpackerBounds;
    Aabb shadowVolumeBounds;
    Aabb fallbackShadowVolumeBounds;
    NativeAlignedBox nativeShadowVolumeBounds;
    std::uint64_t shadowBoundsInstances = 0u;
    std::uint64_t fallbackShadowBoundsInstances = 0u;
    std::uint64_t vpackerOrdinaryObjectCount = 0u;
    std::uint64_t vpackerMipRecordCount = 0u;
    std::uint64_t vpackerFilteredOrdinaryObjectCount = 0u;
    std::uint64_t vpackerFilteredMipRecordCount = 0u;
    std::unordered_set<std::uint32_t> vpackerFilteredMipSelectors;
    std::map<std::uint32_t, std::array<std::uint64_t, 2u>> vpackerVisibleIds;
    const NativeVpackerCullScene nativeVpackerCullScene =
            BuildNativeVpackerCullScene(scene);
    stage("vpacker-cull-scene");
    for (const auto &object : scene.vpackerObjects) {
        ++vpackerVisibleIds[object.shaderVisibleId][object.mipRecord ? 1u : 0u];
        vpackerBounds.Include(ToVec3(object.boundsMin));
        vpackerBounds.Include(ToVec3(object.boundsMax));
        if (object.mipRecord) {
            ++vpackerMipRecordCount;
        } else {
            ++vpackerOrdinaryObjectCount;
        }
        if ((object.shaderVisibleId & 0x1318u) == 0x1000u) {
            if (object.mipRecord) {
                ++vpackerFilteredMipRecordCount;
                if (object.mipSelectorIndex != UINT32_MAX) {
                    vpackerFilteredMipSelectors.insert(
                            object.mipSelectorIndex);
                }
            } else {
                ++vpackerFilteredOrdinaryObjectCount;
            }
        }
    }

    for (const auto &instance : scene.instances) {
        if (!StaticWorldInstance(instance) ||
            instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size() ||
            (!instance.hasVpackerTreeBounds &&
             !NativeVpackerTreeMaterial(
                     scene.materials[instance.materialIndex]))) {
            continue;
        }
        if (scene.vpackerObjects.empty() && instance.hasVpackerTreeBounds) {
            // CHmsPackLightMap::RenderLighting calls AllTreesHq with its
            // (0x1318, 0x1000) visible filter. CullOrAllTreeHqCell applies
            // that filter to the effective shader on every VPacker object.
            // AddTree itself requires a visible tree with a local box/shader
            // and rejects shader visible-id bit 0x0100.  The sandbox preserves
            // the resulting SHmsVPackerObject world box explicitly; use that
            // box rather than the visual mesh AABB used by the old
            // approximation.
            vpackerBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMin.x,
                    instance.vpackerTreeBoundsMin.y,
                    instance.vpackerTreeBoundsMin.z});
            vpackerBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMax.x,
                    instance.vpackerTreeBoundsMax.y,
                    instance.vpackerTreeBoundsMax.z});
        }
        // Hand-authored unit scenes predate the preserved VPacker boxes. Keep
        // an equivalent mesh-bound fallback only when the whole scene lacks
        // native VPacker bounds; real replay scenes take the path above.
        const auto &mesh = scene.meshes[instance.meshIndex];
        for (unsigned corner = 0u; corner < 8u; ++corner) {
            const Vec3 local{
                    (corner & 1u) != 0u ? mesh.boundsMax.x : mesh.boundsMin.x,
                    (corner & 2u) != 0u ? mesh.boundsMax.y : mesh.boundsMin.y,
                    (corner & 4u) != 0u ? mesh.boundsMax.z : mesh.boundsMin.z};
            fallbackShadowVolumeBounds.Include(
                    TransformPoint(instance.worldTransform, local));
        }
        ++fallbackShadowBoundsInstances;
    }
    // Synthetic/legacy scenes without preserved VPacker boxes participate in
    // the first ordinary cell. Native placement below also identifies objects
    // stored in the loose octree's root-cell fallback.
    std::vector<unsigned> nativeVpackerCellLevels(scene.instances.size(), 2u);
    if (scene.hasVpackerBounds) {
        vpackerBounds.minimum = {
                scene.vpackerBoundsMin.x, scene.vpackerBoundsMin.y,
                scene.vpackerBoundsMin.z};
        vpackerBounds.maximum = {
                scene.vpackerBoundsMax.x, scene.vpackerBoundsMax.y,
                scene.vpackerBoundsMax.z};
    }
    stage("shadow-volume");
    const Vec3 vpackerHalfExtent =
            (vpackerBounds.maximum - vpackerBounds.minimum) * 0.5f;
    const unsigned levelX = scene.hasVpackerBounds
            ? scene.vpackerLevelX : 2u;
    const unsigned levelY = scene.hasVpackerBounds
            ? scene.vpackerLevelY : 2u;
    const unsigned levelZ = scene.hasVpackerBounds
            ? scene.vpackerLevelZ : 2u;
    const unsigned levelCount = std::max({levelX, levelY, levelZ}) + 1u;
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        if (!instance.hasVpackerTreeBounds) continue;
        const Vec3 objectHalfExtent{
                (instance.vpackerTreeBoundsMax.x -
                 instance.vpackerTreeBoundsMin.x) * 0.5f,
                (instance.vpackerTreeBoundsMax.y -
                 instance.vpackerTreeBoundsMin.y) * 0.5f,
                (instance.vpackerTreeBoundsMax.z -
                 instance.vpackerTreeBoundsMin.z) * 0.5f};
        const float ratio = std::max({
                objectHalfExtent.x * static_cast<float>(1u << levelX) /
                        vpackerHalfExtent.x,
                objectHalfExtent.y * static_cast<float>(1u << levelY) /
                        vpackerHalfExtent.y,
                objectHalfExtent.z * static_cast<float>(1u << levelZ) /
                        vpackerHalfExtent.z});
        unsigned levelIndex = 0u;
        if (ratio >= 1.0f) {
            levelIndex = static_cast<unsigned>(
                    std::lrintf(std::log2(ratio) + 0.5f));
        }
        bool outside = levelIndex >= levelCount;
        if (!outside) {
            const Vec3 objectCenter{
                    (instance.vpackerTreeBoundsMin.x +
                     instance.vpackerTreeBoundsMax.x) * 0.5f,
                    (instance.vpackerTreeBoundsMin.y +
                     instance.vpackerTreeBoundsMax.y) * 0.5f,
                    (instance.vpackerTreeBoundsMin.z +
                     instance.vpackerTreeBoundsMax.z) * 0.5f};
            const unsigned countX = std::max(1u, (1u << levelX) >> levelIndex);
            const unsigned countY = std::max(1u, (1u << levelY) >> levelIndex);
            const unsigned countZ = std::max(1u, (1u << levelZ) >> levelIndex);
            const auto cellIndex = [](float center, float minimum,
                                      float halfExtent, unsigned count) {
                return static_cast<int>(std::lrintf(
                        static_cast<float>(count) * (center - minimum) /
                                (2.0f * halfExtent) - 0.5f));
            };
            const int x = cellIndex(objectCenter.x, vpackerBounds.minimum.x,
                                    vpackerHalfExtent.x, countX);
            const int y = cellIndex(objectCenter.y, vpackerBounds.minimum.y,
                                    vpackerHalfExtent.y, countY);
            const int z = cellIndex(objectCenter.z, vpackerBounds.minimum.z,
                                    vpackerHalfExtent.z, countZ);
            outside = x < 0 || y < 0 || z < 0 ||
                    x >= static_cast<int>(countX) ||
                    y >= static_cast<int>(countY) ||
                    z >= static_cast<int>(countZ);
        }
        nativeVpackerCellLevels[instanceIndex] =
                outside ? 1u : levelIndex + 2u;
    }

    // AllTreesHq walks every allocated VPacker cell, including the root-cell
    // fallback at octree+96. MIP members are located with their aggregate
    // packing box, but contribute their own object box.
    if (!scene.vpackerObjects.empty()) {
        nativeShadowVolumeBounds = NativeAllTreesHqShadowBounds(
                nativeVpackerCullScene, &shadowBoundsInstances);
        shadowVolumeBounds = nativeShadowVolumeBounds.ToAabb();
    } else {
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto &instance = scene.instances[instanceIndex];
            if (!instance.hasVpackerTreeBounds ||
                (instance.vpackerShaderVisibleId & 0x1318u) != 0x1000u) {
                continue;
            }
            const Vec3 minimum = ToVec3(instance.vpackerTreeBoundsMin);
            const Vec3 maximum = ToVec3(instance.vpackerTreeBoundsMax);
            shadowVolumeBounds.Include(minimum);
            shadowVolumeBounds.Include(maximum);
            nativeShadowVolumeBounds.Include(
                    NativeAlignedBox::FromMinMax(minimum, maximum));
            ++shadowBoundsInstances;
            ++vpackerFilteredOrdinaryObjectCount;
        }
    }
    if (!shadowVolumeBounds.IsValid()) {
        if (fallbackShadowBoundsInstances == 0u) {
            SetDiagnostic(diagnostic,
                          "standalone light-map has no native HQ shadow bounds");
            return false;
        }
        shadowVolumeBounds = fallbackShadowVolumeBounds;
        nativeShadowVolumeBounds =
                NativeAlignedBox::FromAabb(fallbackShadowVolumeBounds);
        if (!vpackerBounds.IsValid()) vpackerBounds = fallbackShadowVolumeBounds;
        shadowBoundsInstances = fallbackShadowBoundsInstances;
    }
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_VPACKER_IDS") != nullptr) {
        std::vector<std::pair<std::uint32_t, std::array<std::uint64_t, 2u>>> ids(
                vpackerVisibleIds.begin(), vpackerVisibleIds.end());
        std::sort(ids.begin(), ids.end(), [](const auto &a, const auto &b) {
            return a.second[0] + a.second[1] > b.second[0] + b.second[1];
        });
        std::fprintf(stderr,
                     "standalone lightmap vpacker id histogram unique=%zu\n",
                     ids.size());
        for (const auto &[id, counts] : ids) {
            std::fprintf(stderr,
                         "standalone lightmap vpacker id=%04x ordinary=%llu "
                         "mip=%llu masked=%04x match=%u\n",
                         id & 0xffffu,
                         static_cast<unsigned long long>(counts[0]),
                         static_cast<unsigned long long>(counts[1]),
                         id & 0x1318u,
                         (id & 0x1318u) == 0x1000u ? 1u : 0u);
        }
        std::fprintf(stderr,
                     "standalone lightmap vpacker filtered bounds="
                     "%g,%g,%g:%g,%g,%g ordinary=%llu mip=%llu\n",
                     shadowVolumeBounds.minimum.x, shadowVolumeBounds.minimum.y,
                     shadowVolumeBounds.minimum.z, shadowVolumeBounds.maximum.x,
                     shadowVolumeBounds.maximum.y, shadowVolumeBounds.maximum.z,
                     static_cast<unsigned long long>(vpackerFilteredOrdinaryObjectCount),
                     static_cast<unsigned long long>(vpackerFilteredMipRecordCount));
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        Aabb reconstructedAllTreesHqBounds;
        std::uint64_t reconstructedAllTreesHqCount = 0u;
        std::uint64_t reconstructedAllTreesHqRootRejected = 0u;
        std::uint64_t reconstructedAllTreesHqFilterRejected = 0u;
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto &instance = scene.instances[instanceIndex];
            if (!instance.vpackerRegisteredObject ||
                !instance.hasVpackerTreeBounds) {
                continue;
            }
            if ((instance.vpackerShaderVisibleId & 0x1318u) != 0x1000u) {
                ++reconstructedAllTreesHqFilterRejected;
                continue;
            }
            ++reconstructedAllTreesHqCount;
            reconstructedAllTreesHqBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMin.x,
                    instance.vpackerTreeBoundsMin.y,
                    instance.vpackerTreeBoundsMin.z});
            reconstructedAllTreesHqBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMax.x,
                    instance.vpackerTreeBoundsMax.y,
                    instance.vpackerTreeBoundsMax.z});
        }
        std::fprintf(
                stderr,
                "standalone lightmap reconstructed AllTreesHq ordinary=%llu "
                "rootRejected=%llu filterRejected=%llu bounds="
                "%g,%g,%g:%g,%g,%g\n",
                static_cast<unsigned long long>(reconstructedAllTreesHqCount),
                static_cast<unsigned long long>(
                        reconstructedAllTreesHqRootRejected),
                static_cast<unsigned long long>(
                        reconstructedAllTreesHqFilterRejected),
                reconstructedAllTreesHqBounds.minimum.x,
                reconstructedAllTreesHqBounds.minimum.y,
                reconstructedAllTreesHqBounds.minimum.z,
                reconstructedAllTreesHqBounds.maximum.x,
                reconstructedAllTreesHqBounds.maximum.y,
                reconstructedAllTreesHqBounds.maximum.z);
    }
    struct VpackerCorpusState {
        std::uint64_t identity = 0u;
        std::uint8_t physicsFlagsLow = 0u;
        bool hasObject = false;
        bool hasRootObject = false;
        bool hasOrdinaryCellObject = false;
    };
    stage("vpacker-cells");
    std::vector<VpackerCorpusState> vpackerCorpuses;
    std::unordered_map<std::uint64_t, std::size_t> vpackerCorpusIndices;
    std::size_t vpackerRegisteredInstanceCount = 0u;
    std::size_t vpackerHqRecordCount = 0u;
    std::unordered_set<std::uint32_t> vpackerMipRecords;
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_VPACKER_STATE") !=
                    nullptr &&
            instance.provenance.blockName == "StadiumGrassClip") {
            std::fprintf(stderr,
                         "standalone lightmap vpacker candidate instance=%zu "
                         "corpus=%llu static=%u registered=%u bounds=%u "
                         "visible=%u shader=%08x vshader=%08x physics=%u "
                         "lod=%u\n",
                         instanceIndex,
                         static_cast<unsigned long long>(
                                 instance.corpusIdentity),
                         instance.staticVisionCorpus ? 1u : 0u,
                         instance.vpackerRegisteredObject ? 1u : 0u,
                         instance.hasVpackerTreeBounds ? 1u : 0u,
                         instance.visible ? 1u : 0u,
                         instance.shaderVisibleId,
                         instance.vpackerShaderVisibleId,
                         static_cast<unsigned>(
                                 instance.shadowTexCastedCount),
                         instance.lodLevel);
        }
        if (!instance.staticVisionCorpus || instance.dynamicCloud ||
            !instance.vpackerRegisteredObject ||
            !instance.hasVpackerTreeBounds) {
            continue;
        }
        ++vpackerRegisteredInstanceCount;
        if (instance.mipBindings.empty()) {
            ++vpackerHqRecordCount;
        } else if (vpackerMipRecords.insert(
                           instance.mipBindings.front().selectorIndex)
                           .second) {
            ++vpackerHqRecordCount;
        }
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_VPACKER_STATE") !=
            nullptr) {
            std::fprintf(stderr,
                         "standalone lightmap vpacker object instance=%zu "
                         "corpus=%llu cell=%u physics=%u purpose=%u lod=%u "
                         "position=%g,%g,%g block=%s object=%s\n",
                         instanceIndex,
                         static_cast<unsigned long long>(
                                 instance.corpusIdentity),
                         nativeVpackerCellLevels[instanceIndex],
                         static_cast<unsigned>(
                                 instance.shadowTexCastedCount),
                         static_cast<unsigned>(instance.purpose),
                         instance.lodLevel,
                         instance.worldTransform.translation.x,
                         instance.worldTransform.translation.y,
                         instance.worldTransform.translation.z,
                         instance.provenance.blockName.c_str(),
                         instance.provenance.sceneObjectId.c_str());
        }
        auto [found, inserted] = vpackerCorpusIndices.emplace(
                instance.corpusIdentity, vpackerCorpuses.size());
        if (inserted) {
            vpackerCorpuses.push_back({
                    instance.corpusIdentity,
                    instance.shadowTexCastedCount});
        }
        auto &corpus = vpackerCorpuses[found->second];
        corpus.hasObject = true;
        if (nativeVpackerCellLevels[instanceIndex] == 1u) {
            corpus.hasRootObject = true;
        } else {
            corpus.hasOrdinaryCellObject = true;
        }
    }
    const auto shadowCasterStateAdd = [](int &state, bool nonzeroLowByte) {
        if (state == 0) {
            if (nonzeroLowByte) state = 2;
        } else if (state == 1) {
            if (!nonzeroLowByte) state = 2;
        } else if (state == 3) {
            state = nonzeroLowByte ? 1 : 0;
        }
    };
    int directionalVpackerState = 3;
    int ambientVpackerState = 3;
    std::unordered_set<std::uint64_t> vpackerCasterCorpuses;
    for (const VpackerCorpusState &corpus : vpackerCorpuses) {
        if (!corpus.hasObject) continue;
        vpackerCasterCorpuses.insert(corpus.identity);
        shadowCasterStateAdd(
                directionalVpackerState, corpus.physicsFlagsLow != 0u);
        // AddNewSolid always folds a non-empty AddTree result into the
        // directional state. The ambient state is narrower: native updates it
        // only when every returned object was placed below the VPacker root
        // cell (vision-data values >= 2).
        if (corpus.hasOrdinaryCellObject && !corpus.hasRootObject) {
            shadowCasterStateAdd(
                    ambientVpackerState, corpus.physicsFlagsLow != 0u);
        }
    }
    const bool directionalUsesVpacker = directionalVpackerState == 1;
    const bool ambientUsesVpacker = ambientVpackerState == 1;
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr, "standalone lightmap grid bounds=%g,%g,%g:%g,%g,%g levels=%u,%u,%u\n",
                     scene.vpackerBoundsMin.x, scene.vpackerBoundsMin.y, scene.vpackerBoundsMin.z,
                     scene.vpackerBoundsMax.x, scene.vpackerBoundsMax.y, scene.vpackerBoundsMax.z,
                     scene.vpackerLevelX, scene.vpackerLevelY, scene.vpackerLevelZ);
    }
    // Shadow_RenderCaster forwards shadow flag 0x400 only for the ambient
    // dome. RenderStaticTrees stores that bit in the CullObjects options,
    // where it suppresses the loose octree's root-cell fallback. Directional
    // shadows pass zero and therefore keep the root cell.
    const bool ambientIncludesRootVpackerCell = !ambientUsesVpacker;
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "standalone lightmap vpacker corpuses=%zu "
                     "directionalState=%d ambientState=%d casters=%zu "
                     "objects=%zu hqRecords=%zu "
                     "rawOrdinary=%llu rawMip=%llu allTreesHq=%llu "
                     "hqOrdinary=%llu hqMip=%llu\n",
                     vpackerCorpuses.size(), directionalVpackerState,
                     ambientVpackerState, vpackerCasterCorpuses.size(),
                     vpackerRegisteredInstanceCount,
                     vpackerHqRecordCount,
                     static_cast<unsigned long long>(
                             vpackerOrdinaryObjectCount),
                     static_cast<unsigned long long>(vpackerMipRecordCount),
                     static_cast<unsigned long long>(
                             vpackerFilteredOrdinaryObjectCount +
                             vpackerFilteredMipRecordCount),
                     static_cast<unsigned long long>(
                             vpackerFilteredOrdinaryObjectCount),
                     static_cast<unsigned long long>(
                             vpackerFilteredMipRecordCount));
    }
    const bool diagnosticStaticGridAllRegistered =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_STATICGRID_ALL_REGISTERED") != nullptr;
    const bool diagnosticStaticGridPackingOnly =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_STATICGRID_PACKING_ONLY") != nullptr;
    const bool diagnosticStaticGridAllStaticVision =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_STATICGRID_ALL_STATICVISION") != nullptr;
    const bool diagnosticAllGeometry =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ALL_GEOMETRY") != nullptr;
    struct NativeShadowGroupMetadata {
        Vec3 center{};
        std::uint32_t groupOrdinal = InvalidIndex;
        std::uint32_t memberOrdinal = 0u;
        bool assigned = false;
    };
    std::vector<NativeShadowGroupMetadata> nativeShadowGroups(
            scene.instances.size());
    std::uint32_t nativeShadowGroupOrdinal = 0u;
    const auto assignShadowGroups =
            [&](const std::vector<NativeVpackerCullObject> &objects,
                bool overwrite) {
                for (const auto &object : objects) {
                    for (std::size_t member = 0u;
                         member < object.sourceInstanceIndices.size();
                         ++member) {
                        const std::uint32_t instanceIndex =
                                object.sourceInstanceIndices[member];
                        if (instanceIndex >= nativeShadowGroups.size() ||
                            (!overwrite &&
                             nativeShadowGroups[instanceIndex].assigned)) {
                            continue;
                        }
                        nativeShadowGroups[instanceIndex] = {
                                object.center, nativeShadowGroupOrdinal,
                                static_cast<std::uint32_t>(member), true};
                    }
                    ++nativeShadowGroupOrdinal;
                }
            };
    for (const auto &cell : nativeVpackerCullScene.cells) {
        // Packed and ordinary AddTree objects are the actual delayed draws.
        // A quality-0 MIP record may reference the same source instance, so
        // use it only when no primary VPacker object supplied draw metadata.
        assignShadowGroups(cell.packed, true);
        assignShadowGroups(cell.ordinary, true);
        assignShadowGroups(cell.mipTrees, false);
    }
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        auto &metadata = nativeShadowGroups[instanceIndex];
        if (metadata.assigned) continue;
        const auto &instance = scene.instances[instanceIndex];
        if (instance.hasVpackerTreeBounds) {
            metadata.center =
                    (ToVec3(instance.vpackerTreeBoundsMin) +
                     ToVec3(instance.vpackerTreeBoundsMax)) *
                    0.5f;
        }
        metadata.groupOrdinal = nativeShadowGroupOrdinal++;
        metadata.assigned = true;
    }
    std::unordered_set<std::uint32_t> nativePackedVpackerInstances;
    for (const auto &cell : nativeVpackerCullScene.cells) {
        for (const auto &object : cell.packed) {
            nativePackedVpackerInstances.insert(
                    object.sourceInstanceIndices.begin(),
                    object.sourceInstanceIndices.end());
        }
    }
    std::uint64_t occluderStaticRejected = 0u;
    std::uint64_t occluderMaterialRejected = 0u;
    std::uint64_t vpackerRuntimeLodBypasses = 0u;
    std::uint64_t diagnosticStaticGridBypasses = 0u;
    Aabb casterBounds;
    NativeAlignedBox nativeCasterBounds;
    // A GPU bake that builds caster triangles itself gets one TraceTriangle
    // per caster instance (the instance's first valid triangle, carrying the
    // instance's bounds and triangle count).
    stage("caster-prepare");
    const bool meshCasters = options.passes != nullptr && options.passes->BuildsCasterTriangles();
    // Each texture's alpha scan once (many instances share a material).
    std::vector<std::int8_t> nonOpaqueAlpha(scene.textures.size(), -1);
    const auto textureHasNonOpaqueAlpha = [&](std::size_t textureIndex) {
        if (nonOpaqueAlpha[textureIndex] < 0) {
            nonOpaqueAlpha[textureIndex] = TextureHasNonOpaqueAlpha(scene.textures[textureIndex]) ? 1 : 0;
        }
        return nonOpaqueAlpha[textureIndex] != 0;
    };
    std::uint64_t meshCasterTriangles = 0u;
    // Scene textures kept encoded, decoded on the CPU when this reference
    // bake reads their texels (alpha-tested casters).
    std::unordered_map<std::uint32_t, sandbox::PhysicsSandboxRenderTexture> decodedTextures;
    const auto decodedTexture = [&](std::uint32_t index) -> const sandbox::PhysicsSandboxRenderTexture & {
        const sandbox::PhysicsSandboxRenderTexture &texture = scene.textures[index];
        if (texture.encoded == nullptr) return texture;
        const auto found = decodedTextures.find(index);
        if (found != decodedTextures.end()) return found->second;
        sandbox::PhysicsSandboxRenderTexture &decoded = decodedTextures[index];
        decoded = texture;
        DecodeSceneTextureTexels(&decoded);
        return decoded;
    };
    // An accepted caster instance: what its triangles are built from.
    struct CasterJob {
        std::size_t instanceIndex;
        const sandbox::PhysicsSandboxRenderMesh *mesh;
        const sandbox::PhysicsSandboxRenderMaterial *material;
        const sandbox::PhysicsSandboxMaterialBitmap *alphaBitmap;
        const sandbox::PhysicsSandboxRenderTexture *alphaTexture;
        std::uint32_t alphaUvIndex;
        NativeWorldAlphaState authoredAlpha;
        bool doubleSided, forcedAlpha01, instanceVpackerCaster, packedVpackerMember, runtimeShadowInstance;
    };
    std::vector<CasterJob> casterJobs;
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        // AllTreesHq emits the ordinary object registered by AddTree
        // independently of the quality-0 STreeMipLocated record. The
        // ordinary object may deliberately be the final/low-detail branch of
        // CPlugTreeVisualMip, so runtime LOD selection must not discard it.
        // vpackerRegisteredObject records an ordinary object that AddTree
        // actually inserted. AllTreesHq applies its aggregate visible filter
        // while choosing cells; leaf materials are then filtered by the
        // forced-shadow pass. The aggregate shader word is not a leaf-level
        // rejection condition (screen and sign subvisuals commonly use 1).
        const bool ordinaryVpackerRecord =
                instance.vpackerRegisteredObject &&
                instance.hasVpackerTreeBounds;
        const bool anyRegisteredVpackerRecord =
                instance.vpackerRegisteredObject &&
                instance.hasVpackerTreeBounds;
        const bool vpackerMipInstance = std::any_of(
                instance.mipBindings.begin(), instance.mipBindings.end(),
                [&](const auto &binding) {
                    return vpackerFilteredMipSelectors.find(
                                   binding.selectorIndex) !=
                            vpackerFilteredMipSelectors.end();
                });
        const bool packingOnlyPurpose =
                instance.purpose == sandbox::PhysicsSandboxScenePurpose::Helper ||
                instance.purpose ==
                        sandbox::PhysicsSandboxScenePurpose::CheckpointTrigger ||
                instance.purpose == sandbox::PhysicsSandboxScenePurpose::
                        DedicatedInitialCollision;
        const bool diagnosticStaticGridSource =
                (diagnosticStaticGridAllRegistered &&
                 anyRegisteredVpackerRecord) ||
                (diagnosticStaticGridPackingOnly && packingOnlyPurpose &&
                 instance.staticVisionCorpus) ||
                (diagnosticStaticGridAllStaticVision &&
                 instance.staticVisionCorpus);
        const bool runtimeShadowInstance = ShadowWorldInstance(instance);
        const bool packedVpackerMember =
                nativePackedVpackerInstances.find(
                        static_cast<std::uint32_t>(instanceIndex)) !=
                nativePackedVpackerInstances.end();
        // A source tree's caster flag survives ordinary VPacker storage, but
        // AddNewPacked emits merged geometry under a fresh TreePacked node.
        // That generated tree has the default caster flag even when one of
        // its source leaves did not. Only actual packed membership gets this
        // exception; an ordinary non-caster remains absent from the forced
        // shadow pass.
        if (!instance.castsShadows && !packedVpackerMember &&
            !diagnosticAllGeometry) {
            ++occluderStaticRejected;
            continue;
        }
        if (!runtimeShadowInstance && !ordinaryVpackerRecord &&
            !vpackerMipInstance &&
            !diagnosticStaticGridSource && !diagnosticAllGeometry) {
            ++occluderStaticRejected;
            continue;
        }
        if (!runtimeShadowInstance && ordinaryVpackerRecord) {
            ++vpackerRuntimeLodBypasses;
        }
        if (!runtimeShadowInstance && diagnosticStaticGridSource) {
            ++diagnosticStaticGridBypasses;
        }
        if (!instance.staticVisionCorpus && !diagnosticAllGeometry) {
            ++occluderStaticRejected;
            continue;
        }
        if (instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size() ||
            (!diagnosticAllGeometry &&
             !ShadowCasterMaterial(scene.materials[instance.materialIndex]))) {
            ++occluderMaterialRejected;
            continue;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        const auto &material = scene.materials[instance.materialIndex];
        // Ordinary VPacker objects are tested directly even when they were
        // produced by the low-detail branch of CPlugTreeVisualMip::AddTree.
        // A matching STreeMipLocated record is an additional quality-0 tree,
        // not a replacement for that ordinary object.
        bool instanceVpackerCaster = ordinaryVpackerRecord ||
                vpackerMipInstance ||
                diagnosticStaticGridSource || diagnosticAllGeometry;
        for (const auto &binding : instance.mipBindings) {
            if (binding.level == 0u &&
                vpackerFilteredMipSelectors.find(binding.selectorIndex) !=
                        vpackerFilteredMipSelectors.end()) {
                instanceVpackerCaster = true;
                break;
            }
        }
        const bool doubleSided = diagnosticAllGeometry ||
                (material.shaderRequirementFlags & 0x400u) != 0u ||
                std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_ALL_DOUBLE_SIDED") !=
                        nullptr;
        // RenderVisual_PrepareVisualShader always selects the standard
        // Alpha01 forced-shadow wrapper for requirement bit 7 when bit 8 is
        // clear. With both bits set it selects that wrapper only when
        // GetTextureApplyOutputAlpha finds an ordinary UV0 alpha bitmap.
        // The generated pixel shader emits clip(MapAlpha01.a - 0.2).
        const bool alpha01Requirement = !diagnosticAllGeometry &&
                (material.shaderRequirementFlags & 0x80u) != 0u;
        const auto *outputAlphaBitmap = ShadowAlphaBitmap(material);
        const bool hasOutputAlphaTexture = outputAlphaBitmap != nullptr &&
                outputAlphaBitmap->textureIndex &&
                *outputAlphaBitmap->textureIndex < scene.textures.size();
        const bool outputAlphaEligible = outputAlphaBitmap != nullptr &&
                ShadowAlphaTexCoordIndex(*outputAlphaBitmap) == 0u &&
                (outputAlphaBitmap->archivedFlags50 & 4u) == 0u &&
                hasOutputAlphaTexture &&
                textureHasNonOpaqueAlpha(*outputAlphaBitmap->textureIndex);
        const bool forcedAlpha01 = alpha01Requirement &&
                ((material.shaderRequirementFlags & 0x100u) == 0u ||
                 outputAlphaEligible);
        const NativeWorldAlphaState authoredAlpha =
                NativeShadowAlphaTest(
                        material.shaderApplyField, hasOutputAlphaTexture);
        const bool authoredAlphaTest = !forcedAlpha01 &&
                authoredAlpha.compare != 6;
        const auto *alphaBitmap = forcedAlpha01 || authoredAlphaTest
                ? outputAlphaBitmap : nullptr;
        if (forcedAlpha01 &&
            (alphaBitmap == nullptr ||
             ShadowAlphaTexCoordIndex(*alphaBitmap) != 0u)) {
            // RenderVisual_PrepareVisualShader cannot build the standard
            // Alpha01 sampler-tweaked shadow shader when the output-alpha
            // bitmap address uses any nonzero/generated texcoord slot. It
            // returns false and the visual is omitted from Shadow_RenderCaster.
            ++occluderMaterialRejected;
            continue;
        }
        const sandbox::PhysicsSandboxRenderTexture *alphaTexture = nullptr;
        std::uint32_t alphaUvIndex = 0u;
        if (alphaBitmap != nullptr && alphaBitmap->textureIndex &&
            *alphaBitmap->textureIndex < scene.textures.size()) {
            const auto &candidate = decodedTexture(*alphaBitmap->textureIndex);
            if (candidate.width != 0u && candidate.height != 0u &&
                candidate.rgbaPixels.size() ==
                        static_cast<std::size_t>(candidate.width) *
                                candidate.height * 4u) {
                alphaTexture = &candidate;
                alphaUvIndex = alphaBitmap->textureCoordinateIndex.value_or(0u);
            }
        }
        const std::size_t triangleCount = mesh.indices.size() / 3u;
        sourceTriangleIds[instanceIndex].assign(triangleCount, InvalidIndex);
        // The triangles are built on the workers after this loop, merged in
        // instance order.
        casterJobs.push_back({instanceIndex, &mesh, &material, alphaBitmap, alphaTexture, alphaUvIndex,
                              authoredAlpha, doubleSided, forcedAlpha01, instanceVpackerCaster,
                              packedVpackerMember, runtimeShadowInstance});
    }
    // Each instance's triangles (or, for mesh casters, its proxy) on the
    // workers; bounds, counts and triangle order as one pass would give.
    struct CasterOutput {
        std::vector<TraceTriangle> triangles;
        std::vector<std::uint32_t> sourceTriangles;  // per non-proxy triangle
        Aabb bounds;
        std::uint64_t meshTriangles = 0u;
    };
    std::vector<CasterOutput> casterOutputs(casterJobs.size());
    const auto buildCasters = [&](const CasterJob &job, CasterOutput &out) {
        const std::size_t instanceIndex = job.instanceIndex;
        const auto &instance = scene.instances[instanceIndex];
        const auto &mesh = *job.mesh;
        const auto &material = *job.material;
        const auto *const alphaBitmap = job.alphaBitmap;
        const auto *const alphaTexture = job.alphaTexture;
        const std::uint32_t alphaUvIndex = job.alphaUvIndex;
        const NativeWorldAlphaState &authoredAlpha = job.authoredAlpha;
        const bool doubleSided = job.doubleSided;
        const bool forcedAlpha01 = job.forcedAlpha01;
        const bool instanceVpackerCaster = job.instanceVpackerCaster;
        const bool packedVpackerMember = job.packedVpackerMember;
        const bool runtimeShadowInstance = job.runtimeShadowInstance;
        const std::size_t triangleCount = mesh.indices.size() / 3u;
        std::optional<TraceTriangle> instanceProxy;
        for (std::size_t triangle = 0u; triangle < triangleCount; ++triangle) {
            const std::uint32_t ia = mesh.indices[triangle * 3u + 0u];
            const std::uint32_t ib = mesh.indices[triangle * 3u + 1u];
            const std::uint32_t ic = mesh.indices[triangle * 3u + 2u];
            if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() ||
                ic >= mesh.vertices.size()) {
                continue;
            }
            if (meshCasters && instanceProxy) {
                // After the instance's first triangle only its bounds and
                // count matter (same arithmetic as the full TraceTriangle).
                const Vec3 localA = ToVec3(mesh.vertices[ia].position);
                const Vec3 localB = ToVec3(mesh.vertices[ib].position);
                const Vec3 localC = ToVec3(mesh.vertices[ic].position);
                const Vec3 a = TransformPoint(instance.worldTransform, localA);
                const Vec3 b = TransformPoint(instance.worldTransform, localB);
                const Vec3 c = TransformPoint(instance.worldTransform, localC);
                const Vec3 edge1 = b - a;
                const Vec3 edge2 = c - a;
                if (LengthSquared(Cross(edge1, edge2)) < 1.0e-16f) continue;
                Aabb bounds;
                bounds.Include(a);
                bounds.Include(b);
                bounds.Include(c);
                out.bounds.Include(bounds);
                instanceProxy->bounds.Include(bounds);
                if (instanceProxy->hasNativeLocalTransform) {
                    instanceProxy->drawBounds.Include(localA);
                    instanceProxy->drawBounds.Include(localA + (localB - localA));
                    instanceProxy->drawBounds.Include(localA + (localC - localA));
                } else {
                    instanceProxy->drawBounds.Include(a);
                    instanceProxy->drawBounds.Include(a + edge1);
                    instanceProxy->drawBounds.Include(a + edge2);
                }
                ++instanceProxy->meshTriangles;
                ++out.meshTriangles;
                continue;
            }
            TraceTriangle traced;
            traced.nativeLocalA = ToVec3(mesh.vertices[ia].position);
            const Vec3 nativeLocalB = ToVec3(mesh.vertices[ib].position);
            const Vec3 nativeLocalC = ToVec3(mesh.vertices[ic].position);
            traced.nativeLocalEdge1 = nativeLocalB - traced.nativeLocalA;
            traced.nativeLocalEdge2 = nativeLocalC - traced.nativeLocalA;
            traced.nativeWorldTransform = instance.worldTransform;
            // VPacker bakes merged objects into a shared world-space vertex
            // buffer and draws it with the identity matrix. Ordinary and MIP
            // trees retain their local vertices and compose the instance
            // matrix into WorldToClip before the vertex shader dp4.
            traced.hasNativeLocalTransform = !packedVpackerMember;
            traced.a = TransformPoint(
                    instance.worldTransform, traced.nativeLocalA);
            const Vec3 b = TransformPoint(
                    instance.worldTransform, nativeLocalB);
            const Vec3 c = TransformPoint(
                    instance.worldTransform, nativeLocalC);
            traced.edge1 = b - traced.a;
            traced.edge2 = c - traced.a;
            traced.uvA = VertexUv(mesh.vertices[ia], alphaUvIndex);
            const Vec2 uvB = VertexUv(mesh.vertices[ib], alphaUvIndex);
            const Vec2 uvC = VertexUv(mesh.vertices[ic], alphaUvIndex);
            traced.uvB = uvB;
            traced.uvC = uvC;
            traced.uvEdge1 = {uvB.x - traced.uvA.x, uvB.y - traced.uvA.y};
            traced.uvEdge2 = {uvC.x - traced.uvA.x, uvC.y - traced.uvA.y};
            if (LengthSquared(Cross(traced.edge1, traced.edge2)) < 1.0e-16f) {
                continue;
            }
            traced.bounds.Include(traced.a);
            traced.bounds.Include(b);
            traced.bounds.Include(c);
            traced.centroid = (traced.a + b + c) / 3.0f;
            traced.instanceIndex = static_cast<std::uint32_t>(instanceIndex);
            traced.sourceTriangleIndex = static_cast<std::uint32_t>(triangle);
            traced.nativeShadowGroupCenter =
                    nativeShadowGroups[instanceIndex].center;
            traced.nativeShadowGroupOrdinal =
                    nativeShadowGroups[instanceIndex].groupOrdinal;
            traced.nativeShadowMemberOrdinal =
                    nativeShadowGroups[instanceIndex].memberOrdinal;
            traced.nativeShadowAlphaSortKey =
                    (material.shaderRequirementFlags & 0x80u) != 0u;
            // Directional Shadow_RenderCaster delays flagged casters by two
            // world units along its parallel DOV. PackLightMap's local spot
            // path does not apply this group offset.
            traced.shadowDepthOffset =
                    (material.shaderFlags & 0x10000u) != 0u ? 2.0f : 0.0f;
            traced.alphaAnisotropic = alphaBitmap != nullptr &&
                    NativeWorldUsesAnisotropicSampler(
                            alphaBitmap->archivedSamplerFlags,
                            alphaBitmap->archivedFlags50);
            if (alphaBitmap != nullptr) {
                traced.alphaAddress = NativeWorldSamplerAddress(
                        alphaBitmap->archivedSamplerFlags,
                        alphaBitmap->archivedFlags4c);
                traced.alphaMipLodBias = NativeWorldSamplerLodBias(
                        alphaBitmap->archivedSamplerFlags,
                        alphaBitmap->archivedMipMapLodBias,
                        alphaBitmap->archivedBitmapMipMapLodBias);
            }
            traced.doubleSided = doubleSided;
            traced.rootVpackerCell =
                    nativeVpackerCellLevels[instanceIndex] == 1u;
            traced.vpackerCaster = instanceVpackerCaster;
            traced.staticVisionCaster =
                    diagnosticAllGeometry ||
                    (runtimeShadowInstance && instance.staticVisionCorpus);
            traced.alphaTexture = alphaTexture;
            // HLSL clip() discards only negative values, so alpha == 0.2
            // survives. With the decoded 8-bit texture this is >= 51/255.
            traced.alphaCompare = alphaTexture == nullptr
                    ? 6u
                    : forcedAlpha01
                            ? 5u
                            : static_cast<std::uint32_t>(
                                      authoredAlpha.compare);
            traced.alphaReference = forcedAlpha01
                    ? 51u
                    : static_cast<std::uint8_t>(std::lround(
                              authoredAlpha.reference * 255.0f));
            traced.alphaUvIndex = alphaUvIndex;
            out.bounds.Include(traced.bounds);
            if (meshCasters) {
                // The positions the GPU draws: corner plus edge, in mesh
                // space for local transforms.
                const Vec3 drawA = traced.hasNativeLocalTransform ? traced.nativeLocalA : traced.a;
                const Vec3 drawB = traced.hasNativeLocalTransform
                        ? traced.nativeLocalA + traced.nativeLocalEdge1 : traced.a + traced.edge1;
                const Vec3 drawC = traced.hasNativeLocalTransform
                        ? traced.nativeLocalA + traced.nativeLocalEdge2 : traced.a + traced.edge2;
                if (!instanceProxy) {
                    instanceProxy = traced;
                    instanceProxy->bounds = Aabb{};
                }
                instanceProxy->bounds.Include(traced.bounds);
                instanceProxy->drawBounds.Include(drawA);
                instanceProxy->drawBounds.Include(drawB);
                instanceProxy->drawBounds.Include(drawC);
                ++instanceProxy->meshTriangles;
                ++out.meshTriangles;
                continue;
            }
            out.sourceTriangles.push_back(static_cast<std::uint32_t>(triangle));
            out.triangles.push_back(traced);
        }
        if (instanceProxy) out.triangles.push_back(*instanceProxy);
    };
    {
        std::uint32_t casterThreads = options.threadCount != 0u
                ? options.threadCount : std::max(1u, std::thread::hardware_concurrency());
        casterThreads = std::clamp<std::uint32_t>(casterThreads, 1u, 64u);
        std::atomic<std::size_t> nextJob{0u};
        const auto work = [&]() {
            for (std::size_t index = nextJob.fetch_add(1u); index < casterJobs.size();
                 index = nextJob.fetch_add(1u)) {
                buildCasters(casterJobs[index], casterOutputs[index]);
            }
        };
        if (casterThreads > 1u && casterJobs.size() > 1u) {
            ParallelExecutor casterExecutor(casterThreads);
            casterExecutor.Run(work);
        } else {
            work();
        }
    }
    for (std::size_t index = 0u; index < casterJobs.size(); ++index) {
        CasterOutput &out = casterOutputs[index];
        if (out.triangles.empty()) continue;
        casterBounds.Include(out.bounds);
        nativeCasterBounds.Include(out.bounds);
        meshCasterTriangles += out.meshTriangles;
        auto &ids = sourceTriangleIds[casterJobs[index].instanceIndex];
        for (std::size_t local = 0u; local < out.sourceTriangles.size(); ++local) {
            ids[out.sourceTriangles[local]] = static_cast<std::uint32_t>(traceTriangles.size() + local);
        }
        traceTriangles.insert(traceTriangles.end(), std::make_move_iterator(out.triangles.begin()),
                              std::make_move_iterator(out.triangles.end()));
        out = CasterOutput{};
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::size_t rootVpackerTriangles = 0u;
        std::size_t rootVpackerCasterTriangles = 0u;
        std::size_t ordinaryVpackerCasterTriangles = 0u;
        for (const TraceTriangle &triangle : traceTriangles) {
            if (triangle.rootVpackerCell) {
                ++rootVpackerTriangles;
                if (triangle.vpackerCaster) ++rootVpackerCasterTriangles;
            } else if (triangle.vpackerCaster) {
                ++ordinaryVpackerCasterTriangles;
            }
        }
        std::fprintf(stderr,
                     "standalone lightmap vpacker triangles root=%zu "
                     "rootCaster=%zu ordinaryCaster=%zu\n",
                     rootVpackerTriangles, rootVpackerCasterTriangles,
                     ordinaryVpackerCasterTriangles);
    }
    output.statistics.occluderTriangles = meshCasters ? meshCasterTriangles : traceTriangles.size();
    if (traceTriangles.empty()) {
        SetDiagnostic(diagnostic, "standalone light-map has no static occluders");
        return false;
    }

    std::uint64_t receiverTriangles = 0u;
    std::uint64_t receiverStaticRejected = 0u;
    std::uint64_t receiverInvalidRejected = 0u;
    std::uint64_t receiverUnmappedRejected = 0u;
    std::uint64_t receiverNoPreLightRejected = 0u;
    std::uint64_t receiverUvRejected = 0u;
    std::uint64_t receiverInstances = 0u;
    std::unordered_set<std::uint32_t> nativeReceiverInstances;
    std::unordered_set<std::uint32_t> nativeReceiverMipSelectors;
    for (const auto &object : scene.vpackerObjects) {
        if (object.mipRecord &&
            object.mipSelectorIndex != InvalidIndex) {
            nativeReceiverMipSelectors.insert(object.mipSelectorIndex);
        }
        if (object.contributesToShadowBounds &&
            object.sourceInstanceIndex < scene.instances.size()) {
            nativeReceiverInstances.insert(object.sourceInstanceIndex);
        }
    }
    for (std::uint32_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        if (std::any_of(
                    instance.mipBindings.begin(), instance.mipBindings.end(),
                    [&](const auto &binding) {
                        return binding.level == 0u &&
                                nativeReceiverMipSelectors.find(
                                        binding.selectorIndex) !=
                                        nativeReceiverMipSelectors.end();
                    })) {
            nativeReceiverInstances.insert(instanceIndex);
        }
    }
    Vec3 receiverBasisLengthMin{
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()};
    Vec3 receiverBasisLengthMax{0.0f, 0.0f, 0.0f};
    // ComputeVisualUvToRaster uses CorpusToLightGenP for ordinary trees, but
    // uses the identity atlas transform for synthetic TreePacked objects.
    // Their vertex stream has already been rewritten into atlas coordinates,
    // so preserve that separate native vertex-shader stage only for members
    // that VPacker actually merged. A lone packable object remains ordinary.
    stage("casters");
    const auto receiverRasterStart = std::chrono::steady_clock::now();
    const auto packedPreLightInstances =
            NativeVpackerPackedInstances(nativeVpackerCullScene);
    const float atlas = static_cast<float>(options.atlasSize);
    std::optional<std::size_t> traceOnlyInstance;
    std::optional<std::array<std::uint32_t, 2u>> traceAtlasTexel;
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ONLY") != nullptr) {
        if (const char *traceInstance =
                    std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_INSTANCE")) {
            char *end = nullptr;
            const unsigned long parsed = std::strtoul(traceInstance, &end, 10);
            if (end != traceInstance && *end == '\0' &&
                parsed < scene.instances.size()) {
                traceOnlyInstance = static_cast<std::size_t>(parsed);
            }
        }
        const char *traceAtlasX =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ATLAS_X");
        const char *traceAtlasY =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ATLAS_Y");
        if (traceAtlasX != nullptr && traceAtlasY != nullptr) {
            char *endX = nullptr;
            char *endY = nullptr;
            const unsigned long parsedX =
                    std::strtoul(traceAtlasX, &endX, 10);
            const unsigned long parsedY =
                    std::strtoul(traceAtlasY, &endY, 10);
            if (endX != traceAtlasX && *endX == '\0' &&
                endY != traceAtlasY && *endY == '\0' &&
                parsedX < options.atlasSize && parsedY < options.atlasSize) {
                traceAtlasTexel = std::array<std::uint32_t, 2u>{
                        static_cast<std::uint32_t>(parsedX),
                        static_cast<std::uint32_t>(parsedY)};
            }
        }
    }
    // Receivers rasterize per instance on worker threads in two passes: the
    // first finds the last triangle (in scene order) covering each texel,
    // the one a serial raster leaves in the record; the second writes it
    // and collects the overwritten fragments for the RGB overlap lists.
    // Tracing diagnostics keep the serial order.
    enum class RasterPhase { Serial, Winners, Records, Select };
    struct RasterCounters {
        std::uint64_t triangles = 0u, staticRejected = 0u, invalidRejected = 0u;
        std::uint64_t unmappedRejected = 0u, noPreLightRejected = 0u, uvRejected = 0u;
        std::uint64_t instances = 0u;
        Vec3 basisMin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                      std::numeric_limits<float>::max()};
        Vec3 basisMax{0.0f, 0.0f, 0.0f};
    };
    struct OverlapFragment {
        std::uint32_t texel = 0u;
        std::uint32_t ordinal = 0u;
        TexelRecord record;
    };
    std::vector<std::uint32_t> triangleOrdinals(scene.instances.size(), 0u);
    {
        std::uint64_t ordinal = 0u;
        for (std::size_t instanceIndex = 0u; instanceIndex < scene.instances.size(); ++instanceIndex) {
            triangleOrdinals[instanceIndex] = static_cast<std::uint32_t>(ordinal);
            const auto meshIndex = scene.instances[instanceIndex].meshIndex;
            if (meshIndex < scene.meshes.size()) ordinal += scene.meshes[meshIndex].indices.size() / 3u;
        }
        if (ordinal >= InvalidIndex) {
            SetDiagnostic(diagnostic, "standalone light-map has too many receiver triangles");
            return false;
        }
    }
    std::unique_ptr<std::atomic<std::uint32_t>[]> rasterWinners;
    const auto rasterInstance = [&](std::size_t instanceIndex, RasterPhase phase,
                                    RasterCounters &counters,
                                    std::vector<OverlapFragment> &overlaps) {
        if (traceOnlyInstance && instanceIndex != *traceOnlyInstance) return;
        const auto &instance = scene.instances[instanceIndex];
        if (!StaticWorldInstance(instance)) {
            ++counters.staticRejected;
            return;
        }
        if (!nativeReceiverInstances.empty() &&
            nativeReceiverInstances.find(
                    static_cast<std::uint32_t>(instanceIndex)) ==
            nativeReceiverInstances.end()) {
            ++counters.staticRejected;
            return;
        }
        if (instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size()) {
            ++counters.invalidRejected;
            return;
        }
        const std::array<float, 4u> mapping =
                output.instanceMappings[instanceIndex];
        if (mapping[0] == 0.0f || mapping[1] == 0.0f) {
            ++counters.unmappedRejected;
            return;
        }
        const auto uvIndex = PreLightUvIndex(
                scene.materials[instance.materialIndex]);
        if (!uvIndex) {
            ++counters.noPreLightRejected;
            return;
        }
        if (*uvIndex > 2u) {
            ++counters.uvRejected;
            return;
        }
        const Vec3 basisLengths{
                Length(ToVec3(instance.worldTransform.basisX)),
                Length(ToVec3(instance.worldTransform.basisY)),
                Length(ToVec3(instance.worldTransform.basisZ))};
        counters.basisMin.x =
                std::min(counters.basisMin.x, basisLengths.x);
        counters.basisMin.y =
                std::min(counters.basisMin.y, basisLengths.y);
        counters.basisMin.z =
                std::min(counters.basisMin.z, basisLengths.z);
        counters.basisMax.x =
                std::max(counters.basisMax.x, basisLengths.x);
        counters.basisMax.y =
                std::max(counters.basisMax.y, basisLengths.y);
        counters.basisMax.z =
                std::max(counters.basisMax.z, basisLengths.z);
        ++counters.instances;
        if (phase == RasterPhase::Select) {
            // The GPU rasterizes this instance's triangles.
            counters.triangles += scene.meshes[instance.meshIndex].indices.size() / 3u;
            return;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        const std::size_t triangleCount = mesh.indices.size() / 3u;
        // CheckGeometryCompresion chooses DEC3N when the device supports it.
        // The classic static keeper sets this declaration bit; separate
        // vertex streams keep their authored float normal representation.
        const auto normalCompression = mesh.nativeUnitVectorCompressionEligible ? 2u : 0u;
        std::size_t directRectanglePair =
                std::numeric_limits<std::size_t>::max();
        NativeLlvmPipeVec3Planes directRectanglePositionPlanes{};
        NativeLlvmPipeVec3Planes directRectangleNormalPlanes{};
        for (std::size_t triangle = 0u; triangle < triangleCount; ++triangle) {
            const std::uint32_t indices[3u]{
                mesh.indices[triangle * 3u + 0u],
                mesh.indices[triangle * 3u + 1u],
                mesh.indices[triangle * 3u + 2u]};
            if (indices[0] >= mesh.vertices.size() ||
                indices[1] >= mesh.vertices.size() ||
                indices[2] >= mesh.vertices.size()) {
                continue;
            }
            std::array<Vec2, 3u> uv{};
            std::array<Vec3, 3u> position{};
            std::array<Vec3, 3u> normal{};
            const bool preconvertPacked =
                    packedPreLightInstances.find(instanceIndex) !=
                    packedPreLightInstances.end();
            for (unsigned vertex = 0u; vertex < 3u; ++vertex) {
                const auto &source = mesh.vertices[indices[vertex]];
                const Vec2 sourceUv = VertexUv(source, *uvIndex);
                uv[vertex] = NativeLightMapRasterPosition(
                        sourceUv, mapping, atlas, preconvertPacked);
                position[vertex] = NativeRasterShaderTransform(
                        instance.worldTransform, ToVec3(source.position), true);
                normal[vertex] = NativeRasterShaderTransform(
                        instance.worldTransform,
                        NativeRasterVertexNormal(ToVec3(source.normal), normalCompression),
                        false);
            }
            const float denominator =
                    (uv[1].y - uv[2].y) * (uv[0].x - uv[2].x) +
                    (uv[2].x - uv[1].x) * (uv[0].y - uv[2].y);
            if (std::fabs(denominator) < 1.0e-12f) continue;
            const std::array<Vec3, 3u> positionValues{
                    {position[0], position[1], position[2]}};
            const std::array<Vec3, 3u> normalValues{
                    {normal[0], normal[1], normal[2]}};
            if ((triangle & 1u) == 0u) {
                directRectanglePair =
                        std::numeric_limits<std::size_t>::max();
                if ((triangleCount & 1u) == 0u &&
                    triangle + 1u < triangleCount) {
                    std::array<Vec2, 6u> pairUv{};
                    std::array<Vec3, 6u> pairPosition{};
                    std::array<Vec3, 6u> pairNormal{};
                    for (std::size_t vertex = 0u; vertex < 3u; ++vertex) {
                        pairUv[vertex] = uv[vertex];
                        pairPosition[vertex] = position[vertex];
                        pairNormal[vertex] = normal[vertex];
                    }
                    bool validPair = true;
                    for (std::size_t vertex = 0u; vertex < 3u; ++vertex) {
                        const std::uint32_t nextIndex = mesh.indices[
                                (triangle + 1u) * 3u + vertex];
                        if (nextIndex >= mesh.vertices.size()) {
                            validPair = false;
                            break;
                        }
                        const auto &source = mesh.vertices[nextIndex];
                        pairUv[vertex + 3u] = NativeLightMapRasterPosition(
                                VertexUv(source, *uvIndex), mapping, atlas,
                                preconvertPacked);
                        pairPosition[vertex + 3u] =
                                NativeRasterShaderTransform(
                                        instance.worldTransform,
                                        ToVec3(source.position), true);
                        pairNormal[vertex + 3u] =
                                NativeRasterShaderTransform(
                                        instance.worldTransform,
                                        NativeRasterVertexNormal(
                                                ToVec3(source.normal), normalCompression),
                                        false);
                    }
                    if (validPair &&
                        NativeLlvmPipeRectangleAffineVec3Planes(
                                pairUv, pairPosition, pairNormal,
                                &directRectanglePositionPlanes,
                                &directRectangleNormalPlanes)) {
                        directRectanglePair = triangle / 2u;
                    }
                }
            }
            NativeLlvmPipeVec3Planes positionPlanes{};
            NativeLlvmPipeVec3Planes normalPlanes{};
            const bool hasNativePositionPlanes =
                    NativeLlvmPipeAffineVec3Planes(
                            uv, positionValues, &positionPlanes);
            const bool hasNativeNormalPlanes =
                    NativeLlvmPipeAffineVec3Planes(
                            uv, normalValues, &normalPlanes);
            const int minimumX = std::max(0, static_cast<int>(std::floor(
                    std::min({uv[0].x, uv[1].x, uv[2].x}) - 0.5f)));
            const int maximumX = std::min(
                    static_cast<int>(options.atlasSize) - 1,
                    static_cast<int>(std::ceil(
                            std::max({uv[0].x, uv[1].x, uv[2].x}) - 0.5f)));
            const int minimumY = std::max(0, static_cast<int>(std::floor(
                    std::min({uv[0].y, uv[1].y, uv[2].y}) - 0.5f)));
            const int maximumY = std::min(
                    static_cast<int>(options.atlasSize) - 1,
                    static_cast<int>(std::ceil(
                            std::max({uv[0].y, uv[1].y, uv[2].y}) - 0.5f)));
            if (minimumX > maximumX || minimumY > maximumY) continue;
            if (traceAtlasTexel && std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_RECEIVER_VERTICES") != nullptr &&
                (*traceAtlasTexel)[0] >= static_cast<std::uint32_t>(minimumX) &&
                (*traceAtlasTexel)[0] <= static_cast<std::uint32_t>(maximumX) &&
                (*traceAtlasTexel)[1] >= static_cast<std::uint32_t>(minimumY) &&
                (*traceAtlasTexel)[1] <= static_cast<std::uint32_t>(maximumY)) {
                std::fprintf(stderr, "standalone receiver vertices instance=%zu triangle=%zu packed=%u compression=%u mapping=%a,%a,%a,%a\n",
                             instanceIndex, triangle, preconvertPacked, normalCompression,
                             mapping[0], mapping[1], mapping[2], mapping[3]);
                for (std::size_t v = 0; v < 3; ++v) {
                    const auto sourceUv = VertexUv(mesh.vertices[indices[v]], *uvIndex);
                    std::fprintf(stderr, "standalone receiver vertex id=%u uv=%a,%a raster=%a,%a world=%a,%a,%a normal=%a,%a,%a\n",
                                 indices[v], sourceUv.x, sourceUv.y, uv[v].x, uv[v].y,
                                 position[v].x, position[v].y, position[v].z,
                                 normal[v].x, normal[v].y, normal[v].z);
                }
            }
            int rasterMinimumX = minimumX;
            int rasterMaximumX = maximumX;
            int rasterMinimumY = minimumY;
            int rasterMaximumY = maximumY;
            if (traceOnlyInstance &&
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_INSTANCE_BAKE") ==
                        nullptr) {
                const int targetX = std::clamp(
                        static_cast<int>(std::floor(
                                (mapping[2] + 0.5f * mapping[0]) * atlas)),
                        0, static_cast<int>(options.atlasSize) - 1);
                const int targetY = std::clamp(
                        static_cast<int>(std::floor(
                                (mapping[3] + 0.5f * mapping[1]) * atlas)),
                        0, static_cast<int>(options.atlasSize) - 1);
                if (targetX < minimumX || targetX > maximumX ||
                    targetY < minimumY || targetY > maximumY) {
                    continue;
                }
                rasterMinimumX = rasterMaximumX = targetX;
                rasterMinimumY = rasterMaximumY = targetY;
            }
            ++counters.triangles;
            std::uint32_t sourceTriangle = InvalidIndex;
            if (triangle < sourceTriangleIds[instanceIndex].size()) {
                sourceTriangle = sourceTriangleIds[instanceIndex][triangle];
            }
            const Vec3 faceNormal = Normalize(Cross(
                    position[1] - position[0], position[2] - position[0]));
            if (std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_NATIVE_FIRST_DRAW") !=
                    nullptr) {
                const auto nearPoint = [](const Vec3 &point, float x, float y,
                                          float z) {
                    return std::fabs(point.x - x) < 1.0e-4f &&
                            std::fabs(point.y - y) < 1.0e-4f &&
                            std::fabs(point.z - z) < 1.0e-4f;
                };
                bool hasA = false;
                bool hasB = false;
                bool hasC = false;
                for (const Vec3 &point : position) {
                    hasA = hasA || nearPoint(point, 32.0f, 9.0f, 0.0f);
                    hasB = hasB || nearPoint(point, 0.0f, 9.0f, 0.0f);
                    hasC = hasC || nearPoint(point, 0.0f, 9.0f, 32.0f);
                }
                if (hasA && hasB && hasC) {
                    std::fprintf(
                            stderr,
                            "standalone native first draw match instance=%zu "
                            "mesh=%u triangle=%zu mapping=%g,%g,%g,%g "
                            "uv=%g,%g:%g,%g:%g,%g raster=%g,%g:%g,%g:%g,%g\n",
                            instanceIndex, instance.meshIndex, triangle,
                            mapping[0], mapping[1], mapping[2], mapping[3],
                            VertexUv(mesh.vertices[indices[0]], *uvIndex).x,
                            VertexUv(mesh.vertices[indices[0]], *uvIndex).y,
                            VertexUv(mesh.vertices[indices[1]], *uvIndex).x,
                            VertexUv(mesh.vertices[indices[1]], *uvIndex).y,
                            VertexUv(mesh.vertices[indices[2]], *uvIndex).x,
                            VertexUv(mesh.vertices[indices[2]], *uvIndex).y,
                            uv[0].x, uv[0].y, uv[1].x, uv[1].y, uv[2].x,
                            uv[2].y);
                }
            }
            for (int y = rasterMinimumY; y <= rasterMaximumY; ++y) {
                const float py = static_cast<float>(y) + 0.5f;
                for (int x = rasterMinimumX; x <= rasterMaximumX; ++x) {
                    const bool rasterCovered =
                            NativeRasterCoversTexel(uv, x, y);
                    if (!rasterCovered)
                        continue;
                    const std::uint32_t ordinal =
                            triangleOrdinals[instanceIndex] +
                            static_cast<std::uint32_t>(triangle) + 1u;
                    if (phase == RasterPhase::Winners) {
                        auto &winner = rasterWinners[
                                static_cast<std::size_t>(y) * options.atlasSize +
                                static_cast<std::size_t>(x)];
                        std::uint32_t current =
                                winner.load(std::memory_order_relaxed);
                        while (current < ordinal &&
                               !winner.compare_exchange_weak(
                                       current, ordinal,
                                       std::memory_order_relaxed)) {
                        }
                        continue;
                    }
                    const float px = static_cast<float>(x) + 0.5f;
                    const float w0 = ((uv[1].y - uv[2].y) * (px - uv[2].x) +
                                      (uv[2].x - uv[1].x) * (py - uv[2].y)) /
                                     denominator;
                    const float w1 = ((uv[2].y - uv[0].y) * (px - uv[2].x) +
                                      (uv[0].x - uv[2].x) * (py - uv[2].y)) /
                                     denominator;
                    const float w2 = 1.0f - w0 - w1;
                    const std::size_t texelIndex =
                            static_cast<std::size_t>(y) * options.atlasSize +
                            static_cast<std::size_t>(x);
                    TexelRecord nextRecord;
                    if (hasNativePositionPlanes) {
                        nextRecord.position = NativeLlvmPipeEvaluateVec3Planes(
                                positionPlanes, x, y);
                    } else {
                        nextRecord.position = position[0] * w0 +
                                position[1] * w1 + position[2] * w2;
                    }
                    Vec3 interpolatedNormal;
                    if (hasNativeNormalPlanes) {
                        interpolatedNormal = NativeLlvmPipeEvaluateVec3Planes(
                                normalPlanes, x, y);
                    } else {
                        interpolatedNormal = normal[0] * w0 +
                                normal[1] * w1 + normal[2] * w2;
                    }
                    // RasterLmPosNrm.VHlsl writes the transformed vertex normal
                    // straight to TEXCOORD1, and the accumulation pixel shaders
                    // pass that interpolant directly to DoLightDir. There is no
                    // per-fragment normalize, so preserve its sub-unit length
                    // on smooth triangles just as the D3D9 rasterizer does.
                    nextRecord.normal =
                            LengthSquared(interpolatedNormal) > 1.0e-12f
                                    ? interpolatedNormal
                                    : faceNormal;
                    nextRecord.directPosition = nextRecord.position;
                    nextRecord.directNormal = nextRecord.normal;
                    if (directRectanglePair == triangle / 2u) {
                        nextRecord.directPosition =
                                NativeLlvmPipeEvaluateVec3Planes(
                                        directRectanglePositionPlanes, x, y);
                        const Vec3 directNormal =
                                NativeLlvmPipeEvaluateVec3Planes(
                                        directRectangleNormalPlanes, x, y);
                        nextRecord.directNormal =
                                LengthSquared(directNormal) > 1.0e-12f
                                ? directNormal
                                : faceNormal;
                    }
                    nextRecord.sourceTriangle = sourceTriangle;
                    nextRecord.chart =
                            static_cast<std::uint32_t>(instanceIndex);
                    if (phase == RasterPhase::Records) {
                        if (rasterWinners[texelIndex].load(
                                    std::memory_order_relaxed) == ordinal) {
                            records[texelIndex] = nextRecord;
                        } else if (!overlappingRgbReceiverHeads.empty()) {
                            overlaps.push_back(
                                    {static_cast<std::uint32_t>(texelIndex),
                                     ordinal, nextRecord});
                        }
                        continue;
                    }
                    TexelRecord &record = records[texelIndex];
                    if (!overlappingRgbReceiverHeads.empty() &&
                        record.chart != InvalidIndex) {
                        const auto overlapIndex = static_cast<std::uint32_t>(
                                overlappingRgbReceivers.size());
                        overlappingRgbReceivers.push_back(
                                {record,
                                 overlappingRgbReceiverHeads[texelIndex]});
                        overlappingRgbReceiverHeads[texelIndex] = overlapIndex;
                    }
                    record = nextRecord;
                }
            }
        }
    };
    RasterCounters rasterCounters;
    const bool serialRaster = traceOnlyInstance.has_value() || traceAtlasTexel.has_value() ||
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_NATIVE_FIRST_DRAW") != nullptr;
    // A GPU bake rasterizes receivers on the GPU; the CPU only selects
    // instances (RGB maps read the receivers back for their local lights).
    const bool gpuReceivers = options.passes != nullptr && options.passes->RastersReceivers() &&
            !serialRaster && !LightMapTraceRequested() &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_CPU_RECEIVERS") == nullptr;
    const bool receiverCheck = gpuReceivers && std::getenv("FOREVERVIEWER_LIGHTMAP_RECEIVER_CHECK") != nullptr;
    if (!gpuReceivers || receiverCheck) records.resize(texelCount);
    std::vector<std::uint8_t> gpuCoverage;
    if (gpuReceivers) {
        std::vector<OverlapFragment> unused;
        std::vector<LightMapBakePasses::ReceiverInstance> receiverInstanceList;
        std::map<std::pair<const void *, std::uint32_t>, std::vector<std::array<float, 3u>>> rasterNormals;
        for (std::size_t instanceIndex = 0u; instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto before = rasterCounters.instances;
            rasterInstance(instanceIndex, RasterPhase::Select, rasterCounters, unused);
            if (rasterCounters.instances == before) continue;
            const auto &instance = scene.instances[instanceIndex];
            const auto &mesh = scene.meshes[instance.meshIndex];
            const auto compression = mesh.nativeUnitVectorCompressionEligible ? 2u : 0u;
            auto &normals = rasterNormals[{&mesh, compression}];
            if (normals.size() != mesh.vertices.size()) {
                normals.resize(mesh.vertices.size());
                for (std::size_t vertex = 0u; vertex < mesh.vertices.size(); ++vertex) {
                    const Vec3 normal = NativeRasterVertexNormal(ToVec3(mesh.vertices[vertex].normal), compression);
                    normals[vertex] = {normal.x, normal.y, normal.z};
                }
            }
            LightMapBakePasses::ReceiverInstance receiver;
            receiver.mesh = &mesh;
            receiver.rasterNormals = &normals;
            const auto &t = instance.worldTransform;
            receiver.transform = {t.basisX.x, t.basisX.y, t.basisX.z, t.basisY.x, t.basisY.y, t.basisY.z,
                                  t.basisZ.x, t.basisZ.y, t.basisZ.z, t.translation.x, t.translation.y,
                                  t.translation.z};
            receiver.mapping = output.instanceMappings[instanceIndex];
            receiver.uvIndex = *PreLightUvIndex(scene.materials[instance.materialIndex]);
            receiver.ordinalBase = triangleOrdinals[instanceIndex];
            receiver.chart = static_cast<std::uint32_t>(instanceIndex);
            receiver.packed = packedPreLightInstances.find(instanceIndex) != packedPreLightInstances.end();
            receiver.ambientEligible = NativeRgbAmbientMaterial(scene.materials[instance.materialIndex]);
            receiverInstanceList.push_back(receiver);
        }
        if (!options.passes->RasterReceivers(receiverInstanceList, !options.ambientDirectionalAsRedGreen,
                                             &gpuCoverage, diagnostic)) return false;
        if (!options.ambientDirectionalAsRedGreen && !receiverCheck &&
            !ReadGpuReceiverRecords(*options.passes, texelCount, &records, &overlappingRgbReceivers,
                                    &overlappingRgbReceiverHeads, diagnostic)) return false;
    } else if (serialRaster) {
        std::vector<OverlapFragment> unused;
        for (std::size_t instanceIndex = 0u; instanceIndex < scene.instances.size(); ++instanceIndex) {
            rasterInstance(instanceIndex, RasterPhase::Serial, rasterCounters, unused);
        }
    }
    // The CPU raster (both passes on the worker threads); a GPU bake runs it
    // only to check its receivers against it.
    const auto cpuRaster = [&]() {
        rasterWinners = std::make_unique<std::atomic<std::uint32_t>[]>(texelCount);
        for (std::size_t texel = 0u; texel < texelCount; ++texel) {
            rasterWinners[texel].store(0u, std::memory_order_relaxed);
        }
        std::uint32_t rasterThreads = options.threadCount != 0u
                ? options.threadCount : std::max(1u, std::thread::hardware_concurrency());
        rasterThreads = std::clamp(rasterThreads, 1u, 64u);
        ParallelExecutor rasterExecutor(rasterThreads);
        std::mutex rasterMutex;
        std::vector<OverlapFragment> overlapFragments;
        for (const RasterPhase phase : {RasterPhase::Winners, RasterPhase::Records}) {
            std::atomic<std::size_t> nextInstance{0u};
            rasterExecutor.Run([&]() {
                RasterCounters counters;
                std::vector<OverlapFragment> overlaps;
                for (std::size_t instanceIndex = nextInstance.fetch_add(1u);
                     instanceIndex < scene.instances.size();
                     instanceIndex = nextInstance.fetch_add(1u)) {
                    rasterInstance(instanceIndex, phase, counters, overlaps);
                }
                const std::lock_guard<std::mutex> lock(rasterMutex);
                if (phase == RasterPhase::Winners) {
                    rasterCounters.triangles += counters.triangles;
                    rasterCounters.staticRejected += counters.staticRejected;
                    rasterCounters.invalidRejected += counters.invalidRejected;
                    rasterCounters.unmappedRejected += counters.unmappedRejected;
                    rasterCounters.noPreLightRejected += counters.noPreLightRejected;
                    rasterCounters.uvRejected += counters.uvRejected;
                    rasterCounters.instances += counters.instances;
                    rasterCounters.basisMin = Minimum(rasterCounters.basisMin, counters.basisMin);
                    rasterCounters.basisMax = Maximum(rasterCounters.basisMax, counters.basisMax);
                }
                overlapFragments.insert(overlapFragments.end(),
                                        std::make_move_iterator(overlaps.begin()),
                                        std::make_move_iterator(overlaps.end()));
            });
        }
        std::sort(overlapFragments.begin(), overlapFragments.end(),
                  [](const OverlapFragment &left, const OverlapFragment &right) {
                      return left.texel != right.texel ? left.texel < right.texel
                                                       : left.ordinal < right.ordinal;
                  });
        for (const OverlapFragment &fragment : overlapFragments) {
            const auto overlapIndex = static_cast<std::uint32_t>(overlappingRgbReceivers.size());
            overlappingRgbReceivers.push_back(
                    {fragment.record, overlappingRgbReceiverHeads[fragment.texel]});
            overlappingRgbReceiverHeads[fragment.texel] = overlapIndex;
        }
    };
    if (!gpuReceivers && !serialRaster) cpuRaster();
    if (receiverCheck) {
        const RasterCounters gpuCounters = rasterCounters;
        rasterCounters = RasterCounters{};
        cpuRaster();
        rasterCounters = gpuCounters;
        if (!CheckGpuReceivers(*options.passes, records, overlappingRgbReceivers, overlappingRgbReceiverHeads,
                               options.atlasSize, diagnostic)) return false;
    }
    receiverTriangles = rasterCounters.triangles;
    receiverStaticRejected = rasterCounters.staticRejected;
    receiverInvalidRejected = rasterCounters.invalidRejected;
    receiverUnmappedRejected = rasterCounters.unmappedRejected;
    receiverNoPreLightRejected = rasterCounters.noPreLightRejected;
    receiverUvRejected = rasterCounters.uvRejected;
    receiverInstances = rasterCounters.instances;
    receiverBasisLengthMin = rasterCounters.basisMin;
    receiverBasisLengthMax = rasterCounters.basisMax;
    const auto receiverRasterEnd = std::chrono::steady_clock::now();
    output.statistics.receiverTriangles = receiverTriangles;
    output.statistics.rasterSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                          rasterStart)
                    .count();
    if (bakeCancelled()) {
        SetDiagnostic(diagnostic, "cancelled");
        return false;
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(
                stderr,
                "standalone lightmap selection instances=%zu "
                "receivers=%llu rejectStatic=%llu rejectInvalid=%llu "
                "rejectUnmapped=%llu rejectNoPreLight=%llu rejectUv=%llu "
                "shadowBoundsInstances=%llu "
                "shadowBounds=%g,%g,%g:%g,%g,%g "
                "casterBounds=%g,%g,%g:%g,%g,%g "
                "receiverBasisLen=%g,%g,%g:%g,%g,%g "
                "occluderTriangles=%llu "
                "occluderRejectStatic=%llu occluderRejectMaterial=%llu\n",
                scene.instances.size(),
                static_cast<unsigned long long>(receiverInstances),
                static_cast<unsigned long long>(receiverStaticRejected),
                static_cast<unsigned long long>(receiverInvalidRejected),
                static_cast<unsigned long long>(receiverUnmappedRejected),
                static_cast<unsigned long long>(receiverNoPreLightRejected),
                static_cast<unsigned long long>(receiverUvRejected),
                static_cast<unsigned long long>(shadowBoundsInstances),
                shadowVolumeBounds.minimum.x, shadowVolumeBounds.minimum.y,
                shadowVolumeBounds.minimum.z, shadowVolumeBounds.maximum.x,
                shadowVolumeBounds.maximum.y, shadowVolumeBounds.maximum.z,
                casterBounds.minimum.x, casterBounds.minimum.y,
                casterBounds.minimum.z, casterBounds.maximum.x,
                casterBounds.maximum.y, casterBounds.maximum.z,
                receiverBasisLengthMin.x, receiverBasisLengthMin.y,
                receiverBasisLengthMin.z, receiverBasisLengthMax.x,
                receiverBasisLengthMax.y, receiverBasisLengthMax.z,
                static_cast<unsigned long long>(
                        output.statistics.occluderTriangles),
                static_cast<unsigned long long>(occluderStaticRejected),
                static_cast<unsigned long long>(occluderMaterialRejected));
        std::fprintf(
                stderr,
                "standalone lightmap ordinary vpacker runtime-lod "
                "bypasses=%llu "
                "diagnostic-static-grid-bypasses=%llu\n",
                static_cast<unsigned long long>(vpackerRuntimeLodBypasses),
                static_cast<unsigned long long>(diagnosticStaticGridBypasses));
    }

    std::vector<std::uint32_t> covered;
    covered.reserve(texelCount);
    for (std::uint32_t index = 0u;
         index < static_cast<std::uint32_t>(texelCount); ++index) {
        if (gpuReceivers ? gpuCoverage[index] != 0u : records[index].chart != InvalidIndex) {
            covered.push_back(index);
        }
    }
    output.statistics.coveredTexels = covered.size();
    if (covered.empty()) {
        SetDiagnostic(diagnostic, "standalone light-map rasterized no texels");
        return false;
    }
    if (traceAtlasTexel.has_value()) {
        const std::uint32_t x = (*traceAtlasTexel)[0];
        const std::uint32_t y = (*traceAtlasTexel)[1];
        const std::uint32_t texelIndex = y * options.atlasSize + x;
        const TexelRecord &record = records[texelIndex];
        if (record.chart != InvalidIndex &&
            record.chart < scene.instances.size()) {
            traceOnlyInstance = static_cast<std::size_t>(record.chart);
            std::fprintf(stderr,
                         "standalone lightmap atlas trace x=%u y=%u chart=%u "
                         "sourceTriangle=%u\n",
                         x, y, record.chart, record.sourceTriangle);
            if (!overlappingRgbReceiverHeads.empty()) {
                std::vector<const TexelRecord *> fragments;
                for (std::uint32_t overlap =
                             overlappingRgbReceiverHeads[texelIndex];
                     overlap != InvalidIndex;
                     overlap = overlappingRgbReceivers[overlap].next) {
                    fragments.push_back(
                            &overlappingRgbReceivers[overlap].record);
                }
                std::reverse(fragments.begin(), fragments.end());
                fragments.push_back(&record);
                for (std::size_t fragment = 0u;
                     fragment < fragments.size(); ++fragment) {
                    const TexelRecord &candidate = *fragments[fragment];
                    std::fprintf(
                            stderr,
                            "standalone lightmap atlas fragment index=%zu "
                            "chart=%u sourceTriangle=%u pos=%.9g,%.9g,%.9g "
                            "normal=%.9g,%.9g,%.9g hexpos=%a,%a,%a\n",
                            fragment, candidate.chart,
                            candidate.sourceTriangle,
                            candidate.position.x, candidate.position.y,
                            candidate.position.z, candidate.normal.x,
                            candidate.normal.y, candidate.normal.z,
                            static_cast<double>(candidate.position.x),
                            static_cast<double>(candidate.position.y),
                            static_cast<double>(candidate.position.z));
                }
            }
        } else {
            std::fprintf(stderr,
                         "standalone lightmap atlas trace x=%u y=%u uncovered\n",
                         x, y);
        }
    }

    output.rgbaPixels.assign(texelCount * 4u, 0u);
    output.coverageMask.assign(texelCount, 0u);
    for (const std::uint32_t index : covered) {
        output.coverageMask[index] = 255u;
    }
    for (const std::uint32_t index : covered) {
        output.rgbaPixels[static_cast<std::size_t>(index) * 4u + 3u] = 255u;
    }

    if (const char *receiverCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_RECEIVER_CAPTURE")) {
        std::vector<float> row(options.atlasSize);
        for (std::size_t component = 0u; component < 6u; ++component) {
            std::ofstream capture(std::string(receiverCapture) + "." +
                                          std::to_string(component) + ".f32",
                                  std::ios::binary | std::ios::trunc);
            for (std::size_t y = 0u; y < options.atlasSize; ++y) {
                for (std::size_t x = 0u; x < options.atlasSize; ++x) {
                    const std::size_t index = y * options.atlasSize + x;
                    const auto &record = records[index];
                    const Vec3 &value = component < 3u
                            ? record.position : record.normal;
                    row[x] = output.coverageMask[index] == 0u ? 0.0f
                            : component % 3u == 0u ? value.x
                            : component % 3u == 1u ? value.y : value.z;
                }
                capture.write(reinterpret_cast<const char *>(row.data()),
                              static_cast<std::streamsize>(row.size() * sizeof(float)));
            }
            if (!capture) {
                SetDiagnostic(diagnostic, "standalone receiver capture failed");
                return false;
            }
        }
        std::ofstream mask(std::string(receiverCapture) + ".mask",
                           std::ios::binary | std::ios::trunc);
        mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                   static_cast<std::streamsize>(output.coverageMask.size()));
        SetDiagnostic(diagnostic, mask ? "standalone receivers captured"
                                       : "standalone receiver mask capture failed");
        return false;
    }

    if (const char *ambientCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_RGB_AMBIENT_CAPTURE")) {
        std::vector<std::uint8_t> pixels(texelCount * 4u, 0u);
        for (const std::uint32_t index : covered) {
            const auto &record = records[index];
            if (record.chart >= scene.instances.size()) continue;
            const auto &instance = scene.instances[record.chart];
            if (instance.materialIndex >= scene.materials.size() ||
                !NativeRgbAmbientMaterial(scene.materials[instance.materialIndex])) continue;
            const auto value = SampleRgbAmbientCube(options.rgbAmbientCubeFaces, record.normal);
            const std::size_t pixel = static_cast<std::size_t>(index) * 4u;
            pixels[pixel] = ToByte(value.x);
            pixels[pixel + 1u] = ToByte(value.y);
            pixels[pixel + 2u] = ToByte(value.z);
            pixels[pixel + 3u] = 255u;
        }
        std::ofstream capture(ambientCapture, std::ios::binary);
        capture.write(reinterpret_cast<const char *>(pixels.data()),
                      static_cast<std::streamsize>(pixels.size()));
        SetDiagnostic(diagnostic, capture ? "standalone RGB ambient base captured"
                                          : "standalone RGB ambient capture failed");
        return false;
    }

    if (const char *ambientEligibilityCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_AMBIENT_ELIGIBILITY")) {
        std::vector<std::uint8_t> eligible(texelCount, 0u);
        for (const std::uint32_t index : covered) {
            const std::uint32_t instanceIndex = records[index].chart;
            if (instanceIndex >= scene.instances.size()) continue;
            const auto &instance = scene.instances[instanceIndex];
            if (instance.materialIndex < scene.materials.size() &&
                NativeRgbAmbientMaterial(
                        scene.materials[instance.materialIndex])) {
                eligible[index] = 255u;
            }
        }
        std::ofstream capture(ambientEligibilityCapture,
                              std::ios::binary | std::ios::trunc);
        capture.write(
                reinterpret_cast<const char *>(eligible.data()),
                static_cast<std::streamsize>(eligible.size()));
        SetDiagnostic(diagnostic,
                      "standalone RGB ambient eligibility captured");
        return false;
    }

    Vec3 sunDirection = Normalize({options.sunDirection[0],
                                   options.sunDirection[1],
                                   options.sunDirection[2]});
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_NEGATE_SUN_X") != nullptr) {
        sunDirection.x = -sunDirection.x;
    }
    const std::uint32_t requestedAmbientCount = options.ambientSampleCount != 0u
            ? options.ambientSampleCount
            : StandaloneLightMapAmbientSampleCount(options.lightMapCompute);
    if (requestedAmbientCount == 0u) {
        SetDiagnostic(diagnostic, "standalone light-map has no ambient samples");
        return false;
    }
    std::vector<Vec3> ambientSamples;
    if (!options.ambientSamples.empty()) {
        ambientSamples.reserve(options.ambientSamples.size());
        for (const auto &sample : options.ambientSamples) {
            // ComputeSpherePoints_Amb copies the authored buffer verbatim;
            // ShaderFxSetLightDir uploads that vector without normalizing it.
            ambientSamples.push_back({sample[0], sample[1], sample[2]});
        }
    } else {
        ambientSamples = UniformSphereSamples(requestedAmbientCount);
    }
    const std::uint32_t ambientCount =
            static_cast<std::uint32_t>(ambientSamples.size());
    if (ambientCount == 0u) {
        SetDiagnostic(diagnostic, "standalone light-map resolved no ambient samples");
        return false;
    }
    if (const char *rasterCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_RASTER_CAPTURE")) {
        std::vector<std::uint16_t> firstSample(texelCount, 0u);
        const Vec3 incoming = ambientSamples.front() * -1.0f;
        const float scale = 4.0f / static_cast<float>(ambientCount);
        for (const std::uint32_t index : covered) {
            const float cosine =
                    std::max(0.0f, Dot(records[index].normal, incoming));
            firstSample[index] = static_cast<std::uint16_t>(std::lround(
                    QuantizeAccumulationUnorm16(cosine * scale) * 65535.0f));
        }
        std::ofstream capture(rasterCapture,
                              std::ios::binary | std::ios::trunc);
        capture.write(reinterpret_cast<const char *>(firstSample.data()),
                      static_cast<std::streamsize>(
                              firstSample.size() * sizeof(firstSample[0])));
        std::ofstream mask(std::string(rasterCapture) + ".mask",
                           std::ios::binary | std::ios::trunc);
        mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                   static_cast<std::streamsize>(output.coverageMask.size()));
        std::fprintf(stderr,
                     "standalone lightmap raster capture sample=%g,%g,%g "
                     "path=%s\n",
                     ambientSamples.front().x, ambientSamples.front().y,
                     ambientSamples.front().z, rasterCapture);
        SetDiagnostic(diagnostic, "standalone light-map raster captured");
        return false;
    }
    if (options.shadowExtentScale > 1.0f) {
        nativeShadowVolumeBounds.half =
                nativeShadowVolumeBounds.half * options.shadowExtentScale;
    }
    const std::vector<Vec3> directionalSamples = NativeDirectionalConeSamples(
            sunDirection, options.directionalSampleCount,
            options.directionalHalfAngleDegrees,
            options.directionalSphereSamples,
            options.directionalSphereMaximumCount);
    std::vector<NativeShadowProjection> ambientShadowProjections;
    ambientShadowProjections.reserve(ambientSamples.size());
    const bool reverseAmbientProjection =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_REVERSE_AMBIENT_DOV") !=
            nullptr;
    for (const Vec3 &sample : ambientSamples) {
        NativeShadowProjection projection = BuildNativeShadowProjection(
                nativeShadowVolumeBounds,
                reverseAmbientProjection ? sample * -1.0f : sample,
                &nativeCasterBounds, options.shadowMapSize);
        ambientShadowProjections.push_back(projection);
    }
    std::vector<std::vector<std::uint32_t>> ambientShadowMipLevels;
    if (ambientUsesVpacker) {
        ambientShadowMipLevels.reserve(ambientShadowProjections.size());
        for (std::size_t index = 0u;
             index < ambientShadowProjections.size(); ++index) {
            // AllTreesHq renders the authored quality-0 member of every MIP
            // tree. It does not make the runtime camera-distance selection
            // used by the ordinary world renderer.
            ambientShadowMipLevels.emplace_back(scene.mipSelectors.size(), 0u);
        }
    }
    std::vector<NativeShadowProjection> directionalShadowProjections;
    directionalShadowProjections.reserve(directionalSamples.size());
    for (const Vec3 &direction : directionalSamples) {
        NativeShadowProjection projection = BuildNativeShadowProjection(
                nativeShadowVolumeBounds, direction * -1.0f,
                &nativeCasterBounds, options.shadowMapSize);
        directionalShadowProjections.push_back(projection);
    }
    std::vector<std::vector<std::uint32_t>> directionalShadowMipLevels;
    if (directionalUsesVpacker) {
        directionalShadowMipLevels.reserve(
                directionalShadowProjections.size());
        for (std::size_t index = 0u;
             index < directionalShadowProjections.size(); ++index) {
            directionalShadowMipLevels.emplace_back(
                    scene.mipSelectors.size(), 0u);
        }
    }
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_SHADOW_PROJECTIONS") !=
        nullptr) {
        const auto dumpProjection = [](const char *kind, std::size_t index,
                                       const Vec3 &sample,
                                       const NativeShadowProjection &projection) {
            std::fprintf(
                    stderr,
                    "standalone lightmap shadow projection kind=%s index=%zu "
                    "sample=%g,%g,%g dov=%g,%g,%g half=%g,%g "
                    "near=%g far=%g range=%g inv=%0.9g receiverBias=%0.9g\n",
                    kind, index, sample.x, sample.y, sample.z,
                    projection.dov.x, projection.dov.y, projection.dov.z,
                    projection.halfX, projection.halfY, projection.nearZ,
                    projection.farZ, projection.farZ - projection.nearZ,
                    projection.inverseDepthRange,
                    projection.receiverDepthBias);
        };
        for (std::size_t index = 0u; index < ambientSamples.size(); ++index) {
            dumpProjection("ambient", index, ambientSamples[index],
                           ambientShadowProjections[index]);
        }
        for (std::size_t index = 0u; index < directionalSamples.size();
             ++index) {
            dumpProjection("directional", index, directionalSamples[index],
                           directionalShadowProjections[index]);
        }
    }

    const bool directionalTraceOnly =
            traceOnlyInstance.has_value() &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_ONLY") !=
                    nullptr &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTION_VARIANTS") ==
                    nullptr;
    if (directionalTraceOnly) {
        const std::size_t instanceIndex = *traceOnlyInstance;
        const auto &mapping = output.instanceMappings[instanceIndex];
        const std::uint32_t x = traceAtlasTexel.has_value()
                ? (*traceAtlasTexel)[0]
                : std::min<std::uint32_t>(
                          options.atlasSize - 1u,
                          static_cast<std::uint32_t>(std::floor(
                                  (mapping[2] + 0.5f * mapping[0]) * atlas)));
        const std::uint32_t y = traceAtlasTexel.has_value()
                ? (*traceAtlasTexel)[1]
                : std::min<std::uint32_t>(
                          options.atlasSize - 1u,
                          static_cast<std::uint32_t>(std::floor(
                                  (mapping[3] + 0.5f * mapping[1]) * atlas)));
        const std::uint32_t texelIndex = y * options.atlasSize + x;
        const TexelRecord &record = records[texelIndex];
        if (record.chart == instanceIndex &&
            !directionalShadowProjections.empty()) {
            Aabb beamBounds;
            float beamPadding = 0.0f;
            for (const auto &projection : directionalShadowProjections) {
                const Vec3 receiverLight = NativeShadowLightSpace(
                        projection, record.position);
                beamBounds.Include(
                        record.position + projection.dov *
                                (projection.nearZ - receiverLight.z));
                beamBounds.Include(
                        record.position + projection.dov *
                                (projection.farZ - receiverLight.z));
                const float pixelWorld = 2.0f *
                        std::max(projection.halfX, projection.halfY) / 2048.0f;
                beamPadding = std::max(beamPadding, pixelWorld * 2.0f);
            }
            const Vec3 padding{beamPadding, beamPadding, beamPadding};
            beamBounds.minimum = beamBounds.minimum - padding;
            beamBounds.maximum = beamBounds.maximum + padding;

            const std::size_t before = traceTriangles.size();
            std::vector<std::uint32_t> remap(
                    before, InvalidIndex);
            std::vector<TraceTriangle> filtered;
            filtered.reserve(std::min<std::size_t>(before, 65536u));
            for (std::size_t oldIndex = 0u; oldIndex < before; ++oldIndex) {
                const TraceTriangle &triangle = traceTriangles[oldIndex];
                if (!BoundsIntersect(triangle.bounds, beamBounds)) continue;
                const bool mayCover = std::any_of(
                        directionalShadowProjections.begin(),
                        directionalShadowProjections.end(),
                        [&](const NativeShadowProjection &projection) {
                            return NativeShadowTriangleMayCoverReceiverSample(
                                    projection, triangle, record.position);
                        });
                if (!mayCover) continue;
                remap[oldIndex] = static_cast<std::uint32_t>(filtered.size());
                filtered.push_back(triangle);
            }
            for (TexelRecord &candidate : records) {
                if (candidate.sourceTriangle == InvalidIndex) continue;
                candidate.sourceTriangle =
                        candidate.sourceTriangle < remap.size()
                        ? remap[candidate.sourceTriangle] : InvalidIndex;
            }
            traceTriangles = std::move(filtered);
            std::fprintf(
                    stderr,
                    "standalone lightmap directional trace caster filter "
                    "before=%zu after=%zu beam=%g,%g,%g:%g,%g,%g\n",
                    before, traceTriangles.size(),
                    beamBounds.minimum.x, beamBounds.minimum.y,
                    beamBounds.minimum.z, beamBounds.maximum.x,
                    beamBounds.maximum.y, beamBounds.maximum.z);
            for (std::size_t triangleIndex = 0u;
                 triangleIndex < traceTriangles.size(); ++triangleIndex) {
                const TraceTriangle &triangle = traceTriangles[triangleIndex];
                const Vec3 b = triangle.a + triangle.edge1;
                const Vec3 c = triangle.a + triangle.edge2;
                const auto &caster = scene.instances[triangle.instanceIndex];
                const auto &material = caster.materialIndex < scene.materials.size()
                        ? scene.materials[caster.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(
                        stderr,
                        "standalone lightmap directional candidate index=%zu "
                        "instance=%u sourceTriangle=%u block=%s object=%s "
                        "material=%s a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n",
                        triangleIndex, triangle.instanceIndex,
                        triangle.sourceTriangleIndex,
                        caster.provenance.blockName.c_str(),
                        caster.provenance.sceneObjectId.c_str(),
                        material.sourcePath.c_str(), triangle.a.x, triangle.a.y,
                        triangle.a.z, b.x, b.y, b.z, c.x, c.y, c.z);
            }
            struct DiagnosticGeometryHit {
                float distance;
                float u;
                float v;
                float determinant;
                std::size_t instanceIndex;
                std::size_t triangleIndex;
            };
            std::vector<DiagnosticGeometryHit> diagnosticGeometryHits;
            const NativeShadowProjection &diagnosticProjection =
                    directionalShadowProjections[0];
            const Vec2 diagnosticShadowPixel = NativeShadowTexturePixel(
                    diagnosticProjection, record.position);
            const float DiagnosticShadowSize = static_cast<float>(options.shadowMapSize);
            const float DiagnosticTextureScale =
                    -(DiagnosticShadowSize - 2.0f) * 0.5f /
                    DiagnosticShadowSize;
            const float DiagnosticTextureTranslate =
                    0.5f / DiagnosticShadowSize + 0.5f;
            const float diagnosticSampleU =
                    (std::floor(diagnosticShadowPixel.x) + 0.5f) /
                    DiagnosticShadowSize;
            const float diagnosticSampleV =
                    (std::floor(diagnosticShadowPixel.y) + 0.5f) /
                    DiagnosticShadowSize;
            const Vec3 diagnosticRayOrigin = diagnosticProjection.center +
                    diagnosticProjection.side *
                            ((diagnosticSampleU - DiagnosticTextureTranslate) /
                             DiagnosticTextureScale *
                             diagnosticProjection.halfX) +
                    diagnosticProjection.up *
                            ((diagnosticSampleV - DiagnosticTextureTranslate) /
                             DiagnosticTextureScale *
                             diagnosticProjection.halfY) +
                    diagnosticProjection.dov * diagnosticProjection.nearZ;
            for (std::size_t candidateInstanceIndex = 0u;
                 candidateInstanceIndex < scene.instances.size();
                 ++candidateInstanceIndex) {
                const auto &candidateInstance =
                        scene.instances[candidateInstanceIndex];
                if (candidateInstance.meshIndex >= scene.meshes.size() ||
                    candidateInstance.materialIndex >= scene.materials.size()) {
                    continue;
                }
                const auto &candidateMesh =
                        scene.meshes[candidateInstance.meshIndex];
                const auto &candidateMaterial =
                        scene.materials[candidateInstance.materialIndex];
                if (candidateInstance.provenance.sceneObjectId == "Warp" ||
                        candidateInstance.provenance.blockName ==
                            "StadiumInflatablePillar" ||
                    candidateInstance.provenance.blockName ==
                            "StadiumPlatformCheckpointLeft") {
                    const Vec3 meshMinimum = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.boundsMin));
                    const Vec3 meshMaximum = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.boundsMax));
                    std::fprintf(
                            stderr,
                            "standalone lightmap named-caster block=%s "
                            "instance=%zu pos=%g,%g,%g "
                            "meshBoundsCorners=%g,%g,%g:%g,%g,%g triangles=%zu "
                            "world=%u staticVision=%u visible=%u shadows=%u "
                            "material=%s\n",
                            candidateInstance.provenance.blockName.c_str(),
                            candidateInstanceIndex,
                            candidateInstance.worldTransform.translation.x,
                            candidateInstance.worldTransform.translation.y,
                            candidateInstance.worldTransform.translation.z,
                            meshMinimum.x, meshMinimum.y, meshMinimum.z,
                            meshMaximum.x, meshMaximum.y, meshMaximum.z,
                            candidateMesh.indices.size() / 3u,
                            ShadowWorldInstance(candidateInstance) ? 1u : 0u,
                            candidateInstance.staticVisionCorpus ? 1u : 0u,
                            candidateInstance.visible ? 1u : 0u,
                            candidateInstance.castsShadows ? 1u : 0u,
                            candidateMaterial.sourcePath.c_str());
                }
                for (std::size_t candidateTriangleIndex = 0u;
                     candidateTriangleIndex + 2u < candidateMesh.indices.size();
                     candidateTriangleIndex += 3u) {
                    const std::uint32_t ia =
                            candidateMesh.indices[candidateTriangleIndex];
                    const std::uint32_t ib =
                            candidateMesh.indices[candidateTriangleIndex + 1u];
                    const std::uint32_t ic =
                            candidateMesh.indices[candidateTriangleIndex + 2u];
                    if (ia >= candidateMesh.vertices.size() ||
                        ib >= candidateMesh.vertices.size() ||
                        ic >= candidateMesh.vertices.size()) {
                        continue;
                    }
                    TraceTriangle candidate;
                    candidate.a = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.vertices[ia].position));
                    const Vec3 candidateB = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.vertices[ib].position));
                    const Vec3 candidateC = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.vertices[ic].position));
                    candidate.edge1 = candidateB - candidate.a;
                    candidate.edge2 = candidateC - candidate.a;
                    candidate.bounds.Include(candidate.a);
                    candidate.bounds.Include(candidateB);
                    candidate.bounds.Include(candidateC);
                    const Vec3 diagnosticP = Cross(
                            diagnosticProjection.dov, candidate.edge2);
                    const float diagnosticDeterminant = Dot(
                            candidate.edge1, diagnosticP);
                    if (std::fabs(diagnosticDeterminant) > 1.0e-9f) {
                        const float diagnosticInverse =
                                1.0f / diagnosticDeterminant;
                        const Vec3 diagnosticFromA =
                                diagnosticRayOrigin - candidate.a;
                        const float diagnosticU = Dot(
                                diagnosticFromA, diagnosticP) *
                                diagnosticInverse;
                        const Vec3 diagnosticQ = Cross(
                                diagnosticFromA, candidate.edge1);
                        const float diagnosticV = Dot(
                                diagnosticProjection.dov, diagnosticQ) *
                                diagnosticInverse;
                        const float diagnosticW =
                                1.0f - diagnosticU - diagnosticV;
                        const float diagnosticDistance = Dot(
                                candidate.edge2, diagnosticQ) *
                                diagnosticInverse;
                        if (diagnosticU >= -0.001f &&
                            diagnosticV >= -0.001f &&
                            diagnosticW >= -0.001f &&
                            diagnosticDistance > 0.0f &&
                            diagnosticDistance <
                                    diagnosticProjection.farZ -
                                            diagnosticProjection.nearZ) {
                            diagnosticGeometryHits.push_back({
                                    diagnosticDistance, diagnosticU,
                                    diagnosticV, diagnosticDeterminant,
                                    candidateInstanceIndex,
                                    candidateTriangleIndex / 3u});
                        }
                    }
                    if (!BoundsIntersect(candidate.bounds, beamBounds)) continue;
                    if (!std::any_of(
                                directionalShadowProjections.begin(),
                                directionalShadowProjections.end(),
                                [&](const NativeShadowProjection &projection) {
                                    return NativeShadowTriangleMayCoverReceiverSample(
                                            projection, candidate,
                                            record.position);
                                })) {
                        continue;
                    }
                    const bool accepted = ShadowWorldInstance(candidateInstance) &&
                            candidateInstance.staticVisionCorpus &&
                            ShadowCasterMaterial(candidateMaterial);
                    if (accepted) continue;
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_REJECTED_CANDIDATES") ==
                        nullptr) {
                        continue;
                    }
                    std::fprintf(
                            stderr,
                            "standalone lightmap directional rejected-candidate "
                            "instance=%zu triangle=%zu world=%u staticVision=%u "
                            "materialAccepted=%u vpackerRegistered=%u treeBounds=%u "
                            "visibleId=%08x lod=%u mipLevel=%u "
                            "visible=%u casts=%u layer=%u block=%s object=%s material=%s "
                            "a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n",
                            candidateInstanceIndex, candidateTriangleIndex / 3u,
                            ShadowWorldInstance(candidateInstance) ? 1u : 0u,
                            candidateInstance.staticVisionCorpus ? 1u : 0u,
                            ShadowCasterMaterial(candidateMaterial) ? 1u : 0u,
                            candidateInstance.vpackerRegisteredObject ? 1u : 0u,
                            candidateInstance.hasVpackerTreeBounds ? 1u : 0u,
                            candidateInstance.vpackerShaderVisibleId,
                            candidateInstance.lodLevel,
                            candidateInstance.mipBindings.empty() ? 0u :
                                    candidateInstance.mipBindings.front().level,
                            candidateInstance.visible ? 1u : 0u,
                            candidateInstance.castsShadows ? 1u : 0u,
                            static_cast<unsigned>(candidateInstance.renderLayer),
                            candidateInstance.provenance.blockName.c_str(),
                            candidateInstance.provenance.sceneObjectId.c_str(),
                            candidateMaterial.sourcePath.c_str(), candidate.a.x,
                            candidate.a.y, candidate.a.z, candidateB.x,
                            candidateB.y, candidateB.z, candidateC.x,
                            candidateC.y, candidateC.z);
                }
            }
            std::sort(
                    diagnosticGeometryHits.begin(), diagnosticGeometryHits.end(),
                    [](const DiagnosticGeometryHit &left,
                       const DiagnosticGeometryHit &right) {
                        return left.distance < right.distance;
                    });
            std::fprintf(
                    stderr,
                    "standalone lightmap all-geometry sample=0 shadow=%g,%g "
                    "receiver=%g,%g,%g hits=%zu\n",
                    diagnosticShadowPixel.x, diagnosticShadowPixel.y,
                    record.position.x, record.position.y, record.position.z,
                    diagnosticGeometryHits.size());
            for (std::size_t rank = 0u;
                 rank < std::min<std::size_t>(
                                diagnosticGeometryHits.size(), 64u);
                 ++rank) {
                const DiagnosticGeometryHit &hit = diagnosticGeometryHits[rank];
                const auto &hitInstance = scene.instances[hit.instanceIndex];
                const auto &hitMaterial =
                        hitInstance.materialIndex < scene.materials.size()
                        ? scene.materials[hitInstance.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(
                        stderr,
                        "standalone lightmap all-geometry hit rank=%zu "
                        "depth=%0.9g distance=%g instance=%zu triangle=%zu "
                        "uvw=%g,%g,%g det=%g world=%u staticVision=%u "
                        "registered=%u treeBounds=%u visibleId=%08x lod=%u "
                        "mipLevel=%u flags=%08x req=%08x block=%s object=%s "
                        "material=%s\n",
                        rank,
                        hit.distance * diagnosticProjection.inverseDepthRange,
                        hit.distance, hit.instanceIndex, hit.triangleIndex,
                        hit.u, hit.v, 1.0f - hit.u - hit.v,
                        hit.determinant,
                        ShadowWorldInstance(hitInstance) ? 1u : 0u,
                        hitInstance.staticVisionCorpus ? 1u : 0u,
                        hitInstance.vpackerRegisteredObject ? 1u : 0u,
                        hitInstance.hasVpackerTreeBounds ? 1u : 0u,
                        hitInstance.vpackerShaderVisibleId,
                        hitInstance.lodLevel,
                        hitInstance.mipBindings.empty() ? 0u :
                                hitInstance.mipBindings.front().level,
                        hitMaterial.shaderFlags,
                        hitMaterial.shaderRequirementFlags,
                        hitInstance.provenance.blockName.c_str(),
                        hitInstance.provenance.sceneObjectId.c_str(),
                        hitMaterial.sourcePath.c_str());
            }
        }
    }

    const bool traceOnCpu = options.passes == nullptr;
    TriangleBvh bvh(std::move(traceTriangles), false, traceOnCpu);
    const bool diagnosticExcludeReceiverInstance =
            std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_EXCLUDE_RECEIVER_INSTANCE") !=
            nullptr;

    if (const char *oraclePath = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_VISIBILITY_ORACLE")) {
        std::ifstream oracle(oraclePath, std::ios::binary);
        std::array<char, 32u> header{};
        std::vector<std::uint16_t> oraclePixels(texelCount * 2u);
        if (!oracle.read(header.data(), header.size()) ||
            !oracle.read(reinterpret_cast<char *>(oraclePixels.data()),
                         static_cast<std::streamsize>(
                                 oraclePixels.size() *
                                 sizeof(oraclePixels[0]))) ||
            directionalShadowProjections.empty()) {
            SetDiagnostic(diagnostic,
                          "standalone light-map visibility oracle is invalid");
            return false;
        }
        struct VisibilityMismatch {
            std::uint32_t texel;
            std::uint32_t chart;
            std::uint32_t hitTriangle;
            std::int32_t shadowX;
            std::int32_t shadowY;
            float hitU;
            float hitV;
            float receiverX;
            float receiverY;
            float receiverZ;
            float receiverDepth;
            float currentShadowDepth;
            std::uint8_t nativeVisible;
            std::uint8_t currentVisible;
            std::uint8_t padding[2];
        };
        std::vector<VisibilityMismatch> mismatches;
        std::unordered_map<std::uint32_t, std::uint64_t> falseBlockers;
        std::uint64_t nativeVisibleCount = 0u;
        std::uint64_t currentVisibleCount = 0u;
        float oracleRasterCenter = 0.5f;
        if (const char *center = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_RASTER_CENTER")) {
            char *end = nullptr;
            const float parsed = std::strtof(center, &end);
            if (end != center && *end == '\0') oracleRasterCenter = parsed;
        }
        for (const std::uint32_t texelIndex : covered) {
            const bool nativeVisible =
                    oraclePixels[static_cast<std::size_t>(texelIndex) * 2u] !=
                    0u;
            std::uint32_t hit = InvalidIndex;
            const bool currentVisible = NativeShadowVisible(
                    bvh, directionalShadowProjections[0],
                    records[texelIndex].position, &hit, true,
                    0, 0, true, directionalUsesVpacker, InvalidIndex,
                    oracleRasterCenter,
                    directionalUsesVpacker ? &scene : nullptr,
                    directionalUsesVpacker
                            ? &directionalShadowMipLevels[0] : nullptr);
            nativeVisibleCount += nativeVisible ? 1u : 0u;
            currentVisibleCount += currentVisible ? 1u : 0u;
            if (nativeVisible == currentVisible) continue;
            const Vec2 shadowPixel = NativeShadowTexturePixel(
                    directionalShadowProjections[0],
                    records[texelIndex].position);
            float hitU = std::numeric_limits<float>::quiet_NaN();
            float hitV = std::numeric_limits<float>::quiet_NaN();
            if (hit != InvalidIndex && hit < bvh.Triangles().size()) {
                const float ShadowMapSize = static_cast<float>(options.shadowMapSize);
                const auto &projection = directionalShadowProjections[0];
                const float textureScale =
                        -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
                const float textureTranslate =
                        0.5f / ShadowMapSize + 0.5f;
                const float sampleU =
                        (std::floor(shadowPixel.x) + oracleRasterCenter) /
                        ShadowMapSize;
                const float sampleV =
                        (std::floor(shadowPixel.y) + oracleRasterCenter) /
                        ShadowMapSize;
                const Vec3 rayOrigin = projection.center +
                        projection.side *
                                ((sampleU - textureTranslate) / textureScale *
                                 projection.halfX) +
                        projection.up *
                                ((sampleV - textureTranslate) / textureScale *
                                 projection.halfY) +
                        projection.dov * projection.nearZ;
                const TraceTriangle &triangle = bvh.Triangles()[hit];
                const Vec3 p = Cross(projection.dov, triangle.edge2);
                const float inverse = 1.0f / Dot(triangle.edge1, p);
                const Vec3 fromA = rayOrigin - triangle.a;
                hitU = Dot(fromA, p) * inverse;
                hitV = Dot(projection.dov,
                           Cross(fromA, triangle.edge1)) * inverse;
            }
            const Vec3 receiverLight = NativeShadowLightSpace(
                    directionalShadowProjections[0],
                    records[texelIndex].position);
            const float receiverDepth =
                    (receiverLight.z - directionalShadowProjections[0].nearZ) *
                            directionalShadowProjections[0].inverseDepthRange -
                    directionalShadowProjections[0].receiverDepthBias;
            const float currentShadowDepth = NativeShadowSampleDepth(
                    bvh, directionalShadowProjections[0],
                    static_cast<int>(std::floor(shadowPixel.x)),
                    static_cast<int>(std::floor(shadowPixel.y)), true, true,
                    directionalUsesVpacker, InvalidIndex, oracleRasterCenter,
                    directionalUsesVpacker ? &scene : nullptr,
                    directionalUsesVpacker
                            ? &directionalShadowMipLevels[0] : nullptr,
                    nullptr);
            mismatches.push_back({
                    texelIndex, records[texelIndex].chart, hit,
                    static_cast<std::int32_t>(std::floor(shadowPixel.x)),
                    static_cast<std::int32_t>(std::floor(shadowPixel.y)),
                    hitU, hitV, records[texelIndex].position.x,
                    records[texelIndex].position.y,
                    records[texelIndex].position.z, receiverDepth,
                    currentShadowDepth,
                    static_cast<std::uint8_t>(nativeVisible),
                    static_cast<std::uint8_t>(currentVisible), {0u, 0u}});
            if (nativeVisible && hit != InvalidIndex &&
                hit < bvh.Triangles().size()) {
                ++falseBlockers[bvh.Triangles()[hit].instanceIndex];
            }
        }
        std::ofstream mismatchOutput(
                std::string(oraclePath) + ".current-mismatches",
                std::ios::binary | std::ios::trunc);
        mismatchOutput.write(
                reinterpret_cast<const char *>(mismatches.data()),
                static_cast<std::streamsize>(
                        mismatches.size() * sizeof(mismatches[0])));
        std::vector<std::pair<std::uint32_t, std::uint64_t>> blockers(
                falseBlockers.begin(), falseBlockers.end());
        std::sort(blockers.begin(), blockers.end(),
                  [](const auto &left, const auto &right) {
                      return left.second > right.second;
                  });
        std::fprintf(
                stderr,
                "standalone lightmap directional visibility oracle "
                "center=%g native=%llu current=%llu mismatch=%zu\n",
                oracleRasterCenter,
                static_cast<unsigned long long>(nativeVisibleCount),
                static_cast<unsigned long long>(currentVisibleCount),
                mismatches.size());
        for (std::size_t rank = 0u;
             rank < std::min<std::size_t>(blockers.size(), 24u); ++rank) {
            const auto &instance = scene.instances[blockers[rank].first];
            const auto &material = instance.materialIndex < scene.materials.size()
                    ? scene.materials[instance.materialIndex]
                    : sandbox::PhysicsSandboxRenderMaterial{};
            std::fprintf(
                    stderr,
                    "standalone lightmap false blocker rank=%zu instance=%u "
                    "count=%llu flags=%08x block=%s object=%s material=%s\n",
                    rank, blockers[rank].first,
                    static_cast<unsigned long long>(blockers[rank].second),
                    material.shaderFlags,
                    instance.provenance.blockName.c_str(),
                    instance.provenance.sceneObjectId.c_str(),
                    material.sourcePath.c_str());
        }
        SetDiagnostic(diagnostic,
                      "standalone light-map visibility oracle compared");
        return false;
    }

    if (const char *shadowCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_SHADOW_CAPTURE")) {
        std::size_t sampleIndex = 0u;
        if (const char *sample = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_SHADOW_INDEX")) {
            char *end = nullptr;
            const unsigned long parsed = std::strtoul(sample, &end, 10);
            if (end != sample && *end == '\0') {
                sampleIndex = static_cast<std::size_t>(parsed);
            }
        }
        if (sampleIndex >= directionalShadowProjections.size()) {
            SetDiagnostic(diagnostic,
                          "standalone light-map shadow capture index is invalid");
            return false;
        }
        const std::uint32_t ShadowSize = options.shadowMapSize;
        const bool captureSlopeBias = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_SHADOW_NO_SLOPE") == nullptr;
        std::vector<float> depths(
                static_cast<std::size_t>(ShadowSize) * ShadowSize, 1.0f);
        std::vector<std::uint32_t> shadowHits(
                static_cast<std::size_t>(ShadowSize) * ShadowSize,
                InvalidIndex);
        std::atomic<std::size_t> nextShadowRow{0u};
        const std::uint32_t shadowThreadCount = std::clamp(
                std::thread::hardware_concurrency(), 1u, 64u);
        const auto shadowWorker = [&]() {
            for (;;) {
                const std::size_t y = nextShadowRow.fetch_add(1u);
                if (y >= ShadowSize) break;
                for (std::uint32_t x = 0u; x < ShadowSize; ++x) {
                    const std::size_t pixel = y * ShadowSize + x;
                    depths[pixel] = NativeShadowSampleDepth(
                            bvh, directionalShadowProjections[sampleIndex],
                            static_cast<int>(x), static_cast<int>(y), true,
                            captureSlopeBias, directionalUsesVpacker,
                            InvalidIndex, 0.5f,
                            directionalUsesVpacker ? &scene : nullptr,
                            directionalUsesVpacker
                                    ? &directionalShadowMipLevels[sampleIndex]
                                    : nullptr,
                            &shadowHits[pixel]);
                }
            }
        };
        std::vector<std::thread> shadowWorkers;
        shadowWorkers.reserve(shadowThreadCount);
        for (std::uint32_t thread = 0u; thread < shadowThreadCount; ++thread) {
            shadowWorkers.emplace_back(shadowWorker);
        }
        for (std::thread &thread : shadowWorkers) thread.join();
        std::ofstream capture(shadowCapture,
                              std::ios::binary | std::ios::trunc);
        capture.write(reinterpret_cast<const char *>(depths.data()),
                      static_cast<std::streamsize>(
                              depths.size() * sizeof(depths[0])));
        std::ofstream hitCapture(std::string(shadowCapture) + ".hits",
                                 std::ios::binary | std::ios::trunc);
        hitCapture.write(
                reinterpret_cast<const char *>(shadowHits.data()),
                static_cast<std::streamsize>(
                        shadowHits.size() * sizeof(shadowHits[0])));
        std::ofstream triangleCapture(
                std::string(shadowCapture) + ".triangles",
                std::ios::binary | std::ios::trunc);
        for (const TraceTriangle &triangle : bvh.Triangles()) {
            struct ShadowTriangleCapture {
                std::uint32_t instanceIndex;
                std::uint32_t sourceTriangleIndex;
                float points[9];
                float slopeBias;
            } captured{
                    triangle.instanceIndex, triangle.sourceTriangleIndex,
                    {triangle.a.x, triangle.a.y, triangle.a.z,
                     triangle.a.x + triangle.edge1.x,
                     triangle.a.y + triangle.edge1.y,
                     triangle.a.z + triangle.edge1.z,
                     triangle.a.x + triangle.edge2.x,
                     triangle.a.y + triangle.edge2.y,
                     triangle.a.z + triangle.edge2.z},
                    NativeShadowCasterSlopeBias(
                            directionalShadowProjections[sampleIndex],
                            triangle)};
            triangleCapture.write(
                    reinterpret_cast<const char *>(&captured),
                    static_cast<std::streamsize>(sizeof(captured)));
        }
        std::fprintf(stderr,
                     "standalone lightmap directional shadow captured "
                     "sample=%zu path=%s\n",
                     sampleIndex, shadowCapture);
        SetDiagnostic(diagnostic,
                      "standalone light-map directional shadow captured");
        return false;
    }

    if (traceOnlyInstance.has_value()) {
            const std::size_t instanceIndex = *traceOnlyInstance;
            const auto &mapping = output.instanceMappings[instanceIndex];
            const std::uint32_t x = traceAtlasTexel.has_value()
                    ? (*traceAtlasTexel)[0]
                    : std::min<std::uint32_t>(
                              options.atlasSize - 1u,
                              static_cast<std::uint32_t>(std::floor(
                                      (mapping[2] + 0.5f * mapping[0]) * atlas)));
            const std::uint32_t y = traceAtlasTexel.has_value()
                    ? (*traceAtlasTexel)[1]
                    : std::min<std::uint32_t>(
                              options.atlasSize - 1u,
                              static_cast<std::uint32_t>(std::floor(
                                      (mapping[3] + 0.5f * mapping[1]) * atlas)));
            const std::uint32_t texelIndex = y * options.atlasSize + x;
            const TexelRecord &record = records[texelIndex];
            const auto &tracedInstance = scene.instances[instanceIndex];
            const auto &tracedMaterial =
                    tracedInstance.materialIndex < scene.materials.size()
                    ? scene.materials[tracedInstance.materialIndex]
                    : sandbox::PhysicsSandboxRenderMaterial{};
            if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTION_VARIANTS") !=
                nullptr) {
                const std::array<Vec3, 6u> permutations{
                    Vec3{sunDirection.x, sunDirection.y, sunDirection.z},
                    Vec3{sunDirection.x, sunDirection.z, sunDirection.y},
                    Vec3{sunDirection.y, sunDirection.x, sunDirection.z},
                    Vec3{sunDirection.y, sunDirection.z, sunDirection.x},
                    Vec3{sunDirection.z, sunDirection.x, sunDirection.y},
                    Vec3{sunDirection.z, sunDirection.y, sunDirection.x}};
                for (std::size_t permutation = 0u;
                     permutation < permutations.size(); ++permutation) {
                    for (unsigned signs = 0u; signs < 8u; ++signs) {
                        Vec3 direction = permutations[permutation];
                        if ((signs & 1u) != 0u) direction.x *= -1.0f;
                        if ((signs & 2u) != 0u) direction.y *= -1.0f;
                        if ((signs & 4u) != 0u) direction.z *= -1.0f;
                        const auto samples = NativeDirectionalConeSamples(
                                Normalize(direction),
                                options.directionalSampleCount,
                                options.directionalHalfAngleDegrees,
                                options.directionalSphereSamples,
                                options.directionalSphereMaximumCount);
                        unsigned visible = 0u;
                        for (const Vec3 &sample : samples) {
                            const auto projection = BuildNativeShadowProjection(
                                    nativeShadowVolumeBounds, sample * -1.0f,
                                    directionalUsesVpacker
                                            ? nullptr : &nativeCasterBounds);
                            const auto mipLevels = directionalUsesVpacker
                                    ? NativeShadowMipLevels(scene, projection)
                                    : std::vector<std::uint32_t>{};
                            if (NativeShadowVisible(
                                        bvh, projection, record.position,
                                        nullptr, true,
                                        0, 0, true,
                                        directionalUsesVpacker,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        directionalUsesVpacker ? &scene : nullptr,
                                        directionalUsesVpacker
                                                ? &mipLevels : nullptr)) {
                                ++visible;
                            }
                        }
                        std::fprintf(stderr,
                                     "standalone lightmap direction variant "
                                     "permutation=%zu signs=%u dir=%g,%g,%g "
                                     "visible=%u/%zu\n",
                                     permutation, signs, direction.x,
                                     direction.y, direction.z, visible,
                                     samples.size());
                    }
                }
            }
            if (record.sourceTriangle != InvalidIndex &&
                record.sourceTriangle < bvh.Triangles().size()) {
                const auto &sourceTriangle = bvh.Triangles()[record.sourceTriangle];
                const Vec3 sourceB = sourceTriangle.a + sourceTriangle.edge1;
                const Vec3 sourceC = sourceTriangle.a + sourceTriangle.edge2;
                std::fprintf(
                        stderr,
                        "standalone lightmap trace source instance=%zu "
                        "recordTriangle=%u triInstance=%u staticVision=%u "
                        "lmOccluder=%u req=%08x material=%s "
                        "a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n",
                        instanceIndex, record.sourceTriangle,
                        sourceTriangle.instanceIndex,
                        tracedInstance.staticVisionCorpus ? 1u : 0u,
                        tracedInstance.occluderForLightMap ? 1u : 0u,
                        tracedMaterial.shaderRequirementFlags,
                        tracedMaterial.sourcePath.c_str(),
                        sourceTriangle.a.x, sourceTriangle.a.y, sourceTriangle.a.z,
                        sourceB.x, sourceB.y, sourceB.z,
                        sourceC.x, sourceC.y, sourceC.z);
            }
            std::unordered_map<std::uint32_t, std::pair<unsigned, float>> hits;
            float totalWeight = 0.0f;
            float blockedWeight = 0.0f;
            float selfBlockedWeight = 0.0f;
            unsigned selfBlockedRays = 0u;
            unsigned candidateRays = 0u;
            const bool traceSampleVisibility =
                    std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_SAMPLE_VISIBILITY") !=
                    nullptr;
            if (!directionalTraceOnly) {
                for (std::size_t sampleIndex = 0u;
                     sampleIndex < ambientSamples.size(); ++sampleIndex) {
                    const Vec3 &sample = ambientSamples[sampleIndex];
                    const Vec3 incoming = sample * -1.0f;
                    const float cosine =
                            std::max(0.0f, Dot(record.normal, incoming));
                    if (cosine <= 0.0f) continue;
                    ++candidateRays;
                    totalWeight += cosine;
                    std::uint32_t hit = InvalidIndex;
                    const bool shadowVisible = NativeShadowVisible(
                                bvh, ambientShadowProjections[sampleIndex],
                                record.position, &hit,
                                ambientIncludesRootVpackerCell,
                                0, 0, true,
                                ambientUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f,
                                ambientUsesVpacker ? &scene : nullptr,
                                ambientUsesVpacker
                                        ? &ambientShadowMipLevels[sampleIndex]
                                        : nullptr);
                    if (traceSampleVisibility) {
                        std::fprintf(
                                stderr,
                                "standalone lightmap sample visibility "
                                "kind=ambient index=%zu cosine=%g visible=%u "
                                "hit=%u\n",
                                sampleIndex, cosine, shadowVisible ? 1u : 0u,
                                hit);
                    }
                    if (!shadowVisible &&
                        hit != InvalidIndex && hit < bvh.Triangles().size()) {
                        blockedWeight += cosine;
                        if (hit == record.sourceTriangle) {
                            selfBlockedWeight += cosine;
                            ++selfBlockedRays;
                        }
                        const std::uint32_t blocker =
                                bvh.Triangles()[hit].instanceIndex;
                        auto &entry = hits[blocker];
                        ++entry.first;
                        entry.second += cosine;
                    }
                }
                if (std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_AMBIENT_VARIANTS") !=
                    nullptr) {
                    struct AmbientVariant {
                        const char *name;
                        bool includeRoot;
                        bool vpackerOnly;
                        bool receiverBias;
                        bool slopeBias;
                        bool reverseDov;
                    };
                    const std::array<AmbientVariant, 10u> Variants{{
                            {"current", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker,
                             true, true, false},
                            {"include-root", true, ambientUsesVpacker,
                             true, true, false},
                            {"static-fallback", false, false,
                             true, true, false},
                            {"all-casters", true, false,
                             true, true, false},
                            {"no-receiver-bias", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, false, true, false},
                            {"no-slope-bias", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, true, false, false},
                            {"no-biases", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, false, false, false},
                            {"reverse-dov", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, true, true, true},
                            {"reverse-all", true, false, true, true, true},
                            {"reverse-all-no-bias", true, false,
                             false, false, true},
                    }};
                    for (const auto &variant : Variants) {
                        float variantBlockedWeight = 0.0f;
                        unsigned variantBlockedRays = 0u;
                        for (std::size_t sampleIndex = 0u;
                             sampleIndex < ambientSamples.size(); ++sampleIndex) {
                            const Vec3 incoming =
                                    ambientSamples[sampleIndex] * -1.0f;
                            const float cosine = std::max(
                                    0.0f, Dot(record.normal, incoming));
                            if (cosine <= 0.0f) continue;
                            NativeShadowProjection projection = variant.reverseDov
                                    ? BuildNativeShadowProjection(
                                              nativeShadowVolumeBounds,
                                              ambientSamples[sampleIndex] * -1.0f,
                                              variant.vpackerOnly
                                                      ? nullptr
                                                      : &nativeCasterBounds)
                                    : ambientShadowProjections[sampleIndex];
                            if (!variant.receiverBias) {
                                projection.receiverDepthBias = 0.0f;
                            }
                            const auto variantMipLevels = variant.vpackerOnly
                                    ? NativeShadowMipLevels(scene, projection)
                                    : std::vector<std::uint32_t>{};
                            if (!NativeShadowVisible(
                                        bvh, projection, record.position,
                                        nullptr, variant.includeRoot, 0, 0,
                                        variant.slopeBias, variant.vpackerOnly,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        variant.vpackerOnly ? &scene : nullptr,
                                        variant.vpackerOnly
                                                ? &variantMipLevels : nullptr)) {
                                variantBlockedWeight += cosine;
                                ++variantBlockedRays;
                            }
                        }
                        const float variantBase = ambientSamples.empty()
                                ? 0.0f
                                : (totalWeight - variantBlockedWeight) * 4.0f /
                                        static_cast<float>(ambientSamples.size());
                        const float variantOut = std::pow(
                                std::clamp(variantBase, 0.0f, 1.0f),
                                options.ambientPower);
                        std::fprintf(
                                stderr,
                                "standalone lightmap ambient variant %s "
                                "blocked=%u/%u weight=%g base=%g out=%g byte=%u\n",
                                variant.name, variantBlockedRays, candidateRays,
                                variantBlockedWeight, variantBase, variantOut,
                                static_cast<unsigned>(ToByte(variantOut)));
                    }
                }
                if (std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_AMBIENT_BIAS_SWEEP") !=
                    nullptr) {
                    constexpr std::array<float, 22u> BiasScales{
                            0.0f, 0.10f, 0.105f, 0.11f, 0.115f, 0.12f,
                            0.125f, 0.13f, 0.135f, 0.14f, 0.145f, 0.15f,
                            0.155f, 0.16f, 0.165f, 0.17f, 0.175f, 0.18f,
                            0.185f, 0.19f, 0.195f, 0.20f};
                    for (const float biasScale : BiasScales) {
                        float scaleBlockedWeight = 0.0f;
                        unsigned scaleBlockedRays = 0u;
                        for (std::size_t sampleIndex = 0u;
                             sampleIndex < ambientSamples.size(); ++sampleIndex) {
                            const Vec3 incoming = ambientSamples[sampleIndex] * -1.0f;
                            const float cosine =
                                    std::max(0.0f, Dot(record.normal, incoming));
                            if (cosine <= 0.0f) continue;
                            NativeShadowProjection projection =
                                    ambientShadowProjections[sampleIndex];
                            projection.receiverDepthBias *= biasScale;
                            if (!NativeShadowVisible(
                                        bvh, projection, record.position,
                                        nullptr,
                                        ambientIncludesRootVpackerCell,
                                        0, 0, true, ambientUsesVpacker,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        ambientUsesVpacker ? &scene : nullptr,
                                        ambientUsesVpacker
                                                ? &ambientShadowMipLevels[
                                                          sampleIndex]
                                                : nullptr)) {
                                scaleBlockedWeight += cosine;
                                ++scaleBlockedRays;
                            }
                        }
                        const float base = ambientSamples.empty()
                                ? 0.0f
                                : (totalWeight - scaleBlockedWeight) * 4.0f /
                                        static_cast<float>(ambientSamples.size());
                        const float powered = std::pow(
                                std::clamp(base, 0.0f, 1.0f),
                                options.ambientPower);
                        const int byteValue = std::clamp(
                                static_cast<int>(std::lround(powered * 255.0f)),
                                0, 255);
                        std::fprintf(
                                stderr,
                                "standalone lightmap ambient bias sweep "
                                "scale=%g blocked=%u/%u weight=%g base=%g "
                                "out=%g byte=%d\n",
                                biasScale, scaleBlockedRays, candidateRays,
                                scaleBlockedWeight, base, powered, byteValue);
                    }

                    // A receiver-depth-bias error can only change samples whose
                    // visibility threshold lies near scale 1.  Binary-search
                    // that threshold so subsequent native probes can focus on
                    // the exact caster/sample pairs rather than tuning a global
                    // multiplier.
                    for (std::size_t sampleIndex = 0u;
                         sampleIndex < ambientSamples.size(); ++sampleIndex) {
                        const Vec3 incoming = ambientSamples[sampleIndex] * -1.0f;
                        const float cosine =
                                std::max(0.0f, Dot(record.normal, incoming));
                        if (cosine <= 0.0f) continue;
                        const auto visibleAtScale = [&](float scale,
                                                        std::uint32_t *hit) {
                            NativeShadowProjection projection =
                                    ambientShadowProjections[sampleIndex];
                            projection.receiverDepthBias *= scale;
                            return NativeShadowVisible(
                                    bvh, projection, record.position, hit,
                                    ambientIncludesRootVpackerCell, 0, 0, true,
                                    ambientUsesVpacker,
                                    diagnosticExcludeReceiverInstance
                                            ? record.chart : InvalidIndex,
                                    0.5f,
                                    ambientUsesVpacker ? &scene : nullptr,
                                    ambientUsesVpacker
                                            ? &ambientShadowMipLevels[
                                                      sampleIndex]
                                            : nullptr);
                        };
                        if (visibleAtScale(0.0f, nullptr) ||
                            !visibleAtScale(1.5f, nullptr)) {
                            continue;
                        }
                        float low = 0.0f;
                        float high = 1.5f;
                        for (unsigned iteration = 0u; iteration < 24u;
                             ++iteration) {
                            const float middle = (low + high) * 0.5f;
                            if (visibleAtScale(middle, nullptr)) {
                                high = middle;
                            } else {
                                low = middle;
                            }
                        }
                        if (high < 0.08f || low > 0.25f) continue;
                        std::uint32_t hit = InvalidIndex;
                        visibleAtScale(low, &hit);
                        const TraceTriangle *blocker =
                                hit != InvalidIndex && hit < bvh.Triangles().size()
                                ? &bvh.Triangles()[hit]
                                : nullptr;
                        std::fprintf(
                                stderr,
                                "standalone lightmap ambient bias threshold "
                                "sample=%zu threshold=%g cosine=%g dir=%g,%g,%g "
                                "hit=%u instance=%u triangle=%u\n",
                                sampleIndex, high, cosine,
                                ambientSamples[sampleIndex].x,
                                ambientSamples[sampleIndex].y,
                                ambientSamples[sampleIndex].z,
                                hit,
                                blocker != nullptr ? blocker->instanceIndex
                                                   : InvalidIndex,
                                blocker != nullptr
                                        ? blocker->sourceTriangleIndex
                                        : InvalidIndex);
                    }
                }
            }
            if (!directionalTraceOnly &&
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_RASTER_CENTER_SWEEP") !=
                        nullptr) {
                constexpr std::array<float, 5u> RasterCenters{
                        0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
                for (const float rasterCenter : RasterCenters) {
                    float rasterBlockedWeight = 0.0f;
                    unsigned rasterBlockedRays = 0u;
                    for (std::size_t sampleIndex = 0u;
                         sampleIndex < ambientSamples.size(); ++sampleIndex) {
                        const Vec3 incoming = ambientSamples[sampleIndex] * -1.0f;
                        const float cosine =
                                std::max(0.0f, Dot(record.normal, incoming));
                        if (cosine <= 0.0f) continue;
                        if (!NativeShadowVisible(
                                    bvh, ambientShadowProjections[sampleIndex],
                                    record.position, nullptr,
                                    ambientIncludesRootVpackerCell, 0, 0, true,
                                    ambientUsesVpacker,
                                    diagnosticExcludeReceiverInstance
                                            ? record.chart : InvalidIndex,
                                    rasterCenter,
                                    ambientUsesVpacker ? &scene : nullptr,
                                    ambientUsesVpacker
                                            ? &ambientShadowMipLevels[
                                                      sampleIndex]
                                            : nullptr)) {
                            rasterBlockedWeight += cosine;
                            ++rasterBlockedRays;
                        }
                    }
                    const float rasterBase = ambientSamples.empty()
                            ? 0.0f
                            : (totalWeight - rasterBlockedWeight) * 4.0f /
                                    static_cast<float>(ambientSamples.size());
                    const float rasterOut = std::pow(
                            std::clamp(rasterBase, 0.0f, 1.0f),
                            options.ambientPower);
                    std::fprintf(
                            stderr,
                            "standalone lightmap ambient raster-center sweep "
                            "center=%g blocked=%u/%u weight=%g base=%g out=%g "
                            "byte=%u\n",
                            rasterCenter, rasterBlockedRays, candidateRays,
                            rasterBlockedWeight, rasterBase, rasterOut,
                            static_cast<unsigned>(ToByte(rasterOut)));
                }
            }
            unsigned directionalVisible = 0u;
            unsigned directionalVisibleWithoutReceiverBias = 0u;
            unsigned directionalRayVisible = 0u;
            float directionalRayDistanceMin =
                    std::numeric_limits<float>::infinity();
            float directionalRayDistanceMax = 0.0f;
            float directionalEdgeMarginMin =
                    std::numeric_limits<float>::infinity();
            float directionalEdgeMarginMax = 0.0f;
            unsigned directionalEdgeMarginHalfPixel = 0u;
            unsigned directionalEdgeMarginOnePixel = 0u;
            float directionalSlopeBiasMin =
                    std::numeric_limits<float>::infinity();
            float directionalSlopeBiasMax = 0.0f;
            unsigned directionalSlopeBiasNonZero = 0u;
            std::unordered_map<std::uint32_t, unsigned> directionalHits;
            std::unordered_map<std::uint32_t, unsigned> directionalRayHits;
            std::unordered_map<std::uint64_t, unsigned>
                    directionalTriangleHits;
            std::unordered_map<std::uint64_t, unsigned>
                    directionalRayTriangleHits;
            const bool diagnosticDynamicStaticGridMips =
                    std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_DYNAMIC_STATICGRID_MIPS") !=
                    nullptr;
            unsigned directionalVisibleDynamicStaticGridMips = 0u;
            std::vector<std::uint64_t> dynamicMipLevelSelections;
            if (diagnosticDynamicStaticGridMips) {
                std::size_t maximumLevelCount = 0u;
                for (const auto &selector : scene.mipSelectors) {
                    maximumLevelCount = std::max(
                            maximumLevelCount,
                            selector.levelFarDistances.size());
                }
                dynamicMipLevelSelections.assign(maximumLevelCount, 0u);
            }
            for (std::size_t sampleIndex = 0u;
                 sampleIndex < directionalSamples.size(); ++sampleIndex) {
                std::vector<std::uint32_t> activeShadowMipLevels;
                if (diagnosticDynamicStaticGridMips) {
                    activeShadowMipLevels.assign(
                            scene.mipSelectors.size(), 0u);
                    const NativeShadowProjection &projection =
                            directionalShadowProjections[sampleIndex];
                    for (std::size_t selectorIndex = 0u;
                         selectorIndex < scene.mipSelectors.size();
                         ++selectorIndex) {
                        const auto &selector = scene.mipSelectors[selectorIndex];
                        const std::size_t levelCount =
                                selector.levelFarDistances.size();
                        if (!selector.hasBounds || levelCount <= 1u) continue;
                        const Vec3 minimum = ToVec3(selector.boundsMin);
                        const Vec3 maximum = ToVec3(selector.boundsMax);
                        const Vec3 center = (minimum + maximum) * 0.5f;
                        const Vec3 half = (maximum - minimum) * 0.5f;
                        const float centerDepth = Dot(
                                center - projection.center, projection.dov);
                        const float radius = Length(half);
                        // CHmsZoneVPacker::CellAreAllMipLow computes
                        //   -plane(center) - projectedRadius
                        // and multiplies by the clipping-frustum depth scale
                        // before SetQualityFromMinZ. For PackLightMap's
                        // orthographic shadow camera this is the selector's
                        // nearest projected depth measured from the shadow
                        // near plane.
                        const float minimumDepth =
                                centerDepth - radius - projection.nearZ;
                        const std::uint32_t level = SelectPlugTreeVisualMipLevel(
                                selector.levelFarDistances, minimumDepth, 1.0f);
                        activeShadowMipLevels[selectorIndex] = level;
                        if (level < dynamicMipLevelSelections.size()) {
                            ++dynamicMipLevelSelections[level];
                        }
                    }
                    if (NativeShadowVisible(
                                bvh,
                                directionalShadowProjections[sampleIndex],
                                record.position, nullptr,
                                true, 0, 0, true,
                                directionalUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f, &scene, &activeShadowMipLevels)) {
                        ++directionalVisibleDynamicStaticGridMips;
                    }
                }
                NativeShadowProjection unbiasedProjection =
                        directionalShadowProjections[sampleIndex];
                unbiasedProjection.receiverDepthBias = 0.0f;
                if (NativeShadowVisible(
                            bvh, unbiasedProjection, record.position,
                            nullptr, true, 0, 0, true,
                            directionalUsesVpacker,
                            diagnosticExcludeReceiverInstance
                                    ? record.chart : InvalidIndex,
                            0.5f,
                            directionalUsesVpacker ? &scene : nullptr,
                            directionalUsesVpacker
                                    ? &directionalShadowMipLevels[sampleIndex]
                                    : nullptr)) {
                    ++directionalVisibleWithoutReceiverBias;
                }
                std::uint32_t hit = InvalidIndex;
                const bool shadowVisible = NativeShadowVisible(
                        bvh, directionalShadowProjections[sampleIndex],
                        record.position, &hit, true,
                        0, 0, true,
                        directionalUsesVpacker,
                        diagnosticExcludeReceiverInstance
                                ? record.chart : InvalidIndex,
                        0.5f,
                        directionalUsesVpacker ? &scene : nullptr,
                        directionalUsesVpacker
                                ? &directionalShadowMipLevels[sampleIndex]
                                : nullptr);
                if (traceSampleVisibility) {
                    const auto &projection =
                            directionalShadowProjections[sampleIndex];
                    const Vec3 receiver = NativeShadowLightSpace(
                            projection, record.position);
                    const Vec2 texturePixel = NativeShadowTexturePixel(
                            projection, record.position);
                    const auto textureRows =
                            NativeOrthographicShadowTextureRows(projection);
                    const float receiverDepth = NativeShaderDp4(
                            record.position,
                            {textureRows[2u].x, textureRows[2u].y,
                             textureRows[2u].z},
                            textureRows[2u].w);
                    std::uint32_t tracedHit = InvalidIndex;
                    const float shadowDepth = NativeShadowSampleDepth(
                            bvh, projection,
                            static_cast<int>(std::floor(texturePixel.x)),
                            static_cast<int>(std::floor(texturePixel.y)), true,
                            true, directionalUsesVpacker,
                            diagnosticExcludeReceiverInstance
                                    ? record.chart : InvalidIndex,
                            0.5f,
                            directionalUsesVpacker ? &scene : nullptr,
                            directionalUsesVpacker
                                    ? &directionalShadowMipLevels[sampleIndex]
                                    : nullptr,
                            &tracedHit);
                    std::fprintf(
                            stderr,
                            "standalone lightmap sample visibility "
                            "kind=directional index=%zu visible=%u hit=%u "
                            "pixel=%a,%a depth=%a/%a light=%a,%a,%a "
                            "center=%a,%a,%a half=%a,%a nearFar=%a,%a\n",
                            sampleIndex, shadowVisible ? 1u : 0u, tracedHit,
                            static_cast<double>(texturePixel.x),
                            static_cast<double>(texturePixel.y),
                            static_cast<double>(receiverDepth),
                            static_cast<double>(shadowDepth),
                            static_cast<double>(receiver.x),
                            static_cast<double>(receiver.y),
                            static_cast<double>(receiver.z),
                            static_cast<double>(projection.center.x),
                            static_cast<double>(projection.center.y),
                            static_cast<double>(projection.center.z),
                            static_cast<double>(projection.halfX),
                            static_cast<double>(projection.halfY),
                            static_cast<double>(projection.nearZ),
                            static_cast<double>(projection.farZ));
                }
                if (hit != InvalidIndex && hit < bvh.Triangles().size()) {
                    const float slopeBias = NativeShadowCasterSlopeBias(
                            directionalShadowProjections[sampleIndex],
                            bvh.Triangles()[hit]);
                    directionalSlopeBiasMin = std::min(
                            directionalSlopeBiasMin, slopeBias);
                    directionalSlopeBiasMax = std::max(
                            directionalSlopeBiasMax, slopeBias);
                    if (slopeBias > 0.0f) ++directionalSlopeBiasNonZero;
                }
                if (shadowVisible) {
                    ++directionalVisible;
                } else if (hit != InvalidIndex && hit < bvh.Triangles().size()) {
                    const float edgeMargin =
                            NativeShadowProjectedEdgeMarginPixels(
                                    directionalShadowProjections[sampleIndex],
                                    bvh.Triangles()[hit], record.position);
                    directionalEdgeMarginMin = std::min(
                            directionalEdgeMarginMin, edgeMargin);
                    directionalEdgeMarginMax = std::max(
                            directionalEdgeMarginMax, edgeMargin);
                    if (edgeMargin < 0.5f) ++directionalEdgeMarginHalfPixel;
                    if (edgeMargin < 1.0f) ++directionalEdgeMarginOnePixel;
                    const TraceTriangle &blocker = bvh.Triangles()[hit];
                    ++directionalHits[blocker.instanceIndex];
                    ++directionalTriangleHits[
                            (static_cast<std::uint64_t>(blocker.instanceIndex)
                             << 32u) |
                             blocker.sourceTriangleIndex];
                }
                float rayDistance = 100000.0f;
                std::uint32_t rayHit = InvalidIndex;
                if (!bvh.NearestIntersection(
                            record.position, directionalSamples[sampleIndex],
                            0.001f, 100000.0f, &rayDistance, &rayHit)) {
                    ++directionalRayVisible;
                } else if (rayHit != InvalidIndex &&
                           rayHit < bvh.Triangles().size()) {
                    directionalRayDistanceMin = std::min(
                            directionalRayDistanceMin, rayDistance);
                    directionalRayDistanceMax = std::max(
                            directionalRayDistanceMax, rayDistance);
                    const TraceTriangle &blocker = bvh.Triangles()[rayHit];
                    ++directionalRayHits[blocker.instanceIndex];
                    ++directionalRayTriangleHits[
                            (static_cast<std::uint64_t>(blocker.instanceIndex)
                             << 32u) |
                            blocker.sourceTriangleIndex];
                }
            }
            if (diagnosticDynamicStaticGridMips) {
                std::fprintf(
                        stderr,
                        "standalone lightmap dynamic-staticgrid-mips "
                        "visible=%u/%zu selections=",
                        directionalVisibleDynamicStaticGridMips,
                        directionalSamples.size());
                for (std::size_t level = 0u;
                     level < dynamicMipLevelSelections.size(); ++level) {
                    std::fprintf(
                            stderr, "%s%zu:%llu", level == 0u ? "" : ",",
                            level,
                            static_cast<unsigned long long>(
                                    dynamicMipLevelSelections[level]));
                }
                std::fputc('\n', stderr);
            }
            if (std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_SHADOW_OFFSETS") !=
                nullptr) {
                unsigned visibleWithoutSlope = 0u;
                unsigned visibleWithoutSlopeOrReceiverBias = 0u;
                for (std::size_t sampleIndex = 0u;
                     sampleIndex < directionalSamples.size(); ++sampleIndex) {
                    if (NativeShadowVisible(
                                bvh,
                                directionalShadowProjections[sampleIndex],
                                record.position, nullptr,
                                true, 0, 0,
                                false, directionalUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f,
                                directionalUsesVpacker ? &scene : nullptr,
                                directionalUsesVpacker
                                        ? &directionalShadowMipLevels[
                                                  sampleIndex]
                                        : nullptr)) {
                        ++visibleWithoutSlope;
                    }
                    NativeShadowProjection projection =
                            directionalShadowProjections[sampleIndex];
                    projection.receiverDepthBias = 0.0f;
                    if (NativeShadowVisible(
                                bvh, projection, record.position, nullptr,
                                true, 0, 0, false,
                                directionalUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f,
                                directionalUsesVpacker ? &scene : nullptr,
                                directionalUsesVpacker
                                        ? &directionalShadowMipLevels[
                                                  sampleIndex]
                                        : nullptr)) {
                        ++visibleWithoutSlopeOrReceiverBias;
                    }
                }
                std::fprintf(
                        stderr,
                        "standalone lightmap shadow bias variants "
                        "noSlope=%u/%zu noSlopeNoReceiver=%u/%zu\n",
                        visibleWithoutSlope, directionalSamples.size(),
                        visibleWithoutSlopeOrReceiverBias,
                        directionalSamples.size());
                for (int offsetY = -3; offsetY <= 3; ++offsetY) {
                    for (int offsetX = -3; offsetX <= 3; ++offsetX) {
                        unsigned visible = 0u;
                        for (std::size_t sampleIndex = 0u;
                             sampleIndex < directionalSamples.size();
                             ++sampleIndex) {
                            if (NativeShadowVisible(
                                        bvh,
                                        directionalShadowProjections[
                                                sampleIndex],
                                        record.position, nullptr,
                                        true,
                                        offsetX, offsetY, true,
                                        directionalUsesVpacker,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        directionalUsesVpacker ? &scene : nullptr,
                                        directionalUsesVpacker
                                                ? &directionalShadowMipLevels[
                                                          sampleIndex]
                                                : nullptr)) {
                                ++visible;
                            }
                        }
                        std::fprintf(
                                stderr,
                                "standalone lightmap shadow offset x=%d y=%d "
                                "visible=%u/%zu\n",
                                offsetX, offsetY, visible,
                                directionalSamples.size());
                    }
                }
            }
            const float ambientBase = ambientSamples.empty()
                    ? 0.0f : (totalWeight - blockedWeight) * 4.0f /
                            static_cast<float>(ambientSamples.size());
            const float directionalBase = directionalSamples.empty()
                    ? 0.0f : static_cast<float>(directionalVisible) /
                            static_cast<float>(directionalSamples.size());
            float receiverBiasMin = std::numeric_limits<float>::infinity();
            float receiverBiasMax = 0.0f;
            float depthRangeMin = std::numeric_limits<float>::infinity();
            float depthRangeMax = 0.0f;
            float receiverBiasWorldMin =
                    std::numeric_limits<float>::infinity();
            float receiverBiasWorldMax = 0.0f;
            for (const auto &projection : directionalShadowProjections) {
                const float depthRange = projection.farZ - projection.nearZ;
                const float biasWorld =
                        projection.receiverDepthBias * depthRange;
                receiverBiasMin = std::min(
                        receiverBiasMin, projection.receiverDepthBias);
                receiverBiasMax = std::max(
                        receiverBiasMax, projection.receiverDepthBias);
                depthRangeMin = std::min(depthRangeMin, depthRange);
                depthRangeMax = std::max(depthRangeMax, depthRange);
                receiverBiasWorldMin = std::min(
                        receiverBiasWorldMin, biasWorld);
                receiverBiasWorldMax = std::max(
                        receiverBiasWorldMax, biasWorld);
            }
            std::vector<std::pair<std::uint32_t, std::pair<unsigned, float>>>
                    sortedHits(hits.begin(), hits.end());
            std::sort(sortedHits.begin(), sortedHits.end(),
                      [](const auto &left, const auto &right) {
                          return left.second.second > right.second.second;
                      });
            std::fprintf(stderr,
                         "standalone lightmap trace instance=%zu texel=%u,%u "
                         "chart=%u pos=%g,%g,%g normal=%g,%g,%g rays=%u "
                         "weight=%g blockedWeight=%g selfBlockedRays=%u "
                         "selfBlockedWeight=%g ambientBase=%g ambientOut=%g "
                         "dirVisible=%u/%zu "
                         "dirVisibleNoBias=%u/%zu "
                         "rayVisible=%u/%zu "
                         "rayDistance=%g..%g dirBase=%g dirOut=%g "
                         "receiverBias=%g..%g edgeMargin=%g..%g "
                         "edgeLtHalf=%u edgeLtOne=%u depthRange=%g..%g "
                         "biasWorld=%g..%g slopeBias=%g..%g nonZero=%u\n",
                         instanceIndex, x, y, record.chart,
                         record.position.x, record.position.y, record.position.z,
                         record.normal.x, record.normal.y, record.normal.z,
                         candidateRays, totalWeight, blockedWeight,
                         selfBlockedRays, selfBlockedWeight, ambientBase,
                         std::pow(std::clamp(ambientBase, 0.0f, 1.0f),
                                  options.ambientPower),
                         directionalVisible, directionalSamples.size(),
                         directionalVisibleWithoutReceiverBias,
                         directionalSamples.size(),
                         directionalRayVisible, directionalSamples.size(),
                         std::isfinite(directionalRayDistanceMin)
                                 ? directionalRayDistanceMin : 0.0f,
                         directionalRayDistanceMax,
                         directionalBase,
                         std::pow(std::clamp(directionalBase, 0.0f, 1.0f),
                                  options.directionalPower),
                         std::isfinite(receiverBiasMin) ? receiverBiasMin : 0.0f,
                         receiverBiasMax,
                         std::isfinite(directionalEdgeMarginMin)
                                 ? directionalEdgeMarginMin : 0.0f,
                         directionalEdgeMarginMax,
                         directionalEdgeMarginHalfPixel,
                         directionalEdgeMarginOnePixel,
                         std::isfinite(depthRangeMin) ? depthRangeMin : 0.0f,
                         depthRangeMax,
                         std::isfinite(receiverBiasWorldMin)
                                 ? receiverBiasWorldMin : 0.0f,
                         receiverBiasWorldMax,
                         std::isfinite(directionalSlopeBiasMin)
                                 ? directionalSlopeBiasMin : 0.0f,
                         directionalSlopeBiasMax,
                         directionalSlopeBiasNonZero);
            const std::size_t reportCount = std::min<std::size_t>(
                    sortedHits.size(), 16u);
            for (std::size_t index = 0u; index < reportCount; ++index) {
                const auto &hit = sortedHits[index];
                const auto &blocker = scene.instances[hit.first];
                const auto &material = blocker.materialIndex < scene.materials.size()
                        ? scene.materials[blocker.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(stderr,
                             "standalone lightmap blocker rank=%zu instance=%u "
                             "rays=%u weight=%g cell=%u block=%s object=%s material=%s "
                             "shader=%s\n",
                             index, hit.first, hit.second.first, hit.second.second,
                             nativeVpackerCellLevels[hit.first],
                             blocker.provenance.blockName.c_str(),
                             blocker.provenance.sceneObjectId.c_str(),
                             material.sourcePath.c_str(), material.shaderPath.c_str());
            }
            std::vector<std::pair<std::uint32_t, unsigned>> sortedDirectionalHits(
                    directionalHits.begin(), directionalHits.end());
            std::sort(sortedDirectionalHits.begin(), sortedDirectionalHits.end(),
                      [](const auto &left, const auto &right) {
                          return left.second > right.second;
                      });
            const std::size_t directionalReportCount = std::min<std::size_t>(
                    sortedDirectionalHits.size(), 16u);
            for (std::size_t index = 0u;
                 index < directionalReportCount; ++index) {
                const auto &hit = sortedDirectionalHits[index];
                const auto &blocker = scene.instances[hit.first];
                std::fprintf(stderr,
                             "standalone lightmap directional blocker rank=%zu "
                             "instance=%u rays=%u staticVision=%u castsShadows=%u "
                             "lmOccluder=%u shadowTex=%u/%u visibleId=%08x "
                             "req=%08x block=%s object=%s material=%s\n",
                             index, hit.first, hit.second,
                             blocker.staticVisionCorpus ? 1u : 0u,
                             blocker.castsShadows ? 1u : 0u,
                             blocker.occluderForLightMap ? 1u : 0u,
                             blocker.shadowTexCastedCount,
                             blocker.shadowTexCastedEnabled ? 1u : 0u,
                             blocker.visibleId,
                             blocker.materialIndex < scene.materials.size()
                                     ? scene.materials[blocker.materialIndex]
                                               .shaderRequirementFlags
                                     : 0u,
                             blocker.provenance.blockName.c_str(),
                             blocker.provenance.sceneObjectId.c_str(),
                             blocker.materialIndex < scene.materials.size()
                                     ? scene.materials[blocker.materialIndex]
                                               .sourcePath.c_str()
                                     : "");
            }
            std::vector<std::pair<std::uint32_t, unsigned>>
                    sortedDirectionalRayHits(
                            directionalRayHits.begin(), directionalRayHits.end());
            std::sort(sortedDirectionalRayHits.begin(),
                      sortedDirectionalRayHits.end(),
                      [](const auto &left, const auto &right) {
                          return left.second > right.second;
                      });
            const std::size_t directionalRayReportCount =
                    std::min<std::size_t>(sortedDirectionalRayHits.size(), 16u);
            for (std::size_t index = 0u;
                 index < directionalRayReportCount; ++index) {
                const auto &hit = sortedDirectionalRayHits[index];
                const auto &blocker = scene.instances[hit.first];
                const auto &material = blocker.materialIndex < scene.materials.size()
                        ? scene.materials[blocker.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(stderr,
                             "standalone lightmap directional ray blocker "
                             "rank=%zu instance=%u rays=%u staticVision=%u "
                             "castsShadows=%u lmOccluder=%u shadowTex=%u/%u "
                             "visibleId=%08x "
                             "req=%08x "
                             "block=%s object=%s "
                             "material=%s\n",
                             index, hit.first, hit.second,
                             blocker.staticVisionCorpus ? 1u : 0u,
                             blocker.castsShadows ? 1u : 0u,
                             blocker.occluderForLightMap ? 1u : 0u,
                             blocker.shadowTexCastedCount,
                             blocker.shadowTexCastedEnabled ? 1u : 0u,
                             blocker.visibleId,
                             material.shaderRequirementFlags,
                             blocker.provenance.blockName.c_str(),
                             blocker.provenance.sceneObjectId.c_str(),
                             material.sourcePath.c_str());
            }
            const auto reportTriangleHits = [&](const char *label,
                                                const auto &triangleHits) {
                std::vector<std::pair<std::uint64_t, unsigned>> sorted(
                        triangleHits.begin(), triangleHits.end());
                std::sort(sorted.begin(), sorted.end(),
                          [](const auto &left, const auto &right) {
                              return left.second > right.second;
                          });
                const std::size_t count = std::min<std::size_t>(sorted.size(), 16u);
                for (std::size_t index = 0u; index < count; ++index) {
                    const std::uint32_t instanceIndex =
                            static_cast<std::uint32_t>(sorted[index].first >> 32u);
                    const std::uint32_t triangleIndex =
                            static_cast<std::uint32_t>(sorted[index].first);
                    std::fprintf(
                            stderr,
                            "standalone lightmap %s triangle rank=%zu "
                            "instance=%u triangle=%u rays=%u\n",
                            label, index, instanceIndex, triangleIndex,
                            sorted[index].second);
                }
            };
            reportTriangleHits("directional blocker", directionalTriangleHits);
            reportTriangleHits(
                    "directional ray blocker", directionalRayTriangleHits);
            if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ONLY") != nullptr &&
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_INSTANCE_BAKE") ==
                        nullptr) {
                SetDiagnostic(diagnostic, "standalone light-map trace-only stop");
                return false;
            }
    }

    const auto activeShadowTriangles = [&](bool vpackerOnly,
                                           bool includeRootVpackerCell,
                                           bool highestDetailOnly = true) {
        return NativeActiveShadowTriangles(bvh.Triangles(), scene,
                vpackerOnly, includeRootVpackerCell, highestDetailOnly);
    };
    TriangleBvh ambientBvh(activeShadowTriangles(
            ambientUsesVpacker, ambientIncludesRootVpackerCell), true, traceOnCpu);
    std::optional<TriangleBvh> distinctDirectionalBvh;
    const bool sharedShadowBvh =
            ambientUsesVpacker == directionalUsesVpacker &&
            ambientIncludesRootVpackerCell;
    if (!sharedShadowBvh) {
        distinctDirectionalBvh.emplace(
                activeShadowTriangles(directionalUsesVpacker, true), true, traceOnCpu);
    }
    const TriangleBvh &directionalBvh = sharedShadowBvh
            ? ambientBvh : *distinctDirectionalBvh;

    struct LocalLight {
        const sandbox::PhysicsSandboxRenderLight *source = nullptr;
        std::vector<Vec3> samplePositions;
        std::vector<NativeSpotShadowProjection> spotShadowProjections;
        std::vector<std::vector<std::uint32_t>> spotShadowMipLevels;
        std::unordered_map<std::uint32_t, std::uint32_t>
                spotReceiverFirstSample;
    };
    struct LocalLightCell {
        int x = 0;
        int y = 0;
        int z = 0;

        bool operator==(const LocalLightCell &other) const {
            return x == other.x && y == other.y && z == other.z;
        }
    };
    struct LocalLightCellHash {
        std::size_t operator()(const LocalLightCell &cell) const {
            std::size_t value = std::hash<int>{}(cell.x);
            value ^= std::hash<int>{}(cell.y) + 0x9e3779b9u +
                    (value << 6u) + (value >> 2u);
            value ^= std::hash<int>{}(cell.z) + 0x9e3779b9u +
                    (value << 6u) + (value >> 2u);
            return value;
        }
    };
    static constexpr float LocalLightCellSize = 32.0f;
    std::vector<LocalLight> localLights;
    std::vector<std::uint32_t> globalLocalLights;
    std::unordered_map<LocalLightCell, std::vector<std::uint32_t>,
                       LocalLightCellHash> localLightCells;
    std::optional<TriangleBvh> localShadowBvh;
    std::vector<std::uint32_t> localShadowMipLevels;
    std::optional<std::uint32_t> diagnosticLocalLightIndex;
    const char *onlyLocalSource =
            std::getenv("FOREVERVIEWER_LIGHTMAP_ONLY_LOCAL_SOURCE");
    const bool ignoreLocalReceiverInstance = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_IGNORE_LOCAL_RECEIVER_INSTANCE") !=
            nullptr;
    if (!options.ambientDirectionalAsRedGreen &&
        std::getenv("FOREVERVIEWER_LIGHTMAP_DISABLE_LOCAL_LIGHTS") ==
                nullptr) {
        // Accepted lights in scene order; each one's samples, receiver
        // bounds and projections are built on the workers, then the lights
        // are registered in that order.
        std::vector<const sandbox::PhysicsSandboxRenderLight *> acceptedLights;
        for (const auto &light : scene.lights) {
            if (!light.visible || light.dynamicVehicle ||
                !HighestDetailLight(light) || (light.flags & 1u) == 0u ||
                !(light.radius > 0.0f) ||
                (light.type != sandbox::PhysicsSandboxRenderLightType::Ball &&
                 light.type != sandbox::PhysicsSandboxRenderLightType::Spot)) {
                continue;
            }
            if (onlyLocalSource != nullptr &&
                light.sourcePath.find(onlyLocalSource) == std::string::npos) {
                continue;
            }
            const Vec3 position = ToVec3(light.position);
            const Vec3 radius{light.radius, light.radius, light.radius};
            const Aabb lightBounds{position - radius, position + radius};
            if (!BoundsIntersect(lightBounds, shadowVolumeBounds)) continue;

            acceptedLights.push_back(&light);
        }
        const auto buildLocalLight = [&](const sandbox::PhysicsSandboxRenderLight &light) {
            const Vec3 position = ToVec3(light.position);
            LocalLight local;
            local.source = &light;
            if (light.type == sandbox::PhysicsSandboxRenderLightType::Spot &&
                light.imageRadius >= 0.0099999998f &&
                options.pointLightSampleCount > 3u) {
                const std::uint32_t side = NativeSpotSampleGridSide(
                        options.pointLightSampleCount);
                if (side > 1u) {
                    local.samplePositions.reserve(side * side);
                    for (std::uint32_t y = 0u; y < side; ++y) {
                        for (std::uint32_t x = 0u; x < side; ++x) {
                            local.samplePositions.push_back(
                                    NativeSpotSamplePosition(
                                            light, side, x, y));
                        }
                    }
                }
            }
            if (local.samplePositions.empty()) {
                local.samplePositions.push_back(position);
            }
            if (light.type == sandbox::PhysicsSandboxRenderLightType::Spot) {
                local.spotShadowProjections.reserve(
                        local.samplePositions.size());
                local.spotShadowMipLevels.reserve(
                        local.samplePositions.size());
                NativeAlignedBox accumulatedReceiverBounds;
                std::unordered_set<const NativeVpackerCullObject *>
                        accumulatedReceiverObjects;
                for (const Vec3 &samplePosition : local.samplePositions) {
                    std::unordered_set<std::uint32_t> sampleReceiverInstances;
                    const NativeAlignedBox sampleReceiverAlignedBounds =
                            NativeSpotReceiverBounds(
                            nativeVpackerCullScene, light, samplePosition,
                            &sampleReceiverInstances,
                            &accumulatedReceiverBounds,
                            &accumulatedReceiverObjects);
                    const Aabb sampleReceiverBounds =
                            sampleReceiverAlignedBounds.ToAabb();
                    const Aabb accumulatedReceiverAabb =
                            accumulatedReceiverBounds.ToAabb();
                    const std::uint32_t sampleIndex =
                            static_cast<std::uint32_t>(
                                    local.spotShadowProjections.size());
                    for (const std::uint32_t instanceIndex :
                         sampleReceiverInstances) {
                        local.spotReceiverFirstSample.try_emplace(
                                instanceIndex, sampleIndex);
                    }
                    // RenderLightSpotMulti resets CullTreesHq for its first
                    // sample only. Later samples union each newly culled
                    // object directly into the retained center/half box.
                    local.spotShadowProjections.push_back(
                            BuildNativeSpotShadowProjection(
                                    light, samplePosition,
                                    accumulatedReceiverBounds, options.shadowMapSize));
                    local.spotShadowMipLevels.push_back(
                            NativeSpotShadowMipLevels(
                                    scene,
                                    local.spotShadowProjections.back()));
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") !=
                                nullptr &&
                        light.sourcePath.find("StadiumspotCP") !=
                                std::string::npos &&
                        ((samplePosition.x > 539.0f &&
                          samplePosition.x < 544.0f &&
                          samplePosition.y > 92.0f &&
                          samplePosition.y < 96.0f) ||
                         (std::fabs(samplePosition.x - 237.281921f) < 0.001f &&
                          std::fabs(samplePosition.y - 47.591087f) < 0.001f &&
                          std::fabs(samplePosition.z - 665.902832f) < 0.001f))) {
                        const auto &projection =
                                local.spotShadowProjections.back();
                        std::fprintf(
                                stderr,
                                "standalone CP projection sample=%g,%g,%g "
                                "sampleBounds=%g,%g,%g:%g,%g,%g "
                                "accumulated=%g,%g,%g:%g,%g,%g "
                                "axes=%g,%g,%g;%g,%g,%g;%g,%g,%g "
                                "slopes=%g,%g,%g,%g near=%g far=%g\n",
                                samplePosition.x, samplePosition.y,
                                samplePosition.z,
                                sampleReceiverBounds.minimum.x,
                                sampleReceiverBounds.minimum.y,
                                sampleReceiverBounds.minimum.z,
                                sampleReceiverBounds.maximum.x,
                                sampleReceiverBounds.maximum.y,
                                sampleReceiverBounds.maximum.z,
                                accumulatedReceiverAabb.minimum.x,
                                accumulatedReceiverAabb.minimum.y,
                                accumulatedReceiverAabb.minimum.z,
                                accumulatedReceiverAabb.maximum.x,
                                accumulatedReceiverAabb.maximum.y,
                                accumulatedReceiverAabb.maximum.z,
                                projection.side.x, projection.side.y,
                                projection.side.z, projection.up.x,
                                projection.up.y, projection.up.z,
                                projection.dov.x, projection.dov.y,
                                projection.dov.z, projection.leftSlope,
                                projection.rightSlope,
                                projection.bottomSlope,
                                projection.topSlope, projection.nearZ,
                                projection.farZ);
                    }
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") !=
                                nullptr &&
                        light.sourcePath.find("StadiumspotBig") !=
                                std::string::npos &&
                        local.spotShadowProjections.size() ==
                                local.samplePositions.size()) {
                        const auto &projection =
                                local.spotShadowProjections.back();
                        std::fprintf(
                                stderr,
                                "standalone RGB final Big receiver sample="
                                "%g,%g,%g sampleBounds=%g,%g,%g:%g,%g,%g "
                                "accumulated=%g,%g,%g:%g,%g,%g near=%g "
                                "far=%g\n",
                                samplePosition.x, samplePosition.y,
                                samplePosition.z,
                                sampleReceiverBounds.minimum.x,
                                sampleReceiverBounds.minimum.y,
                                sampleReceiverBounds.minimum.z,
                                sampleReceiverBounds.maximum.x,
                                sampleReceiverBounds.maximum.y,
                                sampleReceiverBounds.maximum.z,
                                accumulatedReceiverAabb.minimum.x,
                                accumulatedReceiverAabb.minimum.y,
                                accumulatedReceiverAabb.minimum.z,
                                accumulatedReceiverAabb.maximum.x,
                                accumulatedReceiverAabb.maximum.y,
                                accumulatedReceiverAabb.maximum.z,
                                projection.nearZ, projection.farZ);
                    }
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
                        light.sourcePath.find("StadePodium") !=
                                std::string::npos &&
                        local.spotShadowProjections.size() == 1u) {
                        const auto &projection =
                                local.spotShadowProjections.back();
                        std::fprintf(
                                stderr,
                                "standalone RGB spot projection pos=%g,%g,%g "
                                "receiver=%g,%g,%g:%g,%g,%g near=%g far=%g "
                                "invRange=%g valid=%u path=%s\n",
                                samplePosition.x, samplePosition.y,
                                samplePosition.z,
                                accumulatedReceiverAabb.minimum.x,
                                accumulatedReceiverAabb.minimum.y,
                                accumulatedReceiverAabb.minimum.z,
                                accumulatedReceiverAabb.maximum.x,
                                accumulatedReceiverAabb.maximum.y,
                                accumulatedReceiverAabb.maximum.z,
                                projection.nearZ,
                                projection.farZ,
                                projection.inverseDepthRange,
                                projection.valid ? 1u : 0u,
                                light.sourcePath.c_str());
                    }
                }
            }
            return local;
        };
        std::vector<LocalLight> builtLights(acceptedLights.size());
        {
            // Traced diagnostics print per light: keep them in order.
            const bool serialLights = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") != nullptr ||
                    std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr;
            std::uint32_t lightThreads = options.threadCount != 0u
                    ? options.threadCount : std::max(1u, std::thread::hardware_concurrency());
            lightThreads = std::clamp<std::uint32_t>(lightThreads, 1u, 64u);
            std::atomic<std::size_t> nextLight{0u};
            const auto work = [&]() {
                for (std::size_t index = nextLight.fetch_add(1u); index < acceptedLights.size();
                     index = nextLight.fetch_add(1u)) {
                    builtLights[index] = buildLocalLight(*acceptedLights[index]);
                }
            };
            if (!serialLights && lightThreads > 1u && acceptedLights.size() > 1u) {
                ParallelExecutor lightExecutor(lightThreads);
                lightExecutor.Run(work);
            } else {
                work();
            }
        }
        for (std::size_t built = 0u; built < builtLights.size(); ++built) {
            const auto &light = *acceptedLights[built];
            const Vec3 position = ToVec3(light.position);
            localLights.push_back(std::move(builtLights[built]));
            const std::uint32_t localIndex =
                    static_cast<std::uint32_t>(localLights.size() - 1u);
            if (light.radius > 128.0f) {
                globalLocalLights.push_back(localIndex);
            } else {
                const float extent = light.radius + light.imageRadius;
                const auto cell = [](float value) {
                    return static_cast<int>(std::floor(
                            value / LocalLightCellSize));
                };
                const int minimumX = cell(position.x - extent);
                const int minimumY = cell(position.y - extent);
                const int minimumZ = cell(position.z - extent);
                const int maximumX = cell(position.x + extent);
                const int maximumY = cell(position.y + extent);
                const int maximumZ = cell(position.z + extent);
                for (int z = minimumZ; z <= maximumZ; ++z) {
                    for (int y = minimumY; y <= maximumY; ++y) {
                        for (int x = minimumX; x <= maximumX; ++x) {
                            localLightCells[{x, y, z}].push_back(localIndex);
                        }
                    }
                }
            }
        }
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_LIST_LOCAL_LIGHTS") != nullptr) {
            for (std::size_t index = 0u; index < localLights.size(); ++index) {
                const auto &local = localLights[index];
                const auto &light = *local.source;
                std::fprintf(stderr, "standalone local light %zu type=%s radius=%g samples=%zu "
                        "position=%g,%g,%g source=%s\n", index,
                        light.type == sandbox::PhysicsSandboxRenderLightType::Spot ? "spot" : "ball",
                        light.radius, local.samplePositions.size(), light.position.x, light.position.y,
                        light.position.z, light.sourcePath.c_str());
            }
        }
        if (std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") !=
            nullptr) {
            SetDiagnostic(diagnostic,
                          "standalone local-light projections traced");
            return false;
        }
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_DISABLE_LOCAL_SHADOWS") ==
            nullptr) {
            // Shadow_RenderCaster takes the VPacker path while the aggregate
            // shadow state is exactly one. Local lights use the same forced
            // shadow bitmap as the directional pass, so they must not fall
            // back to the much broader StaticVision corpus set here.
            // The local-light volume sets shadow flag 0x400. That becomes
            // RenderStaticTrees' category selector 1, for which CullObjects
            // deliberately skips the root VPacker cell.
            // Unlike forced-HQ orthographic casters, a spot keeps every
            // level here and selects the active member per sample below.
            localShadowBvh.emplace(
                    activeShadowTriangles(true, false, false), true, traceOnCpu);
        }
        localShadowMipLevels.assign(scene.mipSelectors.size(), 0u);
        if (const char *position = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_LIGHT_POSITION")) {
            Vec3 target;
            if (std::sscanf(position, "%f,%f,%f", &target.x, &target.y,
                            &target.z) == 3 && !localLights.empty()) {
                float nearest = std::numeric_limits<float>::infinity();
                for (std::uint32_t index = 0u; index < localLights.size();
                     ++index) {
                    const float distance = LengthSquared(
                            ToVec3(localLights[index].source->position) -
                            target);
                    if (distance < nearest) {
                        nearest = distance;
                        diagnosticLocalLightIndex = index;
                    }
                }
                const auto &selected =
                        localLights[*diagnosticLocalLightIndex];
                std::fprintf(
                        stderr,
                        "standalone RGB isolated local light=%u "
                        "position=%g,%g,%g samples=%zu source=%s\n",
                        *diagnosticLocalLightIndex,
                        selected.source->position.x,
                        selected.source->position.y,
                        selected.source->position.z,
                        selected.samplePositions.size(),
                        selected.source->sourcePath.c_str());
                std::fprintf(
                        stderr,
                        "standalone RGB isolated direction=%g,%g,%g "
                        "cosines=%g,%g radius=%g imageRadius=%g "
                        "basisX=%.9g,%.9g,%.9g basisY=%.9g,%.9g,%.9g\n",
                        selected.source->direction.x,
                        selected.source->direction.y,
                        selected.source->direction.z,
                        selected.source->innerCosine,
                        selected.source->outerCosine,
                        selected.source->radius,
                        selected.source->imageRadius,
                        selected.source->worldTransform.basisX.x,
                        selected.source->worldTransform.basisX.y,
                        selected.source->worldTransform.basisX.z,
                        selected.source->worldTransform.basisY.x,
                        selected.source->worldTransform.basisY.y,
                        selected.source->worldTransform.basisY.z);
            }
        }
        if (const char *shadowCapture = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_SHADOW_CAPTURE")) {
            std::size_t targetSample = 0u;
            if (const char *sample = std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_SHADOW_INDEX")) {
                char *end = nullptr;
                const unsigned long parsed = std::strtoul(sample, &end, 10);
                if (end != sample && *end == '\0') {
                    targetSample = static_cast<std::size_t>(parsed);
                }
            }
            std::optional<Vec3> targetPosition;
            if (const char *position = std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_SHADOW_POSITION")) {
                Vec3 parsed;
                if (std::sscanf(position, "%f,%f,%f", &parsed.x, &parsed.y,
                                &parsed.z) == 3) {
                    targetPosition = parsed;
                }
            }
            const LocalLight *capturedLight = nullptr;
            std::size_t capturedLocalSample = 0u;
            std::size_t flattenedSample = 0u;
            float nearestTargetDistance =
                    std::numeric_limits<float>::infinity();
            for (const LocalLight &light : localLights) {
                for (std::size_t sampleIndex = 0u;
                     sampleIndex < light.samplePositions.size();
                     ++sampleIndex) {
                    const float targetDistance = targetPosition.has_value()
                            ? LengthSquared(light.samplePositions[sampleIndex] -
                                            *targetPosition)
                            : (flattenedSample + sampleIndex == targetSample
                                       ? 0.0f
                                       : std::numeric_limits<float>::infinity());
                    if (targetDistance < nearestTargetDistance) {
                        nearestTargetDistance = targetDistance;
                        capturedLight = &light;
                        capturedLocalSample = sampleIndex;
                        targetSample = flattenedSample + sampleIndex;
                    }
                }
                flattenedSample += light.samplePositions.size();
            }
            if (capturedLight == nullptr || !localShadowBvh.has_value() ||
                capturedLight->source->type != sandbox::
                        PhysicsSandboxRenderLightType::Spot) {
                SetDiagnostic(diagnostic,
                              "standalone local shadow capture index is invalid");
                return false;
            }
            const std::uint32_t ShadowSize = options.shadowMapSize;
            const NativeSpotShadowProjection &projection =
                    capturedLight->spotShadowProjections[capturedLocalSample];
            const std::vector<std::uint32_t> &mipLevels =
                    capturedLight->spotShadowMipLevels[capturedLocalSample];
            std::vector<float> depths(
                    static_cast<std::size_t>(ShadowSize) * ShadowSize, 1.0f);
            std::vector<std::uint32_t> shadowHits(depths.size(), InvalidIndex);
            std::atomic<std::size_t> nextShadowRow{0u};
            const std::uint32_t shadowThreadCount = std::clamp(
                    std::thread::hardware_concurrency(), 1u, 64u);
            const auto shadowWorker = [&]() {
                for (;;) {
                    const std::size_t y = nextShadowRow.fetch_add(1u);
                    if (y >= ShadowSize) break;
                    for (std::uint32_t x = 0u; x < ShadowSize; ++x) {
                        const std::size_t pixel = y * ShadowSize + x;
                        depths[pixel] = NativeSpotShadowSampleDepth(
                                *localShadowBvh, projection,
                                static_cast<int>(x), static_cast<int>(y),
                                scene, mipLevels, InvalidIndex,
                                &shadowHits[pixel]);
                    }
                }
            };
            std::vector<std::thread> shadowWorkers;
            shadowWorkers.reserve(shadowThreadCount);
            for (std::uint32_t thread = 0u; thread < shadowThreadCount;
                 ++thread) {
                shadowWorkers.emplace_back(shadowWorker);
            }
            for (std::thread &thread : shadowWorkers) thread.join();
            std::ofstream capture(shadowCapture,
                                  std::ios::binary | std::ios::trunc);
            capture.write(reinterpret_cast<const char *>(depths.data()),
                          static_cast<std::streamsize>(
                                  depths.size() * sizeof(depths[0])));
            std::ofstream hitCapture(std::string(shadowCapture) + ".hits",
                                     std::ios::binary | std::ios::trunc);
            hitCapture.write(
                    reinterpret_cast<const char *>(shadowHits.data()),
                    static_cast<std::streamsize>(
                            shadowHits.size() * sizeof(shadowHits[0])));
            std::ofstream texelCapture(std::string(shadowCapture) + ".texels",
                                       std::ios::binary | std::ios::trunc);
            texelCapture.write(
                    reinterpret_cast<const char *>(records.data()),
                    static_cast<std::streamsize>(
                            records.size() * sizeof(records[0])));
            struct CapturedTriangle {
                std::array<float, 9u> geometry{};
                std::uint32_t instance = InvalidIndex;
                std::uint32_t sourceTriangle = InvalidIndex;
                std::uint32_t flags = 0u;
            };
            std::vector<CapturedTriangle> capturedTriangles;
            capturedTriangles.reserve(localShadowBvh->Triangles().size());
            for (const TraceTriangle &triangle :
                 localShadowBvh->Triangles()) {
                capturedTriangles.push_back({
                        {triangle.a.x, triangle.a.y, triangle.a.z,
                         triangle.edge1.x, triangle.edge1.y, triangle.edge1.z,
                         triangle.edge2.x, triangle.edge2.y, triangle.edge2.z},
                        triangle.instanceIndex,
                        triangle.sourceTriangleIndex,
                        (triangle.doubleSided ? 1u : 0u) |
                                (triangle.rootVpackerCell ? 2u : 0u) |
                                (triangle.vpackerCaster ? 4u : 0u) |
                                (triangle.staticVisionCaster ? 8u : 0u) |
                                (triangle.alphaTexture != nullptr ? 16u : 0u)});
            }
            std::ofstream triangleCapture(
                    std::string(shadowCapture) + ".triangles",
                    std::ios::binary | std::ios::trunc);
            triangleCapture.write(
                    reinterpret_cast<const char *>(capturedTriangles.data()),
                    static_cast<std::streamsize>(capturedTriangles.size() *
                                                 sizeof(CapturedTriangle)));
            std::ofstream instanceCapture(
                    std::string(shadowCapture) + ".instances",
                    std::ios::trunc);
            for (std::size_t instanceIndex = 0u;
                 instanceIndex < scene.instances.size(); ++instanceIndex) {
                const auto &instance = scene.instances[instanceIndex];
                instanceCapture << instanceIndex << '\t'
                                << instance.meshIndex << '\t'
                                << instance.materialIndex << '\t'
                                << instance.provenance.blockName << '\t'
                                << instance.provenance.descriptorPath << '\t'
                                << instance.provenance.sceneObjectId;
                if (instance.materialIndex < scene.materials.size()) {
                    const auto &material =
                            scene.materials[instance.materialIndex];
                    instanceCapture << '\t' << material.shaderRequirementFlags
                                    << '\t' << material.shaderFlags;
                    for (const auto &bitmap : material.bitmaps) {
                        instanceCapture << '\t' << bitmap.samplerName;
                    }
                }
                instanceCapture << '\n';
            }
            const Vec3 &samplePosition =
                    capturedLight->samplePositions[capturedLocalSample];
            std::fprintf(
                    stderr,
                    "standalone RGB local shadow captured sample=%zu "
                    "localSample=%zu pos=%g,%g,%g sourcePos=%g,%g,%g "
                    "near=%g far=%g "
                    "slopes=%g,%g,%g,%g dov=%g,%g,%g source=%s\n",
                    targetSample, capturedLocalSample, samplePosition.x,
                    samplePosition.y, samplePosition.z,
                    capturedLight->source->position.x,
                    capturedLight->source->position.y,
                    capturedLight->source->position.z, projection.nearZ,
                    projection.farZ, projection.leftSlope,
                    projection.rightSlope, projection.bottomSlope,
                    projection.topSlope, projection.dov.x,
                    projection.dov.y, projection.dov.z,
                    capturedLight->source->sourcePath.c_str());
            SetDiagnostic(diagnostic,
                          "standalone local shadow map captured");
            return false;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::size_t sampleCount = 0u;
            std::map<std::string, std::array<float, 4u>> sources;
            for (const LocalLight &light : localLights) {
                sampleCount += light.samplePositions.size();
                auto &source = sources[light.source->sourcePath];
                source[0u] += 1.0f;
                source[1u] = light.source->radius;
                source[2u] = light.source->imageRadius;
                source[3u] += static_cast<float>(
                        light.samplePositions.size());
            }
            std::fprintf(stderr,
                         "standalone RGB local lights=%zu samples=%zu\n",
                         localLights.size(), sampleCount);
            for (const auto &[path, values] : sources) {
                std::fprintf(stderr,
                             "standalone RGB local source count=%g radius=%g "
                             "imageRadius=%g samples=%g path=%s\n",
                             values[0u], values[1u], values[2u], values[3u],
                             path.c_str());
            }
        }
        if (std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_DUMP_LOCAL_CONSTANTS") !=
                nullptr) {
            for (std::size_t index = 0u; index < localLights.size(); ++index) {
                const auto &light = *localLights[index].source;
                const std::size_t validShadowSamples = std::count_if(
                        localLights[index].spotShadowProjections.begin(),
                        localLights[index].spotShadowProjections.end(),
                        [](const NativeSpotShadowProjection &projection) {
                            return projection.valid;
                        });
                std::fprintf(
                        stderr,
                        "standalone local constant index=%zu position="
                        "%g,%g,%g direction=%g,%g,%g color=%g,%g,%g "
                        "cosines=%g,%g samples=%zu valid=%zu source=%s\n",
                        index, light.position.x, light.position.y,
                        light.position.z, light.direction.x,
                        light.direction.y, light.direction.z, light.color.x,
                        light.color.y, light.color.z, light.innerCosine,
                        light.outerCosine,
                        localLights[index].samplePositions.size(),
                        validShadowSamples,
                        light.sourcePath.c_str());
            }
        }
    }

    std::optional<std::uint32_t> traceWorkerTexel;
    if (const char *traceWorkerX =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_WORKER_X")) {
        if (const char *traceWorkerY =
                    std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_WORKER_Y")) {
            char *endX = nullptr;
            char *endY = nullptr;
            const unsigned long parsedX =
                    std::strtoul(traceWorkerX, &endX, 10);
            const unsigned long parsedY =
                    std::strtoul(traceWorkerY, &endY, 10);
            if (endX != traceWorkerX && *endX == '\0' &&
                endY != traceWorkerY && *endY == '\0' &&
                parsedX < options.atlasSize && parsedY < options.atlasSize) {
                traceWorkerTexel = static_cast<std::uint32_t>(parsedY) *
                        options.atlasSize + static_cast<std::uint32_t>(parsedX);
            }
        }
    }
    if (traceWorkerTexel.has_value() &&
        std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_WORKER_ONLY") != nullptr) {
        covered.assign(1u, *traceWorkerTexel);
    }

    const bool gpuGlobal = options.passes != nullptr;
    if (gpuGlobal && (diagnosticExcludeReceiverInstance || ignoreLocalReceiverInstance ||
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") != nullptr)) {
        SetDiagnostic(diagnostic, "GPU global passes do not support receiver exclusion/full-raster diagnostics");
        return false;
    }
    const auto traceStart = std::chrono::steady_clock::now();
    if (std::getenv("FV_LOAD_PROFILE") != nullptr) {
        std::fprintf(stderr, "bake-setup: wall=%.3fs casters=%.3fs receivers=%.3fs after=%.3fs covered=%zu "
                "caster-triangles=%zu local-lights=%zu\n",
                std::chrono::duration<double>(traceStart - bakeStart).count(),
                std::chrono::duration<double>(receiverRasterStart - bakeStart).count(),
                std::chrono::duration<double>(receiverRasterEnd - receiverRasterStart).count(),
                std::chrono::duration<double>(traceStart - receiverRasterEnd).count(),
                covered.size(), bvh.Triangles().size(), localLights.size());
    }
    const char *accumulationCapture = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_TRACE_ACCUM_CAPTURE");
    std::vector<std::uint16_t> ambientAccumulationCapture;
    std::vector<std::uint16_t> directionalAccumulationCapture;
    if (accumulationCapture != nullptr) {
        ambientAccumulationCapture.resize(texelCount);
        directionalAccumulationCapture.resize(texelCount);
    }
    std::atomic<std::size_t> next{0u};
    std::atomic<std::uint64_t> tracedRays{0u};
    std::atomic<std::uint64_t> blockedRays{0u};
    std::uint32_t threadCount = options.threadCount;
    if (threadCount == 0u) {
        threadCount = std::max(1u, std::thread::hardware_concurrency());
    }
    threadCount = std::min<std::uint32_t>(
            threadCount, static_cast<std::uint32_t>(covered.size()));
    threadCount = std::clamp(threadCount, 1u, 64u);
    if (bakeCancelled()) {
        SetDiagnostic(diagnostic, "cancelled");
        return false;
    }
    ParallelExecutor executor(threadCount);

    // Shadow maps are rendered one light sample at a time. Keep that same
    // traversal order here so every worker walks one projection coherently,
    // rather than cycling the entire set of projections for every atlas
    // texel. The accumulation order for each texel remains unchanged.
    std::vector<float> ambientAccumulations(texelCount, 0.0f);
    std::vector<float> directionalAccumulations(texelCount, 0.0f);
    const bool usePreparedVisibility =
            !diagnosticExcludeReceiverInstance &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_NO_SHADOW") == nullptr &&
            std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") ==
                    nullptr;
    const auto traceProjection = [&](const TriangleBvh &shadowBvh,
                                     const NativeShadowProjection &projection,
                                     const std::vector<std::uint32_t> *mipLevels,
                                     const Vec3 &lightSample,
                                     bool ambientPass,
                                     std::size_t sampleIndex,
                                     float sampleScale,
                                     std::vector<float> *accumulations,
                                     bool vpacker,
                                     bool includeRootVpackerCell) {
        if (bakeCancelled()) return;
        const AlphaRasterFootprint projectionFootprint =
                NativeOrthographicShadowFootprint(projection, 0, 0);
        PreparedOrthographicProjection prepared =
                shadowBvh.PrepareOrthographicProjection(
                        projection.dov, projectionFootprint, true);
        prepared.textureRows =
                NativeOrthographicShadowTextureRows(projection);
        prepared.footprint = projectionFootprint;
        std::atomic<std::size_t> projectionNext{0u};
        std::atomic<std::uint64_t> projectionRays{0u};
        std::atomic<std::uint64_t> projectionBlocked{0u};
        const auto projectionWorker = [&]() {
            std::uint64_t localRays = 0u;
            std::uint64_t localBlocked = 0u;
            std::size_t lastReadyShadowTile =
                    std::numeric_limits<std::size_t>::max();
            constexpr std::size_t ProjectionChunkSize = 256u;
            for (;;) {
                const std::size_t first =
                        projectionNext.fetch_add(ProjectionChunkSize);
                if (first >= covered.size() || bakeCancelled()) break;
                const std::size_t end = std::min(
                        first + ProjectionChunkSize, covered.size());
                const auto sampleValueFor = [&](const TexelRecord &record) {
                    return ambientPass
                            ? std::max(0.0f, Dot(
                                      record.normal,
                                      lightSample * -1.0f))
                            : options.ambientDirectionalAsRedGreen
                                    ? 1.0f
                                    : std::max(0.0f, Dot(
                                              record.normal,
                                              lightSample));
                };
                const auto accumulateVisible = [&](
                        std::uint32_t texelIndex, float sampleValue,
                        bool visible) {
                    if (visible && sampleValue != 0.0f) {
                        (*accumulations)[texelIndex] =
                                QuantizeAccumulationUnorm16(
                                        (*accumulations)[texelIndex] +
                                        sampleValue * sampleScale);
                    }
                };
                std::size_t coveredIndex = first;
                if (usePreparedVisibility) {
                    for (; coveredIndex + 4u <= end; coveredIndex += 4u) {
                        std::array<std::uint32_t, 4u> texelIndices{};
                        std::array<const TexelRecord *, 4u> batchRecords{};
                        std::array<const Vec3 *, 4u> positions{};
                        std::array<float, 4u> sampleValues{};
                        std::array<bool, 4u> trace{};
                        for (std::size_t lane = 0u; lane < 4u; ++lane) {
                            texelIndices[lane] = covered[coveredIndex + lane];
                            batchRecords[lane] = &records[texelIndices[lane]];
                            positions[lane] = &batchRecords[lane]->position;
                            sampleValues[lane] =
                                    sampleValueFor(*batchRecords[lane]);
                            trace[lane] =
                                    !ambientPass || sampleValues[lane] > 0.0f;
                        }
                        std::array<NativePreparedShadowQuery, 4u> queries{};
                        NativeProjectPreparedShadowQueries4(
                                positions, prepared.textureRows, &queries, projection.shadowMapSize);
                        for (std::size_t lane = 0u; lane < 4u; ++lane) {
                            bool visible = false;
                            if (trace[lane]) {
                                ++localRays;
                                visible = NativeShadowVisiblePreparedQuery(
                                        shadowBvh, projection, queries[lane],
                                        prepared, &lastReadyShadowTile);
                                if (!visible) ++localBlocked;
                            }
                            accumulateVisible(
                                    texelIndices[lane], sampleValues[lane],
                                    visible);
                        }
                    }
                }
                for (; coveredIndex < end; ++coveredIndex) {
                    const std::uint32_t texelIndex = covered[coveredIndex];
                    const TexelRecord &record = records[texelIndex];
                    const float sampleValue = sampleValueFor(record);
                    bool visible = false;
                    if (!ambientPass || sampleValue > 0.0f) {
                        ++localRays;
                        visible = usePreparedVisibility
                                ? NativeShadowVisiblePrepared(
                                          shadowBvh, projection,
                                          record.position, prepared,
                                          &lastReadyShadowTile)
                                : NativeShadowVisible(
                                          shadowBvh, projection,
                                          record.position, nullptr,
                                          includeRootVpackerCell, 0, 0, true,
                                          vpacker,
                                          diagnosticExcludeReceiverInstance
                                                  ? record.chart
                                                  : InvalidIndex,
                                          0.5f,
                                          vpacker ? &scene : nullptr,
                                          vpacker ? mipLevels : nullptr,
                                          &prepared);
                        if (!visible) ++localBlocked;
                    }
                    accumulateVisible(texelIndex, sampleValue, visible);
                }
            }
            projectionRays.fetch_add(localRays);
            projectionBlocked.fetch_add(localBlocked);
        };
        executor.Run(projectionWorker);
        if (traceWorkerTexel.has_value()) {
            const auto index = *traceWorkerTexel;
            const auto &record = records[index];
            const float cosine = ambientPass
                    ? std::max(0.0f, Dot(record.normal, lightSample * -1.0f))
                    : options.ambientDirectionalAsRedGreen
                            ? 1.0f
                            : std::max(0.0f, Dot(record.normal, lightSample));
            std::fprintf(stderr,
                    "standalone lightmap stage kind=%s sample=%zu "
                    "texel=%u,%u direction=%.9g,%.9g,%.9g "
                    "position=%.9g,%.9g,%.9g normal=%.9g,%.9g,%.9g "
                    "cosine=%.9g scale=%.9g accumulated=%.9g\n",
                    ambientPass ? "ambient" : "directional", sampleIndex,
                    index % options.atlasSize, index / options.atlasSize,
                    lightSample.x, lightSample.y, lightSample.z,
                    record.position.x, record.position.y, record.position.z,
                    record.normal.x, record.normal.y, record.normal.z,
                    cosine, sampleScale, (*accumulations)[index]);
            std::array<NativePreparedShadowQuery, 4u> queries{};
            NativeProjectPreparedShadowQueries4(
                    {{&record.position, &record.position,
                      &record.position, &record.position}},
                    prepared.textureRows, &queries, projection.shadowMapSize);
            std::size_t lastTile = std::numeric_limits<std::size_t>::max();
            const bool visible = NativeShadowVisiblePreparedQuery(
                    shadowBvh, projection, queries[0], prepared, &lastTile);
            const auto shadowIndex =
                    static_cast<std::size_t>(queries[0].cacheY) * projection.shadowMapSize +
                    queries[0].cacheX;
            const auto packed = prepared.shadowTexelCache[shadowIndex];
            const auto depthBits = static_cast<std::uint32_t>(packed);
            float depth;
            std::memcpy(&depth, &depthBits, sizeof(depth));
            const auto encodedHit = static_cast<std::uint32_t>(packed >> 32u);
            const TraceTriangle *hit = encodedHit != 0u && encodedHit - 1u < shadowBvh.Triangles().size()
                    ? &shadowBvh.Triangles()[encodedHit - 1u] : nullptr;
            std::fprintf(stderr,
                    "standalone lightmap stage shadow kind=%s sample=%zu "
                    "texel=%d,%d receiverDepth=%.9g depth=%.9g visible=%u hit=%d/%d "
                    "doubleSided=%u alpha=%u local=%u\n",
                    ambientPass ? "ambient" : "directional", sampleIndex,
                    queries[0].cacheX, queries[0].cacheY,
                    queries[0].receiverDepth, depth, visible ? 1u : 0u,
                    hit ? static_cast<int>(hit->instanceIndex) : -1,
                    hit ? static_cast<int>(hit->sourceTriangleIndex) : -1,
                    hit && hit->doubleSided ? 1u : 0u, hit && hit->alphaTexture ? 1u : 0u,
                    hit && hit->hasNativeLocalTransform ? 1u : 0u);
            for (std::size_t row = 0; row < prepared.textureRows.size(); ++row) {
                const auto &value = prepared.textureRows[row];
                std::fprintf(stderr,
                        "standalone lightmap stage matrix kind=%s sample=%zu "
                        "row=%zu value=%.9g,%.9g,%.9g,%.9g\n",
                        ambientPass ? "ambient" : "directional", sampleIndex,
                        row, value.x, value.y, value.z, value.w);
            }
        }
        tracedRays.fetch_add(projectionRays.load());
        blockedRays.fetch_add(projectionBlocked.load());
    };
    if (options.ambientDirectionalAsRedGreen && !gpuGlobal) {
        const float ambientSampleScale =
                4.0f / static_cast<float>(ambientCount);
        for (std::size_t sampleIndex = 0u;
             sampleIndex < ambientSamples.size(); ++sampleIndex) {
            traceProjection(
                    ambientBvh, ambientShadowProjections[sampleIndex],
                    ambientUsesVpacker
                            ? &ambientShadowMipLevels[sampleIndex] : nullptr,
                    ambientSamples[sampleIndex], true, sampleIndex, ambientSampleScale,
                    &ambientAccumulations, ambientUsesVpacker,
                    ambientIncludesRootVpackerCell);
            if (sampleIndex == 0u) {
                if (const char *capturePath = std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_ACCUM_CAPTURE")) {
                    std::vector<std::uint16_t> values(texelCount, 0u);
                    for (const auto index : covered) {
                        values[index] = static_cast<std::uint16_t>(std::lround(
                                ambientAccumulations[index] * 65535.0f));
                    }
                    std::ofstream capture(capturePath, std::ios::binary);
                    capture.write(reinterpret_cast<const char *>(values.data()),
                                  static_cast<std::streamsize>(values.size() * sizeof(values[0])));
                    std::ofstream mask(std::string(capturePath) + ".mask", std::ios::binary);
                    mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                               static_cast<std::streamsize>(output.coverageMask.size()));
                    SetDiagnostic(diagnostic, "standalone first shadowed accumulation captured");
                    return false;
                }
            }
        }
    }
    const float directionalSampleScale = directionalSamples.empty()
            ? 0.0f : 1.0f / static_cast<float>(directionalSamples.size());
    for (std::size_t sampleIndex = 0u;
         !gpuGlobal && sampleIndex < directionalSamples.size(); ++sampleIndex) {
        traceProjection(
                directionalBvh, directionalShadowProjections[sampleIndex],
                directionalUsesVpacker
                        ? &directionalShadowMipLevels[sampleIndex] : nullptr,
                directionalSamples[sampleIndex], false, sampleIndex,
                directionalSampleScale, &directionalAccumulations,
                directionalUsesVpacker, true);
        if (sampleIndex == 0u) {
            if (const char *capturePath = std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_DIRECTIONAL_CAPTURE")) {
                std::vector<std::uint16_t> values(texelCount, 0u);
                for (const auto index : covered) {
                    values[index] = static_cast<std::uint16_t>(std::lround(
                            directionalAccumulations[index] * 65535.0f));
                }
                std::ofstream capture(capturePath, std::ios::binary);
                capture.write(reinterpret_cast<const char *>(values.data()),
                              static_cast<std::streamsize>(values.size() * sizeof(values[0])));
                std::ofstream mask(std::string(capturePath) + ".mask", std::ios::binary);
                mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                           static_cast<std::streamsize>(output.coverageMask.size()));
                SetDiagnostic(diagnostic, "standalone first directional accumulation captured");
                return false;
            }
        }
    }
    const bool gpuLocalLights = options.passes != nullptr &&
            !options.ambientDirectionalAsRedGreen && !ignoreLocalReceiverInstance;
    const auto worker = [&]() {
        std::uint64_t localRays = 0u;
        std::uint64_t localBlocked = 0u;
        PreparedPerspectiveTriangles preparedSpotTriangles;
        const bool prepareSpotTriangles = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_UNPREPARED_SPOT_TRIANGLES") == nullptr;
        std::vector<const TexelRecord *> rgbReceiverFragments;
        std::vector<std::uint32_t> rgbCellLights;
        constexpr std::size_t ChunkSize = 64u;
        for (;;) {
            const std::size_t first = next.fetch_add(ChunkSize);
            if (first >= covered.size() || bakeCancelled())
                break;
            const std::size_t end = std::min(first + ChunkSize, covered.size());
            for (std::size_t coveredIndex = first;
                 coveredIndex < end; ++coveredIndex) {
                const std::uint32_t texelIndex = covered[coveredIndex];
                const TexelRecord &record = records[texelIndex];
                const float ambientAccumulation =
                        ambientAccumulations[texelIndex];
                const float directionalAccumulation =
                        directionalAccumulations[texelIndex];
                const float ambientBase = ambientAccumulation;
                if (traceWorkerTexel.has_value() &&
                    texelIndex == *traceWorkerTexel) {
                    if (record.chart < scene.instances.size()) {
                        const auto &traceInstance =
                                scene.instances[record.chart];
                        if (diagnosticLocalLightIndex && std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_MIP")) {
                            const auto &light = localLights[*diagnosticLocalLightIndex];
                            if (!light.spotShadowProjections.empty()) {
                                const auto &projection = light.spotShadowProjections.front();
                                for (const auto &binding : traceInstance.mipBindings) {
                                    if (binding.selectorIndex >= scene.mipSelectors.size()) continue;
                                    const auto &selector = scene.mipSelectors[binding.selectorIndex];
                                    std::fprintf(stderr, "standalone local mip selector=%u hasBounds=%u aligned=%u level=%u center=%.9g,%.9g,%.9g half=%.9g,%.9g,%.9g near=%.9g fovHalf=%.9g dov=%.9g,%.9g,%.9g",
                                            binding.selectorIndex, selector.hasBounds, selector.hasAlignedBounds,
                                            light.spotShadowMipLevels.front()[binding.selectorIndex],
                                            selector.boundsCenter.x, selector.boundsCenter.y, selector.boundsCenter.z,
                                            selector.boundsHalfExtents.x, selector.boundsHalfExtents.y, selector.boundsHalfExtents.z,
                                            projection.nearZ, (projection.topSlope - projection.bottomSlope) * 0.5f,
                                            projection.dov.x, projection.dov.y, projection.dov.z);
                                    for (const auto distance : selector.levelFarDistances) std::fprintf(stderr, " far=%.9g", distance);
                                    std::fprintf(stderr, "\n");
                                }
                            }
                        }
                        std::fprintf(
                                stderr,
                                "standalone trace receiver instance=%u "
                                "corpus=%llu mesh=%u material=%u lod=%u "
                                "world=%g,%g,%g\n",
                                record.chart,
                                static_cast<unsigned long long>(
                                        traceInstance.corpusIdentity),
                                traceInstance.meshIndex,
                                traceInstance.materialIndex,
                                traceInstance.lodLevel,
                                traceInstance.worldTransform.translation.x,
                                traceInstance.worldTransform.translation.y,
                                traceInstance.worldTransform.translation.z);
                        for (const auto &vpacker : scene.vpackerObjects) {
                            if (vpacker.sourceInstanceIndex >=
                                scene.instances.size())
                                continue;
                            const auto &candidate =
                                    scene.instances
                                            [vpacker.sourceInstanceIndex];
                            if (candidate.corpusIdentity !=
                                traceInstance.corpusIdentity)
                                continue;
                            std::fprintf(
                                    stderr,
                                    "standalone trace receiver vpacker "
                                    "instance=%u mesh=%u material=%u lod=%u "
                                    "bounds=%g,%g,%g:%g,%g,%g\n",
                                    vpacker.sourceInstanceIndex,
                                    candidate.meshIndex,
                                    candidate.materialIndex, candidate.lodLevel,
                                    vpacker.boundsMin.x, vpacker.boundsMin.y,
                                    vpacker.boundsMin.z, vpacker.boundsMax.x,
                                    vpacker.boundsMax.y, vpacker.boundsMax.z);
                        }
                    }
                    std::fprintf(stderr,
                                 "standalone lightmap worker trace texel=%u,%u "
                                 "chart=%u pos=%a,%a,%a normal=%a,%a,%a "
                                 "ambientAccum=%g directionalAccum=%g/%zu\n",
                                 texelIndex % options.atlasSize,
                                 texelIndex / options.atlasSize, record.chart,
                                 record.position.x, record.position.y,
                                 record.position.z, record.normal.x,
                                 record.normal.y, record.normal.z,
                                 ambientAccumulation, directionalAccumulation,
                                 directionalSamples.size());
                }
                const float directionalBase = directionalAccumulation;
                if (accumulationCapture != nullptr) {
                    ambientAccumulationCapture[texelIndex] =
                            static_cast<std::uint16_t>(
                                    std::lround(ambientBase * 65535.0f));
                    directionalAccumulationCapture[texelIndex] =
                            static_cast<std::uint16_t>(
                                    std::lround(directionalBase * 65535.0f));
                }
                const std::size_t pixel =
                        static_cast<std::size_t>(texelIndex) * 4u;
                if (options.ambientDirectionalAsRedGreen) {
                    // Packed A/D cache storage contains the power-shaped
                    // masks. GlobalScaleTrans is applied by the consumer.
                    output.rgbaPixels[pixel + 0u] = ToByte(std::pow(
                            ambientBase, std::max(options.ambientPower, 0.0f)));
                    output.rgbaPixels[pixel + 1u] = ToByte(
                            std::pow(directionalBase,
                                     std::max(options.directionalPower, 0.0f)));
                    output.rgbaPixels[pixel + 2u] = 0u;
                } else {
                    const bool isolateLocal =
                            diagnosticLocalLightIndex.has_value() ||
                            onlyLocalSource != nullptr;
                    rgbReceiverFragments.clear();
                    if (!overlappingRgbReceiverHeads.empty()) {
                        for (std::uint32_t overlap =
                                     overlappingRgbReceiverHeads[texelIndex];
                             overlap != InvalidIndex;
                             overlap = overlappingRgbReceivers[overlap].next) {
                            rgbReceiverFragments.push_back(
                                    &overlappingRgbReceivers[overlap].record);
                        }
                        std::reverse(rgbReceiverFragments.begin(),
                                     rgbReceiverFragments.end());
                    }
                    rgbReceiverFragments.push_back(&record);
                    Vec3 ambientColor;
                    if (!isolateLocal &&
                        record.chart < scene.instances.size()) {
                        const auto &instance = scene.instances[record.chart];
                        if (instance.materialIndex < scene.materials.size() &&
                            NativeRgbAmbientMaterial(
                                    scene.materials[instance.materialIndex])) {
                            ambientColor = SampleRgbAmbientCube(
                                    options.rgbAmbientCubeFaces, record.normal);
                        }
                    }
                    std::array<float, 3u> target{};
                    for (std::size_t channel = 0u; channel < 3u; ++channel) {
                        const float ambient = channel == 0u   ? ambientColor.x
                                              : channel == 1u ? ambientColor.y
                                                              : ambientColor.z;
                        target[channel] =
                                static_cast<float>(ToByte(
                                        (isolateLocal ? 0.0f : ambient) +
                                        (isolateLocal
                                                 ? 0.0f
                                                 : directionalBase *
                                                           options.directionalColor
                                                                   [channel]))) /
                                255.0f;
                    }
                    const auto addLocalLight = [&](std::uint32_t localIndex) {
                        if (gpuLocalLights) return;
                        if (diagnosticLocalLightIndex.has_value() &&
                            localIndex != *diagnosticLocalLightIndex) {
                            return;
                        }
                        const bool traceLocal = traceWorkerTexel.has_value() &&
                                                texelIndex == *traceWorkerTexel;
                        const LocalLight &local = localLights[localIndex];
                        const auto &light = *local.source;
                        struct LocalLightContribution {
                            float accumulation = 0.0f;
                            std::array<float, 3u> directSource{};
                        };
                        const auto accumulateReceiver = [&](const TexelRecord
                                                                    &receiver) {
                            LocalLightContribution result;
                            float &accumulation = result.accumulation;
                            const bool directA8Render =
                                    local.samplePositions.size() == 1u;
                            const Vec3 &receiverPosition = directA8Render
                                    ? receiver.directPosition
                                    : receiver.position;
                            const Vec3 &receiverNormal = directA8Render
                                    ? receiver.directNormal
                                    : receiver.normal;
                            const float sampleScale =
                                    1.0f / local.samplePositions.size();
                            for (std::size_t sampleIndex = 0u;
                                 sampleIndex < local.samplePositions.size();
                                 ++sampleIndex) {
                                const Vec3 &samplePosition =
                                        local.samplePositions[sampleIndex];
                                if (light.type ==
                                            sandbox::
                                                    PhysicsSandboxRenderLightType::
                                                            Spot &&
                                    receiver.chart < scene.instances.size()) {
                                    const auto selected =
                                            local.spotReceiverFirstSample.find(
                                                    receiver.chart);
                                    if (selected ==
                                                local.spotReceiverFirstSample
                                                        .end() ||
                                        selected->second > sampleIndex) {
                                        accumulation =
                                                QuantizeAccumulationUnorm16(
                                                        accumulation);
                                        if (traceLocal) {
                                            std::fprintf(
                                                    stderr,
                                                    "standalone local trace "
                                                    "index=%u "
                                                    "sample=%zu/%zu source=%s "
                                                    "receiverCulled=1 "
                                                    "instance=%u "
                                                    "accumulation=%g\n",
                                                    localIndex, sampleIndex,
                                                    local.samplePositions
                                                            .size(),
                                                    light.sourcePath.c_str(),
                                                    receiver.chart,
                                                    accumulation);
                                        }
                                        continue;
                                    }
                                }
                                const Vec3 toLight =
                                        samplePosition - receiverPosition;
                                const bool spot = light.type ==
                                        sandbox::
                                                PhysicsSandboxRenderLightType::
                                                        Spot;
                                const NativeLocalLightShaderResult shader =
                                        NativeLocalLightShader(
                                                toLight, receiverNormal,
                                                spot
                                                        ? NativePreservedSpotDov(
                                                                  light)
                                                        : ToVec3(
                                                                  light.direction),
                                                light.radius,
                                                light.innerCosine,
                                                light.outerCosine, spot);
                                if (!(shader.distanceSquared > 1.0e-12f) ||
                                    shader.distanceSquared >=
                                            light.radius * light.radius) {
                                    accumulation = QuantizeAccumulationUnorm16(
                                            accumulation);
                                    continue;
                                }
                                const float distance =
                                        std::sqrt(shader.distanceSquared);
                                float value = shader.value;
                                bool visible = true;
                                std::uint32_t localHit = InvalidIndex;
                                float receiverDepth = 0.0f;
                                float shadowDepth = 1.0f;
                                int shadowX = -1;
                                int shadowY = -1;
                                // CHmsPackLightMap::RenderLightBall rasterizes
                                // the attenuation volume directly. Only spot
                                // lights enter ShadowLight and sample a shadow
                                // texture.
                                if (value > 0.0f &&
                                    localShadowBvh.has_value() &&
                                    light.type ==
                                            sandbox::
                                                    PhysicsSandboxRenderLightType::
                                                            Spot) {
                                    ++localRays;
                                    visible = NativeSpotShadowVisible(
                                            *localShadowBvh,
                                            local.spotShadowProjections
                                                    [sampleIndex],
                                            receiverPosition, scene,
                                            local.spotShadowMipLevels
                                                    [sampleIndex],
                                            ignoreLocalReceiverInstance
                                                    ? receiver.chart
                                                    : InvalidIndex,
                                            traceLocal ? &localHit : nullptr,
                                            traceLocal ? &receiverDepth
                                                       : nullptr,
                                            traceLocal ? &shadowDepth : nullptr,
                                            traceLocal ? &shadowX : nullptr,
                                            traceLocal ? &shadowY : nullptr,
                                            prepareSpotTriangles
                                                    ? &preparedSpotTriangles : nullptr);
                                    if (!visible) {
                                        value = 0.0f;
                                        ++localBlocked;
                                    }
                                }
                                if (local.samplePositions.size() == 1u &&
                                    visible) {
                                    result.directSource = {
                                            NativeDirectLocalLightSource(
                                                    shader, light.color.x),
                                            NativeDirectLocalLightSource(
                                                    shader, light.color.y),
                                            NativeDirectLocalLightSource(
                                                    shader, light.color.z)};
                                }
                                accumulation = NativeLocalLightAccumulationStep(
                                        accumulation, value, sampleScale,
                                        local.samplePositions.size() == 1u);
                                if (traceLocal) {
                                    const std::uint32_t hitInstance =
                                            localHit < localShadowBvh
                                                                    ->Triangles()
                                                                    .size()
                                                    ? localShadowBvh
                                                              ->Triangles()
                                                                      [localHit]
                                                              .instanceIndex
                                                    : InvalidIndex;
                                    std::fprintf(
                                            stderr,
                                            "standalone local trace index=%u "
                                            "sample=%zu/%zu source=%s "
                                            "distance=%g samplePosition="
                                            "%.9g,%.9g,%.9g "
                                            "lambert=%g attenuation=%g cone=%g "
                                            "visible=%u depth=%g/%g "
                                            "depthHex=%a/%a "
                                            "texel=%d,%d "
                                            "hit=%u/%u value=%g "
                                            "accumulation=%g\n",
                                            localIndex, sampleIndex,
                                            local.samplePositions.size(),
                                            light.sourcePath.c_str(), distance,
                                            samplePosition.x,
                                            samplePosition.y,
                                            samplePosition.z,
                                            shader.lambert,
                                            shader.attenuation,
                                            shader.cone,
                                            visible ? 1u : 0u, receiverDepth,
                                            shadowDepth,
                                            static_cast<double>(receiverDepth),
                                            static_cast<double>(shadowDepth),
                                            shadowX, shadowY,
                                            localHit, hitInstance, value,
                                            accumulation);
                                    if (hitInstance < scene.instances.size()) {
                                        const auto &instance =
                                                scene.instances[hitInstance];
                                        std::fprintf(
                                                stderr,
                                                "standalone local trace hit "
                                                "instance=%u "
                                                "mesh=%u material=%u lod=%u "
                                                "corpus=%llu "
                                                "path=%s\n",
                                                hitInstance, instance.meshIndex,
                                                instance.materialIndex,
                                                instance.lodLevel,
                                                static_cast<unsigned long long>(
                                                        instance.corpusIdentity),
                                                instance.materialIndex <
                                                                scene.materials
                                                                        .size()
                                                        ? scene.materials
                                                                  [instance.materialIndex]
                                                                          .sourcePath
                                                                          .c_str()
                                                        : "");
                                    }
                                }
                            }
                            return result;
                        };
                        const auto addReceiver = [&](const TexelRecord
                                                             &receiver) {
                            const LocalLightContribution contribution =
                                    accumulateReceiver(receiver);
                            const float accumulation =
                                    contribution.accumulation;
                            const std::array<float, 3u> before = target;
                            for (std::size_t channel = 0u; channel < 3u;
                                 ++channel) {
                                const float color = channel == 0u
                                        ? light.color.x
                                        : channel == 1u ? light.color.y
                                                        : light.color.z;
                                const float source =
                                        local.samplePositions.size() == 1u
                                        ? contribution.directSource[channel]
                                        : NativeMapAccumSource(
                                                  accumulation, color);
                                target[channel] = NativeAdditiveA8Blend(
                                        target[channel], source);
                            }
                            if (traceLocal) {
                                std::fprintf(
                                        stderr,
                                        "standalone local trace result "
                                        "index=%u "
                                        "samples=%zu accumulation=%g "
                                        "position=%g,%g,%g direction=%g,%g,%g "
                                        "before=%g,%g,%g after=%g,%g,%g "
                                        "receiver=%u/%u\n",
                                        localIndex,
                                        local.samplePositions.size(),
                                        accumulation, light.position.x,
                                        light.position.y, light.position.z,
                                        light.direction.x, light.direction.y,
                                        light.direction.z, before[0u],
                                        before[1u], before[2u], target[0u],
                                        target[1u], target[2u], receiver.chart,
                                        receiver.sourceTriangle);
                            }
                        };
                        // Single-sample ball/spot shaders render directly into
                        // the additive A8R8G8B8 target. Unlike the G16R16
                        // accumulation path, overlapping UV fragments each
                        // retain their own blend operation.
                        if (local.samplePositions.size() == 1u) {
                            for (const TexelRecord *receiver :
                                 rgbReceiverFragments) {
                                addReceiver(*receiver);
                            }
                        } else {
                            addReceiver(record);
                        }
                    };
                    for (const std::uint32_t localIndex : globalLocalLights) {
                        addLocalLight(localIndex);
                    }
                    rgbCellLights.clear();
                    for (const TexelRecord *receiver : rgbReceiverFragments) {
                        const LocalLightCell cell{static_cast<int>(std::floor(
                                                          receiver->position.x /
                                                          LocalLightCellSize)),
                                                  static_cast<int>(std::floor(
                                                          receiver->position.y /
                                                          LocalLightCellSize)),
                                                  static_cast<int>(std::floor(
                                                          receiver->position.z /
                                                          LocalLightCellSize))};
                        const auto cellLights = localLightCells.find(cell);
                        if (cellLights == localLightCells.end())
                            continue;
                        for (const std::uint32_t localIndex :
                             cellLights->second) {
                            if (std::find(rgbCellLights.begin(),
                                          rgbCellLights.end(),
                                          localIndex) == rgbCellLights.end()) {
                                rgbCellLights.push_back(localIndex);
                            }
                        }
                    }
                    for (const std::uint32_t localIndex : rgbCellLights) {
                        addLocalLight(localIndex);
                    }
                    for (std::size_t channel = 0u; channel < 3u; ++channel) {
                        output.rgbaPixels[pixel + channel] =
                                ToByte(target[channel]);
                    }
                }
                output.rgbaPixels[pixel + 3u] = 255u;
            }
        }
        tracedRays.fetch_add(localRays);
        blockedRays.fetch_add(localBlocked);
    };

    if (gpuGlobal) {
        using Passes = LightMapBakePasses;
        auto &passes = *options.passes;
        const auto gpuStart = std::chrono::steady_clock::now();
        std::vector<Passes::Receiver> receivers;
        std::vector<Passes::ReceiverRef> receiverRefs;
        if (!gpuReceivers) {
        receivers.reserve(covered.size());
        receiverRefs.reserve(covered.size());
        for (const auto pixel : covered) {
            const auto &r = records[pixel];
            bool ambientEligible = false;
            if (r.chart < scene.instances.size()) {
                const auto &instance = scene.instances[r.chart];
                ambientEligible = instance.materialIndex < scene.materials.size() &&
                        NativeRgbAmbientMaterial(scene.materials[instance.materialIndex]);
            }
            receiverRefs.push_back({static_cast<std::uint32_t>(receivers.size()), 0u});
            receivers.push_back({{r.position.x, r.position.y, r.position.z},
                    {r.normal.x, r.normal.y, r.normal.z},
                    {r.directPosition.x, r.directPosition.y, r.directPosition.z},
                    {r.directNormal.x, r.directNormal.y, r.directNormal.z}, pixel, true, ambientEligible});
        }
        if (!passes.SetGeometry({}, receivers, output.rgbaPixels, diagnostic)) return false;
        }
        const bool noShadow = std::getenv("FOREVERVIEWER_LIGHTMAP_NO_SHADOW") != nullptr;
        passes.AddExpectedPasses((options.ambientDirectionalAsRedGreen ? ambientSamples.size() : 0u) +
                                 directionalSamples.size());
        const bool cull = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_CULL") == nullptr;
        std::uint64_t shadowPasses = 0u, shadowDraws = 0u;
        double casterSeconds = 0.0, buildSeconds = 0.0, recordSeconds = 0.0;
        const auto phase = [&](const TriangleBvh &shadowBvh,
                               const std::vector<NativeShadowProjection> &projections,
                               const std::vector<std::vector<std::uint32_t>> &mipLevels,
                               const std::vector<Vec3> &samples, bool useMipLevels,
                               unsigned channel, float sampleScale, float power) {
            const auto casterStart = std::chrono::steady_clock::now();
            const auto geometry = BuildGpuCasterGeometry(shadowBvh, true, meshCasters);
            if (meshCasters) {
                std::vector<Passes::ShadowDraw> all;
                all.reserve(geometry.groups.size());
                for (const auto &group : geometry.groups) all.push_back(GpuCasterDraw(group, &scene));
                if (!passes.PrepareCasters(all, diagnostic)) return false;
            }
            casterSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - casterStart).count();
            if ((!meshCasters && !passes.SetCasters(geometry.vertices, geometry.triangles, diagnostic)) ||
                !(gpuReceivers ? passes.BeginAllReceivers(diagnostic)
                               : passes.BeginLight(receiverRefs, diagnostic))) return false;
            // Draw lists are built for a batch of samples at once on the
            // worker threads, then recorded in sample order.
            constexpr std::size_t DrawBatch = 16u;
            std::vector<std::vector<Passes::ShadowDraw>> batchDraws(DrawBatch);
            const auto buildDraws = [&](std::size_t sampleIndex, std::vector<Passes::ShadowDraw> &draws) {
                const auto &projection = projections[sampleIndex];
                const auto footprint = NativeOrthographicShadowFootprint(projection, 0, 0);
                draws.clear();
                for (const auto &group : geometry.groups) {
                    const auto &instance = scene.instances[group.triangle->instanceIndex];
                    if (useMipLevels && std::any_of(instance.mipBindings.begin(), instance.mipBindings.end(),
                                [&](const auto &binding) {
                                    return binding.selectorIndex >= mipLevels[sampleIndex].size() ||
                                            mipLevels[sampleIndex][binding.selectorIndex] != binding.level;
                                })) continue;
                    auto draw = GpuOrthographicCasterDraw(group, footprint, meshCasters ? &scene : nullptr);
                    if (cull) {
                        std::array<NativeShaderRow, 4u> rows{};
                        for (std::size_t row = 0u; row < rows.size(); ++row) {
                            const auto &r = draw.rows[row];
                            rows[row] = {r[0u], r[1u], r[2u], r[3u]};
                        }
                        if (!GpuShadowBoundsMayIntersect(group.bounds, rows, projection.shadowMapSize)) continue;
                    }
                    draws.push_back(draw);
                }
            };
            for (std::size_t sampleIndex = 0u; sampleIndex < samples.size(); ++sampleIndex) {
                if (!noShadow && sampleIndex % DrawBatch == 0u) {
                    const std::size_t batchEnd = std::min(samples.size(), sampleIndex + DrawBatch);
                    std::atomic<std::size_t> nextSample{sampleIndex};
                    const auto buildStart = std::chrono::steady_clock::now();
                    executor.Run([&]() {
                        for (std::size_t index = nextSample.fetch_add(1u); index < batchEnd;
                             index = nextSample.fetch_add(1u)) {
                            buildDraws(index, batchDraws[index % DrawBatch]);
                        }
                    });
                    buildSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - buildStart).count();
                }
                const auto &draws = batchDraws[sampleIndex % DrawBatch];
                const auto &projection = projections[sampleIndex];
                const auto footprint = NativeOrthographicShadowFootprint(projection, 0, 0);
                Passes::GlobalShadowProjection gpuProjection;
                gpuProjection.center = {projection.center.x, projection.center.y, projection.center.z};
                gpuProjection.side = {projection.side.x, projection.side.y, projection.side.z};
                gpuProjection.up = {projection.up.x, projection.up.y, projection.up.z};
                gpuProjection.direction = {projection.dov.x, projection.dov.y, projection.dov.z};
                gpuProjection.halfExtent = {projection.halfX, projection.halfY};
                gpuProjection.pixelsPerWorld = {footprint.pixelsPerWorldX, footprint.pixelsPerWorldY};
                gpuProjection.nearZ = projection.nearZ;
                gpuProjection.depthRange = projection.farZ - projection.nearZ;
                gpuProjection.inverseDepthRange = projection.inverseDepthRange;
                if (!noShadow) {
                    const auto recordStart = std::chrono::steady_clock::now();
                    if (!passes.RenderGlobalShadow(draws, gpuProjection, diagnostic)) return false;
                    recordSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - recordStart).count();
                    ++shadowPasses;
                    shadowDraws += draws.size();
                    if (traceWorkerTexel && *traceWorkerTexel < records.size() &&
                        records[*traceWorkerTexel].chart != InvalidIndex) {
                        // The GPU shadow texel the traced receiver reads, as the CPU trace prints it.
                        const Vec3 &position = records[*traceWorkerTexel].position;
                        std::array<NativePreparedShadowQuery, 4u> queries{};
                        NativeProjectPreparedShadowQueries4({{&position, &position, &position, &position}},
                                NativeOrthographicShadowTextureRows(projection), &queries,
                                projection.shadowMapSize);
                        float depth = 1.0f;
                        if (!passes.ReadShadowPixel(queries[0].cacheX, queries[0].cacheY, &depth, diagnostic))
                            return false;
                        std::fprintf(stderr, "gpu lightmap stage shadow kind=%s sample=%zu texel=%d,%d "
                                "receiverDepth=%.9g depth=%.9g visible=%u\n", channel == 0u ? "ambient" : "directional",
                                sampleIndex, queries[0].cacheX, queries[0].cacheY, queries[0].receiverDepth, depth,
                                queries[0].receiverDepth < depth ? 1u : 0u);
                        if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SHADOW_BLAME") != nullptr && depth < 1.0f &&
                            !draws.empty()) {
                            // The first draw whose prefix gives the final depth; then the full pass again.
                            std::size_t low = 0u, high = draws.size() - 1u;
                            while (low < high) {
                                const std::size_t middle = (low + high) / 2u;
                                const std::vector<Passes::ShadowDraw> prefix(draws.begin(),
                                        draws.begin() + static_cast<std::ptrdiff_t>(middle + 1u));
                                float prefixDepth = 1.0f;
                                if (!passes.RenderGlobalShadow(prefix, gpuProjection, diagnostic) ||
                                    !passes.ReadShadowPixel(queries[0].cacheX, queries[0].cacheY, &prefixDepth,
                                                            diagnostic)) return false;
                                if (prefixDepth == depth) high = middle;
                                else low = middle + 1u;
                            }
                            const auto &culprit = draws[low];
                            const auto *instance = culprit.casterId < scene.instances.size()
                                    ? &scene.instances[culprit.casterId] : nullptr;
                            std::fprintf(stderr, "gpu-shadow-blame draw=%zu/%zu instance=%u mesh=%u material=%s "
                                    "alpha=%u doubleSided=%u lod=%u first=%u count=%u\n", low, draws.size(),
                                    culprit.casterId, instance ? instance->meshIndex : InvalidIndex,
                                    instance && instance->materialIndex < scene.materials.size()
                                            ? scene.materials[instance->materialIndex].sourcePath.c_str() : "",
                                    culprit.alpha != nullptr, culprit.doubleSided, instance ? instance->lodLevel : 0u,
                                    culprit.first, culprit.count);
                            if (!passes.RenderGlobalShadow(draws, gpuProjection, diagnostic)) return false;
                        }
                    }
                }
                Passes::GlobalLightSample sample;
                const auto rows = NativeOrthographicShadowTextureRows(projection);
                for (std::size_t row = 0u; row < rows.size(); ++row) {
                    const auto &r = rows[row];
                    sample.textureRows[row] = {r.x, r.y, r.z, r.w};
                }
                sample.direction = {samples[sampleIndex].x, samples[sampleIndex].y, samples[sampleIndex].z};
                sample.scale = sampleScale;
                sample.ambient = channel == 0u;
                sample.directionalMask = options.ambientDirectionalAsRedGreen;
                sample.shadowed = !noShadow;
                if (!passes.AccumulateGlobal(sample, diagnostic)) return false;
                if (sampleIndex == 0u) {
                    if (const char *capturePath = std::getenv(channel == 0u
                                ? "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_ACCUM_CAPTURE"
                                : "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_DIRECTIONAL_CAPTURE")) {
                        std::vector<std::uint16_t> units;
                        if (!passes.ReadAccumulation(&units, diagnostic)) return false;
                        std::ofstream capture(capturePath, std::ios::binary);
                        capture.write(reinterpret_cast<const char *>(units.data()),
                                static_cast<std::streamsize>(units.size() * sizeof(units[0u])));
                        std::ofstream mask(std::string(capturePath) + ".mask", std::ios::binary);
                        mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                                static_cast<std::streamsize>(output.coverageMask.size()));
                        SetDiagnostic(diagnostic, "GPU first global accumulation captured");
                        return false;
                    }
                }
            }
            if (accumulationCapture) {
                auto &capture = channel == 0u ? ambientAccumulationCapture : directionalAccumulationCapture;
                if (!passes.ReadAccumulation(&capture, diagnostic)) return false;
            }
            if (!options.ambientDirectionalAsRedGreen) {
                std::array<Passes::AmbientCubeFace, 6u> cube{};
                for (std::size_t face = 0u; face < cube.size(); ++face) {
                    if (options.rgbAmbientCubeFaces[face].empty()) continue;
                    const auto &source = options.rgbAmbientCubeFaces[face].front();
                    cube[face] = {source.width, source.height, &source.rgbaPixels};
                }
                return passes.FinishGlobalRgb(cube, options.directionalColor,
                        diagnosticLocalLightIndex.has_value() || onlyLocalSource != nullptr, diagnostic);
            }
            std::vector<std::uint8_t> powerCurve(65536u);
            for (std::uint32_t units = 0u; units < powerCurve.size(); ++units) {
                const float decoded = static_cast<float>(units) * (1.0f / 65535.0f);
                powerCurve[units] = ToByte(std::pow(decoded, std::max(power, 0.0f)));
            }
            return passes.FinishGlobal(channel, powerCurve, diagnostic);
        };
        if ((options.ambientDirectionalAsRedGreen &&
                    !phase(ambientBvh, ambientShadowProjections, ambientShadowMipLevels, ambientSamples,
                    ambientUsesVpacker, 0u, 4.0f / static_cast<float>(ambientCount), options.ambientPower)) ||
            !phase(directionalBvh, directionalShadowProjections, directionalShadowMipLevels, directionalSamples,
                    directionalUsesVpacker, 1u, directionalSampleScale, options.directionalPower)) return false;
        if (std::getenv("FV_LOAD_PROFILE")) {
            std::fprintf(stderr, "gpu-bake-global: wall=%.3fs casters=%.3fs draw-build=%.3fs record=%.3fs "
                    "samples=%zu/%zu shadow-passes=%llu draws=%llu\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - gpuStart).count(),
                    casterSeconds, buildSeconds, recordSeconds,
                    options.ambientDirectionalAsRedGreen ? ambientSamples.size() : 0u, directionalSamples.size(),
                    static_cast<unsigned long long>(shadowPasses), static_cast<unsigned long long>(shadowDraws));
        }
    } else {
        executor.Run(worker);
    }
    if (gpuLocalLights && !localLights.empty()) {
        const auto gpuStart = std::chrono::steady_clock::now();
        double prepareSeconds = 0.0, shadowSeconds = 0.0, lightSeconds = 0.0;
        std::uint64_t gpuShadowPasses = 0u, gpuShadowDraws = 0u;
        using Passes = LightMapBakePasses;
        auto &passes = *options.passes;
        const auto geometry = localShadowBvh ? BuildGpuCasterGeometry(*localShadowBvh, false, meshCasters)
                                             : GpuCasterGeometry{};
        if (meshCasters) {
            std::vector<Passes::ShadowDraw> all;
            all.reserve(geometry.groups.size());
            for (const auto &group : geometry.groups) all.push_back(GpuCasterDraw(group, &scene));
            if (!passes.PrepareCasters(all, diagnostic)) return false;
        }
        const auto &vertices = geometry.vertices;
        const auto &groups = geometry.groups;
        const auto receiverPlanStart = std::chrono::steady_clock::now();
        std::vector<Passes::Receiver> receivers;
        const bool generateReferences = passes.CanGenerateReceiverReferences();
        std::vector<std::uint32_t> receiverCharts;
        std::vector<bool> generatedLights(localLights.size(), false);
        std::vector<std::uint32_t> cpuGlobalLights;
        // Large-scope lights already select every pixel's fragments. Generate
        // only their chart references on the GPU; small-light cell unions and
        // direct-light overlap order stay on the existing path.
        for (const auto index : globalLocalLights) {
            if (generateReferences && localLights[index].samplePositions.size() > 1u &&
                    (!diagnosticLocalLightIndex || index == *diagnosticLocalLightIndex))
                generatedLights[index] = true;
            else cpuGlobalLights.push_back(index);
        }
        std::vector<std::vector<Passes::ReceiverRef>> lightReceivers(localLights.size());
        // Pixels are planned in chunks on the worker threads; the chunks
        // are then joined in pixel order, so receivers and every light's
        // references keep the serial order.
        struct ReceiverChunk {
            std::vector<Passes::Receiver> receivers;
            std::vector<std::uint32_t> charts;
            std::vector<std::pair<std::uint32_t, Passes::ReceiverRef>> references;
        };
        const std::size_t chunkPixels = 4096u;
        std::vector<ReceiverChunk> receiverChunks((covered.size() + chunkPixels - 1u) / chunkPixels);
        std::atomic<std::size_t> nextChunk{0u};
        executor.Run([&]() {
        std::vector<const TexelRecord *> fragments;
        std::vector<std::uint32_t> selectedLights;
        for (std::size_t chunkIndex = nextChunk.fetch_add(1u); chunkIndex < receiverChunks.size();
             chunkIndex = nextChunk.fetch_add(1u)) {
        ReceiverChunk &chunk = receiverChunks[chunkIndex];
        auto &receivers = chunk.receivers;
        auto &receiverCharts = chunk.charts;
        const std::size_t chunkEnd = std::min(covered.size(), (chunkIndex + 1u) * chunkPixels);
        for (std::size_t coveredIndex = chunkIndex * chunkPixels; coveredIndex < chunkEnd; ++coveredIndex) {
            const auto pixel = covered[coveredIndex];
            fragments.clear();
            if (!overlappingRgbReceiverHeads.empty()) {
                for (auto overlap = overlappingRgbReceiverHeads[pixel]; overlap != InvalidIndex;
                     overlap = overlappingRgbReceivers[overlap].next) {
                    fragments.push_back(&overlappingRgbReceivers[overlap].record);
                }
                std::reverse(fragments.begin(), fragments.end());
            }
            fragments.push_back(&records[pixel]);
            selectedLights = cpuGlobalLights;
            for (const auto *fragment : fragments) {
                const LocalLightCell cell{
                        static_cast<int>(std::floor(fragment->position.x / LocalLightCellSize)),
                        static_cast<int>(std::floor(fragment->position.y / LocalLightCellSize)),
                        static_cast<int>(std::floor(fragment->position.z / LocalLightCellSize))};
                const auto found = localLightCells.find(cell);
                if (found == localLightCells.end()) continue;
                for (const auto index : found->second) {
                    if (std::find(selectedLights.begin(), selectedLights.end(), index) == selectedLights.end())
                        selectedLights.push_back(index);
                }
            }
            for (const auto *fragment : fragments) {
                const auto receiverIndex = static_cast<std::uint32_t>(receivers.size());
                const auto &r = *fragment;
                receivers.push_back({{r.position.x, r.position.y, r.position.z},
                        {r.normal.x, r.normal.y, r.normal.z},
                        {r.directPosition.x, r.directPosition.y, r.directPosition.z},
                        {r.directNormal.x, r.directNormal.y, r.directNormal.z},
                        pixel, fragment == &records[pixel]});
                if (generateReferences) receiverCharts.push_back(r.chart);
                for (const auto index : selectedLights) {
                    if (diagnosticLocalLightIndex && index != *diagnosticLocalLightIndex) continue;
                    const auto &local = localLights[index];
                    std::uint32_t first = 0u;
                    if (local.source->type == sandbox::PhysicsSandboxRenderLightType::Spot &&
                        r.chart < scene.instances.size()) {
                        const auto found = local.spotReceiverFirstSample.find(r.chart);
                        if (found == local.spotReceiverFirstSample.end()) continue;
                        first = found->second;
                    }
                    chunk.references.push_back({index, {receiverIndex, first}});
                }
            }
        }
        }
        });
        // Joined on the workers: receivers by chunk offset; each light's
        // references by one worker, which walks the chunks in order.
        std::vector<std::uint32_t> chunkOffsets(receiverChunks.size() + 1u, 0u);
        for (std::size_t index = 0u; index < receiverChunks.size(); ++index) {
            chunkOffsets[index + 1u] = chunkOffsets[index] +
                    static_cast<std::uint32_t>(receiverChunks[index].receivers.size());
        }
        receivers.resize(chunkOffsets.back());
        if (generateReferences) receiverCharts.resize(chunkOffsets.back());
        {
            std::atomic<std::size_t> nextJoin{0u};
            std::atomic<std::uint32_t> nextWorker{0u};
            const std::uint32_t workers = executor.ThreadCount();
            executor.Run([&]() {
                for (std::size_t index = nextJoin.fetch_add(1u); index < receiverChunks.size();
                     index = nextJoin.fetch_add(1u)) {
                    const auto &chunk = receiverChunks[index];
                    std::copy(chunk.receivers.begin(), chunk.receivers.end(),
                              receivers.begin() + chunkOffsets[index]);
                    if (generateReferences) {
                        std::copy(chunk.charts.begin(), chunk.charts.end(),
                                  receiverCharts.begin() + chunkOffsets[index]);
                    }
                }
                const std::uint32_t worker = nextWorker.fetch_add(1u);
                for (std::size_t index = 0u; index < receiverChunks.size(); ++index) {
                    for (const auto &entry : receiverChunks[index].references) {
                        if (entry.first % workers != worker) continue;
                        lightReceivers[entry.first].push_back(
                                {entry.second.index + chunkOffsets[index], entry.second.firstSample});
                    }
                }
            });
        }
        receiverChunks.clear();
        if (generateReferences) {
            if (!passes.SetGeometryWithReceiverCharts(vertices, receivers, receiverCharts,
                    {}, diagnostic)) return false;
        } else if (!passes.SetGeometry(vertices, receivers, {}, diagnostic)) return false;
        const auto submitStart = std::chrono::steady_clock::now();
        const auto rowValues = [](const NativeShaderRow &r) {
            return std::array<float, 4u>{r.x, r.y, r.z, r.w};
        };
        const bool cullShadowGroups = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_CULL") == nullptr;
        const auto spotFootprint = [](const NativeSpotShadowProjection &projection) {
            AlphaRasterFootprint footprint;
            footprint.perspective = true;
            footprint.shadowMapSize = projection.shadowMapSize;
            footprint.side = projection.side;
            footprint.up = projection.up;
            footprint.perspectiveDov = projection.dov;
            footprint.perspectivePosition = projection.position;
            footprint.perspectiveLeftSlope = projection.leftSlope;
            footprint.perspectiveRightSlope = projection.rightSlope;
            footprint.perspectiveBottomSlope = projection.bottomSlope;
            footprint.perspectiveTopSlope = projection.topSlope;
            footprint.perspectiveNearZ = projection.nearZ;
            footprint.perspectiveFarZ = projection.farZ;
            return footprint;
        };
        // A light sample without its shadow draws.
        const auto makeSample = [&](const LocalLight &local, std::size_t sampleIndex) {
            const auto &light = *local.source;
            const bool spot = light.type == sandbox::PhysicsSandboxRenderLightType::Spot;
            const Vec3 direction = spot ? NativePreservedSpotDov(light) : ToVec3(light.direction);
            const auto &position = local.samplePositions[sampleIndex];
            Passes::LightSample sample;
            sample.position = {position.x, position.y, position.z};
            sample.direction = {direction.x, direction.y, direction.z};
            sample.color = {light.color.x, light.color.y, light.color.z};
            sample.radius = light.radius;
            sample.innerCosine = light.innerCosine;
            sample.outerCosine = light.outerCosine;
            sample.scale = 1.0f / local.samplePositions.size();
            sample.index = static_cast<std::uint32_t>(sampleIndex);
            sample.spot = spot;
            sample.direct = local.samplePositions.size() == 1u;
            if (spot) {
                const auto &projection = local.spotShadowProjections[sampleIndex];
                const auto textureRows = NativePerspectiveShadowTextureRows(spotFootprint(projection));
                for (std::size_t row = 0u; row < 3u; ++row)
                    sample.textureRows[row] = rowValues(textureRows[row]);
                const NativeShaderRow viewZ{projection.dov.x, projection.dov.y, projection.dov.z,
                        NativeFloatTransformComponent(projection.position * -1.0f, projection.dov, 0.0f)};
                const float depthScale = projection.inverseDepthRange - projection.receiverDepthBias;
                sample.receiverDepthRow = {viewZ.x * depthScale, viewZ.y * depthScale,
                        viewZ.z * depthScale, viewZ.w * depthScale - projection.nearZ * projection.inverseDepthRange};
            }
            return sample;
        };
        const auto chartFirstSamples = [&](const LocalLight &local) {
            std::vector<std::uint32_t> firstSamples(scene.instances.size(), InvalidIndex);
            for (const auto &entry : local.spotReceiverFirstSample)
                if (entry.first < firstSamples.size()) firstSamples[entry.first] = entry.second;
            return firstSamples;
        };
        // Shadowed spot samples: the shadow-map texels their receivers read,
        // for every light at once (one wait), so each pass renders and
        // draws only what covers them.
        std::vector<std::vector<Passes::SpotBounds>> spotRects(localLights.size());
        const auto boundsStart = std::chrono::steady_clock::now();
        if (localShadowBvh && passes.CanQuerySpotBounds()) {
            std::vector<std::pair<std::uint32_t, std::uint32_t>> queried;
            for (std::size_t lightIndex = 0u; lightIndex < localLights.size(); ++lightIndex) {
                const auto &local = localLights[lightIndex];
                if (local.source->type != sandbox::PhysicsSandboxRenderLightType::Spot) continue;
                if (!generatedLights[lightIndex] && lightReceivers[lightIndex].empty()) continue;
                bool selected = false;
                for (std::size_t sampleIndex = 0u; sampleIndex < local.samplePositions.size(); ++sampleIndex) {
                    if (!local.spotShadowProjections[sampleIndex].valid) continue;
                    if (!selected) {
                        const auto firstSamples = generatedLights[lightIndex] ? chartFirstSamples(local)
                                                                              : std::vector<std::uint32_t>{};
                        if (!passes.SelectLight(generatedLights[lightIndex] ? nullptr : &lightReceivers[lightIndex],
                                    &firstSamples, true, diagnostic)) return false;
                        selected = true;
                    }
                    if (!passes.QuerySpotBounds(makeSample(local, sampleIndex), diagnostic)) return false;
                    queried.push_back({static_cast<std::uint32_t>(lightIndex), static_cast<std::uint32_t>(sampleIndex)});
                }
            }
            std::vector<Passes::SpotBounds> rects;
            if (!passes.ReadSpotBounds(&rects, diagnostic)) return false;
            for (std::size_t index = 0u; index < queried.size() && index < rects.size(); ++index) {
                auto &lightRects = spotRects[queried[index].first];
                if (lightRects.empty())
                    lightRects.assign(localLights[queried[index].first].samplePositions.size(), Passes::SpotBounds{});
                lightRects[queried[index].second] = rects[index];
            }
        }
        const double boundsSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - boundsStart).count();
        std::uint64_t skippedSpotSamples = 0u;
        // A sample's light values and, for spots, its shadow draws in
        // submission order.
        const auto prepareSample = [&](std::size_t lightIndex, std::size_t sampleIndex, Passes::LightSample &sample,
                                       std::vector<Passes::ShadowDraw> &draws) {
            const auto &local = localLights[lightIndex];
            sample = makeSample(local, sampleIndex);
            draws.clear();
            static const bool tileCull = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_SPOT_TILES") == nullptr;
            const Passes::SpotBounds *bounds = nullptr;
            if (!spotRects[lightIndex].empty()) {
                if (tileCull) bounds = &spotRects[lightIndex][sampleIndex];
                sample.hasRect = true;
                sample.rect = spotRects[lightIndex][sampleIndex].rect;
            }
            const bool emptyRect = sample.hasRect && (sample.rect[0] > sample.rect[2] || sample.rect[1] > sample.rect[3]);
            if (!sample.spot || emptyRect) return;
            const auto &projection = local.spotShadowProjections[sampleIndex];
            if (!projection.valid) return;
            const AlphaRasterFootprint footprint = spotFootprint(projection);
            // Groups in submission order: the comparison keys of
            // NativeShadowSubmissionPrecedes, computed once per group.
            struct OrderedGroup {
                const GpuCasterGroup *group;
                float distance;
                std::array<NativeShaderRow, 4u> rows;
            };
            std::vector<OrderedGroup> ordered;
            const auto &levels = local.spotShadowMipLevels[sampleIndex];
            for (const auto &group : groups) {
                const auto &instance = scene.instances[group.triangle->instanceIndex];
                if (std::any_of(instance.mipBindings.begin(), instance.mipBindings.end(),
                            [&](const auto &binding) {
                                return binding.selectorIndex >= levels.size() || levels[binding.selectorIndex] != binding.level;
                            })) continue;
                const auto rows = NativePerspectiveProjector(*group.triangle, footprint).Rows();
                if (cullShadowGroups && !GpuShadowBoundsMayIntersect(group.bounds, rows,
                            projection.shadowMapSize)) continue;
                if (sample.hasRect && !GpuShadowBoundsMayCoverRect(group.bounds, rows,
                            projection.shadowMapSize, sample.rect)) continue;
                if (bounds != nullptr && !GpuShadowBoundsMayCoverTiles(group.bounds, rows,
                            projection.shadowMapSize, bounds->tiles)) continue;
                ordered.push_back({&group,
                        NativeShadowSortDistanceSquared(group.triangle->nativeShadowGroupCenter, footprint),
                        rows});
            }
            std::stable_sort(ordered.begin(), ordered.end(), [](const OrderedGroup &a, const OrderedGroup &b) {
                const TraceTriangle &candidate = *a.group->triangle;
                const TraceTriangle &current = *b.group->triangle;
                if (candidate.nativeShadowAlphaSortKey != current.nativeShadowAlphaSortKey)
                    return !candidate.nativeShadowAlphaSortKey;
                if (a.distance != b.distance) return a.distance < b.distance;
                if (candidate.nativeShadowGroupOrdinal != current.nativeShadowGroupOrdinal)
                    return candidate.nativeShadowGroupOrdinal < current.nativeShadowGroupOrdinal;
                if (candidate.nativeShadowMemberOrdinal != current.nativeShadowMemberOrdinal)
                    return candidate.nativeShadowMemberOrdinal < current.nativeShadowMemberOrdinal;
                return candidate.sourceTriangleIndex < current.sourceTriangleIndex;
            });
            draws.reserve(ordered.size());
            const float inverse = 1.0f / (projection.farZ - projection.nearZ);
            const float translation = -projection.nearZ * inverse;
            const bool clockwise = Dot(Cross(projection.side, projection.up), projection.dov) > 0.0f;
            for (const auto &entry : ordered) {
                auto draw = GpuCasterDraw(*entry.group, meshCasters ? &scene : nullptr);
                for (std::size_t row = 0u; row < 4u; ++row) draw.rows[row] = rowValues(entry.rows[row]);
                const auto &z = entry.rows[3u];
                const float w = z.w * inverse;
                draw.rows[4u] = {z.x * inverse, z.y * inverse, z.z * inverse, w + translation};
                draw.clockwise = clockwise;
                draws.push_back(draw);
            }
        };
        // Every light's samples in recording order. Batches of them are
        // prepared on the worker threads while the previous batch records.
        struct WorkItem {
            std::uint32_t light;
            std::uint32_t sample;
        };
        std::vector<WorkItem> work;
        for (std::size_t lightIndex = 0u; lightIndex < localLights.size(); ++lightIndex) {
            if (!generatedLights[lightIndex] && lightReceivers[lightIndex].empty()) continue;
            for (std::size_t sampleIndex = 0u; sampleIndex < localLights[lightIndex].samplePositions.size(); ++sampleIndex)
                work.push_back({static_cast<std::uint32_t>(lightIndex), static_cast<std::uint32_t>(sampleIndex)});
        }
        constexpr std::size_t WorkBatch = 64u;
        struct Prepared {
            std::vector<Passes::LightSample> samples;
            std::vector<std::vector<Passes::ShadowDraw>> draws;
        };
        std::array<Prepared, 2u> prepared;
        const auto prepareBatch = [&](std::size_t first, Prepared &batch) {
            const std::size_t end = std::min(work.size(), first + WorkBatch);
            batch.samples.resize(end - first);
            batch.draws.resize(end - first);
            std::atomic<std::size_t> next{first};
            executor.Run([&]() {
                for (std::size_t index = next.fetch_add(1u); index < end; index = next.fetch_add(1u)) {
                    prepareSample(work[index].light, work[index].sample, batch.samples[index - first],
                                  batch.draws[index - first]);
                }
            });
        };
        if (!work.empty()) {
            const auto prepareStart = std::chrono::steady_clock::now();
            prepareBatch(0u, prepared[0u]);
            prepareSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - prepareStart).count();
        }
        for (std::size_t first = 0u; first < work.size(); first += WorkBatch) {
            Prepared &batch = prepared[(first / WorkBatch) % 2u];
            std::future<void> ahead;
            if (first + WorkBatch < work.size()) {
                ahead = std::async(std::launch::async, [&, first]() {
                    prepareBatch(first + WorkBatch, prepared[(first / WorkBatch + 1u) % 2u]);
                });
            }
            const std::size_t end = std::min(work.size(), first + WorkBatch);
            for (std::size_t index = first; index < end; ++index) {
                const std::size_t lightIndex = work[index].light;
                const std::size_t sampleIndex = work[index].sample;
                const auto &local = localLights[lightIndex];
                const auto &light = *local.source;
                const bool spot = light.type == sandbox::PhysicsSandboxRenderLightType::Spot;
                if (sampleIndex == 0u) {
                    Passes::LightReceiverBounds receiverBounds;
                    receiverBounds.minimum.fill(std::numeric_limits<float>::infinity());
                    receiverBounds.maximum.fill(-std::numeric_limits<float>::infinity());
                    bool finiteSamples = true;
                    for (const auto &position : local.samplePositions) {
                        const std::array<float, 3u> value{position.x, position.y, position.z};
                        for (unsigned axis = 0u; axis < value.size(); ++axis) {
                            finiteSamples = finiteSamples && std::isfinite(value[axis]);
                            receiverBounds.minimum[axis] = std::min(receiverBounds.minimum[axis], value[axis]);
                            receiverBounds.maximum[axis] = std::max(receiverBounds.maximum[axis], value[axis]);
                        }
                    }
                    receiverBounds.radius = light.radius;
                    if (!finiteSamples) receiverBounds.radius = std::numeric_limits<float>::quiet_NaN();
                    receiverBounds.sampleCount = static_cast<std::uint32_t>(local.samplePositions.size());
                    if (generatedLights[lightIndex]) {
                        if (!passes.BeginGeneratedLight(chartFirstSamples(local), spot, receiverBounds, diagnostic))
                            return false;
                    } else if (!passes.BeginLight(lightReceivers[lightIndex], diagnostic, &receiverBounds)) {
                        return false;
                    }
                }
                const auto &position = local.samplePositions[sampleIndex];
                Passes::LightSample &sample = batch.samples[index - first];
                const auto &draws = batch.draws[index - first];
                const bool emptyRect = sample.hasRect && (sample.rect[0] > sample.rect[2] || sample.rect[1] > sample.rect[3]);
                if (emptyRect && local.spotShadowProjections[sampleIndex].valid) {
                    // No receiver lit by this sample: its pass and
                    // accumulation change nothing.
                    ++skippedSpotSamples;
                } else {
                    if (spot) {
                        const auto &projection = local.spotShadowProjections[sampleIndex];
                        const auto &levels = local.spotShadowMipLevels[sampleIndex];
                        const auto shadowStart = std::chrono::steady_clock::now();
                        if (!passes.RenderSpotShadow(draws, sample, diagnostic)) return false;
                        shadowSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - shadowStart).count();
                        ++gpuShadowPasses;
                        gpuShadowDraws += draws.size();
                        sample.shadowed = projection.valid && localShadowBvh.has_value();
                        if (sample.shadowed && traceWorkerTexel &&
                            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SHADOW_COMPARE")) {
                            const auto &record = records[*traceWorkerTexel];
                            const Vec3 &receiver = sample.direct ? record.directPosition : record.position;
                            float receiverDepth = 0.0f, cpuDepth = 1.0f, gpuDepth = 1.0f;
                            int x = 0, y = 0;
                            std::uint32_t hit = InvalidIndex;
                            const bool cpuVisible = NativeSpotShadowVisible(*localShadowBvh, projection,
                                    receiver, scene, levels, InvalidIndex, &hit, &receiverDepth, &cpuDepth, &x, &y);
                            const int size = static_cast<int>(projection.shadowMapSize);
                            if (x >= 0 && y >= 0 && x < size && y < size &&
                                !passes.ReadShadowPixel(x, y, &gpuDepth, diagnostic)) return false;
                            if (cpuVisible != (receiverDepth < gpuDepth)) {
                                const auto *triangle = hit < localShadowBvh->Triangles().size()
                                        ? &localShadowBvh->Triangles()[hit] : nullptr;
                                std::fprintf(stderr, "gpu-shadow-compare light=%zu sample=%zu visible=%u/%u "
                                        "receiver=%a cpu=%a gpu=%a texel=%d,%d lightPosition=%.9g,%.9g,%.9g "
                                        "hit=%u/%u alpha=%u source=%s\n", lightIndex, sampleIndex,
                                        cpuVisible, receiverDepth < gpuDepth, receiverDepth, cpuDepth, gpuDepth,
                                        x, y, position.x, position.y, position.z,
                                        triangle ? triangle->instanceIndex : InvalidIndex,
                                        triangle ? triangle->sourceTriangleIndex : InvalidIndex,
                                        triangle && triangle->alphaTexture != nullptr, light.sourcePath.c_str());
                                if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SHADOW_BLAME") != nullptr && !draws.empty()) {
                                    // The first draw whose prefix gives the final depth.
                                    std::size_t low = 0u, high = draws.size() - 1u;
                                    while (low < high) {
                                        const std::size_t middle = (low + high) / 2u;
                                        const std::vector<Passes::ShadowDraw> prefix(draws.begin(),
                                                draws.begin() + static_cast<std::ptrdiff_t>(middle + 1u));
                                        float depth = 1.0f;
                                        if (!passes.RenderSpotShadow(prefix, sample, diagnostic) ||
                                            !passes.ReadShadowPixel(x, y, &depth, diagnostic)) return false;
                                        if (depth == gpuDepth) high = middle;
                                        else low = middle + 1u;
                                    }
                                    const auto &culprit = draws[low];
                                    const auto instanceIndex = culprit.casterId;
                                    const auto *instance = instanceIndex < scene.instances.size()
                                            ? &scene.instances[instanceIndex] : nullptr;
                                    std::fprintf(stderr, "gpu-shadow-blame draw=%zu/%zu instance=%u mesh=%u "
                                            "material=%s alpha=%u doubleSided=%u lod=%u\n", low, draws.size(),
                                            instanceIndex, instance ? instance->meshIndex : InvalidIndex,
                                            instance && instance->materialIndex < scene.materials.size()
                                                    ? scene.materials[instance->materialIndex].sourcePath.c_str() : "",
                                            culprit.alpha != nullptr, culprit.doubleSided, instance ? instance->lodLevel : 0u);
                                    if (instance != nullptr && instance->meshIndex < scene.meshes.size()) {
                                        // The culprit's triangles on the texel's centre ray.
                                        const float size = static_cast<float>(projection.shadowMapSize);
                                        const float scale = -(size - 2.0f) * 0.5f / size;
                                        const float translate = 0.5f / size + 0.5f;
                                        const float ndcX = ((x + 0.5f) / size - translate) / scale;
                                        const float ndcY = ((y + 0.5f) / size - translate) / scale;
                                        const float sx = 0.5f * (ndcX * (projection.rightSlope - projection.leftSlope) +
                                                projection.rightSlope + projection.leftSlope);
                                        const float sy = 0.5f * (ndcY * (projection.topSlope - projection.bottomSlope) +
                                                projection.topSlope + projection.bottomSlope);
                                        Vec3 ray{};
                                        NativeSpotRayDirection(projection.side, projection.up, projection.dov, sx, sy, &ray);
                                        const auto &mesh = scene.meshes[instance->meshIndex];
                                        for (std::size_t t = 0u; t + 2u < mesh.indices.size(); t += 3u) {
                                            const Vec3 a = TransformPoint(instance->worldTransform,
                                                    ToVec3(mesh.vertices[mesh.indices[t]].position));
                                            const Vec3 b = TransformPoint(instance->worldTransform,
                                                    ToVec3(mesh.vertices[mesh.indices[t + 1u]].position));
                                            const Vec3 c = TransformPoint(instance->worldTransform,
                                                    ToVec3(mesh.vertices[mesh.indices[t + 2u]].position));
                                            const Vec3 e1 = b - a, e2 = c - a;
                                            const Vec3 p = Cross(ray, e2);
                                            const float det = Dot(e1, p);
                                            if (std::fabs(det) < 1.0e-12f) continue;
                                            const Vec3 o = projection.position - a;
                                            const float u = Dot(o, p) / det;
                                            const Vec3 q = Cross(o, e1);
                                            const float v = Dot(ray, q) / det;
                                            const float distance = Dot(e2, q) / det;
                                            if (u < -0.01f || v < -0.01f || u + v > 1.01f || distance <= 0.0f) continue;
                                            std::fprintf(stderr, "gpu-shadow-blame triangle=%zu u=%g v=%g distance=%g "
                                                    "det=%g forward=%g a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n", t / 3u, u, v,
                                                    distance, det, Dot(projection.dov, ray) * distance,
                                                    a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
                                        }
                                        std::fprintf(stderr, "gpu-shadow-blame receiver=%g,%g,%g near=%g far=%g\n",
                                                receiver.x, receiver.y, receiver.z, projection.nearZ, projection.farZ);
                                    }
                                    if (!passes.RenderSpotShadow(draws, sample, diagnostic)) return false;
                                }
                            }
                        }
                    }
                    const auto lightStart = std::chrono::steady_clock::now();
                    if (!passes.Accumulate(sample, diagnostic)) return false;
                    lightSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - lightStart).count();
                }
                if (sampleIndex + 1u == local.samplePositions.size() && local.samplePositions.size() > 1u &&
                    !passes.FinishLight({light.color.x, light.color.y, light.color.z}, diagnostic)) {
                    return false;
                }
            }
            if (ahead.valid()) {
                const auto waitStart = std::chrono::steady_clock::now();
                ahead.get();
                prepareSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - waitStart).count();
            }
        }
        const auto readbackStart = std::chrono::steady_clock::now();
        if (std::getenv("FV_LOAD_PROFILE") != nullptr) {
            const auto end = std::chrono::steady_clock::now();
            std::fprintf(stderr, "gpu-bake: global-pass=%.3fs gpu-local=%.3fs shadow-passes=%llu draws=%llu\n",
                    std::chrono::duration<double>(gpuStart - traceStart).count(),
                    std::chrono::duration<double>(end - gpuStart).count(),
                    static_cast<unsigned long long>(gpuShadowPasses),
                    static_cast<unsigned long long>(gpuShadowDraws));
            std::fprintf(stderr, "gpu-bake-host: geometry=%.3fs receivers-upload=%.3fs spot-bounds=%.3fs "
                    "prepare=%.3fs shadow-submit=%.3fs light-submit=%.3fs readback=%.3fs skipped-samples=%llu\n",
                    std::chrono::duration<double>(receiverPlanStart - gpuStart).count(),
                    std::chrono::duration<double>(submitStart - receiverPlanStart).count(), boundsSeconds,
                    prepareSeconds, shadowSeconds, lightSeconds,
                    std::chrono::duration<double>(end - readbackStart).count(),
                    static_cast<unsigned long long>(skippedSpotSamples));
        }
    }
    if (bakeCancelled()) {
        SetDiagnostic(diagnostic, "cancelled");
        return false;
    }
    if (accumulationCapture != nullptr) {
        std::ofstream ambientCapture(std::string(accumulationCapture) +
                                             ".ambient",
                                     std::ios::binary | std::ios::trunc);
        ambientCapture.write(reinterpret_cast<const char *>(
                                     ambientAccumulationCapture.data()),
                             static_cast<std::streamsize>(
                                     ambientAccumulationCapture.size() *
                                     sizeof(ambientAccumulationCapture[0])));
        std::ofstream directionalCapture(std::string(accumulationCapture) +
                                                 ".directional",
                                         std::ios::binary | std::ios::trunc);
        directionalCapture.write(
                reinterpret_cast<const char *>(
                        directionalAccumulationCapture.data()),
                static_cast<std::streamsize>(
                        directionalAccumulationCapture.size() *
                        sizeof(directionalAccumulationCapture[0])));
    }
    output.statistics.tracedRays = tracedRays.load();
    output.statistics.blockedRays = blockedRays.load();
    output.statistics.traceSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                          traceStart)
                    .count();

    if (options.passes != nullptr) {
        // The atlas is still on the GPU: dilate it there.
        if (!options.passes->Finish(options.gutterTexelCount, &output.rgbaPixels,
                                    &output.statistics.dilatedTexels, diagnostic)) {
            return false;
        }
    } else {
        DilateFourNeighbours(options.atlasSize, options.gutterTexelCount,
                             &output.rgbaPixels, &output.statistics.dilatedTexels);
    }

    std::ostringstream report;
    report << "standalone light map atlas=" << options.atlasSize
           << " samples=" << ambientCount
           << " receivers=" << output.statistics.receiverTriangles
           << " occluders=" << output.statistics.occluderTriangles
           << " covered=" << output.statistics.coveredTexels
           << " dilated=" << output.statistics.dilatedTexels
           << " rays=" << output.statistics.tracedRays
           << " blocked=" << output.statistics.blockedRays
           << " raster=" << std::fixed << std::setprecision(3)
           << output.statistics.rasterSeconds
           << "s trace=" << output.statistics.traceSeconds
           << "s shadow=" << options.shadowMapSize << "-r32f-point";
    SetDiagnostic(diagnostic, report.str());
    output.backend = "cpu";
    *result = std::move(output);
    return true;
}

bool WriteStandaloneLightMapPpm(
        const std::filesystem::path &path,
        const StandaloneLightMapBakeResult &lightMap,
        std::uint32_t atlasSize,
        std::string *error) {
    const std::size_t required = static_cast<std::size_t>(atlasSize) *
            atlasSize * 4u;
    if (atlasSize == 0u || lightMap.rgbaPixels.size() != required) {
        SetDiagnostic(error, "standalone light-map PPM dimensions are invalid");
        return false;
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        SetDiagnostic(error, "standalone light-map PPM could not be opened");
        return false;
    }
    output << "P6\n" << atlasSize << ' ' << atlasSize << "\n255\n";
    for (std::uint32_t row = 0u; row < atlasSize; ++row) {
        const std::uint32_t sourceY = atlasSize - row - 1u;
        for (std::uint32_t x = 0u; x < atlasSize; ++x) {
            const std::size_t source =
                    (static_cast<std::size_t>(sourceY) * atlasSize + x) * 4u;
            output.put(static_cast<char>(lightMap.rgbaPixels[source + 0u]));
            output.put(static_cast<char>(lightMap.rgbaPixels[source + 1u]));
            output.put(static_cast<char>(lightMap.rgbaPixels[source + 2u]));
        }
    }
    if (!output.good()) {
        SetDiagnostic(error, "standalone light-map PPM write failed");
        return false;
    }
    return true;
}

} // namespace foreverviewer
