#include "format/materials/dds_image.h"
#include "format/materials/dxt1_compressor.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

void PutU32(std::vector<std::uint8_t> *bytes, std::size_t offset,
            std::uint32_t value) {
    for (std::size_t index = 0; index < 4; ++index) {
        (*bytes)[offset + index] =
                static_cast<std::uint8_t>(value >> (index * 8u));
    }
}

bool TestDxt5Block() {
    std::vector<std::uint8_t> bytes(144u, 0u);
    PutU32(&bytes, 0u, 0x20534444u);
    PutU32(&bytes, 4u, 124u);
    PutU32(&bytes, 12u, 4u);
    PutU32(&bytes, 16u, 4u);
    PutU32(&bytes, 76u, 32u);
    PutU32(&bytes, 84u, 0x35545844u);

    bytes[128u] = 255u;
    bytes[129u] = 0u;
    bytes[136u] = 0x00u;
    bytes[137u] = 0xf8u;
    bytes[138u] = 0x1fu;
    bytes[139u] = 0x00u;
    PutU32(&bytes, 140u, 0xe4e4e4e4u);

    const auto image = DdsFormat::DecodeRgba(bytes.data(), bytes.size());
    if (!image || image->width != 4u || image->height != 4u ||
        image->pixels.size() != 64u) {
        std::cerr << "DXT5 dimensions were not decoded\n";
        return false;
    }
    const std::uint8_t expected[16]{
            255u, 0u, 0u, 255u,
            0u, 0u, 255u, 255u,
            170u, 0u, 85u, 255u,
            85u, 0u, 170u, 255u};
    for (std::size_t index = 0; index < 16u; ++index) {
        if (image->pixels[index] != expected[index]) {
            std::cerr << "DXT5 color or alpha table differs at byte "
                      << index << '\n';
            return false;
        }
    }
    return !DdsFormat::DecodeRgba(bytes.data(), bytes.size() - 1u);
}

bool TestDxt5MipChain() {
    std::vector<std::uint8_t> bytes(160u, 0u);
    PutU32(&bytes, 0u, 0x20534444u);
    PutU32(&bytes, 4u, 124u);
    PutU32(&bytes, 12u, 4u);
    PutU32(&bytes, 16u, 4u);
    PutU32(&bytes, 28u, 2u);
    PutU32(&bytes, 76u, 32u);
    PutU32(&bytes, 84u, 0x35545844u);
    bytes[128u] = 255u;
    bytes[144u] = 17u;

    const auto levels = DdsFormat::DecodeRgbaMipChain(
            bytes.data(), bytes.size());
    if (!levels || levels->size() != 2u ||
        (*levels)[0].width != 4u || (*levels)[0].height != 4u ||
        (*levels)[1].width != 2u || (*levels)[1].height != 2u ||
        (*levels)[0].pixels[3u] != 255u ||
        (*levels)[1].pixels[3u] != 17u) {
        std::cerr << "DXT5 mip chain was not decoded level-by-level\n";
        return false;
    }
    return !DdsFormat::DecodeRgbaMipChain(
            bytes.data(), bytes.size() - 1u);
}

bool TestDxt5CubeMipChains() {
    constexpr std::size_t FaceBytes = 32u;
    std::vector<std::uint8_t> bytes(128u + 6u * FaceBytes, 0u);
    PutU32(&bytes, 0u, 0x20534444u);
    PutU32(&bytes, 4u, 124u);
    PutU32(&bytes, 12u, 4u);
    PutU32(&bytes, 16u, 4u);
    PutU32(&bytes, 28u, 2u);
    PutU32(&bytes, 76u, 32u);
    PutU32(&bytes, 84u, 0x35545844u);
    PutU32(&bytes, 112u, 0x0000fe00u);
    for (std::size_t face = 0u; face < 6u; ++face) {
        bytes[128u + face * FaceBytes] =
                static_cast<std::uint8_t>(10u + face);
        bytes[128u + face * FaceBytes + 16u] =
                static_cast<std::uint8_t>(20u + face);
    }

    const auto cube = DdsFormat::DecodeRgbaCubeMipChains(
            bytes.data(), bytes.size());
    if (!cube) {
        std::cerr << "DXT5 cube was not decoded\n";
        return false;
    }
    for (std::size_t face = 0u; face < cube->size(); ++face) {
        if ((*cube)[face].size() != 2u ||
            (*cube)[face][0].width != 4u ||
            (*cube)[face][1].width != 2u ||
            (*cube)[face][0].pixels[3u] != 10u + face ||
            (*cube)[face][1].pixels[3u] != 20u + face) {
            std::cerr << "DXT5 cube face or mip ordering differs\n";
            return false;
        }
    }
    bytes.resize(bytes.size() - 1u);
    return !DdsFormat::DecodeRgbaCubeMipChains(
            bytes.data(), bytes.size());
}

