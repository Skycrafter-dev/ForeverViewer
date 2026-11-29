#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"
#include "format/static_solid/static_solid_archive_payload_decode.h"
#include "fixtures/native_inline_gpu_archive_fixtures.h"
#include "fixtures/native_inline_gpu_feedback.h"

#include <openssl/blowfish.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using NativeInlineGpuArchiveFixtures::Case;
using NativeInlineGpuArchiveFixtures::FeedbackEvent;
constexpr std::array<u32, 7> Classes{
        0x09075000u, 0x09076000u, 0x09074000u, 0x09077000u,
        0x09042000u, 0x09045000u, 0x09040000u};

std::string Source(unsigned id) {
    switch (id) {
    case 0u: return {};
    case 1u: return "vs_2_0\nmov oPos, v0\n";
    case 2u: return "// Decl(t2, Texture, Opacity)\nps_2_0\nmov oC0, c0\n";
    case 3u: {
        std::string bytes;
        for (unsigned i = 0u; i != 256u; ++i) bytes.push_back(static_cast<char>(i));
        return bytes;
    }
    case 4u: return std::string(65537u, '/');
    default: return {};
    }
}

std::optional<MaterialRenderDefinition> Decode(unsigned mode, std::string_view bytes) {
    CPlugFilePack pack;
    const bool material = (mode & 1024u) != 0u;
    const char *path = material ? "Inline.Material.Gbx" : "Inline.Shader.Gbx";
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = UINT32_MAX;
    file.name = path;
    file.uncompressedSize = file.compressedSize = bytes.size();
    file.classId = material ? TMNF_CLASS_CPlugMaterial : TMNF_CLASS_CPlugShaderApply;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size());
    pack.files.push_back(file);
    return material ? DecodeMaterialRenderArchive(pack, path) : DecodeShaderRenderArchive(pack, path);
}

bool DecodeFeedback(std::string_view bytes, CGameCtnReplayStaticSolidArchiveDecodeStats *stats = nullptr) {
    StaticSolidArchivePayload payload;
    payload.payloadUncompressedSize = bytes.size();
    StaticSolidArchiveLoadSession store;
    return CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
            payload, reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size(),
            &store, nullptr, StaticSolidArchiveId::FromIndex(0u), stats) != 0;
}

bool CheckFeedback(const Case &fixture) {
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    if (!DecodeFeedback(fixture.bytes, &stats)) return false;
    const unsigned programs = fixture.mode & 2097152u ? 0u : (fixture.mode & 524288u ? 4u : 1u);
    return stats.rootFeedbackApplied == 1u &&
           stats.nestedFeedbackApplied + programs + 1u == stats.archiveNodeCount;
}

bool CheckTextClasses() {
    using ClassInfo = CGameCtnReplayStaticSolidArchiveClassInfo;
    for (const u32 classId : Classes) {
        if (!ClassInfo::IsTextFileClass(classId) ||
            !ClassInfo::IsKnownNodeClass(classId) || ClassInfo::FeedbackClassId(classId)) return false;
    }
    return ClassInfo::IsTextFileClass(TMNF_CLASS_CPlugFileText) &&
           ClassInfo::IsKnownNodeClass(TMNF_CLASS_CPlugFileText) &&
           !ClassInfo::FeedbackClassId(TMNF_CLASS_CPlugFileText) &&
           !ClassInfo::IsTextFileClass(TMNF_CLASS_CPlugFileGen) &&
           !ClassInfo::IsTextFileClass(TMNF_CLASS_CPlugShaderPass) &&
           !ClassInfo::IsTextFileClass(UINT32_MAX);
}

// Test-only CBC encoding. Feedback positions/words are original buffer writes,
// not inferred by the decoder or by scanning the serialized class IDs.
std::vector<unsigned char> Encrypt(std::string_view plain, const std::vector<FeedbackEvent> &events) {
    using Block = std::array<unsigned char, 8>;
    const auto reverseWords = [](Block block) {
        for (unsigned i = 0u; i < 8u; i += 4u) {
            std::swap(block[i], block[i + 3u]);
            std::swap(block[i + 1u], block[i + 2u]);
        }
        return block;
    };
    std::array<unsigned char, 16> key{};
    for (unsigned i = 0u; i < key.size(); ++i) key[i] = i;
    BF_KEY schedule;
    BF_set_key(&schedule, key.size(), key.data());
    Block previous{0x91, 0x82, 0x73, 0x64, 0x55, 0x46, 0x37, 0x28};
    std::vector<unsigned char> bytes(previous.begin(), previous.end());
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
            block[i] = (offset + i < plain.size() ? static_cast<unsigned char>(plain[offset + i]) : 0u) ^ previous[i];
        block = reverseWords(block);
        BF_ecb_encrypt(block.data(), previous.data(), &schedule, BF_ENCRYPT);
        previous = reverseWords(previous);
        bytes.insert(bytes.end(), previous.begin(), previous.end());
    }
    return bytes;
}

