#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_class_info.h"

#include <openssl/blowfish.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Bytes = std::vector<unsigned char>;
using Block = std::array<unsigned char, 8>;
struct Feedback { std::size_t offset; u32 word; };

Bytes Hex(const std::string &text) {
    if (text.size() % 2u) throw std::runtime_error("odd fixture extent");
    Bytes bytes;
    for (std::size_t i = 0; i < text.size(); i += 2u)
        bytes.push_back(std::stoul(text.substr(i, 2u), nullptr, 16));
    return bytes;
}
Block ReverseWords(Block block) {
    for (unsigned i = 0; i < 8u; i += 4u) {
        std::swap(block[i], block[i + 3u]);
        std::swap(block[i + 1u], block[i + 2u]);
    }
    return block;
}

// Test-only encryption of original native saves. The feedback offsets and words
// come from the native archive calls, not from the decoder under test.
Bytes Encrypt(const Bytes &plain, const std::vector<Feedback> &events) {
    std::array<unsigned char, 16> key{};
    for (unsigned i = 0; i < key.size(); ++i) key[i] = i;
    BF_KEY schedule;
    BF_set_key(&schedule, key.size(), key.data());
    Block previous{0x91, 0x82, 0x73, 0x64, 0x55, 0x46, 0x37, 0x28};
    Bytes bytes(previous.begin(), previous.end());
    std::size_t event = 0u;
    for (std::size_t offset = 0u; offset < plain.size(); offset += 8u) {
        if (offset % 256u == 0u) {
            u32 low = 0u, high = 0u;
            while (event < events.size() && events[event].offset <= offset) {
                for (unsigned shift = 0u; shift < 32u; shift += 8u) {
                    const u32 mixed = ((events[event].word >> shift) & 0xffu) | 0xaau;
                    const u32 nextLow = mixed ^ (low << 13u) ^ (high >> 19u);
                    high = (low >> 19u) | (high << 13u);
                    low = nextLow;
                }
                ++event;
            }
            for (unsigned i = 0u; i < 4u; ++i) {
                previous[i] ^= low >> (8u * i);
                previous[i + 4u] ^= high >> (8u * i);
            }
        }
        Block block{};
        for (unsigned i = 0u; i < 8u; ++i)
            block[i] = (offset + i < plain.size() ? plain[offset + i] : 0u) ^ previous[i];
        block = ReverseWords(block);
        BF_ecb_encrypt(block.data(), previous.data(), &schedule, BF_ENCRYPT);
        previous = ReverseWords(previous);
        bytes.insert(bytes.end(), previous.begin(), previous.end());
    }
    return bytes;
}
bool Decode(const Bytes &plain, const std::vector<Feedback> &events, u32 flags, bool truncate = false) {
    Bytes encrypted = Encrypt(plain, events);
    if (truncate) encrypted.pop_back();
    CPlugFilePack pack;
    pack.key.words = {0x03020100u, 0x07060504u, 0x0b0a0908u, 0x0f0e0d0cu};
    pack.bytes.Append(encrypted.data(), encrypted.size());
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = UINT32_MAX;
    file.name = "Water.Texture.Gbx";
    file.classId = TMNF_CLASS_CPlugBitmap;
    file.uncompressedSize = file.compressedSize = plain.size();
    pack.files.push_back(file);
    ByteBuffer decoded;
    if (!pack.ExtractPathWithStreamFeedbackStrict(file.name.c_str(), &decoded) ||
        decoded.Size() != plain.size() || std::memcmp(decoded.Data(), plain.data(), plain.size())) return false;
    const auto bitmap = DecodeBitmapRenderArchive(decoded.Data(), decoded.Size(), file.name.c_str());
    return bitmap && bitmap->renderClassId == TMNF_CLASS_CPlugBitmapRenderWater &&
           bitmap->water && bitmap->water->flags == flags;
}