bool TestD3dx9Dxt1Compression() {
    constexpr std::uint32_t Width = 32u;
    constexpr std::uint32_t Height = 4u;
    std::vector<std::uint8_t> rgba(Width * Height * 4u);
    std::uint32_t random = 0x12345678u;
    for (std::size_t index = 0u; index != Width * Height; ++index) {
        for (std::size_t channel = 0u; channel != 3u; ++channel) {
            random ^= random << 13u;
            random ^= random >> 17u;
            random ^= random << 5u;
            rgba[index * 4u + channel] = static_cast<std::uint8_t>(random);
        }
        rgba[index * 4u + 3u] = 255u;
    }
    constexpr std::array<std::uint8_t, 64u> Expected{{
            0x74u, 0x8fu, 0x0fu, 0x79u, 0x1au, 0x59u, 0x1eu, 0xf4u,
            0x2eu, 0x78u, 0x4fu, 0x4fu, 0x3cu, 0xb6u, 0xe7u, 0x8fu,
            0x35u, 0xc7u, 0x28u, 0x71u, 0xabu, 0xd8u, 0x6au, 0xaau,
            0x11u, 0x99u, 0x6au, 0x7fu, 0xc7u, 0x70u, 0xfau, 0x9eu,
            0x50u, 0x6eu, 0x8eu, 0x58u, 0xd0u, 0x46u, 0x0eu, 0x14u,
            0xf3u, 0xa8u, 0x2cu, 0x87u, 0x62u, 0x64u, 0xd6u, 0x80u,
            0x67u, 0x5fu, 0x94u, 0x52u, 0x5bu, 0x5au, 0x07u, 0xe1u,
            0x53u, 0x77u, 0x6du, 0x69u, 0xf7u, 0x37u, 0x3au, 0x40u}};
    const auto compressed = DdsFormat::CompressDxt1D3dx9(
            rgba.data(), rgba.size(), Width, Height);
    if (!compressed || compressed->size() != Expected.size() ||
        !std::equal(compressed->begin(), compressed->end(), Expected.begin())) {
        std::cerr << "D3DX9 DXT1 output differs from the native encoder\n";
        if (compressed) {
            for (std::size_t index = 0u;
                 index != std::min(compressed->size(), Expected.size());
                 ++index) {
                if ((*compressed)[index] != Expected[index]) {
                    std::cerr << "first differing byte " << index << ": got "
                              << static_cast<unsigned>((*compressed)[index])
                              << ", expected "
                              << static_cast<unsigned>(Expected[index]) << '\n';
                    break;
                }
            }
        }
        return false;
    }
    if (DdsFormat::CompressDxt1D3dx9(
                rgba.data(), rgba.size(), Width - 1u, Height)) {
        return false;
    }

    constexpr std::uint32_t MipWidth = 8u;
    constexpr std::uint32_t MipHeight = 8u;
    std::vector<std::uint8_t> mipRgba(MipWidth * MipHeight * 4u);
    for (std::uint32_t y = 0u; y != MipHeight; ++y) {
        for (std::uint32_t x = 0u; x != MipWidth; ++x) {
            const std::size_t offset =
                    (static_cast<std::size_t>(y) * MipWidth + x) * 4u;
            mipRgba[offset] = static_cast<std::uint8_t>(
                    (x * 37u + y * 19u + x * y * 11u) % 256u);
            mipRgba[offset + 1u] = static_cast<std::uint8_t>(
                    (x * 13u + y * 53u + x * y * 7u) % 256u);
            mipRgba[offset + 2u] = static_cast<std::uint8_t>(
                    (x * 71u + y * 29u + x * y * 3u) % 256u);
            mipRgba[offset + 3u] = 255u;
        }
    }
    constexpr std::array<std::uint8_t, 8u> ExpectedMip{{
            0x91u, 0x8du, 0xedu, 0x61u,
            0xb5u, 0xeau, 0x8eu, 0xb3u}};
    const auto compressedMip = DdsFormat::CompressDxt1D3dx9Mip(
            mipRgba.data(), mipRgba.size(), MipWidth, MipHeight, 1u);
    if (!compressedMip || compressedMip->size() != ExpectedMip.size() ||
        !std::equal(compressedMip->begin(), compressedMip->end(),
                    ExpectedMip.begin())) {
        std::cerr << "D3DX9 DXT1 mip output differs from the native encoder\n";
        return false;
    }
    return true;
}

}  // namespace

int main() {
    return TestDxt5Block() && TestDxt5MipChain() &&
            TestDxt5CubeMipChains() &&
            TestD3dx9Dxt1Compression() ? 0 : 1;
}
