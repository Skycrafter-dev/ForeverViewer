#pragma once

#include "engine/core/func_keys_real.h"
#include "engine/rendering/native_function_shader_uv.h"

#include <map>
#include <optional>
#include <string>

class CPlugShader;
class CPlugBitmap;
namespace TmnfFormat { struct FunctionShaderArchiveCodec; }

class CFuncPlug : public CFunc {
public:
    using InputValues = std::map<CMwId, float>;
    void SetPeriod(float period);
    void SetPhase(float phase);
    float Period() const { return period_; }
    float Phase() const { return phase_; }
    const CMwId &InputId() const { return input_; }
    void SetInputId(const CMwId &input) { input_ = input; }
    const std::array<u32, 2> &ArchivedControlWords() const { return archivedControlWords_; }

protected:
    friend struct TmnfFormat::FunctionShaderArchiveCodec;
    std::array<u32, 2> archivedControlWords_{1u, 0u};
    float period_ = 1.0f, phase_ = 0.0f;
    CMwId input_;
};

class CFuncShader : public CFuncPlug {
public:
    struct CCache {
        virtual ~CCache() = default;
        virtual std::optional<u32> LayerIndexWord() const { return std::nullopt; }
    };
    virtual CCache *CreateNewCache(CPlugShader &shader);
    void Compute(float phase, CPlugShader &shader, CCache *&cache);
    virtual void ComputeFromTime(u32 timeMs, CPlugShader &shader, CCache *&cache,
                                 const InputValues &inputs = {});
    virtual void ResetShader(CPlugShader &shader, CCache *&cache);
    virtual void ComputeInternal(float phase, CPlugShader &shader, CCache *&cache) = 0;
    std::vector<std::string> LayerNames() const;
    void ConvertOldChunks(CPlugShader &shader);
    static bool RemoveByLayerName_IsLayerFound(CFuncShader *&function, const CMwId &name);
};

class CFuncShaders : public CFuncShader {
public:
    CFuncShaders() = default;
    CFuncShaders(const CFuncShaders &) = delete;
    CFuncShaders &operator=(const CFuncShaders &) = delete;
    struct CCacheArray : CCache {
        std::vector<CCache *> children;
        ~CCacheArray() override;
        void SetCount(u32 count);
        std::optional<u32> LayerIndexWord() const override { return static_cast<u32>(children.size()); }
    };
    ~CFuncShaders() override;
    void AddFuncShader(CFuncShader *function);
    void SubFuncShader(u32 index);
    u32 Count() const { return static_cast<u32>(functions_.size()); }
    CFuncShader *At(u32 index) const { return functions_.at(index); }
    CCache *CreateNewCache(CPlugShader &shader) override;
    void ComputeInternal(float phase, CPlugShader &shader, CCache *&cache) override;
    void ComputeFromTime(u32 timeMs, CPlugShader &shader, CCache *&cache,
                         const InputValues &inputs = {}) override;
    void ResetShader(CPlugShader &shader, CCache *&cache) override;

private:
    friend struct TmnfFormat::FunctionShaderArchiveCodec;
    std::vector<CFuncShader *> functions_;
};

class CFuncShaderLayerUV : public CFuncShader {
public:
    struct CCacheLayerUV : CCache {
        explicit CCacheLayerUV(u32 layer) : layer(layer) {}
        u32 layer;
        std::optional<u32> LayerIndexWord() const override { return layer; }
    };
    CFuncShaderLayerUV();
    ~CFuncShaderLayerUV() override;
    const std::string &LayerName() const { return layerName_; }
    void SetLayerName(std::string name) { layerName_ = std::move(name); }
    u32 SignalFlags() const { return signalFlags_; }
    u32 LegacyLayerIndex() const { return legacyLayerIndex_; }
    void SetSignalType(u32 type);
    void SetSignalModifiers(u32 flags) { signalFlags_ = (signalFlags_ & 0xffu) | (flags & ~0xffu); }
    NativeFunctionShaderUv::Words &Parameters() { return parameters_; }
    const NativeFunctionShaderUv::Words &Parameters() const { return parameters_; }
    void PreComputeWhenDirty();
    void SetBitmapToCopy(CPlugBitmap *bitmap);
    CCache *CreateNewCache(CPlugShader &shader) override;
    void ResetShader(CPlugShader &shader, CCache *&cache) override;
    void ComputeInternal(float phase, CPlugShader &shader, CCache *&cache) override;

private:
    friend struct TmnfFormat::FunctionShaderArchiveCodec;
    friend class CFuncShader;
    std::string layerName_ = "EnvMap";
    u32 legacyLayerIndex_ = 0u;
    u32 signalFlags_ = 0u;
    NativeFunctionShaderUv::Words parameters_{0u, 0u, 0x3f800000u, 0x3f800000u, 0u, 0u};
    CMwNodRef<CPlugBitmap> bitmapToCopy_;
};

struct CFuncShaderProxy {
    explicit CFuncShaderProxy(CFuncShader *function);
    CFuncShaderProxy(const CFuncShaderProxy &) = delete;
    CFuncShaderProxy &operator=(const CFuncShaderProxy &) = delete;
    ~CFuncShaderProxy();
    void SetFuncShader(CFuncShader *next);
    void CacheReset();
    CFuncShader::CCache *cache = nullptr;
    CMwNod *auxiliary = nullptr;
    CMwNodRef<CFuncShader> function;
};
