#pragma once

// Whether an instance draws in the pass being drawn: visible, with a color
// pass (and not left out of the main pass by its shader category), at its
// level of detail (the car's active visual, or the mip levels the pass
// gates on); and the blend alpha of a tree whose level changes.

#include "app/viewer/frame/instance_table.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/pass_state.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/native_main_shader_visibility.h"
#include "app/viewer/native_world_mip_collection.h"
#include "app/viewer/renderer_shared.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace foreverviewer {

class InstanceVisibility {
public:
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Scene = forevervalidator::experimental::PhysicsSandboxRenderScene;

    // raceColorDrawable(material): whether a material has a color pass (read
    // only for objects outside the scene's table). worldMipRuntime may be
    // null.
    InstanceVisibility(const Scene &scene, const InstanceTable &table, const MipSelection &mips,
                       const PassState &pass, std::size_t meshCount,
                       FunctionRef<bool(std::uint32_t material)> raceColorDrawable,
                       std::uint32_t activeVehicleLod, const NativeWorldMipRuntime *worldMipRuntime)
        : scene_(scene), table_(table), mips_(mips), pass_(pass), meshCount_(meshCount),
          raceColorDrawable_(raceColorDrawable), activeVehicleLod_(activeVehicleLod),
          worldMipRuntime_(worldMipRuntime) {}

    // The instance's packed entry; nullptr for an object outside the scene.
    const InstanceHot *Entry(const Instance &instance) const { return table_.Find(scene_, instance); }
    // Whether the entry's mip bindings name the levels the pass gates on.
    bool MipsActive(const InstanceHot &entry, bool mainPass) const {
        return table_.MipsActive(entry, mips_.LevelsFor(mainPass));
    }
    // Visible with its mip bindings active (the default level gate).
    bool VisibleMipsActive(const Instance &instance) const;
    // At its level of detail: the car's parts at `vehicleLod`, the others
    // with their mip bindings active (the main pass's levels in the scene's
    // color pass, or with mainPass).
    bool LodActive(const Instance &instance, std::uint32_t vehicleLod, bool mainPass = false) const;
    // Drawable in this pass but for the level of detail.
    bool DrawEligibleAnyLevel(const Instance &instance) const;
    // Drawable in this pass at the active level of detail.
    bool DrawEligible(const Instance &instance, bool mainPass = false) const {
        return DrawEligibleAnyLevel(instance) && LodActive(instance, activeVehicleLod_, mainPass);
    }
    // Whether a non-packed tree's mip alpha comes from the main pass's
    // refreshed depth of its selector (in the scene's color pass, for a
    // selector the world MIP runtime registers).
    bool TreeMipFromMain(std::uint32_t selector) const {
        return pass_.mainSceneColor && mips_.mainFrame && worldMipRuntime_ != nullptr &&
                selector < worldMipRuntime_->registered.size() && worldMipRuntime_->registered[selector];
    }
    // A tree's mip alpha: from the main pass's refreshed depth (main), else
    // from the packed alphas; none while not fresh.
    std::optional<float> TreeMipAlpha(std::uint32_t selector, bool main) const;

private:
    const Scene &scene_;
    const InstanceTable &table_;
    const MipSelection &mips_;
    const PassState &pass_;
    std::size_t meshCount_;
    FunctionRef<bool(std::uint32_t)> raceColorDrawable_;
    std::uint32_t activeVehicleLod_;
    const NativeWorldMipRuntime *worldMipRuntime_;
};

inline bool InstanceVisibility::VisibleMipsActive(const Instance &instance) const {
    if (const InstanceHot *entry = Entry(instance)) {
        return (entry->flags & InstanceHot::Visible) != 0u && MipsActive(*entry, false);
    }
    return instance.visible && mips_.BindingsActive(instance.mipBindings);
}

inline bool InstanceVisibility::LodActive(const Instance &instance, std::uint32_t vehicleLod, bool mainPass) const {
    const bool mainLevels = (pass_.useMainMipLevels && !RecordingOffScene()) || mainPass;
    if (const InstanceHot *entry = Entry(instance)) {
        return (entry->flags & InstanceHot::Vehicle) != 0u ? entry->lod == vehicleLod
                                                            : MipsActive(*entry, mainLevels);
    }
    return instance.dynamicVehicle ? instance.lodLevel == vehicleLod
                                   : mips_.BindingsActive(instance.mipBindings, mainLevels);
}

inline bool InstanceVisibility::DrawEligibleAnyLevel(const Instance &instance) const {
    if (const InstanceHot *entry = Entry(instance)) {
        return (entry->flags & InstanceHot::Drawable) != 0u &&
                !(pass_.mainSceneColor && (entry->flags & InstanceHot::MainRejected) != 0u);
    }
    return instance.visible && instance.meshIndex < meshCount_ &&
            instance.materialIndex < scene_.materials.size() &&
            !(pass_.mainSceneColor &&
              instance.renderLayer == forevervalidator::experimental::PhysicsSandboxRenderLayer::World &&
              NativeMainShaderCategoryRejected(instance.shaderVisibleId)) &&
            raceColorDrawable_(instance.materialIndex);
}

inline std::optional<float> InstanceVisibility::TreeMipAlpha(std::uint32_t selector, bool main) const {
    if (main) {
        const auto &depth = mips_.mainFrame->refreshedDepths[selector];
        if (!depth) return std::nullopt;
        return PlugTreeVisualMipAlpha(*depth, scene_.mipSelectors[selector].levelFarDistances.front());
    }
    if (selector < mips_.hasFreshPackedAlpha.size() && mips_.hasFreshPackedAlpha[selector]) {
        return mips_.freshPackedAlphas[selector];
    }
    return std::nullopt;
}

}  // namespace foreverviewer
