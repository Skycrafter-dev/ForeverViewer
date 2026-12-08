#include "app/viewer/draw/texture_upload.h"

#include "app/viewer/installed_user_content.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_dds_texture.h"
#include "app/viewer/native_normalization_cube.h"
#include "app/viewer/native_tga_texture.h"
#include "engine/rendering/native_image_filter.h"
#include "format/materials/native_bitmap_opacity.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>

namespace foreverviewer {


std::uint32_t ReadU32Le(const std::vector<unsigned char> &bytes,
                        std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
            (static_cast<std::uint32_t>(bytes[offset + 1u]) << 8u) |
            (static_cast<std::uint32_t>(bytes[offset + 2u]) << 16u) |
            (static_cast<std::uint32_t>(bytes[offset + 3u]) << 24u);
}

std::array<std::uint8_t, 4> FilterWrappedPixel(
        const std::vector<std::uint8_t> &pixels,
        std::uint32_t width,
        std::uint32_t height,
        float u,
        float v) {
    return NativeImageFilter::WrappedBilinearRgba(pixels, width, height, u, v)
            .value_or(std::array<std::uint8_t, 4>{0u, 0u, 0u, 255u});
}

bool UploadDdsBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                    bool srgb, vk::TextureId *nameOut,
                    std::uint32_t requestedMipSkip,
                    bool allowNarrowMipSkip,
                    bool rebaseMipSkip,
                    bool flipVertical,
                    std::optional<bool> *opacityEligible,
                    bool *nativeDxtRows) {
    return UploadNativeDdsBytes(gpu, bytes, srgb, nameOut, requestedMipSkip,
            allowNarrowMipSkip, rebaseMipSkip, flipVertical, opacityEligible,
            nativeDxtRows);
}

bool UploadDds(vk::Gpu &gpu, const assets::GameFile &path, bool srgb, vk::TextureId *nameOut,
               std::uint32_t requestedMipSkip,
               std::optional<bool> *opacityEligible) {
    if (nameOut == nullptr) {
        return false;
    }
    std::vector<unsigned char> bytes;
    if (!ReadFileBytes(path, &bytes) || bytes.size() < 128u) {
        return false;
    }
    return UploadDdsBytes(gpu, bytes, srgb, nameOut, requestedMipSkip,
                          false, false, false, opacityEligible);
}

