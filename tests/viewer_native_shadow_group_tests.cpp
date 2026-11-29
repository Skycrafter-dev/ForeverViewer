#include "app/viewer/native_shadow_group.h"
#ifndef NATIVE_SHADOW_GROUP_BULK
#include "fixtures/native_shadow_group_fixtures.h"
#endif

#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace foreverviewer;
float Float(std::uint32_t value) { float result; std::memcpy(&result, &value, 4); return result; }
std::uint32_t Bits(float value) { std::uint32_t result; std::memcpy(&result, &value, 4); return result; }
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }

NativeShadowGroupSettings ReadGroup(const std::uint32_t *r) {
    NativeShadowGroupSettings g;
    g.width = r[0]; g.height = r[1]; g.shadeSlope = Float(r[2]); g.soft2dSlope = Float(r[3]);
    g.depthBiasConst = Float(r[4]); g.depthBiasSlope = Float(r[5]); g.depthBiasConstShaderExtra = Float(r[6]);
    g.flags = r[7]; g.viewDependentPlaneMinY = Float(r[8]); g.viewDependentPlaneProjectionY = Float(r[9]);
    g.viewDependentPlaneMaxY = Float(r[10]); g.viewDependentFarZ = Float(r[11]); g.clipPlaneY = Float(r[12]);
    g.softSizeInWorld = {{Float(r[13]), Float(r[14])}}; g.bitmap = r[15]; g.fileGpuP = r[16]; g.baseVolume = r[17];
    g.pssm.textureSize = r[18]; g.pssm.shadowCount = r[19]; g.activeCascadeCount = r[20];
    g.pssm.overlap = Float(r[21]);
    for (unsigned i = 0; i < 5; ++i) g.pssm.distances[i] = Float(r[22+i]);
    g.pssm.distanceScale = Float(r[27]);
    return g;
}

std::array<std::uint32_t, 28> WriteGroup(const NativeShadowGroupSettings &g) {
    return {{g.width, g.height, Bits(g.shadeSlope), Bits(g.soft2dSlope), Bits(g.depthBiasConst),
        Bits(g.depthBiasSlope), Bits(g.depthBiasConstShaderExtra), g.flags, Bits(g.viewDependentPlaneMinY),
        Bits(g.viewDependentPlaneProjectionY), Bits(g.viewDependentPlaneMaxY), Bits(g.viewDependentFarZ),
        Bits(g.clipPlaneY), Bits(g.softSizeInWorld[0]), Bits(g.softSizeInWorld[1]), g.bitmap, g.fileGpuP,
        g.baseVolume, g.pssm.textureSize, g.pssm.shadowCount, g.activeCascadeCount, Bits(g.pssm.overlap),
        Bits(g.pssm.distances[0]), Bits(g.pssm.distances[1]), Bits(g.pssm.distances[2]),
        Bits(g.pssm.distances[3]), Bits(g.pssm.distances[4]), Bits(g.pssm.distanceScale)}};
}

struct Backend {
    const std::array<std::uint32_t, 128> &row;
    NativeShadowVolumeLifetime volume;
    std::array<NativeShadowGroupSettings, 16> groups{};
    std::array<unsigned, 4> references{{100, 100, 100, 100}};
    std::vector<unsigned> events;
    unsigned count = 0, grows = 0, constructions = 0, formatQueries = 0;
    explicit Backend(const std::array<std::uint32_t, 128> &input) : row(input), count(input[1]) {}
    unsigned GroupCount() const { return count; }
    void SetGroupCount(unsigned value) {
        Check(value <= groups.size() && value > count, "Invalid group growth");
        ++grows; events.push_back(0x10000u | value);
        while (count < value) { groups[count++] = {}; ++constructions; }
    }
    NativeShadowGroupSettings &ShadowGroup(unsigned index) { return groups.at(index); }
    unsigned GroupId(unsigned index) const { return index+1u; }
    int RefreshShadows(bool flag) {
        Check(!flag, "Wrong refresh argument"); events.push_back(0x60000u);
        return static_cast<std::int32_t>(row[22]);
    }
    bool HasFloatingShadowFormat() { ++formatQueries; events.push_back(0x20000u); return row[14] != 0; }
    unsigned LightFlags(unsigned light) const { Check(light == 1u, "Wrong light"); return row[19]; }
    bool LightHasPosition(unsigned light) {
        Check(light == 1u, "Wrong light position query"); events.push_back(0x30000u); return row[20] != 0;
    }
    bool BitmapHasKeeper(unsigned bitmap) const { return (row[35] & (1u << (bitmap-1u))) != 0; }
    bool ValidateBitmap(unsigned bitmap) { events.push_back(0x40000u | bitmap); return row[21] != 0; }
    unsigned BitmapUsage(unsigned bitmap) const { return row[35+bitmap]; }
    void AddRefBitmap(unsigned bitmap) { ++references.at(bitmap-1u); }
    void ReleaseBitmap(unsigned bitmap) {
        const auto external = groups.at(volume.group-1u).bitmap;
        const auto ref = external ? references.at(external-1u) : 0u;
        events.push_back(0x50000000u | (bitmap << 16u) | ref);
        Check(references.at(bitmap-1u) != 0, "Reference underflow"); --references[bitmap-1u];
    }
    int AllocateShadow(NativeShadowVolumeLifetime &shadow) {
        Check(&shadow == &volume, "Wrong allocation volume");
        events.push_back(0x70000u | (volume.flags & 0xffffu)); return static_cast<std::int32_t>(row[22]);
    }
};

