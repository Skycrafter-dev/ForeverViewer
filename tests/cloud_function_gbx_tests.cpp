#include "format/config/cloud_function_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

#include "format/compression/lzo1x.h"

namespace {

void Natural(std::vector<std::uint8_t> &bytes, std::uint32_t value) {
    for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void Real(std::vector<std::uint8_t> &bytes, float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    Natural(bytes, bits);
}

std::vector<std::uint8_t> Body(std::uint32_t rootChunk = 0x0503a004u) {
    std::vector<std::uint8_t> body;
    Natural(body, 0x0503a002u);
    Natural(body, 3u);
    for (const auto point : {std::pair{5000.0f, 3000.0f},
                             std::pair{15000.0f, -3000.0f},
                             std::pair{20000.0f, -4000.0f}}) {
        Real(body, point.first);
        Real(body, point.second);
    }
    Natural(body, 0x0503a003u);
    Natural(body, 1u);
    Real(body, 512.0f);
    Real(body, 512.0f);
    Natural(body, rootChunk);
    Natural(body, 0u);
    Real(body, 3500.0f);
    Real(body, 3000.0f);
    Natural(body, UINT32_MAX);
    Natural(body, UINT32_MAX);
    Natural(body, 0u);
    if (rootChunk != 0x0503a000u) {
        Real(body, rootChunk == 0x0503a001u ? 50.0f : 97.192001f);
    }
    Natural(body, 0xfacade01u);
    return body;
}

std::vector<std::uint8_t> Gbx(const std::vector<std::uint8_t> &body,
                            bool compressed = false) {
    std::vector<std::uint8_t> bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Natural(bytes, 0x0503a000u);
    Natural(bytes, 0u);
    Natural(bytes, 1u);
    Natural(bytes, 0u);
    if (compressed) {
        bytes[7] = 'C';
        std::vector<std::uint8_t> packed(body.size() * 2u + 64u);
        std::size_t size = packed.size();
        Lzo1xDictionary dictionary;
        if (lzo1x_1_compress(body.data(), body.size(), packed.data(), &size,
                            dictionary) != LZO_E_OK) return {};
        Natural(bytes, body.size());
        Natural(bytes, size);
        bytes.insert(bytes.end(), packed.begin(), packed.begin() + size);
    } else {
        bytes.insert(bytes.end(), body.begin(), body.end());
    }
    return bytes;
}

} // namespace

int main() {
    using namespace forevervalidator::config;
    CloudFunction function;
    for (const auto chunk : {0x0503a000u, 0x0503a001u, 0x0503a004u}) {
        for (const bool compressed : {false, true}) {
            const auto bytes = Gbx(Body(chunk), compressed);
            if (!DecodeCloudFunctionGbx(bytes.data(), bytes.size(), &function) ||
                function.heightPoints.size() != 2u || !function.centered ||
                function.centerX != 512.0f || function.centerZ != 512.0f ||
                function.baseHeight != 3500.0f || function.farHeight != 3000.0f ||
                function.speed != 97.192001f) {
                std::cerr << "native cloud archive fields were not decoded\n";
                return 1;
            }
        }
    }
    for (const auto sample : {std::pair{0.0f, 3500.0f},
                              std::pair{5000.0f, 3000.0f},
                              std::pair{10000.0f, 0.0f},
                              std::pair{15000.0f, -3000.0f},
                              std::pair{32500.0f, 0.0f},
                              std::pair{50000.0f, 3000.0f},
                              std::pair{67500.0f, 6000.0f}}) {
        if (CloudFunctionHeight(function, 512.0f + sample.first, 512.0f,
                                50000.0f) != sample.second) {
            std::cerr << "native cloud height interpolation differs\n";
            return 1;
        }
    }
    function.centered = false;
    if (CloudFunctionHeight(function, 50000.0f, 0.0f, 50000.0f) != 3000.0f ||
        CloudFunctionHeight(function, 40000.0f, 0.0f, 40000.0f) != 3000.0f) {
        std::cerr << "cloud height ignored centering or camera far distance\n";
        return 1;
    }
    // Live native SetTranslation calls from OnRenderBefore at 007d44e5.
    for (const auto fixture : {std::pair{0x4610d27du, 0x43db69d0u},
                               std::pair{0x4480b27fu, 0x455450adu},
                               std::pair{0x46a6c758u, 0xc4eefa7du},
                               std::pair{0x466ec5a6u, 0xc5387c20u}}) {
        float distance;
        std::memcpy(&distance, &fixture.first, sizeof(distance));
        const float height = CloudFunctionHeight(
                function, distance, 0.0f, 50000.0f);
        std::uint32_t actual;
        std::memcpy(&actual, &height, sizeof(actual));
        if (actual != fixture.second) {
            std::cerr << "cloud height did not match native assignment bits\n";
            return 1;
        }
    }
    const auto valid = Gbx(Body());
    function.farHeight = 123.0f;
    for (std::size_t size = 0u; size < valid.size(); ++size) {
        if (DecodeCloudFunctionGbx(valid.data(), size, &function) ||
            function.farHeight != 123.0f) {
            std::cerr << "truncated cloud archive modified its output\n";
            return 1;
        }
    }
    auto bad = Body();
    bad[0] = 0xffu;
    auto bytes = Gbx(bad);
    if (DecodeCloudFunctionGbx(bytes.data(), bytes.size(), &function)) return 1;
    bad = Body();
    bad[4] = 0xffu;
    bytes = Gbx(bad);
    if (DecodeCloudFunctionGbx(bytes.data(), bytes.size(), &function)) return 1;
    bad = Body();
    bad.push_back(0u);
    bytes = Gbx(bad);
    if (DecodeCloudFunctionGbx(bytes.data(), bytes.size(), &function)) return 1;
    return 0;
}
