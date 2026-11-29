#include "engine/core/fast_algo.h"
#include "engine/resources/system_pack_manager.h"
#include "platform/native/native_system_file_operations.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
unsigned checks = 0u, failures = 0u, cases = 0u;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        if (failures < 16u) std::cerr << message << '\n';
        ++failures;
    }
}

struct Buffer : CClassicBuffer {
    std::array<unsigned char, 12289u> bytes{};
    u32 size = 0u, offset = 0u, chunk = UINT32_MAX, stop = UINT32_MAX;
    u32 read = 0u, calls = 0u;
    Buffer() {
        for (u32 i = 0u; i < bytes.size(); ++i) bytes[i] = (i * 131u + i / 7u) & 255u;
    }
    unsigned long Read(void *out, unsigned long requested) override {
        ++calls;
        if (offset >= size || read >= stop) return 0u;
        const u32 count = std::min({u32(requested), size - offset, chunk, stop - read});
        std::memcpy(out, bytes.data() + offset, count);
        offset += count;
        read += count;
        return count;
    }
    unsigned long Write(const void *, unsigned long) override { return 0u; }
    int Close() override { return 1; }
    unsigned long GetCurOffset() const override { return offset; }
    unsigned long GetActualSize() const override { return size; }
};

struct Loader : CSystemFid::CLoader {
    mutable Buffer buffer;
    mutable u32 opens = 0u, closes = 0u;
    bool missing = false;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        ++opens;
        Check(mode == CClassicBuffer::EMode::Read && refs == 0, "checksum loader mode differs");
        return missing ? nullptr : &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *value) const override {
        Check(value == &buffer, "checksum closed a different buffer");
        ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};

void HashCases(std::ostream *oracle) {
    const std::array<u32, 12u> sizes{0,1,55,56,63,64,65,4095,4096,4097,8192,12289};
    const std::array<u32, 9u> limits{0,1,55,64,4095,4096,4097,8192,UINT32_MAX};
    const std::array<u32, 4u> chunks{1,17,4096,UINT32_MAX};
    Loader loader;
    CSystemFidFile fid;
    fid.SetVirtualLoader(&loader, 0u);
    Buffer &buffer = loader.buffer;
    const SNat128 sentinel{{1u, 0u, 0u, 0u}};
    for (u32 method = 0u; method < 3u; ++method)
    for (u32 s = 0u; s < sizes.size(); ++s)
    for (u32 p = 0u; p < 4u; ++p)
    for (u32 l = 0u; l < limits.size(); ++l)
    for (u32 c = 0u; c < chunks.size(); ++c)
    for (u32 stop = 0u; stop < 3u; ++stop) {
        ++cases;
        buffer.size = sizes[s];
        buffer.offset = p == 0u ? 0u : p == 1u ? buffer.size / 2u : buffer.size + p - 2u;
        const u32 start = buffer.offset;
        buffer.chunk = chunks[c];
        buffer.stop = stop == 0u ? UINT32_MAX : stop == 1u ? 0u : 4101u;
        buffer.read = buffer.calls = loader.opens = loader.closes = 0u;
        loader.missing = stop == 1u && p == 3u;
        SNat128 digest = sentinel;
        const bool success = method == 0u ? CFastAlgo::ComputeMD5_Digest(buffer, digest, limits[l]) :
                method == 1u ? fid.ComputeMd5(digest, limits[l]) : CSystemPackDesc::ComputeChecksum(fid, digest);
        const u32 end = std::min(buffer.size, method == 2u ? UINT32_MAX : limits[l]);
        const bool expectedSuccess = !(method != 0u && loader.missing) &&
                start <= end && end - start <= buffer.stop;
        Check(success == expectedSuccess, "checksum completion status differs");
        SNat128 expected = method == 2u ? SNat128{{2u,0u,0u,0u}} : sentinel;
        if (expectedSuccess) {
            Check(CFastAlgo::ComputeMD5_Digest(buffer.bytes.data() + start, end - start, expected),
                  "raw digest failed");
        }
        Check(digest == expected, "buffer digest or failure preservation differs");
        const std::array<u32, 15u> row{method,s,p,l,c,stop,buffer.offset,buffer.read,buffer.calls,
            loader.opens,loader.closes,digest.words[0],digest.words[1],digest.words[2],digest.words[3]};
        if (oracle) oracle->write(reinterpret_cast<const char *>(row.data()), sizeof(row));
    }
    for (u32 size = 0u; size <= buffer.bytes.size(); ++size) {
        ++cases;
        SNat128 digest;
        Check(CFastAlgo::ComputeMD5_Digest(buffer.bytes.data(), size, digest), "raw MD5 failed");
        SNat128 checksum;
        Check(CSystemPackDesc::ComputeChecksum(buffer.bytes.data(), size, checksum) && checksum == digest,
              "raw pack checksum differs");
        const std::array<u32, 15u> row{3,size,0,0,0,0,0,0,0,0,0,
            digest.words[0],digest.words[1],digest.words[2],digest.words[3]};
        if (oracle) oracle->write(reinterpret_cast<const char *>(row.data()), sizeof(row));
    }
    SNat128 abc;
    Check(CFastAlgo::ComputeMD5_Digest("abc", 3u, abc) &&
          abc == SNat128{{0x98500190u,0xb04fd23cu,0x7d3f96d6u,0x727fe128u}}, "MD5 abc vector differs");
}

