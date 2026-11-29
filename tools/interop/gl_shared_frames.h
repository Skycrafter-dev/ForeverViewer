#pragma once

// The OpenGL side of vk::SharedFrames, for hosts: imports each shared frame's
// memory as a GL texture (GL_EXT_memory_object) and its semaphores
// (GL_EXT_semaphore), so a GL host shows the renderer's frames without
// copying them. Header only; the host supplies its GL loader (GLFW, EGL,
// SDL, WGL), so this needs no GL headers or libraries beyond the system's
// basic types.
//
//   GlSharedFrames gl;
//   gl.Load(getProcAddress);
//   gl.Import(ring);                          // once, after making the ring
//   per frame, after ring.End() and gpu.EndFrame():
//     GLuint texture = gl.Acquire(slot);      // GPU waits for the frame
//     ... sample or blit `texture` (rows bottom-up, as GL's own) ...
//     gl.Release(slot);  ring.Released(slot); // after glFlush

#include "app/vk/interop.h"

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#define FV_GL_API __stdcall
#else
#define FV_GL_API
#endif

namespace foreverviewer::interop {

namespace gl {
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLuint64 = std::uint64_t;
using GLubyte = unsigned char;
using GLboolean = unsigned char;
using GLbitfield = unsigned int;

constexpr GLenum TEXTURE_2D = 0x0DE1;
constexpr GLenum RGBA8 = 0x8058;
constexpr GLenum TEXTURE_TILING_EXT = 0x9580;
constexpr GLenum OPTIMAL_TILING_EXT = 0x9584;
constexpr GLenum DEDICATED_MEMORY_OBJECT_EXT = 0x9581;
constexpr GLenum HANDLE_TYPE_OPAQUE_FD_EXT = 0x9586;
constexpr GLenum HANDLE_TYPE_OPAQUE_WIN32_EXT = 0x9587;
constexpr GLenum LAYOUT_COLOR_ATTACHMENT_EXT = 0x958E;
constexpr GLenum LAYOUT_SHADER_READ_ONLY_EXT = 0x9591;
constexpr GLenum LAYOUT_TRANSFER_SRC_EXT = 0x9592;
constexpr GLenum NUM_DEVICE_UUIDS_EXT = 0x9596;
constexpr GLenum DEVICE_UUID_EXT = 0x9597;
constexpr GLenum DRIVER_UUID_EXT = 0x9598;
constexpr GLenum EXTENSIONS = 0x1F03;
constexpr GLenum NUM_EXTENSIONS = 0x821D;
constexpr GLenum TRUE_ = 1;

using CreateMemoryObjects = void(FV_GL_API *)(GLsizei, GLuint *);
using DeleteMemoryObjects = void(FV_GL_API *)(GLsizei, const GLuint *);
using MemoryObjectParameteriv = void(FV_GL_API *)(GLuint, GLenum, const GLint *);
using ImportMemoryFd = void(FV_GL_API *)(GLuint, GLuint64, GLenum, GLint);
using ImportMemoryWin32Handle = void(FV_GL_API *)(GLuint, GLuint64, GLenum, void *);
using CreateTextures = void(FV_GL_API *)(GLenum, GLsizei, GLuint *);
using DeleteTextures = void(FV_GL_API *)(GLsizei, const GLuint *);
using TextureParameteri = void(FV_GL_API *)(GLuint, GLenum, GLint);
using TextureStorageMem2D = void(FV_GL_API *)(GLuint, GLsizei, GLenum, GLsizei, GLsizei, GLuint, GLuint64);
using GenSemaphores = void(FV_GL_API *)(GLsizei, GLuint *);
using DeleteSemaphores = void(FV_GL_API *)(GLsizei, const GLuint *);
using ImportSemaphoreFd = void(FV_GL_API *)(GLuint, GLenum, GLint);
using ImportSemaphoreWin32Handle = void(FV_GL_API *)(GLuint, GLenum, void *);
using WaitSemaphore = void(FV_GL_API *)(GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum *);
using SignalSemaphore = void(FV_GL_API *)(GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum *);
using GetUnsignedBytev = void(FV_GL_API *)(GLenum, GLubyte *);
using GetUnsignedBytei = void(FV_GL_API *)(GLenum, GLuint, GLubyte *);
using GetStringi = const GLubyte *(FV_GL_API *)(GLenum, GLuint);
using GetIntegerv = void(FV_GL_API *)(GLenum, GLint *);
using Flush = void(FV_GL_API *)();
}  // namespace gl

using GetProcAddress = void *(*)(const char *);

class GlSharedFrames {
public:
    // Loads the entry points through the host's loader; fills `error` when
    // the context lacks GL_EXT_memory_object(_fd/_win32) or GL_EXT_semaphore.
    bool Load(GetProcAddress get, std::string *error) {
        const auto load = [&](auto &function, const char *name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(get(name));
            return function != nullptr;
        };
        bool ok = load(getIntegerv_, "glGetIntegerv") && load(getStringi_, "glGetStringi");
        if (!ok) return Fail(error, "no glGetStringi (a GL 3+ context is needed)");
#ifdef _WIN32
        const char *memoryExtension = "GL_EXT_memory_object_win32";
        const char *semaphoreExtension = "GL_EXT_semaphore_win32";
#else
        const char *memoryExtension = "GL_EXT_memory_object_fd";
        const char *semaphoreExtension = "GL_EXT_semaphore_fd";
#endif
        for (const char *name : {"GL_EXT_memory_object", "GL_EXT_semaphore", memoryExtension, semaphoreExtension}) {
            if (!HasExtension(name)) return Fail(error, std::string("the GL context lacks ") + name);
        }
        ok = load(createMemoryObjects_, "glCreateMemoryObjectsEXT") &&
             load(deleteMemoryObjects_, "glDeleteMemoryObjectsEXT") &&
             load(memoryObjectParameteriv_, "glMemoryObjectParameterivEXT") &&
#ifdef _WIN32
             load(importMemoryWin32_, "glImportMemoryWin32HandleEXT") &&
             load(importSemaphoreWin32_, "glImportSemaphoreWin32HandleEXT") &&
#else
             load(importMemoryFd_, "glImportMemoryFdEXT") &&
             load(importSemaphoreFd_, "glImportSemaphoreFdEXT") &&
#endif
             load(createTextures_, "glCreateTextures") && load(deleteTextures_, "glDeleteTextures") &&
             load(textureParameteri_, "glTextureParameteri") &&
             load(textureStorageMem2D_, "glTextureStorageMem2DEXT") &&
             load(genSemaphores_, "glGenSemaphoresEXT") && load(deleteSemaphores_, "glDeleteSemaphoresEXT") &&
             load(waitSemaphore_, "glWaitSemaphoreEXT") && load(signalSemaphore_, "glSignalSemaphoreEXT") &&
             load(getUnsignedBytev_, "glGetUnsignedBytevEXT") &&
             load(getUnsignedBytei_, "glGetUnsignedBytei_vEXT") && load(flush_, "glFlush");
        if (!ok) return Fail(error, "GL interop entry points missing (GL 4.5 DSA + EXT_memory_object)");
        return true;
    }

