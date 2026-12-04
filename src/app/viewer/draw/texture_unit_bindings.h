#pragma once

// GL's texture units as the race program's samplers read them (see
// Renderer::worldSamplerUnits_): what a draw binds to each unit for 2D and
// cube samplers, with the sampling it gives that texture, and the unit's
// sampler object (whose state replaces the texture's).

#include "app/viewer/world_texture_units.h"
#include "app/vk/gpu.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace foreverviewer {

class TextureUnitBindings {
public:
    // This thread's units, every unit empty. Only the units the previous
    // draw touched are emptied: clearing all of them (5 KB) on each draw
    // cost more than the draw's own work.
    static TextureUnitBindings &Begin() {
        thread_local TextureUnitBindings units;
        for (std::uint32_t unit = 0u, mask = units.touched_; mask != 0u; ++unit, mask >>= 1u) {
            if ((mask & 1u) == 0u) continue;
            units.units_[unit] = {};
            units.samplers_[unit].reset();
        }
        units.touched_ = 0u;
        units.active_ = 0u;
        return units;
    }

    // The unit the next Bind and Sampling are for.
    void Activate(std::uint32_t unit) { active_ = unit; }

    // Binds texture to the active unit's 2D (or cube) target. Sampling
    // given to a texture stays with it (GL texture state).
    void Bind(bool cube, vk::TextureId texture) {
        touched_ |= 1u << active_;
        Binding &binding = units_[active_][cube];
        if (binding.bound && binding.texture == texture) return;
        binding = {texture, std::nullopt, true};
    }

    // The active unit's 2D texture's sampling for this draw (from the
    // texture's own until changed).
    vk::SamplerDesc &Sampling(vk::Gpu &gpu) {
        touched_ |= 1u << active_;
        Binding &binding = units_[active_][0];
        if (!binding.sampling) binding.sampling = binding.texture != 0u ? gpu.Sampling(binding.texture) : vk::SamplerDesc{};
        return *binding.sampling;
    }

    // The unit's sampler object (null: none).
    void BindSampler(std::uint32_t unit, const std::optional<vk::SamplerDesc> &sampler) {
        touched_ |= 1u << unit;
        samplers_[unit] = sampler;
    }
    const std::optional<vk::SamplerDesc> &Sampler(std::uint32_t unit) const { return samplers_[unit]; }

    // Sets each sampler of `samplerUnits` (entries with unit, cube and
    // slot) to its unit's bound texture and sampling.
    template <typename SamplerUnits>
    void Apply(vk::DrawState &ds, const SamplerUnits &samplerUnits) const {
        for (const auto &entry : samplerUnits) {
            const Binding &binding = units_[entry.unit][entry.cube];
            if (!binding.bound) continue;
            if (const auto &sampler = samplers_[entry.unit]) {
                ds.SetTexture(entry.slot, binding.texture, *sampler);
            } else if (binding.sampling) {
                ds.SetTexture(entry.slot, binding.texture, *binding.sampling);
            } else {
                ds.SetTexture(entry.slot, binding.texture);
            }
        }
    }

private:
    struct Binding {
        vk::TextureId texture = 0u;
        std::optional<vk::SamplerDesc> sampling;
        bool bound = false;
    };
    // The material units (those below the shadow maps').
    static constexpr std::size_t UnitCount = WorldTextureUnits::ShadowFirst;
    static_assert(UnitCount <= 32u);
    std::array<std::array<Binding, 2>, UnitCount> units_{};
    std::array<std::optional<vk::SamplerDesc>, UnitCount> samplers_{};
    std::uint32_t touched_ = 0u;
    std::uint32_t active_ = 0u;
};

}  // namespace foreverviewer
