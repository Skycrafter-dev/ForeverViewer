#include "app/viewer/native_shadow_group.h"
#include "app/viewer/native_world_shadow_schedule.h"
#ifndef NATIVE_WORLD_SHADOW_SCHEDULE_BULK
#include "fixtures/native_world_shadow_schedule_fixtures.h"
#endif

#include <cstring>
#include <iostream>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
float Float(std::uint32_t value) { float result; std::memcpy(&result, &value, 4); return result; }
std::uint32_t Bits(float value) { std::uint32_t result; std::memcpy(&result, &value, 4); return result; }

void VerifyCleanupOrder() {
    struct CleanupBackend {
        std::array<NativeShadowGroupSettings, 3> groups;
        unsigned retired = 0, cleared = 0;
        unsigned VisibleZoneCount() const { return 2; }
        void EndZoneShadowVolumes(unsigned index) {
            Check(index == retired++, "Visible zones were not retired in order");
            for (const auto &group : groups) Check(group.baseVolume != 0, "Base references cleared before zone retirement");
            Check(cleared == 0, "Cascades cleared before zone retirement");
        }
        unsigned GroupCount() const {
            Check(retired == 2, "Group count sampled before visible-zone retirement"); return 3;
        }
        NativeShadowGroupSettings &ShadowGroup(unsigned index) { return groups.at(index); }
        void ClearGroupCascades(unsigned index) {
            Check(index == cleared++ && groups[index].baseVolume == 0, "Group cleanup order differs");
        }
    } backend;
    for (auto &group : backend.groups) group.baseVolume = 7;
    CleanNativeShadowAndProjectors(backend);
    Check(backend.retired == 2 && backend.cleared == 3, "Incomplete visible-zone/group cleanup");
}