bool UploadDdsCubeBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes, bool srgb,
                        vk::TextureId *nameOut,
                        std::uint32_t requestedMipSkip) {
    if (nameOut == nullptr || bytes.size() < 128u ||
        ReadU32Le(bytes, 0u) != 0x20534444u ||
        (ReadU32Le(bytes, 112u) & 0x00000200u) == 0u) {
        return false;
    }
    const std::uint32_t baseWidth = ReadU32Le(bytes, 16u);
    const std::uint32_t baseHeight = ReadU32Le(bytes, 12u);
    const std::uint32_t mipCount = std::max(ReadU32Le(bytes, 28u), 1u);
    const std::uint32_t fourCc = ReadU32Le(bytes, 84u);
    // Native samplers keep D3DSAMP_SRGBTEXTURE disabled: stored values.
    (void)srgb;
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    std::uint32_t blockBytes = 0u, pixelBytes = 0u;
    if (fourCc == 0x31545844u) {
        format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        blockBytes = 8u;
    } else if (fourCc == 0x33545844u) {
        format = VK_FORMAT_BC2_UNORM_BLOCK;
        blockBytes = 16u;
    } else if (fourCc == 0x35545844u) {
        format = VK_FORMAT_BC3_UNORM_BLOCK;
        blockBytes = 16u;
    } else if (fourCc == 0u && ReadU32Le(bytes, 88u) == 24u) {
        pixelBytes = 3u;
    } else if (fourCc == 0u && ReadU32Le(bytes, 88u) == 32u) {
        pixelBytes = 4u;
    } else {
        return false;
    }
    const std::uint32_t mipSkip = std::min(requestedMipSkip, mipCount - 1u);
    const auto levelBytesAt = [&](std::uint32_t width, std::uint32_t height) {
        return blockBytes != 0u
                ? static_cast<std::size_t>((width + 3u) / 4u) * ((height + 3u) / 4u) * blockBytes
                : static_cast<std::size_t>(width) * pixelBytes * height;
    };
    {
        std::size_t offset = 128u;
        for (std::uint32_t face = 0u; face < 6u; ++face) {
            std::uint32_t width = baseWidth, height = baseHeight;
            for (std::uint32_t level = 0u; level < mipCount; ++level) {
                const std::size_t levelBytes = levelBytesAt(width, height);
                if (offset > bytes.size() || levelBytes > bytes.size() - offset) return false;
                offset += levelBytes;
                width = std::max(width / 2u, 1u);
                height = std::max(height / 2u, 1u);
            }
        }
    }
    vk::ImageDesc desc;
    desc.kind = vk::ImageKind::Cube;
    desc.format = format;
    desc.width = std::max(baseWidth >> mipSkip, 1u);
    desc.height = std::max(baseHeight >> mipSkip, 1u);
    desc.mipLevels = mipCount - mipSkip;
    const vk::TextureId name = gpu.CreateTexture(desc, "dds cube");
    std::size_t offset = 128u;
    for (std::uint32_t face = 0u; face < 6u; ++face) {
        std::uint32_t width = baseWidth;
        std::uint32_t height = baseHeight;
        for (std::uint32_t level = 0u; level < mipCount; ++level) {
            const std::size_t levelBytes = levelBytesAt(width, height);
            if (level >= mipSkip && blockBytes != 0u) {
                gpu.Upload(name, level - mipSkip, face, 0u, 0u, width, height, bytes.data() + offset, levelBytes);
            } else if (level >= mipSkip) {
                const std::uint32_t masks[4] = {ReadU32Le(bytes, 92u), ReadU32Le(bytes, 96u),
                                                ReadU32Le(bytes, 100u), ReadU32Le(bytes, 104u)};
                if (!DecodeDdsRgbLevelGpu(gpu, name, level - mipSkip, gpu.StageBytes(bytes.data() + offset, levelBytes),
                                          width, height, pixelBytes, masks, face)) {
                    gpu.DestroyTexture(name);
                    return false;
                }
            }
            offset += levelBytes;
            width = std::max(width / 2u, 1u);
            height = std::max(height / 2u, 1u);
        }
    }
    vk::SamplerDesc &sampling = gpu.Sampling(name);
    sampling.addressU = sampling.addressV = sampling.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = mipCount - mipSkip > 1u;
    sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    *nameOut = name;
    return true;
}

vk::TextureId CopyCubeLevels(vk::Gpu &gpu, vk::TextureId source, std::uint32_t firstLevel) {
    if (!gpu.IsTexture(source)) return 0u;
    vk::Image &image = gpu.ImageOf(source);
    const std::uint32_t levels = std::min(gpu.Tex(source).maxLevel + 1u, image.Desc().mipLevels);
    if (firstLevel >= levels) return 0u;
    vk::ImageDesc desc = image.Desc();
    desc.width = image.Width(firstLevel);
    desc.height = image.Height(firstLevel);
    desc.mipLevels = levels - firstLevel;
    const vk::TextureId copy = gpu.CreateTexture(desc, "cube levels");
    for (std::uint32_t level = 0u; level < desc.mipLevels; ++level) {
        for (std::uint32_t face = 0u; face < 6u; ++face) {
            gpu.CopyImage(image, firstLevel + level, face, 0, 0, gpu.ImageOf(copy), level, face, 0, 0,
                          image.Width(firstLevel + level), image.Height(firstLevel + level));
        }
    }
    gpu.Sampling(copy) = gpu.Sampling(source);
    return copy;
}

bool UploadDdsCube(vk::Gpu &gpu, const assets::GameFile &path, bool srgb,
                   vk::TextureId *nameOut,
                   std::uint32_t requestedMipSkip) {
    if (nameOut == nullptr) {
        return false;
    }
    std::vector<unsigned char> bytes;
    return ReadFileBytes(path, &bytes) && bytes.size() >= 128u &&
            UploadDdsCubeBytes(gpu, bytes, srgb, nameOut, requestedMipSkip);
}