bool CheckEncrypted(const Case &fixture, const std::vector<FeedbackEvent> &events, bool truncate = false) {
    auto encrypted = Encrypt(fixture.bytes, events);
    if (truncate) encrypted.pop_back();
    CPlugFilePack pack;
    pack.key.words = {0x03020100u, 0x07060504u, 0x0b0a0908u, 0x0f0e0d0cu};
    pack.bytes.Append(encrypted.data(), encrypted.size());
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = UINT32_MAX;
    file.name = "Inline.Gbx";
    file.classId = fixture.mode & 1024u ? TMNF_CLASS_CPlugMaterial : TMNF_CLASS_CPlugShaderApply;
    file.uncompressedSize = file.compressedSize = fixture.bytes.size();
    pack.files.push_back(file);
    ByteBuffer decoded;
    return pack.ExtractPathWithStreamFeedbackStrict(file.name.c_str(), &decoded) &&
           decoded.Size() == fixture.bytes.size() &&
           !std::memcmp(decoded.Data(), fixture.bytes.data(), fixture.bytes.size());
}

bool Check(const Case &fixture) {
    const auto decoded = Decode(fixture.mode, fixture.bytes);
    if (!decoded || !decoded->ShaderTextureApplySlotsComplete() ||
        !decoded->ShaderPassesComplete() || decoded->ShaderTextureApplyCount() != 4u ||
        decoded->ShaderTextureApplies().size() != 4u) return false;
    const u32 visible = (fixture.mode & 1024u) && !(fixture.mode & 2048u) ? 7u : 1u;
    if (decoded->ShaderVisibleId() != visible) return false;
    const std::size_t count = fixture.mode & 2097152u ? 0u : 4u;
    if (decoded->ShaderPasses().size() != count) return false;
    const bool pixel = fixture.kind < 6u && (fixture.kind & 1u);
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned object = fixture.mode & 2u ? 0u : (fixture.mode & 512u ? i % 2u : i);
        const auto &pass = decoded->ShaderPasses()[i];
        const auto &program = pixel ? pass.pixelProgram : pass.vertexProgram;
        const auto &empty = pixel ? pass.vertexProgram : pass.pixelProgram;
        if (pass.renderState != 0x100u + object ||
            pass.parameterIds != std::vector<std::string>{"SharedSampler"} ||
            program.usesFileReference || program.classId != Classes[fixture.kind] ||
            !program.plainPath.empty() || !program.selectedPath.empty() ||
            program.source != Source(fixture.source) || empty.classId != 0u ||
            !empty.source.empty() || !empty.loads.empty() || !empty.values.empty()) return false;
        std::optional<u32> alpha;
        if (fixture.kind == 3u || fixture.kind == 5u)
            alpha = fixture.kind == 5u && fixture.source == 2u ? 2u : 0u;
        if (program.outputAlphaTextureApplyIndex != alpha) return false;
        const std::size_t values = fixture.mode & 1048576u ? 2u : 0u;
        if (program.loads.size() != values || program.values.size() != values) return false;
        for (unsigned j = 0u; j < values; ++j) {
            const u32 packed = (object + 1u) * 0x10203040u + j * 0x01010203u;
            const std::array<u32, 4> words{packed & 7u, (packed >> 3u) & 7u,
                                          (packed >> 9u) & 0x3ffu, packed >> 19u};
            if (program.loads[j].name != "SharedSampler" ||
                program.loads[j].descriptorWords != words) return false;
            for (unsigned k = 0u; k < 4u; ++k) {
                u32 bits;
                std::memcpy(&bits, &program.values[j][k], sizeof bits);
                if (bits != 0x3e800000u + (object * 8u + j * 4u + k) * 0x10000u) return false;
            }
        }
    }
    return true;
}

void Word(std::string &bytes, std::size_t offset, u32 word) {
    for (unsigned byte = 0u; byte < 4u; ++byte)
        bytes[offset + byte] = static_cast<char>(word >> (byte * 8u));
}