void NameCases() {
    struct Case { const char *input; const char16_t *expected; };
    const std::array<Case, 13u> values{{
        {"Skins%5cBay%5CSigns%5CRightRed.zip", u"Skins\\Bay\\Signs\\RightRed.zip"},
        {"a+b%2Bc", u"a b+c"}, {"%", u""}, {"%4", u""}, {"%xA", u"A"},
        {"%4xZ", u"Z"}, {"a%00b", u"a"}, {"%09%0A%0D", u"\t\n\r"},
        {"%01%7F", u""}, {"caf%C3%A9.zip", u"caf\u00e9.zip"},
        {"%EF%BB%BFx", u"x"}, {"a%%41z", u"a41z"}, {"x%ffy", u"xy"}
    }};
    for (const auto &value : values) {
        ++cases;
        CFastStringInt name;
        name.SetEscaped(CFastString(value.input));
        Check(name.View() == value.expected, "escaped pack name differs");
        CFastStringInt cached;
        const std::string filename = std::string(32u, 'a') + '_' + value.input;
        cached.SetString({filename.data(), u32(filename.size())});
        CSystemPackManager::ExtractNameFromFileNameInCache(cached, name);
        Check(name.View() == value.expected, "cache filename suffix differs");
        CSystemPackManager::ExtractNameFromFileNameInCache(cached, cached);
        Check(cached.View() == value.expected, "in-place cache filename decoding differs");
    }
    for (u32 size = 0; size <= 33u; ++size) {
        ++cases;
        CFastStringInt name(L"notempty"), filename;
        filename.Assign(std::u16string(size, u'a'));
        CSystemPackManager::ExtractNameFromFileNameInCache(filename, name);
        Check(name.Empty(), "short cache filename did not clear output");
    }
}

void RegistrationCases() {
    CSystemFidsFolder root, user, data, skins, foreign, cache, cacheChild;
    root.AddTree(&user);
    root.AddTree(&data);
    data.AddTree(&skins);
    data.AddTree(&cache);
    cache.AddTree(&cacheChild);
    user.SetDirName(CFastStringInt(L"User"));
    data.SetDirName(CFastStringInt(L"GameData"));
    skins.SetDirName(CFastStringInt(L"Skins"));
    cache.SetDirName(CFastStringInt(L"Cache"));
    cacheChild.SetDirName(CFastStringInt(L"Nested"));
    Loader firstLoader, secondLoader;
    CSystemFidFile installed, sameBytes, lightmap, cached, cachedChild, outside;
    firstLoader.buffer.size = secondLoader.buffer.size = 55u;
    installed.SetVirtualLoader(&firstLoader, 0u);
    sameBytes.SetVirtualLoader(&secondLoader, 0u);
    installed.SetFileName(CFastStringInt(L"Proof.zip"));
    sameBytes.SetFileName(CFastStringInt(L"Other.zip"));
    lightmap.SetFileName(CFastStringInt(L"proof.LiGhTmAp.ZiP"));
    skins.AddLeave(&installed);
    skins.AddLeave(&sameBytes);
    skins.AddLeave(&lightmap);
    foreign.AddLeave(&outside);
    const SNat128 supplied{{11u,12u,13u,14u}};
    CSystemPackManager manager;
    manager.SetStorageRoots(&user, &data, nullptr);
    manager.SetCacheDir(&cache);
    Check(manager.AddPackDesc(nullptr, nullptr) == nullptr && !manager.IsDirty(), "null FID registered a descriptor");
    auto *first = manager.AddPackDesc(&installed, nullptr);
    Check(first != nullptr && first->ReferencesFid(&installed), "source FID identity lost");
    SNat128 digest;
    CFastAlgo::ComputeMD5_Digest(firstLoader.buffer.bytes.data(), 55u, digest);
    Check(manager.FindPackDesc(digest, CFastStringInt(L"Skins\\Proof.zip")) == first,
          "installed source digest/name was not registered");
    Check(manager.AddPackDesc(&installed, &supplied) == first && firstLoader.opens == 1u,
          "registered source was rehashed or replaced by supplied checksum");
    auto *second = manager.AddPackDesc(&sameBytes, nullptr);
    Check(first != second && second->ReferencesFid(&sameBytes), "equal file bytes aliased distinct source FIDs");
    Check(manager.AddPackDesc(&sameBytes, nullptr) == second && secondLoader.opens == 1u,
          "source-FID lookup did not precede the first-checksum-match rule");
    auto *noChecksum = manager.AddPackDesc(&lightmap, nullptr);
    Check(noChecksum != nullptr && manager.FindPackDesc(CFastStringInt(L"Skins\\proof.LiGhTmAp.ZiP"), 1) == noChecksum,
          "lightmap registration attempted to read file contents");
    Check(!CSystemPackManager::CanComputeChecksum(CFastStringInt(L"x.LightMap.zip")) &&
          CSystemPackManager::CanComputeChecksum(CFastStringInt(L"x.LightMap.zipx")) &&
          CSystemPackManager::CanComputeChecksum(CFastStringInt(L"x.zip")), "checksum extension predicate differs");
    cached.SetFileName(CFastStringInt(L"0123456789abcdef0123456789abcdef_Skins%5cBay%5cProof.zip"));
    cache.AddLeave(&cached);
    auto *cacheDescriptor = manager.AddPackDesc(&cached, &supplied);
    Check(manager.FindPackDesc(supplied, CFastStringInt(L"Skins\\Bay\\Proof.zip")) == cacheDescriptor,
          "cache basename was not decoded before registration");
    cachedChild.SetFileName(CFastStringInt(L"Child.zip"));
    cacheChild.AddLeave(&cachedChild);
    auto *nested = manager.AddPackDesc(&cachedChild, &supplied);
    Check(manager.FindPackDesc(supplied, CFastStringInt(L"Cache\\Nested\\Child.zip")) == nested,
          "cache descendants incorrectly used cache-basename extraction");
    CFastStringInt name(L"stale");
    manager.GetPackNameFromFid(&outside, name);
    Check(name.Empty(), "foreign source acquired an absolute fallback name");
    manager.GetPackNameFromFid(nullptr, name);
    Check(name.Empty(), "null source did not clear pack name");
    firstLoader.missing = true;
    CSystemFidFile unreadable;
    unreadable.SetFileName(CFastStringInt(L"Unreadable.zip"));
    unreadable.SetVirtualLoader(&firstLoader, 0u);
    skins.AddLeave(&unreadable);
    bool rejected = false;
    try { manager.AddPackDesc(&unreadable, nullptr); }
    catch (const std::runtime_error &) { rejected = true; }
    Check(rejected && manager.FindPackDesc(&unreadable) == nullptr, "failed hash invented a pack identity");
    Check(manager.AddPackDesc(&unreadable, &supplied) != nullptr, "supplied checksum unnecessarily opened source");
    ++cases;
}

