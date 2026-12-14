#ifndef FOREVERVIEWER_RENDER_HPP
#define FOREVERVIEWER_RENDER_HPP

// C++ wrapper over the C render interface (render.h): move-only owners of
// the handles. Header only; it adds nothing to the ABI, so a host may mix it
// with direct fvr_* calls. Failed calls leave an empty object (false) or
// return false; fvr_last_error() says why. No exceptions are thrown.
//
// Destroying a Context destroys what was made from it; wrappers that outlive
// it then hold dead handles and destroy nothing.

#include <foreverviewer/render.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fvr {

namespace detail {

template <typename Handle, void (*Destroy)(Handle)>
class Owner {
public:
    Owner() = default;
    // Takes ownership of a handle made with the C functions. With a parent
    // (Context::Life), the handle is only destroyed while the parent lives.
    explicit Owner(Handle handle) : handle_(handle) {}
    Owner(Handle handle, std::weak_ptr<void> parent)
        : handle_(handle), parent_(std::move(parent)), hasParent_(true) {}
    ~Owner() { Reset(); }
    Owner(Owner &&other) noexcept
        : handle_(other.handle_), parent_(std::move(other.parent_)), hasParent_(other.hasParent_) {
        other.handle_ = nullptr;
        other.hasParent_ = false;
    }
    Owner &operator=(Owner &&other) noexcept {
        if (this != &other) {
            Reset();
            handle_ = other.handle_;
            parent_ = std::move(other.parent_);
            hasParent_ = other.hasParent_;
            other.handle_ = nullptr;
            other.hasParent_ = false;
        }
        return *this;
    }
    Owner(const Owner &) = delete;
    Owner &operator=(const Owner &) = delete;

    Handle Get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }
    // Gives up ownership without destroying.
    Handle Release() {
        Handle handle = handle_;
        handle_ = nullptr;
        return handle;
    }
    void Reset() {
        if (handle_ != nullptr && (!hasParent_ || !parent_.expired())) Destroy(handle_);
        handle_ = nullptr;
        parent_.reset();
        hasParent_ = false;
    }

private:
    Handle handle_ = nullptr;
    std::weak_ptr<void> parent_;
    bool hasParent_ = false;
};

}  // namespace detail

inline std::string LastError() { return fvr_last_error(); }

class Context {
public:
    Context() = default;
    // Takes ownership of a context made with fvr_context_create.
    explicit Context(fvr_context handle)
        : handle_(handle), life_(handle != nullptr ? std::make_shared<char>(0) : nullptr) {}
    ~Context() { Reset(); }
    Context(Context &&other) noexcept : handle_(other.handle_), life_(std::move(other.life_)) {
        other.handle_ = nullptr;
    }
    Context &operator=(Context &&other) noexcept {
        if (this != &other) {
            Reset();
            handle_ = other.handle_;
            life_ = std::move(other.life_);
            other.handle_ = nullptr;
        }
        return *this;
    }
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;

    fvr_context Get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }
    // Gives up ownership without destroying; wrappers made from it stop
    // destroying their handles (the context's owner destroys them with it).
    fvr_context Release() {
        life_.reset();
        fvr_context handle = handle_;
        handle_ = nullptr;
        return handle;
    }
    void Reset() {
        life_.reset();  // first: wrappers made from it no longer destroy
        if (handle_ != nullptr) fvr_context_destroy(handle_);
        handle_ = nullptr;
    }
    // Alive while this wrapper owns the context.
    std::weak_ptr<void> Life() const { return life_; }

    static Context Create(const fvr_context_desc &desc) {
        fvr_context handle = nullptr;
        fvr_context_create(&desc, &handle);
        return Context(handle);
    }
    // Just the installation's Packs directory, on the first suitable GPU.
    static Context Create(const char *packsDirectory, const char *cacheDirectory = nullptr) {
        fvr_context_desc desc = FVR_INIT(fvr_context_desc);
        desc.packs_directory = packsDirectory;
        desc.cache_directory = cacheDirectory;
        return Create(desc);
    }
    fvr_vulkan_handles Vulkan() const {
        fvr_vulkan_handles handles = FVR_INIT(fvr_vulkan_handles);
        fvr_context_get_vulkan(Get(), &handles);
        return handles;
    }
    bool WaitIdle() const { return fvr_context_wait_idle(Get()) == FVR_OK; }
    // The skin the player's TrackMania profile picks for a car
    // (FVR_VEHICLE_*), empty when none.
    std::string ProfileVehicleSkin(std::uint32_t vehicle) const {
        std::size_t length = 0u;
        if (fvr_context_profile_vehicle_skin(Get(), vehicle, nullptr, 0u, &length) != FVR_ERROR_TOO_SMALL &&
            length == 0u)
            return {};
        std::string skin(length + 1u, '\0');
        if (fvr_context_profile_vehicle_skin(Get(), vehicle, &skin[0], skin.size(), &length) != FVR_OK) return {};
        skin.resize(length);
        return skin;
    }
    // The skins installed for a car (FVR_VEHICLE_*), as game paths.
    std::vector<std::string> VehicleSkins(std::uint32_t vehicle) const {
        std::vector<std::string> skins;
        fvr_context_vehicle_skins(
                Get(), vehicle,
                [](void *user, const char *skin) { static_cast<std::vector<std::string> *>(user)->push_back(skin); },
                &skins, nullptr);
        return skins;
    }
    // A file in memory, in front of every other source, for later loads.
    bool AddFile(std::uint32_t area, const char *path, const void *bytes, std::size_t count,
                 std::uint64_t stamp = 0u) const {
        return fvr_context_add_file(Get(), area, path, bytes, count, stamp) == FVR_OK;
    }