bool UploadNormalizationCube(vk::Gpu &gpu, std::uint32_t size,
        unsigned filtering, vk::TextureId *nameOut) {
    if (nameOut == nullptr || size < 2u || size > 4096u) return false;
    std::uint32_t power = 1u;
    while (power <= size / 2u) power *= 2u;
    size = power;
    std::vector<std::array<std::uint16_t, 4u>> pixels(static_cast<std::size_t>(size) * size);
    vk::ImageDesc desc;
    desc.kind = vk::ImageKind::Cube;
    desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    desc.width = desc.height = size;
    const vk::TextureId name = gpu.CreateTexture(desc, "normalization cube");
    for (std::uint32_t face = 0u; face < 6u; ++face) {
        for (std::uint32_t y = 0u; y < size; ++y) {
            for (std::uint32_t x = 0u; x < size; ++x) {
                const auto value = NativeCubeUnpack(NativeCubePack(NativeCubeNormal(face, x, y, size)));
                auto &texel = pixels[static_cast<std::size_t>(y) * size + x];
                for (std::size_t channel = 0u; channel < 4u; ++channel) {
                    texel[channel] = glm::packHalf1x16(value[channel]);
                }
            }
        }
        gpu.Upload(name, 0u, face, 0u, 0u, size, size, pixels.data(), pixels.size() * sizeof(pixels[0]));
    }
    // D3D9/DXVK cube samplers override all three archived address modes.
    // With mip filtering disabled, DXVK retains its zero LOD range/bias and
    // disables anisotropy.
    vk::SamplerDesc &sampling = gpu.Sampling(name);
    sampling.addressU = sampling.addressV = sampling.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampling.minFilter = sampling.magFilter = filtering == 0u ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    sampling.mipmaps = false;
    sampling.minLod = sampling.maxLod = sampling.lodBias = 0.0f;
    sampling.anisotropy = 1.0f;
    *nameOut = name;
    return true;
}

glm::vec3 CubeFaceDirection(std::uint32_t face, std::uint32_t row, std::uint32_t column, std::uint32_t size) {
    const float step = 2.0f / static_cast<float>(size - 1u);
    const float inset = (static_cast<float>(size) - 0.5f) / static_cast<float>(size);
    const float v = (static_cast<float>(row) * step - 1.0f) * inset;
    const float u = (static_cast<float>(column) * step - 1.0f) * inset;
    switch (face) {
    case 0u: return {1.0f, -v, -u};
    case 1u: return {-1.0f, -v, u};
    case 2u: return {u, 1.0f, v};
    case 3u: return {u, -1.0f, -v};
    case 4u: return {u, -v, 1.0f};
    default: return {-u, -v, -1.0f};
    }
}

bool UploadCubeInvHemi(vk::Gpu &gpu, std::uint32_t size, vk::TextureId *nameOut) {
    if (nameOut == nullptr || size < 2u || size > 4096u) {
        return false;
    }
    std::vector<std::uint16_t> pixels(
            static_cast<std::size_t>(size) * size * 2u);
    vk::ImageDesc desc;
    desc.kind = vk::ImageKind::Cube;
    desc.format = VK_FORMAT_R16G16_UNORM;
    desc.width = desc.height = size;
    desc.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO,
                    VK_COMPONENT_SWIZZLE_ONE};
    const vk::TextureId name = gpu.CreateTexture(desc, "cube inverse hemisphere");
    for (std::uint32_t face = 0u; face < 6u; ++face) {
        for (std::uint32_t row = 0u; row < size; ++row) {
            for (std::uint32_t column = 0u; column < size; ++column) {
                const glm::vec3 direction = CubeFaceDirection(face, row, column, size);
                float x = direction.x, y = direction.y, z = direction.z;
                const float lengthSquared = x * x + y * y + z * z;
                const float length = std::sqrt(lengthSquared);
                const float inverseLength = 1.0f / length;
                x *= inverseLength;
                y *= inverseLength;
                z *= inverseLength;
                const float halfOneMinusZ = 0.5f * (1.0f - z);
                const float root = std::sqrt(halfOneMinusZ);
                const float scale = (1.0f / root) * 0.5f;
                const float red = std::clamp(
                        (x * scale + 1.0f) * 0.5f, 0.0f, 1.0f);
                const float green = std::clamp(
                        (y * scale + 1.0f) * 0.5f, 0.0f, 1.0f);
                const std::size_t index =
                        (static_cast<std::size_t>(row) * size + column) * 2u;
                pixels[index] = static_cast<std::uint16_t>(
                        red * 65535.0f);
                pixels[index + 1u] = static_cast<std::uint16_t>(
                        green * 65535.0f);
            }
        }
        gpu.Upload(name, 0u, face, 0u, 0u, size, size, pixels.data(), pixels.size() * sizeof(std::uint16_t));
    }
    vk::SamplerDesc &sampling = gpu.Sampling(name);
    sampling.addressU = sampling.addressV = sampling.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = false;
    *nameOut = name;
    return true;
}

