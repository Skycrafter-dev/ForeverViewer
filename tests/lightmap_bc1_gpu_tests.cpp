// The GPU DXT1 encoder gives CompressDxt1D3dx9Chain's bytes. Runs on the
// default Vulkan device (VK_DRIVER_FILES selects lavapipe).
//
//   foreverviewer-lightmap-bc1-gpu-tests [REF_FILE...]
//
// REF_FILE: CPU light-map references written by foreverviewer-lightmap-bake
// (--ref), encoded both ways as well.

#include <cfenv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "app/viewer/lightmap_bc1_gpu.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/vk/device.h"
#include "format/materials/dxt1_compressor.h"

namespace {

using Clock = std::chrono::steady_clock;

double Ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Smooth light-map-like content with noise and flat runs.
std::vector<std::uint8_t> Image(std::uint32_t size, std::uint32_t seed) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(size) * size * 4u);
    std::uint32_t state = seed;
    for (std::uint32_t y = 0u; y < size; ++y) {
        for (std::uint32_t x = 0u; x < size; ++x) {
            state = state * 1664525u + 1013904223u;
            const std::size_t texel = (static_cast<std::size_t>(y) * size + x) * 4u;
            const bool flat = ((x / 16u + y / 16u) % 5u) == 0u;
            rgba[texel] = flat ? 200u : static_cast<std::uint8_t>((x * 255u) / size + (state >> 29u));
            rgba[texel + 1u] = flat ? 200u : static_cast<std::uint8_t>((y * 255u) / size + ((state >> 24u) & 7u));
            rgba[texel + 2u] = static_cast<std::uint8_t>(seed & 1u ? state >> 24u : 0u);
            rgba[texel + 3u] = 255u;
        }
    }
    return rgba;
}

bool Check(foreverviewer::GpuBc1Encoder &encoder, const std::string &name, const std::vector<std::uint8_t> &rgba,
           std::uint32_t size, std::uint32_t levels) {
    const auto cpuStart = Clock::now();
    const auto cpu = DdsFormat::CompressDxt1D3dx9Chain(rgba.data(), rgba.size(), size, size, levels);
    const double cpuMs = Ms(cpuStart);
    std::vector<std::vector<std::uint8_t>> gpu;
    std::string error;
    const auto gpuStart = Clock::now();
    if (!cpu || !encoder.EncodeChain(rgba.data(), size, levels, &gpu, &error)) {
        std::printf("%s: encode failed: %s\n", name.c_str(), error.c_str());
        return false;
    }
    const double gpuMs = Ms(gpuStart);
    std::size_t blocks = 0u, different = 0u;
    for (std::uint32_t level = 0u; level < levels; ++level) {
        const auto &a = (*cpu)[level];
        const auto &b = gpu[level];
        if (a.size() != b.size()) {
            std::printf("%s: level %u size %zu vs %zu\n", name.c_str(), level, a.size(), b.size());
            return false;
        }
        for (std::size_t offset = 0u; offset < a.size(); offset += 8u) {
            ++blocks;
            if (std::memcmp(a.data() + offset, b.data() + offset, 8u) != 0) {
                if (different < 3u) {
                    std::printf("%s: level %u block %zu cpu", name.c_str(), level, offset / 8u);
                    for (int i = 0; i < 8; ++i) std::printf(" %02x", a[offset + i]);
                    std::printf(" gpu");
                    for (int i = 0; i < 8; ++i) std::printf(" %02x", b[offset + i]);
                    std::printf("\n");
                }
                ++different;
            }
        }
    }
    std::printf("%s: %ux%u levels=%u blocks=%zu different=%zu cpu=%.1f ms gpu=%.1f ms (dispatches %.2f ms)\n",
                name.c_str(), size, size, levels, blocks, different, cpuMs, gpuMs, encoder.LastGpuMs());
    return different == 0u;
}

volatile float Sink;

std::array<float, 4u> Expected(float a, float b) {
    std::array<float, 4u> result{};
    volatile float x = a, y = b;
    std::fesetround(FE_TOWARDZERO);
    Sink = x * y;
    result[0] = Sink;
    Sink = x + y;
    result[1] = Sink;
    Sink = x / y;
    result[2] = Sink;
    std::fesetround(FE_TONEAREST);
    Sink = x / y;
    result[3] = Sink;
    return result;
}

bool CheckArithmetic(foreverviewer::GpuBc1Encoder &encoder) {
    std::vector<std::array<float, 2u>> pairs;
    std::uint32_t state = 99u;
    const auto next = [&]() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8u) / 16777216.0f;
    };
    for (int index = 0; index < 100000; ++index) {
        const float scaleA = std::ldexp(1.0f, static_cast<int>(next() * 16.0f) - 10);
        const float scaleB = std::ldexp(1.0f, static_cast<int>(next() * 16.0f) - 10);
        float a = (next() * 2.0f - 1.0f) * scaleA;
        float b = (next() * 2.0f - 1.0f) * scaleB;
        if (b == 0.0f) b = 1.0f;
        pairs.push_back({a, b});
    }
    std::vector<std::array<float, 4u>> results;
    std::string error;
    if (!encoder.Arithmetic(pairs, &results, &error)) {
        std::printf("arithmetic: %s\n", error.c_str());
        return false;
    }
    const char *names[4] = {"mul rtz", "add rtz", "div rtz", "div rte"};
    std::array<int, 4u> wrong{};
    for (std::size_t index = 0u; index < pairs.size(); ++index) {
        const auto expected = Expected(pairs[index][0], pairs[index][1]);
        for (std::size_t op = 0u; op < 4u; ++op) {
            if (std::memcmp(&expected[op], &results[index][op], sizeof(float)) != 0) {
                if (wrong[op]++ < 2) {
                    std::printf("%s(%.9g, %.9g): cpu %.9g gpu %.9g\n", names[op], pairs[index][0], pairs[index][1],
                                expected[op], results[index][op]);
                }
            }
        }
    }
    std::printf("arithmetic: %zu pairs, wrong mul=%d add=%d div=%d div-rte=%d\n", pairs.size(), wrong[0], wrong[1],
                wrong[2], wrong[3]);
    return wrong == std::array<int, 4u>{};
}