void Word(Bytes &bytes, u32 value) {
    for (unsigned i = 0; i < 4u; ++i) bytes.push_back(value >> (8u * i));
}
void Text(Bytes &bytes, const std::string &value) {
    Word(bytes, value.size()); bytes.insert(bytes.end(), value.begin(), value.end());
}
Bytes Gbx(u32 type, const char *reference, const Bytes &body, u32 inlineNodes = 0u) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    for (u32 word : {type, 0u, 2u + inlineNodes, 1u, 0u, 0u, 1u}) Word(bytes, word);
    Text(bytes, reference);
    for (u32 word : {1u, 1u, 0u}) Word(bytes, word);
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}
void Add(CPlugFilePack &pack, const char *name, u32 type, const Bytes &bytes) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = UINT32_MAX; file.name = name; file.classId = type;
    file.uncompressedSize = file.compressedSize = bytes.size();
    file.offsetRel = pack.bytes.Size();
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size()); pack.files.push_back(file);
}
std::optional<u32> ClearColor(u32 width, u32 height, u32 u, u32 v) {
    constexpr u32 null = 0xffffffffu, end = 0xfacade01u;
    CPlugFilePack pack;
    Bytes water;
    for (u32 word : {0x09011022u, null, 0x400u, 0u, 0u, 0x3f800000u, 0u, 0u,
                    2u, 0x09087000u, 0x0908600bu, 0u, 0u, 1u, u, v, end, end}) Word(water, word);
    Add(pack, "Water.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Gbx(TMNF_CLASS_CPlugBitmap, "Clear.Texture.Gbx", water, 1u));
    Bytes clear;
    for (u32 word : {0x09011022u, 1u, 0u, 0u, 0u, 0x3f800000u, 0u, 0u, end}) Word(clear, word);
    Add(pack, "Clear.Texture.Gbx", TMNF_CLASS_CPlugBitmap, Gbx(TMNF_CLASS_CPlugBitmap, "Clear.dds", clear));
    std::array<u32, 32> header{};
    header[0] = 0x20534444u; header[1] = 124u; header[2] = 0x100fu;
    header[3] = height; header[4] = width; header[5] = width * 4u;
    header[19] = 32u; header[20] = 0x41u; header[22] = 32u;
    header[23] = 0xff0000u; header[24] = 0xff00u; header[25] = 0xffu; header[26] = 0xff000000u;
    header[27] = 0x1000u;
    Bytes image;
    for (u32 word : header) Word(image, word);
    // Same BGRA pixel pattern as the original native P-record oracle, mode 0.
    for (u32 i = 0u; i < width * height * 4u; ++i) image.push_back(i * 37u + 11u);
    Add(pack, "Clear.dds", TMNF_CLASS_CPlugFileDds, image);
    Bytes shader;
    for (u32 word : {0x09002016u, 0xb0038800u, 0u, 0u, null}) Word(shader, word);
    shader.insert(shader.end(), {1u, 0u});
    for (u32 word : {0x09026002u, 1u, 2u, 0x09012000u, 0x0907e008u, 1u, 1u}) Word(shader, word);
    Text(shader, "Diffuse");
    for (u32 word : {1u, 0u, 0u, 0x09047007u, 0u, 0u}) Word(shader, word);
    shader.push_back(0u);
    for (u32 word : {0x09047009u, 0u, 0x09012004u, 1u, end, 0x09026008u, 0x06000021u, 0x007f007fu, end}) Word(shader, word);
    Add(pack, "Water.Shader.Gbx", TMNF_CLASS_CPlugShaderApply, Gbx(TMNF_CLASS_CPlugShaderApply, "Water.Texture.Gbx", shader, 1u));
    const auto material = DecodeShaderRenderArchive(pack, "Water.Shader.Gbx");
    if (!material || material->Bitmaps().size() != 1u || !material->Bitmaps()[0].water) return std::nullopt;
    return material->Bitmaps()[0].water->clearColor;
}
bool Sampling(const char *path) {
    std::ifstream input(path);
    std::string line;
    unsigned cases = 0u, failed = 0u;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() != 'P') continue;
        std::istringstream row(line);
        char kind;
        u32 id, mode, width, height, u, v, expected;
        row >> kind >> id >> mode >> width >> height >> std::hex >> u >> v >> expected;
        if (!row) throw std::runtime_error("native sampling fixture record");
        if (mode != 0u) continue;
        const auto actual = ClearColor(width, height, u, v);
        if (!actual || *actual != expected) {
            if (++failed <= 8u) std::cerr << "native clear sampling case " << id
                                        << (actual ? " color mismatch\n" : " decode failed\n");
        }
        ++cases;
    }
    if (!input.eof() || cases != 676u) throw std::runtime_error("native sampling fixture count");
    std::cout << cases << " native clear samples through material decoding, " << failed << " failures\n";
    return failed == 0u;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    std::ifstream input(argv[1]);
    std::string line;
    unsigned cases = 0u, failed = 0u, parentFailures = 0u, decodeFailures = 0u, sensitive = 0u;
    std::size_t bytes = 0u;
    try {
        while (std::getline(input, line)) {
            if (line.empty() || line.front() == '#') continue;
            std::istringstream row(line);
            unsigned id, count;
            row >> id >> count;
            if (id != cases || count != 2u) throw std::runtime_error("fixture record identity");
            std::vector<Feedback> events;
            for (unsigned i = 0; i < count; ++i) {
                std::string event; row >> event;
                const auto colon = event.find(':');
                // Native temporary-save feedback offsets are relative to the
                // body, following this corpus's 25-byte GBX header.
                events.push_back({25u + std::stoul(event.substr(0, colon)),
                                  static_cast<u32>(std::stoul(event.substr(colon + 1u), nullptr, 16))});
            }
            std::string hex; row >> hex;
            const auto plain = Hex(hex);
            const auto header = Hex("47425806004255555200100109000000000300000000000000");
            if (plain.size() < header.size() || !std::equal(header.begin(), header.end(), plain.begin()) ||
                events[0].word != TMNF_CLASS_CPlug || events[1].word != TMNF_CLASS_CPlugBitmapRender)
                throw std::runtime_error("native fixture contract");
            const bool parent = CGameCtnReplayStaticSolidArchiveClassInfo::FeedbackClassId(
                TMNF_CLASS_CPlugBitmapRenderWater) == events[1].word;
            const bool decoded = Decode(plain, events, id);
            parentFailures += !parent; decodeFailures += !decoded;
            const bool nextPageUsed = ((events[1].offset + 255u) / 256u) * 256u < plain.size();
            const bool missingParent = Decode(plain, {events.front()}, id);
            sensitive += nextPageUsed;
            if (!parent || !decoded || missingParent == nextPageUsed || Decode(plain, events, id, true)) {
                if (++failed <= 8u) std::cerr << "native water feedback case " << id << " failed\n";
            }
            ++cases; bytes += plain.size();
        }
        if (!input.eof() || cases != 64u) throw std::runtime_error("fixture record count");
        if (!Sampling(argv[2])) ++failed;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
    std::cout << cases << " native saves, " << bytes << " expected decoded bytes, " << failed
              << " failures (parent=" << parentFailures << ", decode=" << decodeFailures
              << "), " << sensitive << " feedback-sensitive cases\n";
    return failed ? 1 : 0;
}
