#include "engine/resources/system_fid_file.h"

#include <array>
#include <cstdio>
#include <iostream>
#include <vector>

namespace {

unsigned checks = 0u, failures = 0u;

void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        ++failures;
        std::cerr << message << '\n';
    }
}

void Word(std::vector<unsigned char> &bytes, u32 value) {
    for (unsigned shift = 0u; shift != 32u; shift += 8u) {
        bytes.push_back(static_cast<unsigned char>(value >> shift));
    }
}

void Natural(std::vector<unsigned char> &bytes, u32 value, bool text, bool mask) {
    if (!text) {
        Word(bytes, value);
        return;
    }
    char line[32]{};
    const int count = std::snprintf(line, sizeof(line), mask ? "%08x\r\n" : "%u\r\n", value);
    bytes.insert(bytes.end(), line, line + count);
}

std::vector<unsigned char> Header(unsigned version, bool text, bool compressed,
                                  const std::vector<unsigned char> &userData = {},
                                  u32 nodes = 1u) {
    std::vector<unsigned char> bytes = {'G', 'B', 'X', static_cast<unsigned char>(version), 0u,
            static_cast<unsigned char>(text ? 'T' : 'B'), 'U',
            static_cast<unsigned char>(compressed ? 'C' : 'U')};
    if (version >= 4u) bytes.push_back('R');
    Natural(bytes, 0x09026000u, text, true);
    if (version >= 6u) {
        Natural(bytes, static_cast<u32>(userData.size()), text, false);
        bytes.insert(bytes.end(), userData.begin(), userData.end());
    }
    Natural(bytes, nodes, text, false);
    return bytes;
}

}  // namespace

int main() {
    for (unsigned version = 3u; version != 7u; ++version) {
        for (bool text : {false, true}) {
            for (bool compressed : {false, true}) {
                auto bytes = Header(version, text, compressed);
                CClassicBufferMemory buffer;
                buffer.Attach(bytes.data(), bytes.size());
                CSystemFidFile fid;
                fid.LoadHeaderUserData(&buffer);
                Check(buffer.GetCurOffset() == bytes.size(), "header cursor differs from native");
                Check(fid.GetAssetType() == AssetType::PlugShaderApply, "GBX header resource type was lost");
                const unsigned char *cache = nullptr;
                unsigned long size = 99u;
                fid.HeaderUserData_DumpToCache(cache, size);
                Check(cache != nullptr && size == 0u, "empty header must retain the known-absent marker");
#ifdef FV_NATIVE_HEADER_METADATA
                Check(fid.ArchiveIsText() == text, "native text-archive property was lost");
                Check(fid.ArchiveBodyIsCompressed() == compressed, "native body-compression property was lost");
#endif
            }
        }
    }
    std::vector<unsigned char> payload;
    Word(payload, 2u);
    Word(payload, 0x03043005u);
    Word(payload, 4u);
    Word(payload, 0x01001000u);
    Word(payload, 3u);
    payload.insert(payload.end(), {1u, 2u, 3u, 4u, 5u, 6u, 7u});
    auto bytes = Header(6u, false, true, payload);
    CClassicBufferMemory buffer;
    buffer.Attach(bytes.data(), bytes.size());
    CSystemFidFile fid;
    fid.LoadHeaderUserData(&buffer);
    const unsigned char *cache = nullptr;
    unsigned long size = 0u;
    fid.HeaderUserData_DumpToCache(cache, size);
    payload[11u] = 0x80u;
    payload.erase(payload.begin() + 20u, payload.begin() + 24u);
    Check(cache != nullptr && size == payload.size() &&
                  std::vector<unsigned char>(cache, cache + size) == payload,
          "forced-deferred header chunk was retained or reordered");
    Check(buffer.GetCurOffset() == bytes.size(), "deferred header chunk was not skipped");
    Check(fid.GetAssetType() == AssetType::PlugShaderApply, "retained header lost the resource class");

    std::vector<unsigned char> deferred;
    Word(deferred, 1u);
    Word(deferred, 0x01001000u);
    Word(deferred, 0x80000004u);
    Word(deferred, 2u);
    bytes = Header(6u, false, false, deferred, 7u);
    CClassicBufferMemory onlyDeferred;
    onlyDeferred.Attach(bytes.data(), bytes.size());
    CSystemFidFile second;
    second.LoadHeaderUserData(&onlyDeferred);
    Check(onlyDeferred.GetCurOffset() == bytes.size() - 4u,
          "native all-deferred header payload-loop behavior changed");
    Check(second.GetAssetType() == AssetType::PlugShaderApply, "all-deferred header lost its resource class");
    for (const u32 nodes : {50000u, 50001u}) {
        bytes = Header(6u, false, false, {}, nodes);
        CClassicBufferMemory boundary;
        boundary.Attach(bytes.data(), bytes.size());
        CSystemFidFile file;
        file.LoadHeaderUserData(&boundary);
        Check(file.GetAssetType() == (nodes == 50000u ? AssetType::PlugShaderApply : AssetType::Unknown),
              "native node-count limit changed");
    }
    std::cout << "FID header metadata checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