struct Backend {
    const std::array<std::uint32_t, 256> &row;
    NativeShadowDeviceSettings device;
    std::array<NativeShadowGroupSettings, 16> groups{};
    std::array<NativeShadowVolumeLifetime, 12> volumes{};
    std::array<unsigned, 40> references{};
    std::array<unsigned, 3> attempts{};
    NativeShadowVolumeLists lists;
    std::vector<unsigned> freeBitmaps;
    std::vector<std::array<unsigned, 8>> events;
    unsigned groupCount = 0, volumeCount = 0, constructed = 0, objectAttempts = 0, emptyTarget = 0;
    explicit Backend(const std::array<std::uint32_t, 256> &input) : row(input), groupCount(input[1]),
            volumeCount(input[4]), emptyTarget(input[18]) {
        references.fill(100);
        device.renderShadows = static_cast<std::int32_t>(row[7]);
        device.textureRender = static_cast<std::int32_t>(row[8]); device.disableShadowBuffer = row[9] != 0;
        device.depthFormatCount = row[10]; device.supportedDevice = row[11];
        device.maximumTextureWidth = row[13]; device.maximumTextureHeight = row[14];
    }
    void Observe(unsigned kind, unsigned a = 0, unsigned b = 0, unsigned c = 0,
            const NativeShadowVolumeLifetime *volume = nullptr) {
        Check(events.size() < 128, "Event overflow");
        events.push_back({kind, a, b, c, volume ? volume->flags : 0u, groups[1].flags, groups[2].flags,
                static_cast<unsigned>(lists.active.size())});
    }
    unsigned GroupCount() const { return groupCount; }
    NativeShadowGroupSettings &ShadowGroup(unsigned index) { return groups.at(index); }
    unsigned GroupId(unsigned index) const { return index+1u; }
    unsigned GroupFlags(unsigned id) const { return groups.at(id-1u).flags; }
    void SetGroupCount(unsigned count) {
        Check(count > groupCount && count <= groups.size(), "Invalid group growth"); Observe(3, count);
        while (groupCount < count) groups[groupCount++] = {};
    }
    NativeShadowVolumeLifetime &Volume(unsigned id) { return volumes.at(id-1u); }
    unsigned VolumeId(const NativeShadowVolumeLifetime &v) const {
        const auto offset = &v - volumes.data();
        Check(offset >= 0 && static_cast<unsigned>(offset) < volumeCount, "Unknown volume");
        return static_cast<unsigned>(offset)+1u;
    }
    unsigned CreateVolume() {
        Check(volumeCount < volumes.size(), "Volume overflow"); ++objectAttempts;
        const auto id = ++volumeCount; Observe(1, id, 0x1e0); ++constructed; Observe(2, id);
        Volume(id) = {}; return id;
    }
    unsigned LightGeneratorFlags(unsigned light) const { return row[112+(light-1)*8]; }
    unsigned LightFlags(unsigned light) const { return row[113+(light-1)*8]; }
    bool LightHasPosition(unsigned light) { Observe(5, light); return row[114+(light-1)*8] != 0; }
    bool LightIsPoint(unsigned light) {
        if (LightHasPosition(light)) return true;
        Observe(6, light); return false;
    }
    bool HasFloatingShadowFormat() { Observe(4, row[12]); return row[12] != 0; }
    bool BitmapHasKeeper(unsigned bitmap) const { Check(bitmap == 40, "Unknown external bitmap"); return row[232] != 0; }
    bool ValidateBitmap(unsigned bitmap) { Observe(7, bitmap, row[16]); return row[16] != 0; }
    unsigned BitmapUsage(unsigned bitmap) const { Check(bitmap == 40, "Unknown bitmap usage"); return row[233]; }
    void AddRefBitmap(unsigned bitmap) { ++references.at(bitmap-1u); }
    void ReleaseBitmap(unsigned bitmap) {
        Observe(9, bitmap, references.at(bitmap-1u), references[39]);
        Check(references[bitmap-1u] != 0, "Bitmap reference underflow"); --references[bitmap-1u];
    }
    void FreeBitmap(unsigned &bitmap) {
        AddRefBitmap(bitmap); freeBitmaps.push_back(bitmap); ReleaseBitmap(bitmap); bitmap = 0;
    }
    void InitializeVolume(unsigned id, unsigned group, unsigned light) {
        InitializeNativeShadowVolume(Volume(id), *this, device, group, light);
    }
    int AllocateShadow(NativeShadowVolumeLifetime &volume) {
        const auto id = VolumeId(volume), light = volume.light;
        Check(light >= 1 && light <= 3, "Missing light for allocation");
        const auto attempt = attempts[light-1u]++;
        const auto outcome = (row[115+(light-1)*8] >> ((attempt%8)*4)) & 15u;
        for (unsigned i = 0; i < 2; ++i) if ((outcome & (2u << i)) && !volume.bitmaps[i]) {
            const auto bitmap = (id-1u)*3+i+1u; AddRefBitmap(bitmap); volume.bitmaps[i] = bitmap;
        }
        if (outcome & 8u) groups.at(volume.group-1u).flags |= 0x20000u;
        Observe(8, id, attempt, outcome, &volume); return outcome & 1u;
    }
    bool CreateTextures(NativeShadowVolumeLifetime &volume) { return CreateNativeShadowTextures(volume, *this); }
    bool ComputeFrustumLocation(unsigned id) {
        auto &v = Volume(id); const auto *input = row.data()+112+(v.light-1u)*8;
        v.flags ^= input[6]; Observe(10, id, input[4], input[6], &v); return input[4] != 0;
    }
    bool SetShadowTarget(unsigned id, unsigned &flags) {
        auto &v = Volume(id); const auto *input = row.data()+112+(v.light-1u)*8;
        flags = input[7]; Observe(11, id, input[5], flags, &v); return input[5] != 0;
    }
    void PrepareWorldReceiverBounds() { if (row[6]) Observe(20); }
    void ComputeWorldProjection(unsigned id, bool point, unsigned light) { Observe(12, id, point, light, &Volume(id)); }
    void RenderCaster(unsigned id, unsigned category, unsigned flags) { Observe(13, id, category, flags, &Volume(id)); }
    bool ValidateEmptyShadowTarget(unsigned bitmap) { Observe(14, bitmap, row[15]); return row[15] != 0; }
    void SetEmptyShadowTarget(unsigned bitmap) { Check(bitmap == 40, "Unknown empty target"); emptyTarget = row[232]; Observe(15, emptyTarget); }
    void ClearEmptyShadowTarget() { Observe(16, 1, 0xffffffffu, Bits(1.0f)); }
    unsigned VisibleZoneCount() const { return 1; }
    void EndZoneShadowVolumes(unsigned index) {
        Check(index == 0, "Wrong visible zone");
        std::vector<NativeShadowVolumeGroup> retiredGroups(groupCount);
        EndNativeShadowVolumeFrame(lists, retiredGroups, *this);
    }
    void ClearGroupCascades(unsigned index) { Check(index < groupCount, "Wrong group cleanup"); }
    void CleanShadowAndProjectors() { CleanNativeShadowAndProjectors(*this); }
    void PrepareShadowAndProjectors() { Observe(18, groups[1].baseVolume, groups[2].baseVolume, static_cast<unsigned>(lists.unused.size())); }
    unsigned UpdateLightDependentTextures() { Observe(19, row[17]); return row[17]; }
};

