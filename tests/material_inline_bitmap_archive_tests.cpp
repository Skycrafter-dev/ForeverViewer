#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "fixtures/native_inline_bitmap_archive_fixtures.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using NativeInlineBitmapArchiveFixtures::Case;

u32 Bits(float value) { u32 bits; std::memcpy(&bits, &value, sizeof bits); return bits; }
void Word(std::string &bytes, std::size_t offset, u32 value) {
    for (unsigned i = 0u; i < 4u; ++i) bytes[offset + i] = static_cast<char>(value >> (i * 8u));
}
void Add(CPlugFilePack &pack, const char *path, u32 classId, std::string_view bytes) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = UINT32_MAX;
    file.name = path;
    file.classId = classId;
    file.uncompressedSize = file.compressedSize = bytes.size();
    file.offsetRel = pack.bytes.Size();
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size());
    pack.files.push_back(file);
}
std::optional<MaterialRenderDefinition> Decode(unsigned mode, std::string_view bytes) {
    CPlugFilePack pack;
    // The native oracle archives a FID, not the external image's contents.
    // This declared input independently checks the normal DDS resolution path.
    std::string dds(132u, '\0');
    for (auto [index, value] : std::array<std::pair<unsigned, u32>, 14>{{
            {0, 0x20534444u}, {1, 124u}, {2, 0x100fu}, {3, 1u}, {4, 1u}, {5, 4u},
            {19, 32u}, {20, 0x41u}, {22, 32u}, {23, 0xffu}, {24, 0xff00u},
            {25, 0xff0000u}, {26, 0xff000000u}, {27, 0x1000u}}}) Word(dds, index * 4u, value);
    Word(dds, 128u, 0xff332211u);
    Add(pack, "Inline.dds", TMNF_CLASS_CPlugFileDds, dds);
    const bool material = (mode & 1024u) != 0u;
    const char *path = material ? "Inline.Material.Gbx" : "Inline.Shader.Gbx";
    Add(pack, path, material ? TMNF_CLASS_CPlugMaterial : TMNF_CLASS_CPlugShaderApply, bytes);
    return material ? DecodeMaterialRenderArchive(pack, path) : DecodeShaderRenderArchive(pack, path);
}

bool CheckBitmap(unsigned mode, unsigned object, const std::array<u32, 48> &state,
                 const MaterialRenderBitmapDefinition &bitmap, bool root) {
    const auto *words = state.data() + object * 12u;
    if (bitmap.bitmapClassId != TMNF_CLASS_CPlugBitmap ||
        bitmap.archivedFlags4c != words[1] || bitmap.archivedFlags50 != words[2] ||
        bitmap.archivedFlags54 != words[3] || Bits(bitmap.archivedBumpScale) != words[4] ||
        Bits(bitmap.archivedBumpMipScale) != words[5] ||
        Bits(bitmap.archivedBitmapMipMapLodBias) != words[6]) return false;
    for (unsigned i = 0u; i < 5u; ++i)
        if (Bits(bitmap.archivedUvTransform[i]) != words[7u + i]) return false;
    if (mode & 4u) {
        if (bitmap.renderClassId != TMNF_CLASS_CPlugBitmapRenderCamera ||
            bitmap.cameraRenderFlags != 0u || bitmap.cameraRenderPostFlags != 0x7800u ||
            bitmap.cameraRenderVisibleFilters != std::array<std::uint16_t, 4>{824u, 0u, 824u, 0u}) return false;
    } else if (bitmap.renderClassId != 0u || bitmap.cameraRenderFlags) return false;
    const bool external = (mode & (33554432u | 134217728u)) == (33554432u | 134217728u);
    const bool generated = (mode & (33554432u | 1073741824u)) == (33554432u | 1073741824u);
    if (external) {
        if (bitmap.imagePlainPath != "Inline.dds" || !bitmap.image ||
            bitmap.image->width != 1u || bitmap.image->height != 1u ||
            bitmap.image->rgbaPixels != std::vector<unsigned char>{0x11, 0x22, 0x33, 0xff}) return false;
    } else if (bitmap.image || !bitmap.imagePlainPath.empty()) return false;
    if (generated) {
        if (!bitmap.fileGen || bitmap.fileGen->archivedVersion != 0x80000002u ||
            bitmap.fileGen->kind != (mode & 536870912u ? 12u : 5u) ||
            !bitmap.fileGen->vectorParameters.empty() || !bitmap.fileGen->floatParameters.empty()) return false;
        std::vector<u32> parameters{1280u, 960u, mode & 536870912u ? 4u : 3u};
        if (mode & 268435456u) parameters.push_back(words[0]);
        if (bitmap.fileGen->integerParameters != parameters) return false;
    } else if (bitmap.fileGen) return false;
    return root || (bitmap.samplerName == "SharedSampler" && bitmap.plainPath.empty() && bitmap.selectedPath.empty());
}

