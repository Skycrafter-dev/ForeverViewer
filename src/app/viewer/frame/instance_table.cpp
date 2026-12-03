#include "app/viewer/frame/instance_table.h"

#include "app/viewer/native_main_shader_visibility.h"

namespace foreverviewer {

void InstanceTable::Update(const Scene &scene, std::size_t meshCount,
                           const std::function<bool(std::uint32_t material)> &raceColorDrawable) {
    if (entries_.size() == scene.instances.size()) return;
    entries_.assign(scene.instances.size(), InstanceHot{});
    mips_.clear();
    ++version_;
    for (std::size_t index = 0u; index < scene.instances.size(); ++index) {
        const auto &instance = scene.instances[index];
        InstanceHot &entry = entries_[index];
        entry.lod = instance.lodLevel;
        if (instance.visible) entry.flags |= InstanceHot::Visible;
        if (instance.visible && instance.meshIndex < meshCount &&
            instance.materialIndex < scene.materials.size() &&
            raceColorDrawable(instance.materialIndex)) entry.flags |= InstanceHot::Drawable;
        if (instance.renderLayer == forevervalidator::experimental::PhysicsSandboxRenderLayer::World &&
            NativeMainShaderCategoryRejected(instance.shaderVisibleId)) entry.flags |= InstanceHot::MainRejected;
        if (instance.dynamicVehicle) entry.flags |= InstanceHot::Vehicle;
        if (instance.dynamicCloud) entry.flags |= InstanceHot::Cloud;
        if (instance.staticVisionCorpus) entry.flags |= InstanceHot::StaticVision;
        if (instance.highMipLeaf) entry.flags |= InstanceHot::HighMipLeaf;
        entry.mipFirst = static_cast<std::uint32_t>(mips_.size());
        for (const auto &binding : instance.mipBindings) mips_.push_back({binding.selectorIndex, binding.level});
        entry.mipCount = static_cast<std::uint32_t>(instance.mipBindings.size());
    }
}

}  // namespace foreverviewer