    // Whether the GL context runs on the renderer's device (same UUIDs);
    // memory only imports there.
    bool SameDevice(vk::Device &device) const {
        gl::GLubyte uuid[16] = {};
        getUnsignedBytev_(gl::DRIVER_UUID_EXT, uuid);
        if (std::memcmp(uuid, device.Capabilities().driverUuid.data(), 16u) != 0) return false;
        gl::GLint devices = 0;
        getIntegerv_(gl::NUM_DEVICE_UUIDS_EXT, &devices);
        for (gl::GLint index = 0; index < devices; ++index) {
            getUnsignedBytei_(gl::DEVICE_UUID_EXT, static_cast<gl::GLuint>(index), uuid);
            if (std::memcmp(uuid, device.Capabilities().deviceUuid.data(), 16u) == 0) return true;
        }
        return false;
    }

    // Imports every slot of the ring. The textures are immutable RGBA8.
    void Import(vk::SharedFrames &frames) {
        Destroy();
        slots_.resize(frames.Count());
        hostLayout_ = frames.HostLayout() == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                ? gl::LAYOUT_COLOR_ATTACHMENT_EXT
                : frames.HostLayout() == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? gl::LAYOUT_TRANSFER_SRC_EXT
                                                                              : gl::LAYOUT_SHADER_READ_ONLY_EXT;
        for (std::uint32_t index = 0u; index < frames.Count(); ++index) {
            vk::SharedFrames::Slot &slot = frames.At(index);
            Slot &mine = slots_[index];
            createMemoryObjects_(1, &mine.memory);
            const gl::GLint dedicated = gl::TRUE_;
            memoryObjectParameteriv_(mine.memory, gl::DEDICATED_MEMORY_OBJECT_EXT, &dedicated);
#ifdef _WIN32
            void *memoryHandle = slot.image->ExportWin32();
            importMemoryWin32_(mine.memory, slot.image->Size(), gl::HANDLE_TYPE_OPAQUE_WIN32_EXT, memoryHandle);
            CloseNt(memoryHandle);
#else
            importMemoryFd_(mine.memory, slot.image->Size(), gl::HANDLE_TYPE_OPAQUE_FD_EXT,
                            slot.image->ExportFd());
#endif
            createTextures_(gl::TEXTURE_2D, 1, &mine.texture);
            textureParameteri_(mine.texture, gl::TEXTURE_TILING_EXT, gl::OPTIMAL_TILING_EXT);
            textureStorageMem2D_(mine.texture, 1, gl::RGBA8, static_cast<gl::GLsizei>(slot.image->Width()),
                                 static_cast<gl::GLsizei>(slot.image->Height()), mine.memory, 0u);
            genSemaphores_(1, &mine.ready);
            genSemaphores_(1, &mine.released);
#ifdef _WIN32
            void *ready = slot.ready->ExportWin32();
            void *released = slot.released->ExportWin32();
            importSemaphoreWin32_(mine.ready, gl::HANDLE_TYPE_OPAQUE_WIN32_EXT, ready);
            importSemaphoreWin32_(mine.released, gl::HANDLE_TYPE_OPAQUE_WIN32_EXT, released);
            CloseNt(ready);
            CloseNt(released);
#else
            importSemaphoreFd_(mine.ready, gl::HANDLE_TYPE_OPAQUE_FD_EXT, slot.ready->ExportFd());
            importSemaphoreFd_(mine.released, gl::HANDLE_TYPE_OPAQUE_FD_EXT, slot.released->ExportFd());
#endif
        }
    }

