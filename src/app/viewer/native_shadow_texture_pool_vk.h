#pragma once

#include "native_target_stack.h"
#include "native_shadow_texture_pool.h"

#include <limits>

namespace foreverviewer {

// Floating, unblurred color bitmaps. The target stack owns GPU storage and
// borrowed depth surfaces and must outlive this pool. Samplers, volume cache
// invalidation and draw scheduling remain caller-owned. Release unused color
// maps only after popping every target that uses them; IDs never get recycled.
class NativeShadowTexturePool {
public:
    explicit NativeShadowTexturePool(NativeTargetStack &targets) : backend_{targets, {Resource{}}} {}
    NativeShadowTexturePool(const NativeShadowTexturePool &) = delete;
    NativeShadowTexturePool &operator=(const NativeShadowTexturePool &) = delete;

    bool Allocate(const NativeFloatingShadowTextureRequest &request,
            std::uint32_t &bitmap, std::uint32_t &groupFlags) {
        return AllocateNativeFloatingShadowTexture(pool_, backend_, request, bitmap, groupFlags);
    }
    void Free(std::uint32_t &bitmap) { FreeNativeFloatingShadowTexture(pool_, backend_, bitmap); }
    bool Bind(std::uint32_t bitmap, std::uint32_t &clearFlags) {
        return BindNativeFloatingShadowTarget(backend_.targets,
            bitmap ? backend_.resources.at(bitmap).surface : 0u, clearFlags);
    }
    vk::TextureId Texture(std::uint32_t bitmap) const {
        const auto surface = backend_.resources.at(bitmap).surface;
        return surface ? backend_.targets.Texture(surface) : 0u;
    }
    NativeFloatingShadowTextureFormat Format(std::uint32_t bitmap) const {
        const auto &resource = backend_.resources.at(bitmap);
        if (!resource.description.hasKeeper) throw std::logic_error("Shadow bitmap has no keeper");
        return resource.format;
    }
    void ReleaseUnused() {
        while (!pool_.unused.empty()) {
            backend_.Release(pool_.unused.back());
            pool_.unused.pop_back();
        }
    }

private:
    struct Resource {
        NativeFloatingShadowBitmap description;
        std::uint32_t references = 0, surface = 0;
        NativeFloatingShadowTextureFormat format = NativeFloatingShadowTextureFormat::R16Float;
    };
    struct Backend {
        NativeTargetStack &targets;
        std::vector<Resource> resources;

        const NativeFloatingShadowBitmap &Describe(std::uint32_t bitmap) const {
            return resources.at(bitmap).description;
        }
        void AddRef(std::uint32_t bitmap) { ++resources.at(bitmap).references; }
        void Release(std::uint32_t bitmap) {
            auto &resource = resources.at(bitmap);
            if (!resource.references) throw std::logic_error("Shadow bitmap is not owned");
            if (resource.references == 1u && resource.surface) targets.ReleaseColorSurface(resource.surface);
            if (!--resource.references) resource = {};
        }
        std::uint32_t Create(const NativeFloatingShadowTextureRequest &request) {
            Resource resource;
            resource.description.width = request.width;
            resource.description.height = request.height;
            resource.description.precision = request.precision;
            resource.description.cascadeIndex = 0;
            if (resources.size() >= std::numeric_limits<std::uint32_t>::max())
                throw std::length_error("Shadow bitmap identity space exhausted");
            resources.push_back(resource);
            return static_cast<std::uint32_t>(resources.size() - 1u);
        }
        bool Validate(std::uint32_t bitmap) {
            auto &resource = resources.at(bitmap);
            if (resource.description.hasKeeper) return true;
            const auto &description = resource.description;
            vk::Gpu &gpu = targets.Owner();
            const auto &limits = gpu.GetDevice().Properties().limits;
            if (!description.width || !description.height ||
                    description.width > limits.maxImageDimension2D ||
                    description.height > limits.maxImageDimension2D) return false;
            const auto storage = [](NativeFloatingShadowTextureFormat format) {
                using Format = NativeFloatingShadowTextureFormat;
                return format == Format::R16Float ? VK_FORMAT_R16_SFLOAT
                        : format == Format::R32Float ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R16G16_SFLOAT;
            };
            const auto format = FindNativeFloatingShadowTextureFormat(description.precision, [&](auto candidate) {
                return gpu.GetDevice().FormatSupports(storage(candidate),
                        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
            });
            if (!format) return false;
            vk::ImageDesc desc;
            desc.format = storage(*format);
            desc.width = description.width;
            desc.height = description.height;
            desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            // Single-channel formats read as GL's (r, 0, 0, 1).
            if (*format != NativeFloatingShadowTextureFormat::Rg16Float) {
                desc.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO,
                                VK_COMPONENT_SWIZZLE_ONE};
            } else {
                desc.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE};
            }
            const vk::TextureId texture = gpu.CreateTexture(desc, "floating shadow");
            try {
                resource.surface = targets.RegisterSurface(texture, static_cast<std::uint32_t>(*format),
                    *format == NativeFloatingShadowTextureFormat::R16Float ? 2u : 4u, false, true);
            } catch (...) {
                gpu.DestroyTexture(texture);
                throw;
            }
            resource.format = *format;
            resource.description.hasKeeper = true;
            return true;
        }
        void Stamp(std::uint32_t bitmap, bool cachedCascade, std::int32_t cascadeIndex) {
            auto &description = resources.at(bitmap).description;
            description.cachedCascade = cachedCascade;
            description.cascadeIndex = cascadeIndex;
        }
    } backend_;
    NativeFloatingShadowTexturePool pool_;
};

} // namespace foreverviewer