bool UploadSpecularCube(vk::Gpu &gpu, std::uint32_t size, float exponent,
                        vk::TextureId *nameOut) {
    if (nameOut == nullptr || size < 2u || size > 4096u ||
        !std::isfinite(exponent) || exponent < 0.0f) {
        return false;
    }
    std::vector<std::uint8_t> pixels(
            static_cast<std::size_t>(size) * size);
    std::uint32_t levels = 1u;
    for (std::uint32_t axis = size; axis > 1u; axis /= 2u) ++levels;
    vk::ImageDesc desc;
    desc.kind = vk::ImageKind::Cube;
    desc.format = VK_FORMAT_R8_UNORM;
    desc.width = desc.height = size;
    desc.mipLevels = levels;
    // D3DFMT_L8: luminance in every colour channel, opaque alpha.
    desc.swizzle = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R,
                    VK_COMPONENT_SWIZZLE_ONE};
    const vk::TextureId name = gpu.CreateTexture(desc, "specular cube");
    for (std::uint32_t face = 0u; face < 6u; ++face) {
        for (std::uint32_t row = 0u; row < size; ++row) {
            for (std::uint32_t column = 0u; column < size; ++column) {
                const glm::vec3 direction = CubeFaceDirection(face, row, column, size);
                const float inverseLength = 1.0f / std::sqrt(glm::dot(direction, direction));
                const float lobe = std::pow(
                        std::max(direction.z * inverseLength, 0.0f), exponent);
                pixels[static_cast<std::size_t>(row) * size + column] =
                        static_cast<std::uint8_t>(lobe * 255.0f);
            }
        }
        gpu.Upload(name, 0u, face, 0u, 0u, size, size, pixels.data(), pixels.size());
    }
    vk::SamplerDesc &sampling = gpu.Sampling(name);
    sampling.addressU = sampling.addressV = sampling.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = true;
    sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    gpu.GenerateMipmaps(name);
    *nameOut = name;
    return true;
}

bool UploadTgaBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes, bool srgb,
                    vk::TextureId *nameOut,
                    std::uint32_t requestedMipSkip,
                    std::optional<bool> *opacityEligible,
                    const NativeBitmapMips::Policy *bitmapPolicy,
                    bool mipmapped) {
    (void)srgb;
    if (bitmapPolicy && UploadNativeTga(gpu, bytes, *bitmapPolicy, mipmapped,
                                      requestedMipSkip, nameOut)) {
        if (opacityEligible) *opacityEligible = NativeTgaBlendFromOpacityEligible(bytes.data(), bytes.size());
        return true;
    }
    // Retain the existing loader for formats and usage conversions outside
    // the proved native TGA color/opacity pipeline.
    if (nameOut == nullptr) {
        return false;
    }
    TextureLoadScope profile(TextureProducer::TgaFallback, bytes.size());
    // TgaFormat::DecodeRgba on the GPU, then UploadRgbaTexture's mips and
    // sampling.
    vk::TextureId name = 0u;
    std::uint32_t width = 0u, height = 0u;
    if (!DecodeTgaRgbaGpu(gpu, bytes, true, "tga", &name, &width, &height)) {
        return false;
    }
    gpu.GenerateMipmaps(name);
    {
        vk::SamplerDesc &sampling = gpu.Sampling(name);
        sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
        sampling.mipmaps = true;
        sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    }
    if (width > 64u && height > 64u) {
        const std::uint32_t maximumSkip = static_cast<std::uint32_t>(
                std::floor(std::log2(static_cast<double>(
                        std::max(width, height)))));
        gpu.Tex(name).baseLevel = std::min(requestedMipSkip, maximumSkip);
    }
    if (opacityEligible != nullptr) {
        *opacityEligible = NativeTgaBlendFromOpacityEligible(bytes.data(), bytes.size());
    }
    *nameOut = name;
    return true;
}