    // The slot's texture, once the GL queue has waited for the renderer.
    gl::GLuint Acquire(std::uint32_t slot) {
        Slot &mine = slots_[slot];
        waitSemaphore_(mine.ready, 0u, nullptr, 1u, &mine.texture, &hostLayout_);
        return mine.texture;
    }
    // Hands the slot back after the host's last use of it this frame, and
    // flushes so the renderer may wait on it (then call SharedFrames::Released).
    void Release(std::uint32_t slot) {
        Slot &mine = slots_[slot];
        signalSemaphore_(mine.released, 0u, nullptr, 1u, &mine.texture, &hostLayout_);
        flush_();
    }
    gl::GLuint Texture(std::uint32_t slot) const { return slots_[slot].texture; }

    void Destroy() {
        for (Slot &slot : slots_) {
            deleteTextures_(1, &slot.texture);
            deleteMemoryObjects_(1, &slot.memory);
            deleteSemaphores_(1, &slot.ready);
            deleteSemaphores_(1, &slot.released);
        }
        slots_.clear();
    }
    ~GlSharedFrames() { if (deleteTextures_ != nullptr) Destroy(); }

private:
    struct Slot {
        gl::GLuint memory = 0u, texture = 0u, ready = 0u, released = 0u;
    };
    static bool Fail(std::string *error, const std::string &text) {
        if (error != nullptr) *error = text;
        return false;
    }
    bool HasExtension(const char *name) const {
        gl::GLint count = 0;
        getIntegerv_(gl::NUM_EXTENSIONS, &count);
        for (gl::GLint index = 0; index < count; ++index) {
            const auto *entry = reinterpret_cast<const char *>(getStringi_(gl::EXTENSIONS, static_cast<gl::GLuint>(index)));
            if (entry != nullptr && std::strcmp(entry, name) == 0) return true;
        }
        return false;
    }
#ifdef _WIN32
    static void CloseNt(void *handle);
#endif

    std::vector<Slot> slots_;
    gl::GLenum hostLayout_ = gl::LAYOUT_SHADER_READ_ONLY_EXT;
    gl::GetIntegerv getIntegerv_ = nullptr;
    gl::GetStringi getStringi_ = nullptr;
    gl::CreateMemoryObjects createMemoryObjects_ = nullptr;
    gl::DeleteMemoryObjects deleteMemoryObjects_ = nullptr;
    gl::MemoryObjectParameteriv memoryObjectParameteriv_ = nullptr;
    gl::ImportMemoryFd importMemoryFd_ = nullptr;
    gl::ImportMemoryWin32Handle importMemoryWin32_ = nullptr;
    gl::CreateTextures createTextures_ = nullptr;
    gl::DeleteTextures deleteTextures_ = nullptr;
    gl::TextureParameteri textureParameteri_ = nullptr;
    gl::TextureStorageMem2D textureStorageMem2D_ = nullptr;
    gl::GenSemaphores genSemaphores_ = nullptr;
    gl::DeleteSemaphores deleteSemaphores_ = nullptr;
    gl::ImportSemaphoreFd importSemaphoreFd_ = nullptr;
    gl::ImportSemaphoreWin32Handle importSemaphoreWin32_ = nullptr;
    gl::WaitSemaphore waitSemaphore_ = nullptr;
    gl::SignalSemaphore signalSemaphore_ = nullptr;
    gl::GetUnsignedBytev getUnsignedBytev_ = nullptr;
    gl::GetUnsignedBytei getUnsignedBytei_ = nullptr;
    gl::Flush flush_ = nullptr;
};

#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall CloseHandle(void *);
inline void GlSharedFrames::CloseNt(void *handle) { CloseHandle(handle); }
#endif

}  // namespace foreverviewer::interop