// The device copy for the texture: the CPU chain in texture row order.
bool CheckTextureLevels(foreverviewer::vk::Device &device, foreverviewer::GpuBc1Encoder &encoder,
                        std::uint32_t size, std::uint32_t levelCount) {
    const auto rgba = Image(size, 11u);
    auto expected = DdsFormat::CompressDxt1D3dx9Chain(rgba.data(), rgba.size(), size, size, levelCount);
    std::shared_ptr<foreverviewer::GpuBc1Levels> texture;
    std::string error;
    if (!expected || !encoder.EncodeChain(rgba.data(), size, levelCount, nullptr, &error, &texture) || !texture) {
        std::printf("texture levels: encode failed: %s\n", error.c_str());
        return false;
    }
    VkDeviceSize total = 0u;
    for (std::uint32_t level = 0u; level < levelCount; ++level) {
        const auto side = size >> level;
        if (!foreverviewer::NativeDxtFlipVertical(&(*expected)[level], side, side, 0x31545844u)) return false;
        total += (*expected)[level].size();
    }
    const VkDevice handle = device.Handle();
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = total;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer host = VK_NULL_HANDLE;
    vkCreateBuffer(handle, &info, nullptr, &host);
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(handle, host, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    vkAllocateMemory(handle, &allocate, nullptr, &memory);
    vkBindBufferMemory(handle, host, memory, 0u);
    // As the renderer: the graphics queue reads after the encode's semaphore.
    device.WaitTimeline(texture->Done(), texture->DoneValue());
    device.Immediate([&](VkCommandBuffer commands) {
        const VkBufferCopy copy{0u, 0u, total};
        vkCmdCopyBuffer(commands, texture->Buffer(), host, 1u, &copy);
    });
    void *mapped = nullptr;
    vkMapMemory(handle, memory, 0u, VK_WHOLE_SIZE, 0u, &mapped);
    std::size_t different = 0u;
    for (std::uint32_t level = 0u; level < levelCount; ++level) {
        const auto &bytes = (*expected)[level];
        different += std::memcmp(static_cast<const std::uint8_t *>(mapped) + texture->Offset(level), bytes.data(),
                                 bytes.size()) != 0 ? 1u : 0u;
    }
    vkUnmapMemory(handle, memory);
    vkDestroyBuffer(handle, host, nullptr);
    vkFreeMemory(handle, memory, nullptr);
    std::printf("texture levels %ux%u: %zu of %u levels differ from the flipped CPU chain\n", size, size, different,
                levelCount);
    return different == 0u;
}

}  // namespace

int main(int argc, char **argv) {
    std::unique_ptr<foreverviewer::vk::Device> device;
    try {
        foreverviewer::vk::DeviceOptions options;
        options.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
        device = std::make_unique<foreverviewer::vk::Device>(options);
    } catch (const std::exception &failure) {
        std::printf("no Vulkan device: %s\n", failure.what());
        return 1;
    }
    std::printf("device: %s\n", device->Name().c_str());
    std::string error;
    const auto createStart = Clock::now();
    auto encoder = foreverviewer::GpuBc1Encoder::Create(*device, &error);
    if (!encoder) {
        std::printf("encoder: %s\n", error.c_str());
        return 1;
    }
    std::printf("encoder created in %.1f ms\n", Ms(createStart));
    bool passed = CheckArithmetic(*encoder);
    passed &= Check(*encoder, "random64", Image(64u, 7u), 64u, 4u);
    passed &= Check(*encoder, "random256", Image(256u, 8u), 256u, 2u);
    passed &= Check(*encoder, "flat", std::vector<std::uint8_t>(128u * 128u * 4u, 255u), 128u, 2u);
    passed &= Check(*encoder, "random2048", Image(2048u, 9u), 2048u, 2u);
    passed &= CheckTextureLevels(*device, *encoder, 256u, 2u);
    passed &= CheckTextureLevels(*device, *encoder, 64u, 4u);
    for (int index = 1; index < argc; ++index) {
        std::ifstream file(argv[index], std::ios::binary);
        char magic[4]{};
        std::uint32_t atlas = 0u;
        if (!file.read(magic, 4) || std::memcmp(magic, "FVLR", 4) != 0 ||
            !file.read(reinterpret_cast<char *>(&atlas), sizeof atlas) || atlas == 0u) {
            std::printf("%s: not a reference\n", argv[index]);
            passed = false;
            continue;
        }
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(atlas) * atlas * 4u);
        file.read(reinterpret_cast<char *>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
        passed &= Check(*encoder, argv[index], rgba, atlas, foreverviewer::NativeLightMapMipLevelCount(atlas));
    }
    if (device->ValidationErrors() != 0u) {
        std::printf("validation errors: %u\n", device->ValidationErrors());
        passed = false;
    }
    std::printf(passed ? "bc1 gpu tests passed\n" : "bc1 gpu tests FAILED\n");
    return passed ? 0 : 1;
}