bool UploadTga(vk::Gpu &gpu, const assets::GameFile &path, bool srgb, vk::TextureId *nameOut,
               std::uint32_t requestedMipSkip,
               std::optional<bool> *opacityEligible,
               const NativeBitmapMips::Policy *bitmapPolicy,
               bool mipmapped) {
    std::vector<unsigned char> bytes;
    return ReadFileBytes(path, &bytes) &&
           UploadTgaBytes(gpu, bytes, srgb, nameOut, requestedMipSkip, opacityEligible, bitmapPolicy, mipmapped);
}

bool UploadInstalledTexture(vk::Gpu &gpu, const assets::GameFile &path, bool srgb,
                            vk::TextureId *nameOut,
                            std::uint32_t requestedMipSkip,
                            std::optional<bool> *opacityEligible,
                            const NativeBitmapMips::Policy *bitmapPolicy,
                            bool mipmapped) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (extension == ".dds") {
        return UploadDds(gpu, path, srgb, nameOut, requestedMipSkip, opacityEligible);
    }
    if (extension == ".tga") {
        return UploadTga(gpu, path, srgb, nameOut, requestedMipSkip, opacityEligible, bitmapPolicy, mipmapped);
    }
    return false;
}

bool DecodeTgaWrappedSample(const std::vector<unsigned char> &bytes,
                            float u,
                            std::array<float, 3> *colorOut) {
    if (colorOut == nullptr || bytes.size() < 18u) {
        return false;
    }
    std::array<unsigned char, 18> header{};
    std::copy_n(bytes.data(), header.size(), header.data());
    if (header[1] != 0u || header[2] != 2u ||
        (header[16] != 24u && header[16] != 32u)) {
        return false;
    }
    const std::uint32_t width = header[12] |
            (static_cast<std::uint32_t>(header[13]) << 8u);
    const std::uint32_t height = header[14] |
            (static_cast<std::uint32_t>(header[15]) << 8u);
    const std::size_t pixelBytes = header[16] / 8u;
    const std::size_t pixelOffset = 18u + header[0];
    if (width == 0u || height == 0u || pixelOffset > bytes.size() ||
        static_cast<std::uint64_t>(width) * height >
                std::numeric_limits<std::size_t>::max() / pixelBytes ||
        static_cast<std::size_t>(width) * height * pixelBytes >
                bytes.size() - pixelOffset) {
        return false;
    }
    std::vector<std::uint8_t> rgba(
            static_cast<std::size_t>(width) * height * 4u);
    for (std::size_t pixel = 0u;
         pixel < static_cast<std::size_t>(width) * height; ++pixel) {
        const unsigned char *source = bytes.data() + pixelOffset +
                pixel * pixelBytes;
        rgba[pixel * 4u] = source[2];
        rgba[pixel * 4u + 1u] = source[1];
        rgba[pixel * 4u + 2u] = source[0];
        rgba[pixel * 4u + 3u] = pixelBytes == 4u
                ? source[3] : 255u;
    }
    const std::array<std::uint8_t, 4> sample =
            FilterWrappedPixel(rgba, width, height, u, 0.0f);
    *colorOut = NativeWeatherImageRgb(sample);
    return true;
}

bool LoadTgaWrappedSample(const assets::GameFile &path,
                          float u,
                          std::array<float, 3> *colorOut) {
    std::vector<unsigned char> bytes;
    return ReadFileBytes(path, &bytes) &&
           DecodeTgaWrappedSample(bytes, u, colorOut);
}



}  // namespace foreverviewer