bool Check(unsigned mode, std::string_view bytes, const std::array<u32, 48> &state) {
    if (mode & 2147483648u) {
        const auto bitmap = DecodeBitmapRenderArchive(reinterpret_cast<const unsigned char *>(bytes.data()),
                                                      bytes.size(), "Root.Texture.Gbx");
        return bitmap && CheckBitmap(mode, 0u, state, *bitmap, true);
    }
    const auto decoded = Decode(mode, bytes);
    const bool opaqueImage = (mode & 33554432u) && !(mode & (134217728u | 1073741824u));
    // CPlugFileImg::Archive writes only its identity, not pixels or dimensions.
    // Keep this unsupported rather than manufacture an image from that word.
    if (opaqueImage) return !decoded;
    if (!decoded || decoded->Bitmaps().size() != 4u || !decoded->ShaderTextureApplySlotsComplete() ||
        !decoded->ShaderPassesComplete() || decoded->ShaderPasses().size() != 4u ||
        decoded->ShaderTextureApplies().size() != 4u) return false;
    for (unsigned i = 0u; i < 4u; ++i) {
        const unsigned apply = mode & 1u ? 0u : mode & 512u ? i % 2u : i;
        const unsigned object = mode & 8388608u ? 0u : mode & 16777216u ? apply % 2u : apply;
        if (!CheckBitmap(mode, object, state, decoded->Bitmaps()[i], false) ||
            decoded->Bitmaps()[i].shaderTextureApplyIndex != i ||
            !decoded->ShaderTextureApplies()[i].hasBitmapReference) return false;
    }
    return true;
}

std::string Read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

bool CheckFlags(const std::array<u32, 4> &row) {
    std::string bytes(NativeInlineBitmapArchiveFixtures::RootBitmap);
    const auto chunk = bytes.find(std::string_view("\x24\x10\x01\x09", 4u));
    if (chunk == std::string::npos) return false;
    Word(bytes, chunk, row[0]);
    Word(bytes, chunk + 4u, row[1]);
    const auto bitmap = DecodeBitmapRenderArchive(reinterpret_cast<const unsigned char *>(bytes.data()),
                                                  bytes.size(), "Flags.Texture.Gbx");
    return bitmap && bitmap->archivedFlags54 == row[3];
}

