// Texture kernels against their CPU references: random inputs through
// both, texture bytes compared exactly. Runs in a few seconds on any
// Vulkan device (lavapipe: VK_DRIVER_FILES=.../lvp_icd.json).
//
//   foreverviewer-texture-kernel-parity [--device N] [--seed S]

#include "app/viewer/native_bitmap_upload.h"
#include "app/viewer/native_dds_texture.h"
#include "app/viewer/native_mip_kernels.h"
#include "app/viewer/native_tga_texture.h"
#include "format/materials/tga_image.h"
#include "format/materials/dds_image.h"
#include "format/materials/encoded_texture.h"
#include "app/viewer/native_scene_texture.h"
#include "app/viewer/native_specular_lut_texture.h"
#include "app/viewer/native_projector_image_gpu.h"
#include "app/viewer/native_height_effects_texture.h"
#include "app/viewer/native_height_normal_texture.h"
#include "app/viewer/native_texture_kernels.h"
#include "app/vk/gpu.h"
#include "engine/rendering/plug_image_dxt.h"

#include <glm/gtc/packing.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "app/viewer/native_texture_reference.h"

namespace vk = foreverviewer::vk;
using NativeBitmapSurface::Format;

namespace {

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string &what) {
    ++checks;
    if (!ok) {
        ++failures;
        if (failures <= 20 || std::getenv("PARITY_ALL")) std::printf("FAIL %s\n", what.c_str());
    }
}

