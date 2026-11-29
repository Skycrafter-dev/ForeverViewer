#include "app/viewer/native_shadow_volume_lifetime.h"
#include "fixtures/native_shadow_volume_lifetime_fixtures.h"

#include <iostream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }

struct Backend {
    std::vector<NativeShadowVolumeLifetime> volumes{NativeShadowVolumeLifetime{}};
    std::vector<NativeShadowVolumeGroup> groups;
    std::array<unsigned, 24> references{};
    std::vector<unsigned> freeBitmaps;
    unsigned attempts = 0, constructed = 0;
    bool failAllocation = false;
    NativeShadowVolumeLifetime &Volume(unsigned id) { return volumes.at(id); }
    unsigned GroupFlags(unsigned id) { return groups.at(id-1u).flags; }
    unsigned CreateVolume() {
        ++attempts;
        if (failAllocation) return 0;
        ++constructed; volumes.emplace_back();
        return static_cast<unsigned>(volumes.size()-1u);
    }
    void ReleaseBitmap(unsigned bitmap) {
        Check(references.at(bitmap-1u) != 0, "Bitmap reference underflow");
        --references[bitmap-1u];
    }
    void FreeBitmap(unsigned &bitmap) {
        ++references.at(bitmap-1u);
        freeBitmaps.push_back(bitmap);
        ReleaseBitmap(bitmap); bitmap = 0;
    }
};

std::array<std::uint32_t, 192> RunCase(const std::array<std::uint32_t, 128> &row) {
    Backend backend;
    backend.failAllocation = row[2];
    backend.groups.resize(row[6]);
    for (unsigned i = 0; i < row[1]; ++i) {
        const auto *r = row.data()+54+i*9;
        NativeShadowVolumeLifetime volume;
        volume.groupIndex = r[0]; volume.group = r[1]; volume.light = r[2]; volume.corpus = r[3];
        volume.flags = r[4]; volume.cascadeIndex = static_cast<std::int32_t>(r[5]);
        volume.casterCategory = static_cast<std::int32_t>(r[6]);
        for (unsigned j = 0; j < 3; ++j) if (r[7] & (1u << j)) {
            volume.bitmaps[j] = i*3+j+1; backend.references[i*3+j] = 1;
        }
        backend.volumes.push_back(volume);
    }
    NativeShadowVolumeLists lists;
    std::array<std::vector<unsigned>, 2> absent;
    std::array<std::vector<unsigned> *, 5> buffers{&lists.unused, &lists.cached, &lists.active, &absent[0], &absent[1]};
    for (unsigned i = 0; i < backend.groups.size(); ++i) {
        backend.groups[i].flags = row[7+i]; buffers[3+i] = &backend.groups[i].cascades;
    }
    for (unsigned i = 0; i < 5; ++i)
        buffers[i]->assign(row.begin()+14+i*8, row.begin()+14+i*8+row[9+i]);
    unsigned selected = 0;
    if (row[0] == 2 || row[0] == 4 || row[0] == 5) EndNativeShadowVolumeFrame(lists, backend.groups, backend);
    if (row[0] == 0 || row[0] == 5) selected = AllocateNativeDynamicShadowVolume(lists, backend);
    else if (row[0] == 1 || row[0] == 4) selected = AllocateNativeShadowVolume(lists, backend, row[3], row[4], row[5]);
    else if (row[0] == 3 && row[1]) FreeNativeShadowVolumeBitmaps(backend.Volume(row[3] % row[1]+1u), backend);
    std::array<std::uint32_t, 192> result{selected, static_cast<unsigned>(backend.volumes.size()-1u),
        backend.constructed, backend.attempts};
    for (unsigned i = 0; i < 5; ++i) {
        result[4+i] = static_cast<unsigned>(buffers[i]->size());
        for (unsigned j = 0; j < buffers[i]->size(); ++j) result[11+i*8+j] = (*buffers[i])[j];
    }
    result[9] = static_cast<unsigned>(backend.freeBitmaps.size());
    for (unsigned i = 1; i < backend.volumes.size(); ++i) {
        const auto &v = backend.Volume(i);
        auto *r = result.data()+51+(i-1)*10;
        r[0] = v.groupIndex; r[1] = v.group; r[2] = v.light; r[3] = v.corpus; r[4] = v.flags;
        r[5] = static_cast<unsigned>(v.cascadeIndex); r[6] = static_cast<unsigned>(v.casterCategory);
        for (unsigned j = 0; j < 3; ++j) r[7+j] = v.bitmaps[j];
    }
    for (unsigned i = 0; i < backend.freeBitmaps.size(); ++i) result[141+i] = backend.freeBitmaps[i];
    for (unsigned i = 0; i < 24; ++i) result[165+i] = backend.references[i];
    return result;
}
} // namespace

int main() {
    try {
        for (const auto &fixture : NativeShadowVolumeLifetimeFixtures::Cases)
            Check(RunCase(fixture.input) == fixture.output, "Native shadow volume lifetime differs");
        std::cout << NativeShadowVolumeLifetimeFixtures::Cases.size() << " native shadow volume lifetime fixtures passed.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