private:
    fvr_context handle_ = nullptr;
    std::shared_ptr<void> life_;
};

class Target : public detail::Owner<fvr_target, fvr_target_destroy> {
public:
    using Owner::Owner;
    static Target Create(const Context &context, std::uint32_t width, std::uint32_t height,
                         std::uint32_t format = FVR_FORMAT_RGBA8) {
        fvr_target_desc desc = FVR_INIT(fvr_target_desc);
        desc.width = width;
        desc.height = height;
        desc.format = format;
        fvr_target handle = nullptr;
        fvr_target_create(context.Get(), &desc, &handle);
        return Target(handle, context.Life());
    }
    static Target WrapVulkan(const Context &context, const fvr_vulkan_image_desc &desc) {
        fvr_target handle = nullptr;
        fvr_target_wrap_vulkan(context.Get(), &desc, &handle);
        return Target(handle, context.Life());
    }
    // The context's window (fvr_context_desc.window).
    static Target ForWindow(const Context &context, std::uint32_t width, std::uint32_t height,
                               bool vsync = true) {
        fvr_window_target_desc desc = FVR_INIT(fvr_window_target_desc);
        desc.width = width;
        desc.height = height;
        desc.flags = vsync ? 0u : FVR_PRESENT_NO_VSYNC;
        fvr_target handle = nullptr;
        fvr_target_create_window(context.Get(), &desc, &handle);
        return Target(handle, context.Life());
    }
    // A ring of exported images for OpenGL hosts and other processes.
    static Target CreateShared(const Context &context, const fvr_shared_target_desc &desc) {
        fvr_target handle = nullptr;
        fvr_target_create_shared(context.Get(), &desc, &handle);
        return Target(handle, context.Life());
    }
    // One target per D3D texture; empty on failure.
    static std::vector<Target> ImportD3D(const Context &context, const fvr_d3d_import_desc &desc) {
        std::vector<fvr_target> handles(desc.texture_count, nullptr);
        std::vector<Target> targets;
        if (fvr_target_import_d3d(context.Get(), &desc, handles.data()) != FVR_OK) return targets;
        for (fvr_target handle : handles) targets.emplace_back(handle, context.Life());
        return targets;
    }
    bool Resize(std::uint32_t width, std::uint32_t height) const {
        return fvr_target_resize(Get(), width, height) == FVR_OK;
    }
    std::uint32_t SlotCount() const { return fvr_target_slot_count(Get()); }
    fvr_shared_slot_handles ExportSlot(std::uint32_t slot) const {
        fvr_shared_slot_handles handles = FVR_INIT(fvr_shared_slot_handles);
        handles.memory_fd = handles.ready_fd = handles.released_fd = -1;
        fvr_target_export_shared(Get(), slot, &handles);
        return handles;
    }
    // The slot the last frame drew into; false before one.
    bool LastSlot(std::uint32_t *slot) const { return fvr_target_last_slot(Get(), slot) == FVR_OK; }
    bool ReleaseSlot(std::uint32_t slot) const { return fvr_target_release_slot(Get(), slot) == FVR_OK; }
    std::uint64_t VulkanImage() const { return fvr_target_vulkan_image(Get()); }
    // Top-down rows of `format`, tightly packed.
    bool ReadPixels(std::vector<unsigned char> *pixels, std::uint32_t width, std::uint32_t height,
                    std::uint32_t format = FVR_FORMAT_RGBA8) const {
        pixels->resize(static_cast<std::size_t>(width) * height * (format == FVR_FORMAT_RGB8 ? 3u : 4u));
        return fvr_target_read_pixels(Get(), format, pixels->data(), pixels->size(), 0u) == FVR_OK;
    }
};

class Scene : public detail::Owner<fvr_scene, fvr_scene_destroy> {
public:
    using Owner::Owner;
    static Scene LoadMap(const Context &context, const fvr_map_desc &desc) {
        fvr_scene handle = nullptr;
        fvr_scene_load_map(context.Get(), &desc, &handle);
        return Scene(handle, context.Life());
    }
    static Scene LoadMap(const Context &context, const char *path) {
        fvr_map_desc desc = FVR_INIT(fvr_map_desc);
        desc.path = path;
        return LoadMap(context, desc);
    }
    static Scene LoadBlocks(const Context &context, const fvr_blocks_desc &desc) {
        fvr_scene handle = nullptr;
        fvr_scene_load_blocks(context.Get(), &desc, &handle);
        return Scene(handle, context.Life());
    }
    // The car's skin from the next frame on: a game path, a zip on disk, or
    // empty for the car's own material.
    bool SetVehicleSkin(const char *skin) const { return fvr_scene_set_vehicle_skin(Get(), skin) == FVR_OK; }
    bool SetVehicleSkinBytes(const void *zip, std::size_t count) const {
        return fvr_scene_set_vehicle_skin_bytes(Get(), zip, count) == FVR_OK;
    }
    fvr_scene_info Info() const {
        fvr_scene_info info = FVR_INIT(fvr_scene_info);
        fvr_scene_get_info(Get(), &info);
        return info;
    }
    bool Render(fvr_target target, const fvr_view &view, const fvr_submit *submit = nullptr) const {
        return fvr_render(Get(), target, &view, submit) == FVR_OK;
    }
    bool Render(const Target &target, const fvr_view &view, const fvr_submit *submit = nullptr) const {
        return Render(target.Get(), view, submit);
    }
};

}  // namespace fvr

#endif
