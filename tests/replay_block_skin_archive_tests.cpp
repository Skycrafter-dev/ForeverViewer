#include "format/replay/replay_block_skin_archive.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

void AppendU32(std::vector<std::uint8_t> *bytes, std::uint32_t value) {
    for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        bytes->push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void AppendString(std::vector<std::uint8_t> *bytes, const std::string &value) {
    AppendU32(bytes, static_cast<std::uint32_t>(value.size()));
    bytes->insert(bytes->end(), value.begin(), value.end());
}

void AppendPackDesc(std::vector<std::uint8_t> *bytes,
                    std::uint8_t version,
                    const std::string &path,
                    const std::string &locator = {}) {
    bytes->push_back(version);
    AppendString(bytes, path);
    if (!path.empty() && version != 0u) AppendString(bytes, locator);
}

bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}

}  // namespace

int main() {
    std::vector<std::uint8_t> bytes;
    AppendU32(&bytes, 0x03059002u);
    AppendString(&bytes, "!2");
    const std::size_t primaryVersionOffset = bytes.size();
    AppendPackDesc(&bytes, 2u,
                   "Skins\\Any\\Advertisement\\Advert3.zip",
                   "https://example.test/primary.zip");
    AppendPackDesc(&bytes, 2u, {});
    AppendU32(&bytes, 0xfacade01u);
    bytes.push_back(0xabu);

    const auto decoded = DecodeReplayBlockSkinArchive(bytes.data(), bytes.size());
    bool okay = Check(decoded.has_value(), "native block skin archive rejected");
    if (decoded) {
        okay &= Check(decoded->primary ==
                              "Skins\\Any\\Advertisement\\Advert3.zip",
                      "primary pack descriptor path differs");
        okay &= Check(decoded->secondary.empty(),
                      "null secondary pack descriptor became nonempty");
        okay &= Check(decoded->packDescriptors[0u].name == decoded->primary &&
                              decoded->packDescriptors[0u].url ==
                                      "https://example.test/primary.zip" &&
                              decoded->packDescriptors[1u].name.empty() &&
                              decoded->packDescriptors[1u].url.empty(),
                      "pack descriptor URL was lost or assigned to the secondary pack");
        okay &= Check(decoded->bytesConsumed + 1u == bytes.size(),
                      "block skin archive consumed the following block");
    }

    for (std::uint8_t version = 0u; version <= 2u; ++version) {
        std::vector<std::uint8_t> pair;
        AppendU32(&pair, 0x03059002u);
        AppendString(&pair, "label");
        AppendPackDesc(&pair, version, "Any//Unused/../Advertisement/Primary.zip",
                       "https://example.test/primary.zip");
        AppendPackDesc(&pair, version, "Any/Advertisement/Secondary.zip",
                       "https://example.test/secondary.zip");
        AppendU32(&pair, 0xfacade01u);
        const auto result = DecodeReplayBlockSkinArchive(pair.data(), pair.size());
        const std::string root = version < 2u ? "Skins\\" : "";
        okay &= Check(result && result->bytesConsumed == pair.size() &&
                              result->primary == root + "Any\\Advertisement\\Primary.zip" &&
                              result->secondary == root + "Any\\Advertisement\\Secondary.zip" &&
                              result->packDescriptors[0u].url == (version == 0u
                                      ? "" : "https://example.test/primary.zip") &&
                              result->packDescriptors[1u].url == (version == 0u
                                      ? "" : "https://example.test/secondary.zip"),
                      "native descriptor version, normalization or independent URLs differ");
        for (std::size_t end = 0u; end < pair.size(); ++end) {
            okay &= Check(!DecodeReplayBlockSkinArchive(pair.data(), end),
                          "partial descriptor payload was accepted");
        }
    }

    auto truncated = bytes;
    truncated.resize(truncated.size() - 3u);
    okay &= Check(!DecodeReplayBlockSkinArchive(
                           truncated.data(), truncated.size()),
                  "truncated block skin archive accepted");
    auto invalidVersion = bytes;
    invalidVersion[primaryVersionOffset] = 3u;
    okay &= Check(!DecodeReplayBlockSkinArchive(
                           invalidVersion.data(), invalidVersion.size()),
                  "unsupported pack descriptor version accepted");
    return okay ? 0 : 1;
}
