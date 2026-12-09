#pragma once

#include "app/viewer/authored_shader_geometry.h"

#include "app/viewer/authored_shader_compiler.h"
#include "app/viewer/native_authored_bindings.h"
#include "app/vk/gpu.h"
#include <optional>
#include <array>
#include <memory>
#include <mutex>

class CPlugShaderPass;

namespace foreverviewer {

struct AuthoredShaderConstantValues {
    std::array<std::array<float, 4>, 256> floating{};
    std::array<std::array<std::int32_t, 4>, 16> integer{};
    std::array<std::array<std::uint32_t, 4>, 16> boolean{};
};

struct AuthoredShaderTextureBinding {
    std::uint32_t slot = 0;
    vk::TextureId texture = 0;
    // Sampling state; none samples with the texture's own.
    std::optional<vk::SamplerDesc> sampler;
};

struct AuthoredShaderAlphaTest {
    // D3DCMPFUNC 1..8, byte ALPHAREF and DXVK's target-precision selector:
    // 0..8 means 8..16 bits. The floating-reference selector 15 is not yet
    // qualified across drivers and is rejected, not silently approximated.
    std::uint32_t compare = 8;
    std::uint32_t reference = 0;
    std::uint32_t precision = 0;
    // D3D9's fixed-function fog after the pixel program: the colour blended
    // toward fogColor by the vertex program's FOG output (0: all fog).
    bool fog = false;
    std::array<float, 3> fogColor{};
    // The output alpha written as zero (an IsNight alpha-tested opaque draw
    // leaves no lamp reflection mask).
    bool zeroAlpha = false;
    // User clip plane 0 in clip space (applied while the draw state enables it).
    std::array<float, 4> clipPlane{0.0f, 0.0f, 0.0f, 1.0f};
};

struct AuthoredShaderStageBindings {
    const AuthoredShaderConstantValues *constants = nullptr;
    std::vector<AuthoredShaderTextureBinding> textures;
    AuthoredShaderAlphaTest alphaTest; // Pixel stage only.
};

struct NativeAuthoredStageResources {
    NativeAuthoredValueProvider value;
    // The resolver owns the reflected slot; the provider selects resources by
    // normalized engine sampler name and dimension, not captured registers.
    std::function<std::optional<AuthoredShaderTextureBinding>(const NativeAuthoredSampler &)> texture;
    const PlugGpuFxState *passFx = nullptr;
    AuthoredShaderAlphaTest alphaTest; // Pixel stage only.
};

// A draw scope changes only the program, its alpha test, constant banks and
// declared textures in the frame's draw state. Geometry, native clip/viewport
// convention, blend/depth and target stay with the renderer. The scope
// restores the preceding program and bank bindings and keeps its resources
// alive. Rebinding the same pipeline while scoped is rejected.
// The draw state the authored passes bind and draw into on this thread: the
// one an AuthoredTargetScope names (a worker's), else the GPU's main state.
vk::DrawState &AuthoredTarget(vk::Gpu &gpu);
// Whether the game's programs take their record form: banks as uniforms and
// vertex inputs pulled from their streams, so that their draws batch,
// capture and record as the world program's (experimental: opt-in
// FOREVERVIEWER_GAME_RECORDS=1).
bool GameRecordForm();
// Held while a pass's shader functions update its layers (passes draw from
// several threads and may share their shader).
std::mutex &AuthoredUvMutex();
class AuthoredTargetScope {
public:
    explicit AuthoredTargetScope(vk::DrawState &state);
    ~AuthoredTargetScope();
    AuthoredTargetScope(const AuthoredTargetScope &) = delete;
    AuthoredTargetScope &operator=(const AuthoredTargetScope &) = delete;
private:
    vk::DrawState *previous_;
};

class AuthoredShaderDrawScope {
public:
    ~AuthoredShaderDrawScope();
    AuthoredShaderDrawScope(const AuthoredShaderDrawScope &) = delete;
    AuthoredShaderDrawScope &operator=(const AuthoredShaderDrawScope &) = delete;
private:
    friend class AuthoredShaderPipeline;
    struct State;
    explicit AuthoredShaderDrawScope(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

class AuthoredShaderPipeline {
public:
    // `recordForm`: in record form when the game's programs take it (see
    // GameRecordForm; its draws must then set their streams with
    // SetPulledStreams).
    static std::unique_ptr<AuthoredShaderPipeline> Create(vk::Gpu &gpu,
            CompiledAuthoredShaderPair shaders, std::string *error, bool recordForm = false);
    static std::unique_ptr<AuthoredShaderPipeline> Create(vk::Gpu &gpu,
            const CompiledAuthoredShaderStage &vertex, const CompiledAuthoredShaderStage &pixel,
            std::string *error, bool recordForm = false);
    static std::unique_ptr<AuthoredShaderPipeline> Create(vk::Gpu &gpu,
            const CPlugShaderPass &pass, std::string *error, bool recordForm = false);
    ~AuthoredShaderPipeline();
    AuthoredShaderPipeline(const AuthoredShaderPipeline &) = delete;
    AuthoredShaderPipeline &operator=(const AuthoredShaderPipeline &) = delete;

    const CompiledAuthoredShaderPair &Shaders() const;
    std::unique_ptr<AuthoredShaderDrawScope> Bind(
            const AuthoredShaderStageBindings &vertex,
            const AuthoredShaderStageBindings &pixel,
            std::string *error);
    std::unique_ptr<AuthoredShaderDrawScope> BindNative(
            const NativeAuthoredBindings &vertexBindings, const NativeAuthoredStageResources &vertex,
            const NativeAuthoredBindings &pixelBindings, const NativeAuthoredStageResources &pixel,
            std::string *error);
    // Uses the pass's owned values and compiled programs. Rebuild the linked
    // pipeline after publication; a stale program pair is rejected.
    std::unique_ptr<AuthoredShaderDrawScope> BindNative(
            const CPlugShaderPass &pass, const NativeAuthoredStageResources &vertex,
            const NativeAuthoredStageResources &pixel, std::string *error);

    // The draw BindNative and DrawIndexed would make, added to the batch of
    // the draw's state (see GameBatch). False when the pair has no batched
    // program (the caller then draws it so).
    bool AddBatched(const NativeAuthoredBindings &vertexBindings, const NativeAuthoredStageResources &vertex,
                    const NativeAuthoredBindings &pixelBindings, const NativeAuthoredStageResources &pixel,
                    const AuthoredVertexStream *streams, std::size_t streamCount, VkBuffer indices,
                    std::uint32_t count, std::uint32_t firstIndex, std::int32_t vertexOffset, std::string *error);
    // The same with the pass's owned values (as BindNative of a pass).
    bool AddBatched(const CPlugShaderPass &pass, const NativeAuthoredStageResources &vertex,
                    const NativeAuthoredStageResources &pixel, const AuthoredVertexStream *streams,
                    std::size_t streamCount, VkBuffer indices, std::uint32_t count, std::uint32_t firstIndex,
                    std::int32_t vertexOffset, std::string *error);

    // Whether the pair is in record form (see GameRecordForm): its draws
    // then set their streams with SetPulledStreams (no vertex attributes,
    // the index buffer bound) instead of binding them.
    bool Pulled() const;
    bool SetPulledStreams(const AuthoredVertexStream *streams, std::size_t streamCount, VkBuffer indices,
                          std::string *error);

private:
    bool AddBatchedResolved(const std::array<const NativeAuthoredBindings *, 2> &layouts,
                            const std::array<const NativeAuthoredStageResources *, 2> &resources,
                            const std::function<std::optional<NativeAuthoredRegisters>(unsigned)> &resolve,
                            const AuthoredVertexStream *streams, std::size_t streamCount, VkBuffer indices,
                            std::uint32_t count, std::uint32_t firstIndex, std::int32_t vertexOffset,
                            std::string *error,
                            const std::array<const NativeAuthoredBindings *, 2> *resolvedLoads = nullptr);
    friend class AuthoredShaderDrawScope;
    struct State;
    explicit AuthoredShaderPipeline(std::shared_ptr<State> state);
    std::unique_ptr<AuthoredShaderDrawScope> BindNativeResolved(
            const std::array<const NativeAuthoredBindings *, 2> &layouts,
            const std::array<const NativeAuthoredStageResources *, 2> &resources,
            const std::function<std::optional<NativeAuthoredRegisters>(unsigned)> &resolve,
            std::string *error, const std::array<const NativeAuthoredBindings *, 2> *resolvedLoads = nullptr);
    // A record-form draw's per-frame built-ins, for the recorder capturing
    // it (see GameSlotRecording).
    void RecordDynamics(const std::array<const NativeAuthoredBindings *, 2> &loads, struct GameSlotRecorder &recorder);
    std::shared_ptr<State> state_;
};

} // namespace foreverviewer
