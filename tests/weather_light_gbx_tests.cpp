#include "format/config/weather_light_gbx_reader.h"
#include "format/compression/lzo1x.h"
#include "format/archive/archive_class_ids.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"
#include "format/static_solid/static_solid_archive_shader_reader.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
using namespace forevervalidator::config;
constexpr std::uint32_t Weather = 0x05034000u;
constexpr std::uint32_t Manager = 0x08053000u;
constexpr std::uint32_t End = 0xfacade01u;

void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void Word(Bytes &bytes, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(value >> shift);
}
void Text(Bytes &bytes, const std::string &value) {
    Word(bytes, value.size()); bytes.insert(bytes.end(), value.begin(), value.end());
}
Bytes Body(bool optional, unsigned variant = 0, bool inlineCloud = false) {
    Bytes body;
    Word(body, Manager + 1); Word(body, 10); Word(body, variant == 1 ? 2 : 1);
    Word(body, 5); Word(body, Weather);
    Word(body, Weather + 7);
    Word(body, Weather + 0x0d);
    // A decoy reference in a different chunk must never be interpreted as a light.
    Word(body, Weather + 0x0f); Word(body, 1);
    for (unsigned i = 2; i < 18; ++i) Word(body, 0);
    Word(body, Weather + 0x0e);
    for (unsigned i = 0; i < 14; ++i) Word(body, 0);
    Word(body, 3); Word(body, 0x40000000u); Text(body, "Sunny");
    for (unsigned i = 1; i <= 3; ++i) Word(body, i);
    Word(body, 2); Word(body, 3);
    Word(body, 0x41900000u); Word(body, 0x40100000u); // 18 and 2.25 degrees
    for (unsigned i = 0; i < 4; ++i) Word(body, 0);
    Word(body, UINT32_MAX); Word(body, UINT32_MAX);
    if (optional) { Word(body, Weather + 0x0f); Word(body, variant == 2 ? 7 : 4); }
    if (inlineCloud) {
        for (auto value : {Weather + 0x16u, 6u, 0x0503a000u,
                          0x0503a002u, 2u, 0x3f800000u, 0u, 0x40000000u, 0u,
                          0x0503a003u, 1u, 0u, 0u,
                          0x0503a004u, 1u, 3u, 0u, 0u, 1u, 2u, 0u, 0u, End,
                          Weather + 0x17u, 6u}) Word(body, value);
    }
    if (variant == 3) Word(body, Weather + 0x99);
    Word(body, End); Word(body, UINT32_MAX); Word(body, End);
    if (variant == 4) Word(body, 0);
    return body;
}
Bytes Gbx(const Bytes &body, bool compressed) {
    Bytes bytes{'G','B','X',6,0,'B','U','U','R'};
    Word(bytes, Manager); Word(bytes, 0); Word(bytes, 7); Word(bytes, 4);
    Word(bytes, 1); Word(bytes, 0);
    unsigned index = 1;
    for (const auto name : {"Ambient.tga", "Sun.tga", "Moon.tga", "DoubleSided.tga"}) {
        Word(bytes, 1); Text(bytes, name); Word(bytes, index++); Word(bytes, 1); Word(bytes, 0);
    }
    if (compressed) {
        bytes[7] = 'C';
        Bytes packed(body.size() * 2 + 64);
        std::size_t size = packed.size();
        Lzo1xDictionary dictionary;
        Require(lzo1x_1_compress(body.data(), body.size(), packed.data(), &size, dictionary) == LZO_E_OK,
                "Fixture compression failed");
        Word(bytes, body.size()); Word(bytes, size);
        bytes.insert(bytes.end(), packed.begin(), packed.begin() + size);
    } else bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}
bool Decode(const Bytes &bytes, WeatherLightImages *out, std::size_t size = SIZE_MAX) {
    return DecodeWeatherLightImagesGbx(bytes.data(), size == SIZE_MAX ? bytes.size() : size,
            "Speed\\Weather\\Day.Gbx", out);
}

bool Archive(const Bytes &bytes, std::size_t size) {
    StaticSolidArchivePayload payload{};
    payload.payloadUncompressedSize = size;
    StaticSolidArchiveLoadSession store{};
    const bool result = CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
            payload, bytes.data(), size, &store, nullptr, StaticSolidArchiveId::Invalid(), nullptr);
    store.Free();
    return result;
}