void InstalledCases(const char *gameData) {
    const std::array<const char *, 4u> paths{
        "Skins\\Bay\\Signs\\RightRed.zip", "Skins\\Bay\\Signs\\Warning!.zip",
        "Skins\\Bay\\Signs\\WrongWay.zip", "Skins\\Stadium\\Inflatable\\White.zip"};
    const std::array<SNat128, 4u> checksums{{
        {{3491186358u,4085579437u,3637274232u,1827212840u}},
        {{3173839852u,822578629u,1777246683u,2106764777u}},
        {{2522554087u,1463229614u,189860407u,2016494672u}},
        {{3309643465u,4267455274u,1929284106u,4196955339u}}
    }};
    CSystemFidsFolder data, skins, bay, signs, stadium, inflatable;
    data.SetDirName(CFastStringInt(SStringParam{gameData}));
    skins.SetDirName(CFastStringInt(L"Skins"));
    bay.SetDirName(CFastStringInt(L"Bay"));
    signs.SetDirName(CFastStringInt(L"Signs"));
    stadium.SetDirName(CFastStringInt(L"Stadium"));
    inflatable.SetDirName(CFastStringInt(L"Inflatable"));
    data.AddTree(&skins);
    skins.AddTree(&bay);
    bay.AddTree(&signs);
    skins.AddTree(&stadium);
    stadium.AddTree(&inflatable);
    std::array<CSystemFidFile, 4u> fids;
    CSystemPackManager manager;
    manager.SetStorageRoots(nullptr, &data, nullptr);
    for (u32 i = 0u; i < paths.size(); ++i) {
        ++cases;
        const char *basename = std::strrchr(paths[i], '\\') + 1;
        fids[i].SetFileName(CFastStringInt(SStringParam{basename}));
        (i < 3u ? signs : inflatable).AddLeave(&fids[i]);
        auto *descriptor = manager.AddPackDesc(&fids[i], nullptr);
        Check(descriptor != nullptr && descriptor->ReferencesFid(&fids[i]) &&
              manager.FindPackDesc(checksums[i], CFastStringInt(SStringParam{paths[i]})) == descriptor,
              "installed descriptor differs from captured native checksum/name/source identity");
        Check(manager.AddPackDesc(&fids[i], nullptr) == descriptor, "installed source identity not stable");
    }
}
}

int main(int argc, char **argv) {
    tmnf::platform::InstallNativeSystemFileOperations();
    std::ofstream oracle;
    if (argc > 1) oracle.open(argv[1], std::ios::binary);
    if (argc > 1 && !oracle) return 2;
    HashCases(argc > 1 ? &oracle : nullptr);
    NameCases();
    RegistrationCases();
    if (argc > 2) InstalledCases(argv[2]);
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    return failures != 0u;
}