bool InvalidControls(const Case &fixture, std::size_t &controls) {
    if (fixture.mode & 2097152u) return true;
    std::string marker(4u, '\0');
    Word(marker, 0u, Classes[fixture.kind]);
    const auto body = fixture.bytes.find(marker);
    if (body == std::string::npos || body < 8u) return false;
    // A GPU node is text, not a facade. File references cannot introduce an
    // inline body, and aliases cannot point to a pass or unfinished node.
    for (auto [offset, value] : std::array<std::pair<std::size_t, u32>, 8>{{
             {body, 0x09012000u}, {body, 0x09067000u}, {body + 4u, UINT32_MAX},
             {body - 8u, 1u}, {body - 8u, 2u}, {body - 4u, 0u},
             {body - 4u, 1u}, {body - 4u, 0x100000u}}}) {
        std::string damaged(fixture.bytes);
        Word(damaged, offset, value);
        ++controls;
        if (Decode(fixture.mode, damaged)) {
            std::cerr << "Invalid GPU accepted: " << fixture.mode << '-' << fixture.kind
                      << '-' << fixture.source << " offset=" << offset << " value=" << value << '\n';
            return false;
        }
        if (offset == body + 4u || offset == body - 8u) {
            ++controls;
            if (DecodeFeedback(damaged)) return false;
        }
    }
    if (!(fixture.mode & (2u | 524288u))) {
        const std::string_view chunk("\x0a\x70\x06\x09", 4u);
        const auto first = fixture.bytes.find(chunk);
        const auto second = fixture.bytes.find(chunk, first + chunk.size());
        if (first == std::string::npos || second == std::string::npos) return false;
        const bool pixel = fixture.kind < 6u && (fixture.kind & 1u);
        const auto alias = second + 16u + (pixel ? 8u : 0u);
        if (fixture.bytes.substr(alias, 4u) != fixture.bytes.substr(body - 4u, 4u)) return false;
        // Replace an index-only GPU alias with the already archived first
        // pass. It must not be decoded again as a new GPU body.
        const std::string_view passClass("\x00\x70\x06\x09", 4u);
        const auto pass = fixture.bytes.find(passClass);
        if (pass == std::string::npos || pass < 4u) return false;
        std::string damaged(fixture.bytes);
        damaged.replace(alias, 4u, fixture.bytes, pass - 4u, 4u);
        ++controls;
        if (Decode(fixture.mode, damaged)) return false;
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    if (!CheckTextClasses()) return 1;
    std::size_t cases = 0u, failures = 0u, controls = 0u;
    const auto check = [&](const Case &fixture, const std::vector<FeedbackEvent> &events) {
        ++cases;
        if (events.empty() || !Check(fixture) || !CheckFeedback(fixture) || !CheckEncrypted(fixture, events)) {
            if (failures < 12u) std::cerr << "Inline GPU mismatch: " << fixture.mode << '-'
                                        << fixture.kind << '-' << fixture.source << '\n';
            ++failures;
        }
        controls += 2u;
        auto missing = events;
        if (!missing.empty()) missing.erase(missing.begin());
        if (CheckEncrypted(fixture, events, true) || CheckEncrypted(fixture, missing)) ++failures;
    };
    if (argc == 2) {
        for (const auto &entry : std::filesystem::directory_iterator(argv[1])) {
            if (entry.path().extension() != ".bin") continue;
            Case fixture{};
            if (std::sscanf(entry.path().stem().string().c_str(), "%u-%u-%u",
                            &fixture.mode, &fixture.kind, &fixture.source) != 3 ||
                !(fixture.mode & 65536u)) continue;
            std::ifstream input(entry.path(), std::ios::binary);
            fixture.bytes.assign(std::istreambuf_iterator<char>(input), {});
            auto tracePath = entry.path(); tracePath.replace_extension(".events");
            std::ifstream trace(tracePath);
            std::vector<FeedbackEvent> events;
            FeedbackEvent event{};
            while (trace >> event.offset >> event.word) events.push_back(event);
            if (!trace.eof()) return 1;
            check(fixture, events);
        }
    } else {
        for (const auto &fixture : NativeInlineGpuArchiveFixtures::Cases) {
            const auto &trace = NativeInlineGpuArchiveFixtures::FeedbackTraces[cases];
            if (fixture.mode != trace.mode || fixture.kind != trace.kind || fixture.source != trace.source) return 1;
            check(fixture, trace.events);
            std::set<std::size_t> sizes;
            const auto length = fixture.bytes.size();
            for (std::size_t i = 0u; i < length; i += length > 4096u ? 1024u : 1u) sizes.insert(i);
            for (std::size_t i = length > 32u ? length - 32u : 0u; i < length; ++i) sizes.insert(i);
            for (std::size_t size : sizes) {
                ++controls;
                if (Decode(fixture.mode, std::string_view(fixture.bytes).substr(0u, size))) {
                    ++failures;
                    std::cerr << "Truncated inline program accepted\n";
                    break;
                }
                ++controls;
                if (DecodeFeedback(std::string_view(fixture.bytes).substr(0u, size))) {
                    ++failures;
                    std::cerr << "Truncated inline feedback archive accepted\n";
                    break;
                }
            }
            if (!InvalidControls(fixture, controls)) {
                ++failures;
                std::cerr << "Invalid inline program accepted\n";
            }
        }
    }
    std::cout << cases << " native inline GPU archives, " << failures << " mismatches; "
              << controls << " malformed/truncation controls\n";
    return failures != 0u;
}
