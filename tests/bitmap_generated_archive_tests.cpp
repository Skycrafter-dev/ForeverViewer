#include "format/archive/archive_binary.h"
#include "format/archive/plug_file_gen_archive_codec.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/static_solid/static_solid_archive_bitmap_reader.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_stream_roles.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Bytes = std::vector<unsigned char>;
using BitmapReader = CGameCtnReplayStaticSolidArchiveBitmapReader;
std::size_t checks = 0, failures = 0, cases = 0, negativeChecks = 0;
unsigned caseId = 0;
void Check(bool value, const char *field) {
    ++checks;
    if (!value && ++failures <= 16u) std::cerr << "case " << caseId << ": " << field << '\n';
}
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    if (text.size() % 2u != 0u) throw std::runtime_error("Odd hex length");
    Bytes result;
    for (std::size_t i = 0; i < text.size(); i += 2u)
        result.push_back(static_cast<unsigned char>(std::stoul(text.substr(i, 2u), nullptr, 16)));
    return result;
}
void Equal(const void *data, std::size_t size, const Bytes &expected, const char *field) {
    Check(size == expected.size(), field);
    if (size == expected.size()) {
        const auto *actual = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0; i < size; ++i) Check(actual[i] == expected[i], field);
    }
}
void Word(Bytes &bytes, std::size_t offset, u32 value) {
    for (unsigned i = 0; i < 4; ++i) bytes.at(offset + i) = value >> (8u * i);
}
u32 Word(const Bytes &bytes, std::size_t offset) {
    if (offset + 4u > bytes.size()) throw std::runtime_error("Short word");
    return TmnfFormat::ArchiveBinary::ReadU32LE(bytes.data() + offset);
}
struct NodeRefs : CGameCtnReplayStaticSolidArchiveNodeRefReader {
    CGameCtnReplayStaticSolidArchiveByteStream &stream;
    bool seen = false;
    unsigned calls = 0u, fileGenStart = 0u, fileGenEnd = 0u;
    explicit NodeRefs(CGameCtnReplayStaticSolidArchiveByteStream &input) : stream(input) {}
    int ReadNodeRef(ArchiveNodeReference *out) override {
        ++calls;
        u32 index = 0u;
        if (!stream.ReadU32(&index) || (index != 1u && index != UINT32_MAX)) return 0;
        if (out != nullptr) *out = ArchiveNodeReference::FromIndex(index);
        if (index == UINT32_MAX || seen) return 1;
        seen = true;
        u32 classId = 0u;
        if (!stream.ReadU32(&classId)) return 0;
        if (classId == 0x09087000u) {
            struct Feedback : CGameCtnReplayStaticSolidArchiveFeedbackSink {
                int ApplyFeedbackU32(u32, int) override { return 1; }
            } feedback;
            for (;;) {
                u32 chunk = 0u;
                if (!stream.ReadU32(&chunk)) return 0;
                if (chunk == 0xfacade01u) return 1;
                if (!BitmapReader::ParseCPlugBitmapRenderWaterChunk(&stream, chunk, this, &feedback)) return 0;
            }
        }
        if (classId != 0x0902f000u) return 0;
        fileGenStart = stream.Offset();
        if (!BitmapReader::ParseCPlugFileGenPayload(&stream, this)) return 0;
        fileGenEnd = stream.Offset();
        return 1;
    }
    int ReadNodeRefWithInlineState(ArchiveNodeReference *out, int *isInternal) override {
        const unsigned before = calls;
        const int result = ReadNodeRef(out);
        if (isInternal != nullptr) *isInternal = calls != before && seen;
        return result;
    }
};
struct StaticResult { bool success = false; unsigned begin = 0u, end = 0u, refs = 0u; };
StaticResult DecodeStatic(const Bytes &bytes) {
    if (bytes.size() < 25u) return {};
    StaticSolidArchivePayload payload{};
    payload.payloadUncompressedSize = bytes.size();
    CGameCtnReplayStaticSolidArchiveByteStream stream;
    if (!stream.OpenDecodedPayload(&payload, bytes.data(), bytes.size()) || !stream.Skip(25u)) return {};
    NodeRefs refs(stream);
    for (;;) {
        u32 chunk = 0u;
        if (!stream.ReadU32(&chunk)) return {};
        if (chunk == 0xfacade01u)
            return {stream.Offset() == bytes.size(), refs.fileGenStart, refs.fileGenEnd, refs.calls};
        if (!BitmapReader::ParseCPlugBitmapChunk(&stream, chunk, &refs)) return {};
    }
}
std::optional<MaterialRenderBitmapDefinition> Decode(const Bytes &bytes) {
    return DecodeBitmapRenderArchive(bytes.data(), bytes.size(), "Generated.Texture.Gbx");
}
void FileGen(std::istringstream &row, const Bytes &bytes) {
    unsigned begin, end, kind, width, height, flags, byteCount;
    std::string ints, vectors, floats, pixels;
    row >> begin >> end >> std::hex >> kind >> ints >> vectors >> floats >> std::dec
        >> width >> height >> std::hex >> flags >> std::dec >> byteCount >> pixels;
    if (!row) throw std::runtime_error("Bad filegen fixture");
    const auto bitmap = Decode(bytes);
    Check(bitmap && bitmap->fileGen, "material filegen decode");
    if (bitmap && bitmap->fileGen) {
        const auto &gen = *bitmap->fileGen;
        Check(gen.archivedVersion == Word(bytes, begin), "version");
        Check(gen.kind == kind, "kind");
        Check(gen.sourceName.empty(), "no foreign source suffix");
        Equal(gen.integerParameters.data(), gen.integerParameters.size() * 4u, Hex(ints), "integer parameters");
        Equal(gen.vectorParameters.data(), gen.vectorParameters.size() * 16u, Hex(vectors), "vector bits");
        Equal(gen.floatParameters.data(), gen.floatParameters.size() * 4u, Hex(floats), "float bits");
        Equal(gen.pixelBytes.data(), gen.pixelBytes.size(), Hex(pixels), "pixel bytes");
        if (kind == 9u) {
            u32 size = 0u;
            Check(TmnfFormat::FileGenPixelByteCount(gen.integerParameters, &size), "pixel size available");
            Check(size == byteCount, "native pixel size");
            Check(gen.integerParameters.size() >= 3u && gen.integerParameters[0] == width &&
                  gen.integerParameters[1] == height, "native pixel dimensions");
            Check(((flags >> 2u) & 7u) == (gen.integerParameters[2] & 7u), "native pixel components");
        }
    }
    const auto stat = DecodeStatic(bytes);
    Check(stat.success, "static filegen decode");
    Check(stat.begin == begin && stat.end == end, "static filegen exact cursor");
    const std::size_t countOffset = begin + ((Word(bytes, begin) & 0x80000000u) ? 8u : 4u);
    auto invalid = bytes; Word(invalid, countOffset, 0x100001u);
    Check(!Decode(invalid), "oversized integer array");
    Check(!DecodeStatic(invalid).success, "oversized static integer array");
    negativeChecks += 2u;
}
void Invalid(const Bytes &bytes) {
    // Portable bounds checks, not a claim about malformed native execution.
    const std::size_t cuts[] = {0u, 1u, 24u, 25u, 28u, 32u, bytes.size() / 2u, bytes.size() - 1u};
    for (const auto size : cuts) {
        Bytes truncated(bytes.begin(), bytes.begin() + size);
        Check(!Decode(truncated), "truncated material rejection");
        Check(!DecodeStatic(truncated).success, "truncated static rejection");
        negativeChecks += 2u;
    }
    auto suffix = bytes; suffix.push_back(0);
    Check(!Decode(suffix), "material trailing bytes");
    Check(!DecodeStatic(suffix).success, "static trailing bytes");
    negativeChecks += 2u;
}
void DefensiveSizeChecks() {
    const std::vector<std::vector<u32>> invalid{{}, {4}, {4, 4}, {4, 4, 4, 10},
        {4, 4, 4, 15}, {UINT32_MAX, UINT32_MAX, 4}, {UINT32_MAX, 4, 4, 1}};
    for (const auto &params : invalid) {
        u32 size = 0x12345678u;
        Check(!TmnfFormat::FileGenPixelByteCount(params, &size), "invalid pixel layout");
        Check(size == 0x12345678u, "invalid pixel layout leaves output unchanged");
        negativeChecks += 2u;
    }
}
}  // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected native fixture path");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("Cannot open native fixture");
        for (std::string line; std::getline(input, line);) {
            if (line.empty() || line[0] == '#' || line[0] == 'T') continue;
            std::istringstream row(line); char tag; std::string hex;
            row >> tag >> caseId >> hex;
            const auto bytes = Hex(hex);
            if (tag == 'F') FileGen(row, bytes);
            else if (tag == 'B') {
                u32 flags50, count, bumpMip, flags4c;
                row >> std::hex >> flags50 >> std::dec >> count >> std::hex >> bumpMip >> flags4c;
                const auto bitmap = Decode(bytes);
                Check(bitmap.has_value(), "material bitmap chunks");
                if (bitmap) {
                    u32 actualBump; std::memcpy(&actualBump, &bitmap->archivedBumpMipScale, 4u);
                    Check(bitmap->archivedFlags50 == flags50, "legacy flags50 migration");
                    Check(actualBump == bumpMip, "chunk after empty chunk and image payload");
                    Check(((bitmap->archivedFlags4c >> 8u) & 255u) == ((flags4c >> 8u) & 255u), "pixel update");
                }
                const auto stat = DecodeStatic(bytes);
                Check(stat.success, "static bitmap chunks");
                Check(stat.refs == (((flags4c >> 8u) & 255u) == 4u ? 2u : 1u), "static payload selection");
                Check(Word(bytes, 29u) == count, "native u16-pair array count");
            } else if (tag == 'N') {
                u32 update, renderClass; row >> update >> std::hex >> renderClass;
                const auto bitmap = Decode(bytes);
                Check(bitmap && !bitmap->fileGen && bitmap->renderClassId == renderClass, "native null-image save");
                if (bitmap) Check(((bitmap->archivedFlags4c >> 8u) & 255u) == update, "null image update");
                const auto stat = DecodeStatic(bytes);
                Check(stat.success, "static null-image save");
                Check(stat.refs == (update == 4u ? 4u : 1u), "null image render reference");
            } else throw std::runtime_error("Unknown fixture row");
            if (!row) throw std::runtime_error("Malformed fixture row");
            Invalid(bytes); ++cases;
        }
        Check(cases == 2057u, "complete corpus");
        DefensiveSizeChecks();
        std::cout << cases << " original archive cases, " << checks << " exact checks ("
                  << negativeChecks << " portable rejection checks), " << failures << " mismatches\n";
        return failures != 0u;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