void TestArchiveDispatch() {
    using Info = CGameCtnReplayStaticSolidArchiveClassInfo;
    constexpr std::uint32_t Cloud = 0x0503a000u;
    // Original GetChunkInfo and class initializers, with identical O0/O2
    // transcripts. Parent IDs are the native UnWrapClassId results.
    for (const auto klass : {Manager, Weather, Cloud}) {
        CPlugFileFidContainer_SFileDesc file;
        file.classId = klass;
        Require(Info::IsKnownNodeClass(klass) && Info::FeedbackClassId(klass) ==
                (klass == Manager ? 0x0804b000u : 0x05010000u), "Wrong native weather feedback parent");
        Require(file.ShouldTryStreamFeedbackExtraction("Weather.Gbx"), "Weather feedback not routed");
        file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
        Require(!file.ShouldTryStreamFeedbackExtraction("Weather.Gbx"), "Plain weather requested feedback");
        Require(Info::ChunkInfo(klass, klass + 0x100u) == 0u, "Unknown weather chunk accepted");
    }
    for (unsigned i = 0; i <= 0x17; ++i) {
        const unsigned expected = i == 7 || i == 11 || i == 13 || i == 14 || i == 15 ||
                i == 17 || i == 19 || i == 20 || i == 22 || i == 23 ? 3 : 1;
        Require(Info::ChunkInfo(Weather, Weather + i) == expected, "Weather native chunk flags differ");
    }
    struct Case { std::uint32_t klass, chunk, info, nodes, fids; Bytes bytes; };
    std::vector<Case> cases{
        {Manager, Manager, 1, 2, 0, {}}, {Manager, Manager + 1, 3, 3, 0, {}},
        {Weather, Weather + 6, 1, 0, 0, Bytes(48)},
        {Weather, Weather + 7, 3, 0, 0, {}},
        {Weather, Weather + 11, 3, 0, 6, Bytes(24)},
        {Weather, Weather + 13, 3, 0, 0, Bytes(72)},
        {Weather, Weather + 14, 3, 0, 7, Bytes(56)},
    };
    for (unsigned i = 0; i < 2; ++i) {
        Word(cases[i].bytes, 10); Word(cases[i].bytes, 2);
        cases[i].bytes.resize(i ? 20 : 16);
    }
    auto &light = cases.back().bytes;
    Word(light, 3); Word(light, UINT32_MAX); light.resize(light.size() + 52);
    for (unsigned i : {15u, 17u, 19u, 20u, 22u, 23u})
        cases.push_back({Weather, Weather + i, 3, i >= 22 ? 1u : 0u, i >= 22 ? 0u : 1u, Bytes(4)});
    for (unsigned i = 0; i <= 4; ++i) {
        Bytes bytes;
        if (i == 3) bytes.resize(12);
        else {
            Word(bytes, 2);
            bytes.resize(i == 2 ? 20 : i == 0 ? 32 : 36);
        }
        cases.push_back({Cloud, Cloud + i, i <= 1 ? 1u : 3u, 0, i == 2 || i == 3 ? 0u : 4u, bytes});
    }
    struct Refs : CGameCtnReplayStaticSolidArchiveNodeRefReader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        unsigned nodes = 0, fids = 0;
        explicit Refs(CGameCtnReplayStaticSolidArchiveByteStream &value) : stream(value) {}
        int ReadNodeRef(ArchiveNodeReference *) override { ++nodes; return stream.Skip(4); }
        int ReadFidRef(ArchiveNodeReference *) override { ++fids; return stream.Skip(4); }
    };
    for (const auto &test : cases) {
        Require(Info::ChunkInfo(test.klass, test.chunk) == test.info, "Weather chunk flags differ");
        for (unsigned size = 0; size <= test.bytes.size(); ++size) {
            StaticSolidArchivePayload payload{}; payload.payloadUncompressedSize = size;
            CGameCtnReplayStaticSolidArchiveByteStream stream;
            stream.OpenDecodedPayload(&payload, test.bytes.data(), size);
            Refs refs(stream);
            CGameCtnReplayStaticSolidArchiveCMwIdState identifiers;
            CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{};
            context.byteStream = &stream; context.nodeRefs = &refs; context.cmwIdState = &identifiers;
            const bool parsed = CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(context, test.klass, test.chunk);
            Require(parsed == (size == test.bytes.size()), "Weather chunk accepted truncation or rejected complete fields");
            if (parsed) Require(stream.Offset() == test.bytes.size() && refs.nodes == test.nodes && refs.fids == test.fids,
                    "Weather archive used wrong reference types or field lengths");
        }
    }
}
} // namespace

int main(int argc, char **argv) {
    try {
        TestArchiveDispatch();
        for (bool compressed : {false, true}) for (bool optional : {false, true})
        for (bool inlineCloud : {false, true}) {
            const auto bytes = Gbx(Body(optional, 0, inlineCloud), compressed);
            WeatherLightImages images;
            Require(Decode(bytes, &images), "Structured weather decode failed");
            Require(images.ambient == "Speed\\Ambient.tga" && images.sun == "Speed\\Sun.tga" &&
                    images.moon == "Speed\\Moon.tga" &&
                    images.sunFlare == "Speed\\Sun.tga" && images.moonSprite == "Speed\\Moon.tga" &&
                    images.sunHalfAngle == 18.0f && images.moonHalfAngle == 2.25f &&
                    images.doubleSided == (optional ? "Speed\\DoubleSided.tga" : ""),
                    "Weather image reference ownership or ancestry changed");
            for (std::size_t size = 0; size < bytes.size(); ++size) {
                images.doubleSided = "unchanged";
                Require(!Decode(bytes, &images, size) && images.doubleSided == "unchanged",
                        "Truncated weather accepted or output partially changed");
            }
            // The shared archive walker takes decoded bodies. LZO input is
            // covered above by the image-reference decoder's own body reader.
            if (!compressed) {
                for (std::size_t size = 0; size <= bytes.size(); ++size)
                    Require(Archive(bytes, size) == (size == bytes.size()), "Complete weather traversal differs");
                auto trailing = bytes; Word(trailing, 0);
                Require(!Archive(trailing, trailing.size()), "Weather walker accepted trailing data");
            }
            for (unsigned variant = 1; variant <= 4; ++variant)
                Require(!Decode(Gbx(Body(true, variant), compressed), &images),
                        "Unsupported or malformed weather accepted");
        }
        for (int i = 1; i + 1 < argc; i += 2) {
            std::ifstream file(argv[i], std::ios::binary);
            Bytes bytes{std::istreambuf_iterator<char>(file), {}};
            WeatherLightImages images;
            Require(DecodeWeatherLightImagesGbx(bytes.data(), bytes.size(), argv[i + 1], &images),
                    "Installed weather failed to decode");
            Require(Archive(bytes, bytes.size()), "Installed weather failed complete archive traversal");
            std::cout << argv[i] << '\t' << images.ambient << '\t' << images.sun << '\t'
                      << images.moon << '\t' << images.doubleSided << '\n';
        }
        std::cout << "Weather image references: structured, optional, compressed and rejection fixtures passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
