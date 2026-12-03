#pragma once

// Per scene: what the frame's per-instance draw and shadow tests read about
// each scene instance, packed small (a scene instance spans several cache
// lines), with every instance's mip bindings in one array. Built at the
// first frame of a scene.

#include "app/viewer/native_water_capture_cull.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace foreverviewer {

struct InstanceHot {
    enum : std::uint8_t {
        Visible = 1u, Drawable = 2u, MainRejected = 4u, Vehicle = 8u, Cloud = 16u, StaticVision = 32u,
        HighMipLeaf = 64u,
    };
    std::uint32_t mipFirst = 0u;
    std::uint32_t mipCount = 0u;
    std::uint32_t lod = 0u;
    std::uint8_t flags = 0u;
};

class InstanceTable {
public:
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Scene = forevervalidator::experimental::PhysicsSandboxRenderScene;

    // Builds the table for `scene` unless it has one of its instance count.
    // raceColorDrawable(material) says whether a material has a color pass;
    // meshCount is how many meshes the renderer holds.
    void Update(const Scene &scene, std::size_t meshCount,
                const std::function<bool(std::uint32_t material)> &raceColorDrawable);
    // Drops the table (a new scene or new materials).
    void Clear() { entries_.clear(); }

    // The entry of a scene instance; nullptr for another object.
    const InstanceHot *Find(const Scene &scene, const Instance &instance) const {
        const auto address = reinterpret_cast<std::uintptr_t>(&instance);
        const auto begin = reinterpret_cast<std::uintptr_t>(scene.instances.data());
        if (address < begin || entries_.size() != scene.instances.size()) return nullptr;
        const std::size_t index = (address - begin) / sizeof(Instance);
        return index < entries_.size() ? &entries_[index] : nullptr;
    }
    // An entry's mip bindings.
    const NativeWaterCaptureMipBinding *Mips(const InstanceHot &entry) const {
        return mips_.data() + entry.mipFirst;
    }
    // Whether every mip binding of the entry names its selector's level.
    bool MipsActive(const InstanceHot &entry, const std::vector<std::uint32_t> &levels) const {
        const NativeWaterCaptureMipBinding *mip = Mips(entry);
        for (std::uint32_t binding = 0u; binding < entry.mipCount; ++binding, ++mip) {
            if (mip->selector >= levels.size() || levels[mip->selector] != mip->level) return false;
        }
        return true;
    }
    // Every entry's mip bindings, in instance order.
    const std::vector<NativeWaterCaptureMipBinding> &AllMips() const { return mips_; }
    // Counts the table's rebuilds.
    std::uint64_t Version() const { return version_; }

private:
    std::vector<InstanceHot> entries_;
    std::vector<NativeWaterCaptureMipBinding> mips_;
    std::uint64_t version_ = 0u;
};

}  // namespace foreverviewer
