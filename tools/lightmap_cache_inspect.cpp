#include <cstdint>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <vector>

#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"
#include "format/config/light_map_cache_gbx_reader.h"

namespace {

std::uint32_t ReadU32(const std::uint8_t *bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
            (static_cast<std::uint32_t>(bytes[1]) << 8u) |
            (static_cast<std::uint32_t>(bytes[2]) << 16u) |
            (static_cast<std::uint32_t>(bytes[3]) << 24u);
}

}  // namespace

int main(int argc, char **argv) {
    const std::vector<std::uint8_t> file(
            std::istreambuf_iterator<char>(std::cin),
            std::istreambuf_iterator<char>());
    if (argc == 2 && std::string(argv[1]) == "--key") {
        forevervalidator::config::LightMapCacheMetadata metadata;
        std::string error;
        if (!forevervalidator::config::DecodeLightMapCacheGbx(
                    file.data(), file.size(), &metadata, &error)) {
            std::cerr << error << '\n';
            return 1;
        }
        std::cout << metadata.challengeId << '\t' << metadata.mood << '\t'
                  << metadata.atlasSize << '\n';
        return 0;
    }
    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                file.data(), static_cast<std::uint32_t>(file.size()),
                &classId, &references) ||
        references.bodyOffset + 8u > file.size()) {
        std::fprintf(stderr, "invalid GBX\n");
        return 1;
    }
    const std::uint32_t uncompressedSize =
            ReadU32(file.data() + references.bodyOffset);
    const std::uint32_t compressedSize =
            ReadU32(file.data() + references.bodyOffset + 4u);
    const std::size_t compressedOffset = references.bodyOffset + 8u;
    if (compressedOffset + compressedSize != file.size()) {
        std::fprintf(stderr, "invalid body sizes\n");
        return 1;
    }
    std::vector<std::uint8_t> body(uncompressedSize);
    std::size_t outputSize = body.size();
    if (lzo1x_decompress_safe(
                file.data() + compressedOffset, compressedSize,
                body.data(), &outputSize) != LZO_E_OK ||
        outputSize != body.size()) {
        std::fprintf(stderr, "body decompression failed\n");
        return 1;
    }
    std::fprintf(stderr,
                 "class=%08x bodyOffset=%u compressed=%u uncompressed=%u\n",
                 classId, references.bodyOffset, compressedSize,
                 uncompressedSize);
    for (std::size_t offset = 0u; offset < body.size(); offset += 16u) {
        std::printf("%08zx:", offset);
        for (std::size_t index = offset;
             index < body.size() && index < offset + 16u; ++index) {
            std::printf(" %02x", body[index]);
        }
        std::printf("\n");
    }
    return 0;
}
