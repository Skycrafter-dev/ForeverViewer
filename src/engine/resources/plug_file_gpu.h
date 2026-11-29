#pragma once

#include <string>

#include "engine/resources/plug_file_text.h"
#include "engine/resources/plug_gpu_compile_policy.h"
#include "engine/resources/plug_gpu_fx.h"
#include "engine/resources/plug_gpu_geometry.h"

// Shared GPU ownership/publication, independent of the compiler backend.
class CPlugFileGPU : public CPlugFileText {
public:
    static constexpr u32 ChangedMessage = 0x09040000u;
    using Factory = std::function<std::unique_ptr<CPlugFileGPU>(u32, CSystemFid *)>;
    class FactoryScope {
    public:
        explicit FactoryScope(Factory factory);
        ~FactoryScope();
        FactoryScope(const FactoryScope &) = delete;
        FactoryScope &operator=(const FactoryScope &) = delete;
    private:
        friend class CPlugFileGPU;
        Factory factory_;
        const FactoryScope *previous_;
    };
    // Only supported backends with explicit parameter context can enter file loading.
    // The optional origin is absent for inline archive nodes.
    static std::unique_ptr<CPlugFileGPU> Create(u32 classId, CSystemFid *origin = nullptr);
    explicit CPlugFileGPU(u32 classId = ChangedMessage,
                         std::optional<PlugGpuParameterContext> parameters = std::nullopt);
    u32 ClassId() const { return classId_; }
    int Import(CSystemFid *source) override;
    void ApplyFidParameters(const CSystemFidParameters *current,
                            CSystemFidParameters *collected,
                            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) override;
    const PlugGpuSourceState &SourceState() const { return sourceState_; }
    virtual bool CanFidParameterize(const CMwId &parameter) const;
    virtual bool Compile(int force, std::string *error = nullptr) = 0;
    bool IsReady() const { return ready_; }
    u32 Version() const { return compileState_.version; }
    const PlugGpuFxState &FxState() const { return fx_; }
    const PlugGpuCompileState &Compilation() const { return compileState_; }
    const PlugGpuGeometry &Geometry() const { return geometry_; }
    bool IsFixedFunction() const { return fixedFunction_; }
    // Native +0xa0: generated programs are omitted from temporary shader saves.
    bool IsRuntimeGenerated() const { return runtimeGenerated_; }
    void SetRuntimeGenerated(bool generated) { runtimeGenerated_ = generated; }
    const std::vector<CMwId> &SamplerNames() const { return samplerNames_; }
    u32 FindSamplerIndex(const CMwId &name) const;
    u32 OutputAlphaTextureApplyIndex() const { return outputAlphaTextureApplyIndex_; }

protected:
    PlugGpuCompileState compileState_;
    PlugGpuFxState fx_;
    PlugGpuGeometry geometry_;
    bool fixedFunction_ = false;
    std::vector<CMwId> samplerNames_;
    u32 outputAlphaTextureApplyIndex_ = 0u;
    void Publish(u32 bytecodeVersion, PlugGpuFxState fx, PlugGpuGeometry geometry = {},
                 std::vector<CMwId> samplerNames = {});
    void PublishAssemblyPixel(PlugGpuFxState fx, std::vector<CMwId> samplerNames,
                              u32 outputAlphaTextureApplyIndex);

private:
    u32 classId_;
    std::optional<PlugGpuParameterContext> parameters_;
    PlugGpuSourceState sourceState_;
    bool ready_ = false;
    bool runtimeGenerated_ = false;
};