bool InvalidControls(const Case &fixture, std::size_t &controls) {
    const bool root = (fixture.mode & 2147483648u) != 0u;
    if ((fixture.mode & 33554432u) && !(fixture.mode & (134217728u | 1073741824u))) return true;
    const auto accepted = [&](const std::string &bytes) {
        ++controls;
        return root ? DecodeBitmapRenderArchive(reinterpret_cast<const unsigned char *>(bytes.data()),
                                                 bytes.size(), "Invalid.Texture.Gbx").has_value()
                    : Decode(fixture.mode, bytes).has_value();
    };
    if (accepted(std::string(fixture.bytes) + '\0')) return false;
    const auto pairs = fixture.bytes.find(std::string_view("\x1e\x10\x01\x09", 4u));
    if (pairs == std::string_view::npos) return false;
    for (u32 count : {0x100001u, UINT32_MAX}) {
        std::string damaged(fixture.bytes);
        Word(damaged, pairs + 4u, count);
        if (accepted(damaged)) return false;
    }
    if (root) {
        if (fixture.mode & 4u) return true;
        const auto image = fixture.bytes.find(std::string_view("\x22\x10\x01\x09", 4u));
        if (image == std::string_view::npos) return false;
        for (u32 update : {5u, 7u, 8u}) {
            std::string damaged(fixture.bytes);
            Word(damaged, image + 8u, update << 8u);
            if (accepted(damaged)) return false;
        }
        return true;
    }
    const auto bitmap = fixture.bytes.find(std::string_view("\x00\x10\x01\x09", 4u));
    if (bitmap == std::string_view::npos || bitmap < 4u) return false;
    for (auto [offset, value] : std::array<std::pair<std::size_t, u32>, 4>{{
            {bitmap - 4u, 0u}, {bitmap - 4u, 0x100000u},
            {bitmap, TMNF_CLASS_CPlugBitmapAddress}, {bitmap, TMNF_CLASS_CPlugBitmapRenderCamera}}}) {
        std::string damaged(fixture.bytes);
        Word(damaged, offset, value);
        if (accepted(damaged)) return false;
    }
    constexpr unsigned base = 120u | 65536u | 4194304u | 33554432u | 1073741824u;
    const bool bitmapAlias = fixture.mode == (base | 8388608u | 536870912u | 4u);
    const bool imageRenderAliases = fixture.mode == (base | 67108864u | 4u);
    if (!bitmapAlias && !imageRenderAliases) return true;
    const auto generator = fixture.bytes.find(std::string_view("\x00\xf0\x02\x09", 4u));
    const auto render = fixture.bytes.find(std::string_view("\x00\x90\x08\x09", 4u));
    const auto apply = fixture.bytes.find(std::string_view("\x00\x20\x01\x09", 4u));
    if (generator == std::string_view::npos || render == std::string_view::npos ||
        apply == std::string_view::npos || generator < 4u || render < 4u || apply < 4u) return false;
    const auto rejectAlias = [&](std::size_t alias, std::size_t original, std::size_t wrongClass) {
        if (fixture.bytes.substr(alias, 4u) != fixture.bytes.substr(original - 4u, 4u)) return false;
        std::string damaged(fixture.bytes);
        damaged.replace(alias, 4u, fixture.bytes, wrongClass - 4u, 4u);
        return !accepted(damaged);
    };
    // Keep complete native node bodies unchanged; alter only later aliases.
    // A bitmap, generator, render node and sampler cannot alias each other.
    const std::string_view marker = bitmapAlias ? std::string_view("\x08\xe0\x07\x09", 4u)
                                                : std::string_view("\x22\x10\x01\x09", 4u);
    const auto first = fixture.bytes.find(marker);
    const auto second = fixture.bytes.find(marker, first + marker.size());
    if (first == std::string_view::npos || second == std::string_view::npos) return false;
    if (bitmapAlias)
        return rejectAlias(second + 8u, bitmap, generator) &&
               rejectAlias(second + 8u, bitmap, render) && rejectAlias(second + 8u, bitmap, apply);
    return rejectAlias(second + 4u, generator, bitmap) &&
           rejectAlias(second + 4u, generator, render) &&
           rejectAlias(second + 32u, render, bitmap) && rejectAlias(second + 32u, render, generator);
}

} // namespace

int main(int argc, char **argv) {
    std::size_t cases = 0u, failures = 0u, flags = 0u, flagFailures = 0u, controls = 0u;
    const auto check = [&](unsigned mode, std::string_view bytes, const std::array<u32, 48> &state) {
        ++cases;
        if (!Check(mode, bytes, state)) {
            if (failures < 12u) std::cerr << "Native bitmap mismatch: " << mode << '\n';
            ++failures;
        }
    };
    const auto flag = [&](const std::array<u32, 4> &row) {
        ++flags;
        if (!CheckFlags(row)) ++flagFailures;
    };
    if (argc == 3) {
        for (const auto &entry : std::filesystem::directory_iterator(argv[1])) {
            if (entry.path().extension() != ".bin") continue;
            const auto bytes = Read(entry.path());
            const auto states = Read(entry.path().string() + ".state");
            std::array<u32, 48> state{};
            if (states.size() != sizeof state) return 2;
            std::memcpy(state.data(), states.data(), sizeof state);
            check(std::stoul(entry.path().stem().string()), bytes, state);
        }
        std::ifstream input(argv[2], std::ios::binary);
        std::array<u32, 4> row{};
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) flag(row);
        if (!input.eof()) return 2;
    } else {
        for (const auto &fixture : NativeInlineBitmapArchiveFixtures::Cases) {
            check(fixture.mode, fixture.bytes, fixture.state);
            for (std::size_t size = 0u; size < fixture.bytes.size(); ++size) {
                ++controls;
                const auto bytes = fixture.bytes.substr(0u, size);
                const bool decoded = fixture.mode & 2147483648u
                        ? DecodeBitmapRenderArchive(reinterpret_cast<const unsigned char *>(bytes.data()),
                                                    bytes.size(), "Truncated.Texture.Gbx").has_value()
                        : Decode(fixture.mode, bytes).has_value();
                if (decoded) { ++failures; break; }
            }
            if (!InvalidControls(fixture, controls)) {
                ++failures;
                std::cerr << "Invalid bitmap control failed: " << fixture.mode << '\n';
            }
        }
        for (const auto &row : NativeInlineBitmapArchiveFixtures::Flags) flag(row);
    }
    std::cout << cases << " native bitmap graphs, " << failures << " mismatches; "
              << flags << " native flags loads, " << flagFailures << " mismatches; "
              << controls << " malformed/truncation controls\n";
    return failures != 0u || flagFailures != 0u;
}