std::array<std::uint32_t, 1536> RunCase(const std::array<std::uint32_t, 256> &row) {
    Backend backend(row);
    for (unsigned i = 0; i < row[1]; ++i) {
        const auto *r = row.data()+46+i*8; auto &g = backend.groups[i];
        g.flags = r[0]; g.width = r[1]; g.height = r[2]; g.shadeSlope = Float(r[3]);
        g.bitmap = r[4]; g.fileGpuP = r[5]; g.baseVolume = r[6]; g.pssm.textureSize = r[7];
    }
    for (unsigned i = 0; i < row[4]; ++i) {
        const auto *r = row.data()+136+i*16; auto &v = backend.volumes[i];
        v.groupIndex = r[0]; v.group = r[1]; v.light = r[2]; v.corpus = r[3]; v.flags = r[4];
        v.cascadeIndex = static_cast<std::int32_t>(r[5]); v.casterCategory = static_cast<std::int32_t>(r[6]);
        for (unsigned j = 0; j < 3; ++j) if (r[7] & (1u << j)) v.bitmaps[j] = i*3+j+1u;
        if (r[7] & 8u) v.bitmaps[0] = 40;
        v.shadeSlope = Float(r[8]); v.fileGpuP = r[9];
        for (unsigned j = 0; j < 6; ++j) v.casterBounds[j] = Float(r[10+j]);
    }
    std::array<std::vector<unsigned> *, 3> lists{&backend.lists.unused, &backend.lists.cached, &backend.lists.active};
    for (unsigned i = 0; i < 3; ++i) lists[i]->assign(row.begin()+22+i*8, row.begin()+22+i*8+row[19+i]);
    std::array<NativeWorldShadowCasterCategory, 2> allCategories;
    for (unsigned i = 0; i < 2; ++i) {
        const auto *r = row.data()+94+i*9; auto &c = allCategories[i];
        c.groupIndex = r[0]; c.maximumUpdates = r[1]; c.activeVolumeIndex = r[2];
        for (unsigned j = 0; j < 6; ++j) c.bounds[j] = Float(r[3+j]);
    }
    std::vector<NativeWorldShadowCasterCategory> categories(allCategories.begin(), allCategories.begin()+row[2]);
    std::vector<unsigned> lights;
    for (unsigned i = 0; i < row[3]; ++i) lights.push_back(i+1);
    auto volumeFlag10Count = row[5]; std::array<std::uint32_t, 1536> result{};
    if (row[0]) result[13] = ForceNativeShadowVolumeUpdate(backend);
    result[0] = row[0] == 1 ? result[13] : CreateNativeWorldShadowVolumes(categories, lights, backend.lists, volumeFlag10Count, backend);
    std::copy(categories.begin(), categories.end(), allCategories.begin());
    result[1] = backend.groupCount; result[2] = backend.volumeCount; result[3] = backend.constructed;
    result[4] = backend.objectAttempts; result[5] = volumeFlag10Count;
    for (unsigned i = 0; i < 3; ++i) {
        Check(lists[i]->size() <= 16, "List overflow"); result[6+i] = static_cast<unsigned>(lists[i]->size());
        std::copy(lists[i]->begin(), lists[i]->end(), result.begin()+16+i*16);
    }
    Check(backend.freeBitmaps.size() <= 32, "Bitmap list overflow");
    result[9] = static_cast<unsigned>(backend.freeBitmaps.size()); result[10] = static_cast<unsigned>(backend.events.size());
    result[11] = backend.emptyTarget;
    // The input light vector represents native category-1 parsing, not its
    // mutable arena cursor. Retain that cursor only as trace context.
    result[12] = row[0] != 1 && !categories.empty() ? 1u : 0u;
    result[14] = row[6];
    std::copy(backend.freeBitmaps.begin(), backend.freeBitmaps.end(), result.begin()+64);
    for (unsigned i = 0; i < 16; ++i) {
        const auto &g = backend.groups[i];
        const std::array<unsigned, 8> state{g.flags, g.width, g.height, Bits(g.shadeSlope), g.bitmap, g.fileGpuP, g.baseVolume, g.pssm.textureSize};
        std::copy(state.begin(), state.end(), result.begin()+96+i*8);
    }
    for (unsigned i = 0; i < backend.volumeCount; ++i) {
        const auto &v = backend.volumes[i];
        const std::array<unsigned, 12> state{v.groupIndex, v.group, v.light, v.corpus, v.flags,
            static_cast<unsigned>(v.cascadeIndex), static_cast<unsigned>(v.casterCategory), v.bitmaps[0], v.bitmaps[1], v.bitmaps[2], Bits(v.shadeSlope), v.fileGpuP};
        std::copy(state.begin(), state.end(), result.begin()+224+i*18);
        for (unsigned j = 0; j < 6; ++j) result[236+i*18+j] = Bits(v.casterBounds[j]);
    }
    for (unsigned i = 0; i < 2; ++i) {
        const auto &c = allCategories[i]; auto *r = result.data()+440+i*9;
        r[0] = c.groupIndex; r[1] = c.maximumUpdates; r[2] = c.activeVolumeIndex;
        for (unsigned j = 0; j < 6; ++j) r[3+j] = Bits(c.bounds[j]);
    }
    std::copy(backend.references.begin(), backend.references.end(), result.begin()+458);
    std::copy(backend.attempts.begin(), backend.attempts.end(), result.begin()+498);
    for (unsigned i = 0; i < backend.events.size(); ++i)
        std::copy(backend.events[i].begin(), backend.events[i].end(), result.begin()+512+i*8);
    return result;
}
} // namespace

#ifndef NATIVE_WORLD_SHADOW_SCHEDULE_BULK
int main() {
    try {
        VerifyCleanupOrder();
        unsigned index = 0;
        for (const auto &test : NativeWorldShadowScheduleFixtures::Cases) {
            const auto actual = RunCase(test.input);
            for (unsigned i = 0; i < actual.size(); ++i) if (actual[i] != test.output[i]) {
                std::cerr << "World scheduling fixture " << index << ", word " << i << ": "
                          << actual[i] << " != " << test.output[i] << '\n'; return 1;
            }
            ++index;
        }
        std::array<unsigned, 256> input{};
        Backend backend(input); std::vector<NativeWorldShadowCasterCategory> categories(1); categories[0].groupIndex = 0;
        unsigned count = 0; bool rejected = false;
        try { CreateNativeWorldShadowVolumes(categories, {}, backend.lists, count, backend); }
        catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected && backend.events.empty(), "Unsupported corpus group was silently scheduled");
        std::cout << index << " native world scheduling state/call-order fixtures passed\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