std::array<std::uint32_t, 512> RunCase(const std::array<std::uint32_t, 128> &row) {
    Backend backend(row);
    for (unsigned i = 0; i < row[1] && i < 3; ++i) backend.groups[i] = ReadGroup(row.data()+41+i*28);
    auto &v = backend.volume;
    v.flags = row[23]; v.groupIndex = row[24]; v.group = row[25]; v.light = row[26]; v.corpus = row[27];
    v.cascadeIndex = static_cast<std::int32_t>(row[28]); v.casterCategory = static_cast<std::int32_t>(row[29]);
    for (unsigned i = 0; i < 3; ++i) v.bitmaps[i] = row[30+i];
    v.shadeSlope = Float(row[33]); v.fileGpuP = row[34];
    NativeShadowDeviceSettings device;
    device.renderShadows = static_cast<std::int32_t>(row[2]);
    device.maximumRenderShadows = static_cast<std::int32_t>(row[3]);
    device.textureRender = static_cast<std::int32_t>(row[9]); device.depthFormatCount = row[10];
    device.disableShadowBuffer = row[11] != 0; device.shadowCastBack = row[12] != 0;
    device.supportedDevice = row[13]; device.maximumTextureWidth = row[15]; device.maximumTextureHeight = row[16];
    std::int32_t projectors = 123;
    std::array<std::uint32_t, 512> result{};
    if (row[0] == 0) { backend.groups[0] = {}; ++backend.constructions; }
    if (row[0] == 1 || row[0] == 4)
        result[2] = static_cast<std::uint32_t>(InitializeNativeShadowGroups(backend, projectors,
                device, row[4], static_cast<std::uint16_t>(row[5]), row[row[6] ? 8u : 7u] != 0));
    if (row[0] >= 2) {
        InitializeNativeShadowVolume(v, backend, device, row[17], row[18]);
        if (row[0] >= 3) result[2] = CreateNativeShadowTextures(v, backend);
    }
    result[0] = backend.count; result[1] = static_cast<std::uint32_t>(projectors);
    result[3] = CanRenderNativeShadowInDepth(device); result[4] = backend.grows;
    result[5] = backend.constructions; result[6] = backend.formatQueries;
    result[7] = static_cast<unsigned>(backend.events.size());
    Check(backend.events.size() <= 16u, "Too many events");
    std::copy(backend.events.begin(), backend.events.end(), result.begin()+8);
    const std::array<unsigned, 12> state{{v.groupIndex, v.group, v.light, v.corpus, v.flags,
        static_cast<unsigned>(v.cascadeIndex), static_cast<unsigned>(v.casterCategory),
        v.bitmaps[0], v.bitmaps[1], v.bitmaps[2], Bits(v.shadeSlope), v.fileGpuP}};
    std::copy(state.begin(), state.end(), result.begin()+24);
    std::copy(backend.references.begin(), backend.references.end(), result.begin()+40);
    for (unsigned i = 0; i < 16; ++i) {
        const auto group = WriteGroup(backend.groups[i]);
        std::copy(group.begin(), group.end(), result.begin()+48+i*28);
    }
    return result;
}
} // namespace

#ifndef NATIVE_SHADOW_GROUP_BULK
int main() {
    try {
        unsigned index = 0;
        for (const auto &test : NativeShadowGroupFixtures::Cases) {
            const auto actual = RunCase(test.input);
            for (unsigned i = 0; i < actual.size(); ++i) if (actual[i] != test.output[i]) {
                std::cerr << "Native group fixture " << index << ", word " << i << ": "
                          << actual[i] << " != " << test.output[i] << '\n'; return 1;
            }
            ++index;
        }
        std::cout << index << " native shadow group state/call-order fixtures passed\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