// Every texel byte of one level (blocks for BC formats), waiting for the GPU.
std::vector<unsigned char> ReadLevel(vk::Gpu &gpu, vk::TextureId texture, std::uint32_t level,
                                     std::uint32_t layer = 0u) {
    vk::Image &image = gpu.ImageOf(texture);
    const VkFormat format = image.Desc().format;
    const std::uint32_t width = image.Width(level), height = image.Height(level);
    const bool block = vk::FormatIsBlockCompressed(format);
    const VkDeviceSize size = block ? VkDeviceSize((width + 3u) / 4u) * ((height + 3u) / 4u) * vk::FormatBlockBytes(format)
                                    : VkDeviceSize(width) * height * vk::FormatBlockBytes(format);
    vk::Buffer readback(gpu.Vulkan().Memory(), size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    gpu.Immediate([&](VkCommandBuffer commands) {
        image.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1u};
        copy.imageExtent = {width, height, 1u};
        vkCmdCopyImageToBuffer(commands, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Handle(), 1u,
                               &copy);
        image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    readback.Invalidate();
    std::vector<unsigned char> bytes(size);
    std::memcpy(bytes.data(), readback.Mapped(), size);
    return bytes;
}

// The CPU path UploadNativeBitmapLevel had: Convert, then widen RGB8 or
// expand A2W10V10U10 to RGBA16F.
bool ReferenceSurface(Format format, std::uint32_t usage, const PlugImageLayout &image, const unsigned char *source,
                      std::size_t sourceSize, std::vector<unsigned char> *out) {
    const std::size_t pitch = std::size_t(image.width) * NativeBitmapSurface::PixelBytes(format);
    std::vector<unsigned char> pixels(pitch * image.height);
    if (!NativeBitmapSurface::Convert(format, usage, image, source, sourceSize, pixels.data(),
                                                      pixels.size(), pitch)) {
        return false;
    }
    const std::size_t count = std::size_t(image.width) * image.height;
    if (format == Format::Awvu2101010) {
        std::vector<std::uint16_t> expanded(count * 4u);
        for (std::size_t i = 0u; i < expanded.size(); i += 4u) {
            const auto packed = NativeBitmapSurface::Word(pixels.data() + i) |
                    (NativeBitmapSurface::Word(pixels.data() + i + 2u) << 16u);
            for (unsigned c = 0u; c < 3u; ++c) {
                const int value = (packed >> (10u * c)) & 1023u;
                expanded[i + c] = glm::packHalf1x16(std::max(float(value >= 512 ? value - 1024 : value) / 511.0f, -1.0f));
            }
            expanded[i + 3u] = glm::packHalf1x16(float(packed >> 30u) / 3.0f);
        }
        out->resize(expanded.size() * 2u);
        std::memcpy(out->data(), expanded.data(), out->size());
        return true;
    }
    if (foreverviewer::NativeImageFormat(format).widenBgr) {
        out->resize(count * 4u);
        for (std::size_t i = 0u; i < count; ++i) {
            (*out)[4u * i] = pixels[3u * i];
            (*out)[4u * i + 1u] = pixels[3u * i + 1u];
            (*out)[4u * i + 2u] = pixels[3u * i + 2u];
            (*out)[4u * i + 3u] = 255u;
        }
        return true;
    }
    *out = std::move(pixels);
    return true;
}

void SurfaceTests(vk::Gpu &gpu, std::mt19937 &random) {
    const Format formats[] = {Format::Rgb8, Format::Argb8, Format::Xrgb8, Format::Rgb565, Format::Xrgb1555,
                              Format::Argb1555, Format::Argb4444, Format::L8, Format::Qwvu8888,
                              Format::Abgr2101010, Format::Gr1616, Format::Vu88, Format::Vu1616,
                              Format::Awvu2101010};
    const std::uint32_t sizes[][2] = {{1u, 1u}, {7u, 5u}, {64u, 33u}, {130u, 3u}};
    int tested = 0;
    for (const Format format : formats) {
        for (std::uint32_t components = 1u; components <= 4u; ++components) {
            for (const std::uint32_t componentFormat : {0u, 6u}) {
                for (const auto &size : sizes) {
                    PlugImageLayout image;
                    image.width = size[0];
                    image.height = size[1];
                    image.flags = 1u | (components << 2u) | (componentFormat << 5u);
                    const std::size_t bytes = std::size_t(image.width) * image.height * components *
                            image.ComponentByteCount();
                    std::vector<unsigned char> source(bytes);
                    for (auto &byte : source) byte = static_cast<unsigned char>(random());
                    const std::uint32_t usage = random() % 3u;
                    std::vector<unsigned char> expected;
                    if (!ReferenceSurface(format, usage, image, source.data(), source.size(), &expected)) continue;
                    const vk::TextureId texture = foreverviewer::CreateNativeBitmapTexture(
                            gpu, format, image.width, image.height, 1u, false);
                    const bool converted = foreverviewer::UploadNativeBitmapLevel(
                            gpu, texture, format, usage, image, source.data(), source.size(), 0u);
                    const auto actual = ReadLevel(gpu, texture, 0u);
                    Expect(converted && actual == expected,
                           "surface format " + std::to_string(static_cast<int>(format)) + " components " +
                                   std::to_string(components) + " cf " + std::to_string(componentFormat) + " " +
                                   std::to_string(size[0]) + "x" + std::to_string(size[1]));
                    gpu.DestroyTexture(texture);
                    ++tested;
                }
            }
        }
    }
    // A dispatch over the group count limit (2048x2048 texels: 65536 groups).
    {
        PlugImageLayout image;
        image.width = image.height = 2048u;
        image.flags = 1u | (4u << 2u);
        std::vector<unsigned char> source(std::size_t(image.width) * image.height * 4u);
        for (auto &byte : source) byte = static_cast<unsigned char>(random());
        std::vector<unsigned char> expected;
        ReferenceSurface(Format::Argb8, 0u, image, source.data(), source.size(), &expected);
        const vk::TextureId texture = foreverviewer::CreateNativeBitmapTexture(gpu, Format::Argb8, image.width,
                                                                               image.height, 1u, false);
        foreverviewer::UploadNativeBitmapLevel(gpu, texture, Format::Argb8, 0u, image, source.data(), source.size(),
                                               0u);
        Expect(ReadLevel(gpu, texture, 0u) == expected, "surface 2048x2048");
        gpu.DestroyTexture(texture);
    }
    // Normal repacking (3 components read as 4) and zero levels.
    for (const std::uint32_t mode : {1u, 2u}) {
        PlugImageLayout image;
        image.width = 9u;
        image.height = 4u;
        image.flags = 1u | (4u << 2u);
        std::vector<unsigned char> source(std::size_t(image.width) * image.height * 3u);
        for (auto &byte : source) byte = static_cast<unsigned char>(random());
        std::vector<unsigned char> normal(std::size_t(image.width) * image.height * 4u);
        if (mode == 1u) {
            NativeBitmapSurface::NormalRgbToBgra(source.data(), normal.data(),
                                                                std::size_t(image.width) * image.height);
        }
        std::vector<unsigned char> expected;
        ReferenceSurface(Format::Argb8, 28u, image, normal.data(), normal.size(), &expected);
        const vk::TextureId texture = foreverviewer::CreateNativeBitmapTexture(gpu, Format::Argb8, image.width,
                                                                               image.height, 1u, false);
        foreverviewer::UploadNativeBitmapLevel(gpu, texture, Format::Argb8, 28u, image, source.data(), source.size(),
                                               0u, mode);
        Expect(ReadLevel(gpu, texture, 0u) == expected, "surface normal mode " + std::to_string(mode));
        gpu.DestroyTexture(texture);
    }
    std::printf("surface: %d conversions\n", tested);
}

std::vector<unsigned char> DdsHeader(std::uint32_t width, std::uint32_t height, std::uint32_t mips,
                                     std::uint32_t fourCc, std::uint32_t bits, const std::uint32_t masks[4]) {
    std::vector<unsigned char> header(128u, 0u);
    const auto put = [&](std::size_t at, std::uint32_t value) { std::memcpy(header.data() + at, &value, 4u); };
    put(0u, 0x20534444u);
    put(4u, 124u);
    put(12u, height);
    put(16u, width);
    put(28u, mips);
    put(84u, fourCc);
    put(88u, bits);
    for (int i = 0; i < 4; ++i) put(92u + 4u * i, masks[i]);
    return header;
}

void DdsTests(vk::Gpu &gpu, std::mt19937 &random) {
    const std::uint32_t maskSets[][4] = {{0xff0000u, 0xff00u, 0xffu, 0xff000000u},
                                         {0xffu, 0xff00u, 0xff0000u, 0u},
                                         {0x7c00u, 0x3e0u, 0x1fu, 0x8000u},
                                         {0xf800u, 0x7e0u, 0x1fu, 0u},
                                         {0x3ff00000u, 0xffc00u, 0x3ffu, 0xc0000000u}};
    int tested = 0;
    for (const auto &masks : maskSets) {
        for (const std::uint32_t bits : {24u, 32u}) {
            for (const std::uint32_t mips : {1u, 3u}) {
                const std::uint32_t width = 13u, height = 6u;
                auto bytes = DdsHeader(width, height, mips, 0u, bits, masks);
                std::uint32_t w = width, h = height;
                std::vector<std::vector<unsigned char>> levels;
                for (std::uint32_t level = 0u; level < mips; ++level) {
                    std::vector<unsigned char> level_(std::size_t(w) * h * (bits / 8u));
                    for (auto &byte : level_) byte = static_cast<unsigned char>(random());
                    bytes.insert(bytes.end(), level_.begin(), level_.end());
                    levels.push_back(std::move(level_));
                    w = std::max(w / 2u, 1u);
                    h = std::max(h / 2u, 1u);
                }
                vk::TextureId texture = 0u;
                const bool ok = foreverviewer::UploadNativeDdsBytes(gpu, bytes, false, &texture);
                w = width;
                h = height;
                for (std::uint32_t level = 0u; level < mips && ok; ++level) {
                    std::vector<unsigned char> expected;
                    foreverviewer::NativeDdsUploadDetail::DecodeDdsRgbLevel(levels[level].data(), levels[level].size(),
                                                                            w, h, bits / 8u, masks[0], masks[1],
                                                                            masks[2], masks[3], &expected);
                    Expect(ReadLevel(gpu, texture, level) == expected,
                           "dds rgb bits " + std::to_string(bits) + " level " + std::to_string(level));
                    w = std::max(w / 2u, 1u);
                    h = std::max(h / 2u, 1u);
                    ++tested;
                }
                Expect(ok, "dds rgb upload");
                if (texture != 0u) gpu.DestroyTexture(texture);
            }
        }
    }
    // DXT rows in D3D order.
    const std::uint32_t fourCcs[] = {0x31545844u, 0x33545844u, 0x35545844u};
    const std::uint32_t sizes[][2] = {{4u, 4u}, {8u, 12u}, {12u, 8u}, {16u, 20u}, {2u, 2u}, {1u, 1u}, {8u, 2u},
                                      {64u, 64u}};
    const std::uint32_t none[4] = {0u, 0u, 0u, 0u};
    for (const std::uint32_t fourCc : fourCcs) {
        const std::uint32_t blockBytes = fourCc == 0x31545844u ? 8u : 16u;
        for (const auto &size : sizes) {
            const std::uint32_t mips = size[0] >= 8u && size[1] >= 8u ? 3u : 1u;
            auto bytes = DdsHeader(size[0], size[1], mips, fourCc, 0u, none);
            std::vector<std::vector<unsigned char>> levels;
            std::uint32_t w = size[0], h = size[1];
            for (std::uint32_t level = 0u; level < mips; ++level) {
                std::vector<unsigned char> level_(std::size_t((w + 3u) / 4u) * ((h + 3u) / 4u) * blockBytes);
                for (auto &byte : level_) byte = static_cast<unsigned char>(random());
                bytes.insert(bytes.end(), level_.begin(), level_.end());
                levels.push_back(std::move(level_));
                w = std::max(w / 2u, 1u);
                h = std::max(h / 2u, 1u);
            }
            {
                // Stored rows: every block level as it is, in one copy.
                vk::TextureId direct = 0u;
                bool same = foreverviewer::UploadNativeDdsBytes(gpu, bytes, false, &direct);
                for (std::uint32_t level = 0u; same && level < mips; ++level) {
                    same = ReadLevel(gpu, direct, level) == levels[level];
                }
                Expect(same, "dxt stored " + std::to_string(fourCc) + " " + std::to_string(size[0]) + "x" +
                                     std::to_string(size[1]));
                if (direct) gpu.DestroyTexture(direct);
            }
            vk::TextureId texture = 0u;
            const bool ok = foreverviewer::UploadNativeDdsBytes(gpu, bytes, false, &texture, 0u, false, false, true);
            Expect(ok, "dxt upload");
            w = size[0];
            h = size[1];
            for (std::uint32_t level = 0u; level < mips && ok; ++level) {
                std::vector<unsigned char> expected = levels[level];
                PlugImageDxtFlipVertical(&expected, w, h, fourCc);
                Expect(ReadLevel(gpu, texture, level) == expected,
                       "dxt flip " + std::to_string(fourCc) + " " + std::to_string(w) + "x" + std::to_string(h));
                w = std::max(w / 2u, 1u);
                h = std::max(h / 2u, 1u);
                ++tested;
            }
            if (texture != 0u) gpu.DestroyTexture(texture);
        }
    }
    std::printf("dds: %d levels\n", tested);
}

std::vector<unsigned char> ReadBytes(vk::Gpu &gpu, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) {
    vk::Buffer readback(gpu.Vulkan().Memory(), size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    gpu.Immediate([&](VkCommandBuffer commands) {
        const VkBufferCopy copy{offset, 0u, size};
        vkCmdCopyBuffer(commands, buffer, readback.Handle(), 1u, &copy);
    });
    readback.Invalidate();
    std::vector<unsigned char> bytes(size);
    std::memcpy(bytes.data(), readback.Mapped(), size);
    return bytes;
}

void MipTests(vk::Gpu &gpu, std::mt19937 &random) {
    struct Case { std::uint32_t width, height, depth; bool volume; };
    const Case cases[] = {{64u, 64u, 1u, false}, {32u, 8u, 1u, false}, {1u, 16u, 1u, false}, {2u, 2u, 1u, false},
                          {13u, 7u, 1u, false}, {6u, 9u, 1u, false}, {33u, 1u, 1u, false}, {16u, 16u, 4u, true},
                          {8u, 4u, 2u, true}, {128u, 32u, 1u, false}};
    const std::uint32_t usages[] = {0u, 1u, 10u, 20u, 27u, 28u};
    int tested = 0, rejected = 0, mismatched = 0;
    for (const Case &shape : cases) {
        for (unsigned components = 1u; components <= 4u; ++components) {
            for (const unsigned format : {0u, 6u}) {
                for (int variant = 0; variant < 6; ++variant) {
                    NativeBitmapMips::Policy policy;
                    policy.flags4c = usages[random() % 6u] | ((random() % 3u) << 25u) | ((random() % 3u) << 27u);
                    if (random() % 2u) policy.flags4c |= 0x20000000u;
                    if (random() % 2u) policy.flags4c |= 0x200000u;
                    policy.flags50 = (random() % 2u ? 0x180000u : 0u) | ((random() % 4u) << 6u) |
                            ((random() % 2u) ? 0x80000u : 0u) | ((random() % 3u) << 8u);
                    policy.flags54 = random() % 2u ? 0x1000000u : 0u;
                    policy.borderColor = random();
                    policy.lowerAlpha = static_cast<float>(random() % 100u) / 97.0f;
                    if (random() % 3u == 0u) policy.alphaFactors = {0.9f, 0.5f, 0.25f};
                    const std::size_t baseSize = std::size_t(shape.width) * shape.height * shape.depth * components *
                            (format == 6u ? 2u : 1u);
                    NativeBitmapMips::Bytes base(baseSize);
                    for (auto &byte : base) byte = static_cast<unsigned char>(random());
                    std::vector<NativeBitmapMips::Bytes> expected;
                    const bool cpu = NativeBitmapMips::Generate(base, shape.width, shape.height, shape.depth,
                                                                components, format, shape.volume, policy, expected);
                    foreverviewer::GpuMipChain chain;
                    const vk::Gpu::Bytes staged = gpu.StageBytes(base.data(), base.size());
                    const bool gpuOk = foreverviewer::GenerateNativeMipsGpu(
                            gpu, staged, base.size(), shape.width, shape.height, shape.depth, components, format,
                            shape.volume, policy, &chain);
                    const std::string name = "mips " + std::to_string(shape.width) + "x" +
                            std::to_string(shape.height) + "x" + std::to_string(shape.depth) + " c" +
                            std::to_string(components) + " f" + std::to_string(format) + " usage " +
                            std::to_string(policy.flags4c & 255u) + " flags4c " + std::to_string(policy.flags4c) +
                            " flags50 " + std::to_string(policy.flags50);
                    Expect(cpu == gpuOk, name + " (accepted " + std::to_string(cpu) + " vs " +
                                                 std::to_string(gpuOk) + ")");
                    if (!cpu || !gpuOk) { ++rejected; continue; }
                    Expect(expected.size() == chain.offsets.size(), name + " level count");
                    for (std::size_t level = 0u; level < expected.size() && level < chain.offsets.size(); ++level) {
                        const auto actual = ReadBytes(gpu, chain.levels.Handle(), chain.offsets[level],
                                                      chain.sizes[level]);
                        if (actual != expected[level]) {
                            std::size_t differ = 0u, first = actual.size();
                            for (std::size_t i = 0u; i < actual.size(); ++i) {
                                if (actual[i] != expected[level][i]) { ++differ; first = std::min(first, i); }
                            }
                            ++mismatched;
                            Expect(false, name + " level " + std::to_string(level + 1u) + ": " +
                                                  std::to_string(differ) + " bytes differ, first at " +
                                                  std::to_string(first) + " (" + std::to_string(actual[first]) +
                                                  " vs " + std::to_string(expected[level][first]) + ")");
                        } else {
                            Expect(true, name);
                        }
                    }
                    ++tested;
                }
            }
        }
    }
    std::printf("mips: %d chains, %d rejected by both, %d mismatched levels\n", tested, rejected, mismatched);
}

std::vector<unsigned char> RandomTga(std::mt19937 &random, std::uint32_t width, std::uint32_t height,
                                     unsigned bits, bool gray, bool topOrigin, bool binaryAlpha) {
    std::vector<unsigned char> bytes(18u, 0u);
    const unsigned idLength = random() % 3u;
    bytes[0] = static_cast<unsigned char>(idLength);
    bytes[2] = gray ? 3u : 2u;
    bytes[12] = width & 255u; bytes[13] = width >> 8u;
    bytes[14] = height & 255u; bytes[15] = height >> 8u;
    bytes[16] = static_cast<unsigned char>(bits);
    bytes[17] = static_cast<unsigned char>((topOrigin ? 0x20u : 0u) | (bits == 32u ? 8u : 0u));
    for (unsigned i = 0u; i < idLength; ++i) bytes.push_back(static_cast<unsigned char>(random()));
    const unsigned texelBytes = gray ? 1u : bits / 8u;
    for (std::size_t i = 0u; i < std::size_t(width) * height; ++i) {
        for (unsigned c = 0u; c < texelBytes; ++c) {
            unsigned char value = static_cast<unsigned char>(random());
            if (c == 3u && binaryAlpha) value = random() % 2u ? 255u : 0u;
            bytes.push_back(value);
        }
    }
    return bytes;
}

void TgaTests(vk::Gpu &gpu, std::mt19937 &random) {
    struct Shape { std::uint32_t width, height; };
    const Shape shapes[] = {{64u, 64u}, {16u, 4u}, {1u, 1u}, {1u, 8u}, {13u, 7u}, {32u, 32u}, {6u, 6u}, {128u, 16u}};
    const std::uint32_t usages[] = {0u, 1u, 10u, 20u, 27u, 28u};
    int tested = 0, rejected = 0;
    for (const Shape &shape : shapes) {
        for (const unsigned bits : {16u, 24u, 32u, 8u}) {
            for (int variant = 0; variant < 10; ++variant) {
                const bool gray = bits == 8u;
                const auto bytes = RandomTga(random, shape.width, shape.height, gray ? 8u : bits, gray,
                                             random() % 2u, random() % 2u);
                NativeBitmapMips::Policy policy;
                policy.flags4c = usages[random() % 6u] | ((random() % 3u) << 25u) | ((random() % 3u) << 27u) |
                        ((random() % 3u) << 16u);
                if (random() % 3u == 0u) policy.flags4c |= 0x20000000u;
                if (random() % 3u == 0u) policy.flags4c |= 0x200000u;
                policy.flags50 = (random() % 3u == 0u ? (random() % 2u ? 0x180000u : 0x80000u) : 0u) |
                        ((random() % 4u) << 6u) | (random() % 4u == 0u ? 8u : 0u) | (random() % 2u ? 1u : 0u) |
                        ((random() % 3u) << 8u) | (random() % 4u == 0u ? 2u : 0u) | ((random() % 16u) << 25u);
                if (random() % 4u == 0u) policy.flags50 |= 0x100000u;
                policy.flags54 = random() % 2u ? 0x1000000u : 0u;
                policy.borderColor = random();
                policy.lowerAlpha = static_cast<float>(random() % 100u) / 97.0f;
                const bool mipmapped = random() % 4u != 0u;
                const std::uint32_t skip = random() % 3u;
                vk::TextureId expected = 0u, actual = 0u;
                CPlugBitmap bitmap;
                const bool cpu = foreverviewer::PrepareNativeTga(bitmap, bytes, policy, mipmapped) &&
                        foreverviewer::UploadPreparedNativeTga(gpu, bitmap, mipmapped, skip, &expected);
                const bool gpuOk = foreverviewer::UploadNativeTgaGpu(gpu, bytes, policy, mipmapped, skip, &actual);
                const std::string name = "tga " + std::to_string(shape.width) + "x" + std::to_string(shape.height) +
                        " bits " + std::to_string(bits) + " flags4c " + std::to_string(policy.flags4c) + " flags50 " +
                        std::to_string(policy.flags50) + " mips " + std::to_string(mipmapped);
                Expect(cpu == gpuOk, name + " (accepted " + std::to_string(cpu) + " vs " + std::to_string(gpuOk) + ")");
                if (cpu && gpuOk) {
                    const auto &a = gpu.ImageOf(expected).Desc();
                    const auto &b = gpu.ImageOf(actual).Desc();
                    const bool same = a.format == b.format && a.width == b.width && a.height == b.height &&
                            a.mipLevels == b.mipLevels;
                    Expect(same, name + " texture shape");
                    for (std::uint32_t level = 0u; same && level < a.mipLevels; ++level) {
                        Expect(ReadLevel(gpu, expected, level) == ReadLevel(gpu, actual, level),
                               name + " level " + std::to_string(level));
                    }
                    ++tested;
                } else {
                    ++rejected;
                }
                if (expected) gpu.DestroyTexture(expected);
                if (actual) gpu.DestroyTexture(actual);
            }
        }
    }
    std::printf("tga: %d textures, %d rejected\n", tested, rejected);
}

bool ReferenceHeight(vk::Gpu &gpu, bool normalProducer, const std::vector<unsigned char> &bytes,
                     const NativeBitmapMips::Policy &policy, float scale, float mipScale, bool mipmapped,
                     std::uint32_t skip, vk::TextureId *texture) {
    CPlugBitmap bitmap;
    if (!foreverviewer::PrepareNativeTga(bitmap, bytes, policy, mipmapped, true)) return false;
    const auto flags = bitmap.NativeFlags();
    const bool derived = normalProducer ? NativeHeightNormal::Usage(flags[0] & 255u)
                                        : NativeHeightEffects::Usage(flags[0] & 255u);
    if (!derived) return foreverviewer::UploadPreparedNativeTga(gpu, bitmap, mipmapped, skip, texture);
    const auto &source = *bitmap.Image();
    const auto format = foreverviewer::NativeStaticFormat(source.NativeLayout(), flags[0], flags[1]);
    if (normalProducer) {
        std::uint32_t usage = 0u, componentFormat = 0u;
        if (!NativeHeightNormal::Encoding(flags[0] & 255u, format, usage, componentFormat)) return false;
        NativeHeightNormal::Image normal;
        if (!NativeHeightNormal::Build(source, flags[0], flags[2], scale, mipScale, usage, componentFormat, 0u, true,
                                       normal)) return false;
        return foreverviewer::UploadNativeDerivedBitmap(gpu, normal.layout, normal.pixels, format, flags[0], flags[1],
                                                        mipmapped, skip, texture);
    }
    bool displacement = false, extraComponent = false, wide = false;
    if (!NativeHeightEffects::Encoding(flags[0] & 255u, format, displacement, extraComponent, wide)) return false;
    NativeHeightEffects::Image image;
    if (!NativeHeightEffects::Build(source, flags[0], scale, mipScale, displacement, extraComponent, wide, image)) {
        return false;
    }
    return foreverviewer::UploadNativeDerivedBitmap(gpu, image.layout, image.pixels, format, flags[0], flags[1],
                                                    mipmapped, skip, texture);
}

void HeightTests(vk::Gpu &gpu, std::mt19937 &random) {
    struct Shape { std::uint32_t width, height; };
    const Shape shapes[] = {{64u, 64u}, {16u, 4u}, {1u, 1u}, {13u, 7u}, {32u, 8u}, {6u, 10u}};
    const std::uint32_t normalUsages[] = {5u, 6u, 9u, 19u, 26u};
    const std::uint32_t effectUsages[] = {2u, 4u, 8u, 16u};
    int tested = 0, rejected = 0;
    for (const bool normalProducer : {true, false}) {
        for (const Shape &shape : shapes) {
            for (int variant = 0; variant < 16; ++variant) {
                const bool gray = random() % 4u != 0u;
                const auto bytes = RandomTga(random, shape.width, shape.height, gray ? 8u : 24u, gray,
                                             random() % 2u, false);
                NativeBitmapMips::Policy policy;
                policy.flags4c = (normalProducer ? normalUsages[random() % 5u] : effectUsages[random() % 4u]) |
                        ((random() % 3u) << 25u) | ((random() % 3u) << 27u) | ((random() % 3u) << 16u);
                if (random() % 3u == 0u) policy.flags4c |= 0x20000000u;
                policy.flags50 = (random() % 2u ? 1u : 0u) | ((random() % 16u) << 25u) |
                        (random() % 3u == 0u ? 0x40000000u : 0u) | (random() % 3u == 0u ? 0x20000000u : 0u);
                policy.flags54 = random() % 3u == 0u ? 1u : 0u;
                const float scale = static_cast<float>(static_cast<int>(random() % 2000u) - 1000) / 37.0f;
                const float mipScale = static_cast<float>(random() % 300u) / 101.0f;
                const bool mipmapped = random() % 4u != 0u;
                const std::uint32_t skip = random() % 3u;
                vk::TextureId expected = 0u, actual = 0u;
                const bool cpu = ReferenceHeight(gpu, normalProducer, bytes, policy, scale, mipScale, mipmapped, skip,
                                                 &expected);
                const bool gpuOk = normalProducer
                        ? foreverviewer::UploadNativeHeightNormalGpu(gpu, bytes, policy, scale, mipScale, mipmapped,
                                                                     skip, &actual)
                        : foreverviewer::UploadNativeHeightEffectsGpu(gpu, bytes, policy, scale, mipScale, mipmapped,
                                                                      skip, &actual);
                const std::string name = std::string(normalProducer ? "height-normal " : "height-effects ") +
                        std::to_string(shape.width) + "x" + std::to_string(shape.height) + " gray " +
                        std::to_string(gray) + " flags4c " + std::to_string(policy.flags4c) + " flags50 " +
                        std::to_string(policy.flags50) + " scale " + std::to_string(scale);
                Expect(cpu == gpuOk, name + " (accepted " + std::to_string(cpu) + " vs " + std::to_string(gpuOk) + ")");
                if (cpu && gpuOk) {
                    const auto &a = gpu.ImageOf(expected).Desc();
                    const auto &b = gpu.ImageOf(actual).Desc();
                    const bool same = a.format == b.format && a.width == b.width && a.height == b.height &&
                            a.mipLevels == b.mipLevels;
                    Expect(same, name + " texture shape");
                    for (std::uint32_t level = 0u; same && level < a.mipLevels; ++level) {
                        Expect(ReadLevel(gpu, expected, level) == ReadLevel(gpu, actual, level),
                               name + " level " + std::to_string(level));
                    }
                    ++tested;
                } else {
                    ++rejected;
                }
                if (expected) gpu.DestroyTexture(expected);
                if (actual) gpu.DestroyTexture(actual);
            }
        }
    }
    std::printf("height: %d textures, %d rejected\n", tested, rejected);
}

void TgaRgbaTests(vk::Gpu &gpu, std::mt19937 &random) {
    int tested = 0, rejected = 0;
    for (int variant = 0; variant < 120; ++variant) {
        const unsigned type = std::array<unsigned, 4>{2u, 3u, 10u, 11u}[random() % 4u];
        const bool gray = type == 3u || type == 11u;
        const unsigned bytesPerPixel = gray ? 1u : (random() % 2u ? 3u : 4u);
        const std::uint32_t width = 1u + random() % 40u, height = 1u + random() % 30u;
        std::vector<unsigned char> bytes(18u, 0u);
        bytes[0] = static_cast<unsigned char>(random() % 3u);
        bytes[2] = static_cast<unsigned char>(type);
        bytes[12] = width & 255u; bytes[13] = width >> 8u; bytes[14] = height & 255u; bytes[15] = height >> 8u;
        bytes[16] = static_cast<unsigned char>(bytesPerPixel * 8u);
        bytes[17] = static_cast<unsigned char>(random() % 4u << 4u);
        for (unsigned i = 0u; i < bytes[0]; ++i) bytes.push_back(static_cast<unsigned char>(random()));
        const std::size_t pixels = std::size_t(width) * height;
        if (type == 2u || type == 3u) {
            for (std::size_t i = 0u; i < pixels * bytesPerPixel; ++i) bytes.push_back(static_cast<unsigned char>(random()));
        } else {
            std::size_t done = 0u;
            while (done < pixels) {
                const std::size_t count = std::min<std::size_t>(1u + random() % 20u, pixels - done);
                const bool run = random() % 2u;
                bytes.push_back(static_cast<unsigned char>((run ? 0x80u : 0u) | (count - 1u)));
                for (std::size_t i = 0u; i < (run ? 1u : count) * bytesPerPixel; ++i) {
                    bytes.push_back(static_cast<unsigned char>(random()));
                }
                done += count;
            }
        }
        if (random() % 8u == 0u) bytes.resize(bytes.size() - 1u - random() % 5u);  // truncated
        const auto expected = TgaFormat::DecodeRgba(bytes.data(), bytes.size());
        vk::TextureId texture = 0u;
        std::uint32_t w = 0u, h = 0u;
        const bool ok = foreverviewer::DecodeTgaRgbaGpu(gpu, bytes, false, "tga", &texture, &w, &h);
        const std::string name = "tga-rgba type " + std::to_string(type) + " bpp " + std::to_string(bytesPerPixel) +
                " " + std::to_string(width) + "x" + std::to_string(height) + " flags " + std::to_string(bytes[17]);
        Expect(ok == expected.has_value(), name + " accepted");
        if (ok && expected) {
            Expect(ReadLevel(gpu, texture, 0u) == expected->pixels, name);
            ++tested;
        } else {
            ++rejected;
        }
        if (texture) gpu.DestroyTexture(texture);
    }
    std::printf("tga-rgba: %d images, %d rejected\n", tested, rejected);
}

void DxtRgbaTests(vk::Gpu &gpu, std::mt19937 &random) {
    const std::uint32_t fourCcs[] = {0x31545844u, 0x33545844u, 0x35545844u};
    const std::uint32_t none[4] = {0u, 0u, 0u, 0u};
    int tested = 0;
    for (const std::uint32_t fourCc : fourCcs) {
        for (const auto size : {std::array<std::uint32_t, 2>{64u, 32u}, {13u, 7u}, {1u, 1u}, {6u, 2u}, {130u, 9u}}) {
            const std::uint32_t blockBytes = fourCc == 0x31545844u ? 8u : 16u;
            std::uint32_t mips = 0u;
            for (std::uint32_t axis = std::max(size[0], size[1]); axis; axis >>= 1u) ++mips;
            auto bytes = DdsHeader(size[0], size[1], mips, fourCc, 0u, none);
            std::uint32_t w = size[0], h = size[1];
            for (std::uint32_t level = 0u; level < mips; ++level) {
                for (std::size_t i = 0u; i < std::size_t((w + 3u) / 4u) * ((h + 3u) / 4u) * blockBytes; ++i) {
                    bytes.push_back(static_cast<unsigned char>(random()));
                }
                w = std::max(w / 2u, 1u);
                h = std::max(h / 2u, 1u);
            }
            const auto expected = DdsFormat::DecodeRgbaMipChain(bytes.data(), bytes.size());
            Expect(expected.has_value() && expected->size() == mips, "dxt-rgba reference");
            if (!expected) continue;
            vk::ImageDesc desc;
            desc.width = size[0];
            desc.height = size[1];
            desc.mipLevels = mips;
            const vk::TextureId texture = gpu.CreateTexture(desc, "dxt rgba");
            std::size_t offset = 128u;
            w = size[0];
            h = size[1];
            for (std::uint32_t level = 0u; level < mips; ++level) {
                const std::size_t levelBytes = std::size_t((w + 3u) / 4u) * ((h + 3u) / 4u) * blockBytes;
                foreverviewer::DecodeDxtRgbaLevelGpu(gpu, texture, level, gpu.StageBytes(bytes.data() + offset, levelBytes),
                                                     w, h, fourCc);
                offset += levelBytes;
                w = std::max(w / 2u, 1u);
                h = std::max(h / 2u, 1u);
            }
            for (std::uint32_t level = 0u; level < mips; ++level) {
                Expect(ReadLevel(gpu, texture, level) == (*expected)[level].pixels,
                       "dxt-rgba " + std::to_string(fourCc) + " " + std::to_string(size[0]) + "x" +
                               std::to_string(size[1]) + " level " + std::to_string(level));
                ++tested;
            }
            gpu.DestroyTexture(texture);
        }
    }
    std::printf("dxt-rgba: %d levels\n", tested);
}

// Scene textures kept encoded: Probe and HasNonOpaqueAlpha against the
// CPU decode, and the GPU-made level 0 against the decoded texels.
void EncodedSceneTests(vk::Gpu &gpu, std::mt19937 &random) {
    namespace sandbox = forevervalidator::experimental;
    int tested = 0, rejected = 0;
    const std::uint32_t maskSets[][4] = {{0xff0000u, 0xff00u, 0xffu, 0xff000000u}, {0xffu, 0xff00u, 0u, 0u},
                                         {0x7c00u, 0x3e0u, 0x1fu, 0x8000u}};
    for (int variant = 0; variant < 90; ++variant) {
        std::vector<unsigned char> bytes;
        EncodedTexture::Kind kind = EncodedTexture::Kind::Dds;
        const std::uint32_t width = 1u + random() % 70u, height = 1u + random() % 40u;
        const int shape = variant % 6;
        if (shape <= 2) {
            const std::uint32_t fourCc = std::array<std::uint32_t, 3>{0x31545844u, 0x33545844u, 0x35545844u}[shape];
            const std::uint32_t none[4] = {0u, 0u, 0u, 0u};
            const std::uint32_t mips = 1u + random() % 4u;
            bytes = DdsHeader(width, height, mips, fourCc, 0u, none);
            std::uint32_t w = width, h = height;
            for (std::uint32_t level = 0u; level < mips; ++level) {
                const std::size_t size = std::size_t((w + 3u) / 4u) * ((h + 3u) / 4u) * (fourCc == 0x31545844u ? 8u : 16u);
                for (std::size_t i = 0u; i < size; ++i) {
                    // Mostly opaque blocks, so the alpha answer varies.
                    unsigned char value = static_cast<unsigned char>(random());
                    if (variant % 4 != 0 && fourCc == 0x33545844u && i % 16u < 8u) value = 0xffu;
                    if (variant % 4 != 0 && fourCc == 0x35545844u && i % 16u < 2u) value = 0xffu;
                    bytes.push_back(value);
                }
                w = std::max(w / 2u, 1u);
                h = std::max(h / 2u, 1u);
            }
        } else if (shape == 3) {
            const auto &masks = maskSets[random() % 3u];
            const std::uint32_t bits = random() % 2u ? 24u : 32u;
            bytes = DdsHeader(width, height, 1u, 0u, bits, masks);
            for (std::size_t i = 0u; i < std::size_t(width) * height * (bits / 8u); ++i) {
                bytes.push_back(variant % 3 ? 0xffu : static_cast<unsigned char>(random()));
            }
        } else {
            kind = EncodedTexture::Kind::Tga;
            bytes = RandomTga(random, width, height, shape == 4 ? 32u : 24u, false, random() % 2u, variant % 3 != 0);
            if (variant % 5 == 0) for (std::size_t i = 18u; i < bytes.size(); i += 4u) bytes[i] = 0xffu;
        }
        if (random() % 9u == 0u) bytes.resize(bytes.size() - 1u - random() % 8u);
        const auto decoded = EncodedTexture::Decode(kind, bytes.data(), bytes.size());
        const auto probed = EncodedTexture::Probe(kind, bytes.data(), bytes.size());
        const std::string name = std::string(kind == EncodedTexture::Kind::Dds ? "encoded dds " : "encoded tga ") +
                std::to_string(variant);
        Expect(decoded.has_value() == probed.has_value(), name + " accepted");
        if (!decoded || !probed) { ++rejected; continue; }
        bool sizes = decoded->size() == probed->levels.size();
        bool alpha = false;
        for (std::size_t level = 0u; sizes && level < decoded->size(); ++level) {
            sizes = (*decoded)[level].width == probed->levels[level].width &&
                    (*decoded)[level].height == probed->levels[level].height;
            for (std::size_t i = 3u; i < (*decoded)[level].pixels.size(); i += 4u) {
                alpha = alpha || (*decoded)[level].pixels[i] != 255u;
            }
        }
        Expect(sizes, name + " level sizes");
        Expect(alpha == EncodedTexture::HasNonOpaqueAlpha(kind, bytes.data(), bytes.size()), name + " alpha");
        // Sampled decoded bytes (the bake input digest) at random places.
        {
            std::optional<TgaFormat::RgbaImage> tga;
            bool same = true;
            for (std::size_t level = 0u; level < decoded->size(); ++level) {
                const auto &pixels = (*decoded)[level].pixels;
                for (int sample = 0; sample < 12 && !pixels.empty(); ++sample) {
                    const std::size_t count = std::min<std::size_t>(8u, pixels.size());
                    const std::size_t offset = random() % (pixels.size() - count + 1u);
                    std::uint8_t out[8]{};
                    EncodedTexture::DecodedBytes(kind, bytes.data(), bytes.size(), level, offset, count, out, &tga);
                    same = same && std::memcmp(out, pixels.data() + offset, count) == 0;
                }
            }
            Expect(same, name + " sampled bytes");
        }
        sandbox::PhysicsSandboxRenderTexture texture;
        texture.width = probed->levels[0].width;
        texture.height = probed->levels[0].height;
        texture.encoded = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
        texture.encodedKind = static_cast<std::uint8_t>(kind);
        const vk::TextureId made = foreverviewer::UploadSceneTextureRgba(gpu, texture, random() % 2u, "scene");
        Expect(made != 0u && ReadLevel(gpu, made, 0u) == (*decoded)[0].pixels, name + " level 0");
        if (made) gpu.DestroyTexture(made);
        // Every level, as the bake reads them.
        foreverviewer::SceneTextureLevels chain;
        bool levels = foreverviewer::DecodeSceneTextureLevels(gpu, texture, &chain) &&
                chain.levels.size() == decoded->size();
        for (std::size_t level = 0u; levels && level < decoded->size(); ++level) {
            const auto &expected = (*decoded)[level].pixels;
            const auto bytes = gpu.ReadBytes({chain.texels.buffer, chain.levels[level].offset}, expected.size());
            levels = chain.levels[level].width == (*decoded)[level].width &&
                    chain.levels[level].height == (*decoded)[level].height &&
                    std::memcmp(bytes.data(), expected.data(), expected.size()) == 0;
        }
        Expect(levels, name + " every level");
        ++tested;
    }
    std::printf("encoded scene textures: %d, %d rejected\n", tested, rejected);
}

void SpecularLutTests(vk::Gpu &gpu, std::mt19937 &random) {
    int tested = 0;
    for (const std::uint32_t size : {2u, 16u, 64u, 256u, 1024u}) {
        for (int variant = 0; variant < 4; ++variant) {
            const float exponent = static_cast<float>(random() % 400u) / 7.0f;
            const std::uint32_t flags4c = 0x100000u | ((random() % 3u) << 25u) | ((random() % 3u) << 27u);
            const std::uint32_t flags50 = (random() % 4u) << 6u;
            std::vector<std::uint8_t> pixels(size);
            for (std::uint32_t index = 0u; index < size; ++index) {
                const float coordinate = static_cast<float>(index) / static_cast<float>(size - 1u);
                pixels[index] = static_cast<std::uint8_t>(std::pow(coordinate, exponent) * 255.0f);
            }
            const auto levels = foreverviewer::NativeGeneratedL8MipLevels(pixels, flags4c, flags50);
            vk::TextureId texture = 0u;
            const bool ok = foreverviewer::UploadNativeSpecularLut(gpu, size, exponent, flags4c, flags50, &texture);
            bool same = ok && gpu.ImageOf(texture).Desc().mipLevels == levels.size() + 1u &&
                    ReadLevel(gpu, texture, 0u) == pixels;
            for (std::size_t level = 0u; same && level < levels.size(); ++level) {
                same = ReadLevel(gpu, texture, static_cast<std::uint32_t>(level + 1u)) == levels[level];
            }
            Expect(same, "specular lut " + std::to_string(size) + " flags4c " + std::to_string(flags4c));
            if (texture) gpu.DestroyTexture(texture);
            ++tested;
        }
    }
    std::printf("specular lut: %d\n", tested);
}

void ProjectorTests(vk::Gpu &gpu, std::mt19937 &random) {
    int tested = 0;
    for (int variant = 0; variant < 40; ++variant) {
        const std::uint32_t width = variant % 2 ? 32u : 1u + random() % 50u;
        const std::uint32_t height = variant % 2 ? 16u : 1u + random() % 50u;
        const std::uint32_t flags4c = 0x100000u | ((random() % 3u) << 25u) | ((random() % 3u) << 27u);
        const std::uint32_t flags50 = random() % 5u == 0u ? 0x80000u : 0u;
        std::vector<std::uint8_t> rgba(std::size_t(width) * height * 4u);
        for (auto &byte : rgba) byte = static_cast<std::uint8_t>(random());
        const auto levels = foreverviewer::NativeProjectorMipLevels(rgba, width, height, 4u, flags4c, flags50);
        std::optional<std::array<std::uint8_t, 3u>> expected;
        if (!levels.empty()) expected = {{levels.back()[0], levels.back()[1], levels.back()[2]}};
        const auto actual = foreverviewer::ProjectorRgbaColorGpu(gpu, gpu.StageBytes(rgba.data(), rgba.size()), width,
                                                                 height, flags4c, flags50);
        Expect(actual == expected, "projector rgba " + std::to_string(width) + "x" + std::to_string(height) +
                                           " flags4c " + std::to_string(flags4c));
        ++tested;
    }
    const std::uint32_t none[4] = {0u, 0u, 0u, 0u};
    for (const std::uint32_t fourCc : {0x31545844u, 0x33545844u, 0x35545844u}) {
        for (const std::uint32_t mips : {1u, 3u, 7u}) {
            auto bytes = DdsHeader(64u, 32u, mips, fourCc, 0u, none);
            std::uint32_t w = 64u, h = 32u;
            for (std::uint32_t level = 0u; level < mips; ++level) {
                for (std::size_t i = 0u; i < std::size_t((w + 3u) / 4u) * ((h + 3u) / 4u) * (fourCc == 0x31545844u ? 8u : 16u); ++i)
                    bytes.push_back(static_cast<unsigned char>(random()));
                w = std::max(w / 2u, 1u);
                h = std::max(h / 2u, 1u);
            }
            const auto chain = DdsFormat::DecodeRgbaMipChain(bytes.data(), bytes.size());
            std::optional<std::array<std::uint8_t, 3u>> expected;
            if (chain && chain->size() > 1u) {
                const auto &pixel = chain->back().pixels;
                expected = {{pixel[0], pixel[1], pixel[2]}};
            }
            Expect(foreverviewer::ProjectorDdsColorGpu(gpu, bytes, 0u) == expected,
                   "projector dds " + std::to_string(fourCc) + " mips " + std::to_string(mips));
            ++tested;
        }
    }
    std::printf("projector colours: %d\n", tested);
}

}  // namespace

int main(int argc, char **argv) {
    vk::DeviceOptions options;
    options.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
    unsigned seed = 1u;
    for (int index = 1; index + 1 < argc; index += 2) {
        const std::string argument = argv[index];
        if (argument == "--device") options.physicalDeviceIndex = static_cast<std::uint32_t>(std::atoi(argv[index + 1]));
        else if (argument == "--seed") seed = static_cast<unsigned>(std::strtoul(argv[index + 1], nullptr, 10));
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto start = std::chrono::steady_clock::now();
    vk::Device device(options);
    vk::Context context(device, 1u);
    vk::Gpu gpu(context);
    std::printf("device: %s\n", device.Name().c_str());
    std::mt19937 random(seed);
    SurfaceTests(gpu, random);
    DdsTests(gpu, random);
    MipTests(gpu, random);
    TgaTests(gpu, random);
    HeightTests(gpu, random);
    TgaRgbaTests(gpu, random);
    DxtRgbaTests(gpu, random);
    EncodedSceneTests(gpu, random);
    SpecularLutTests(gpu, random);
    ProjectorTests(gpu, random);
    gpu.Vulkan().Drain();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("%d checks, %d failures, validation errors %u, %.0f ms\n", checks, failures,
                device.ValidationErrors(), ms);
    return failures == 0 && device.ValidationErrors() == 0u ? 0 : 1;
}
