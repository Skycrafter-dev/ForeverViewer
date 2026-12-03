#pragma once

// Textures uploaded from pixels in memory or from game files (DDS, TGA,
// cube maps), and the generated cube maps the materials sample.

#include "app/assets/game_files.h"
#include "app/viewer/texture_load_profile.h"
#include "app/vk/gpu.h"
#include "engine/rendering/native_bitmap_mips.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace foreverviewer {

// RGBA8 pixels as a mipmapped 2D texture (levels generated on the GPU).
inline vk::TextureId UploadRgbaTexture(vk::Gpu &gpu, std::uint32_t width, std::uint32_t height, const void *pixels,
                                bool mipmapped, const char *name) {
    TextureLoadScope profile(TextureProducer::Rgba, std::size_t(width) * height * 4u);
    std::uint32_t levels = 1u;
    if (mipmapped) {
        for (std::uint32_t axis = std::max(width, height); axis > 1u; axis /= 2u) ++levels;
    }
    vk::ImageDesc desc;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = levels;
    const vk::TextureId texture = gpu.CreateTexture(desc, name);
    gpu.Upload(texture, 0u, 0u, 0u, 0u, width, height, pixels, std::size_t(width) * height * 4u);
    if (mipmapped) gpu.GenerateMipmaps(texture);
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = mipmapped;
    sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    return texture;
}


bool UploadDdsBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                    bool srgb, vk::TextureId *nameOut,
                    std::uint32_t requestedMipSkip = 0u,
                    bool allowNarrowMipSkip = false,
                    bool rebaseMipSkip = false,
                    bool flipVertical = false,
                    std::optional<bool> *opacityEligible = nullptr,
                    bool *nativeDxtRows = nullptr);
bool UploadDds(vk::Gpu &gpu, const assets::GameFile &path, bool srgb, vk::TextureId *nameOut,
               std::uint32_t requestedMipSkip = 0u,
               std::optional<bool> *opacityEligible = nullptr);
bool UploadDdsCubeBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes, bool srgb,
                        vk::TextureId *nameOut,
                        std::uint32_t requestedMipSkip = 0u);
// A cube texture holding `source`'s levels from `firstLevel` on as its own
// levels from 0, with its sampling state: sampling it is sampling `source`
// with GL_TEXTURE_BASE_LEVEL firstLevel. 0 when `source` has no such level.
vk::TextureId CopyCubeLevels(vk::Gpu &gpu, vk::TextureId source, std::uint32_t firstLevel);
bool UploadDdsCube(vk::Gpu &gpu, const assets::GameFile &path, bool srgb,
                   vk::TextureId *nameOut,
                   std::uint32_t requestedMipSkip = 0u);
bool UploadNormalizationCube(vk::Gpu &gpu, std::uint32_t size,
        unsigned filtering, vk::TextureId *nameOut);
glm::vec3 CubeFaceDirection(std::uint32_t face, std::uint32_t row, std::uint32_t column, std::uint32_t size);
bool UploadCubeInvHemi(vk::Gpu &gpu, std::uint32_t size, vk::TextureId *nameOut);
bool UploadSpecularCube(vk::Gpu &gpu, std::uint32_t size, float exponent,
                        vk::TextureId *nameOut);
bool UploadTgaBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes, bool srgb,
                    vk::TextureId *nameOut,
                    std::uint32_t requestedMipSkip = 0u,
                    std::optional<bool> *opacityEligible = nullptr,
                    const NativeBitmapMips::Policy *bitmapPolicy = nullptr,
                    bool mipmapped = true);
bool UploadTga(vk::Gpu &gpu, const assets::GameFile &path, bool srgb, vk::TextureId *nameOut,
               std::uint32_t requestedMipSkip = 0u,
               std::optional<bool> *opacityEligible = nullptr,
               const NativeBitmapMips::Policy *bitmapPolicy = nullptr,
               bool mipmapped = true);
bool UploadInstalledTexture(vk::Gpu &gpu, const assets::GameFile &path, bool srgb,
                            vk::TextureId *nameOut,
                            std::uint32_t requestedMipSkip = 0u,
                            std::optional<bool> *opacityEligible = nullptr,
                            const NativeBitmapMips::Policy *bitmapPolicy = nullptr,
                            bool mipmapped = true);
bool DecodeTgaWrappedSample(const std::vector<unsigned char> &bytes,
                            float u,
                            std::array<float, 3> *colorOut);
bool LoadTgaWrappedSample(const assets::GameFile &path,
                          float u,
                          std::array<float, 3> *colorOut);

std::array<std::uint8_t, 4> FilterWrappedPixel(
        const std::vector<std::uint8_t> &pixels,
        std::uint32_t width,
        std::uint32_t height,
        float u,
        float v);
std::uint32_t ReadU32Le(const std::vector<unsigned char> &bytes,
                        std::size_t offset);

}  // namespace foreverviewer
