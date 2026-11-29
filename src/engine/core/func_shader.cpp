#include "engine/core/func_shader.h"

#include "engine/core/fast_string.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"

#include <algorithm>
#include <stdexcept>

void CFuncPlug::SetPeriod(float period) {
    period_ = period > 0.0f ? period : 0.0f;
}

void CFuncPlug::SetPhase(float phase) {
    phase_ = phase <= 0.0f ? 0.0f : phase >= 1.0f ? 1.0f : phase;
    phase_ = NativeFunctionShaderUv::Stored(phase_);
}

CFuncShader::CCache *CFuncShader::CreateNewCache(CPlugShader &) { return new CCache; }

void CFuncShader::Compute(float phase, CPlugShader &shader, CCache *&cache) {
    if (cache == nullptr) cache = CreateNewCache(shader);
    ComputeInternal(phase, shader, cache);
}

void CFuncShader::ComputeFromTime(u32 timeMs, CPlugShader &shader, CCache *&cache,
                                 const InputValues &inputs) {
    const auto input = input_.IsInvalid() ? inputs.end() : inputs.find(input_);
    // 0059aea0 ignores the archived phase and bypasses normalization for inputs.
    const float phase = input != inputs.end() ? NativeFunctionShaderUv::Stored(input->second) :
            NativeFunctionShaderUv::TimePhase(timeMs, period_);
    Compute(phase, shader, cache);
}

void CFuncShader::ResetShader(CPlugShader &shader, CCache *&cache) {
    if (cache == nullptr) cache = CreateNewCache(shader);
}

std::vector<std::string> CFuncShader::LayerNames() const {
    std::vector<std::string> names;
    if (const auto *group = dynamic_cast<const CFuncShaders *>(this)) {
        for (u32 i = 0; i < group->Count(); ++i) {
            const auto *child = group->At(i);
            if (child == nullptr) throw std::logic_error("Native function layer traversal requires nonnull children");
            const auto nested = child->LayerNames();
            names.insert(names.end(), nested.begin(), nested.end());
        }
    } else if (const auto *uv = dynamic_cast<const CFuncShaderLayerUV *>(this)) {
        names.push_back(uv->LayerName());
    }
    return names;
}

void CFuncShader::ConvertOldChunks(CPlugShader &shader) {
    if (auto *uv = dynamic_cast<CFuncShaderLayerUV *>(this)) {
        if (uv->legacyLayerIndex_ != 0xffffffffu) {
            CFastString name;
            if (uv->legacyLayerIndex_ < shader.GetBitmapAdrToRenderCount())
                shader.GetLayerName(uv->legacyLayerIndex_, name);
            // Native retains the old index, so a later conversion rebinds it.
            uv->SetLayerName(name.String());
        }
    } else if (auto *group = dynamic_cast<CFuncShaders *>(this)) {
        for (u32 i = 0; i < group->Count(); ++i) {
            auto *child = group->At(i);
            if (child == nullptr) throw std::logic_error("Native legacy function conversion requires nonnull children");
            child->ConvertOldChunks(shader);
        }
    }
}

bool CFuncShader::RemoveByLayerName_IsLayerFound(CFuncShader *&function, const CMwId &name) {
    if (auto *group = dynamic_cast<CFuncShaders *>(function)) {
        const auto count = group->Count();
        for (u32 i = 0; i < count; ++i) {
            auto *child = group->At(i);
            if (child == nullptr) continue;
            RemoveByLayerName_IsLayerFound(child, name);
            // A nested mutation is not reported unless this slot changes.
            if (child != group->At(i)) { group->SubFuncShader(i); return true; }
        }
    } else if (auto *uv = dynamic_cast<CFuncShaderLayerUV *>(function)) {
        const auto *text = name.GetString();
        if (text != nullptr && CFastString(uv->LayerName().c_str()).Compare(SStringParam(text), 0) == 0) {
            function = nullptr;
            return true;
        }
    }
    return false;
}

CFuncShaders::CCacheArray::~CCacheArray() {
    const auto count = children.size();
    for (std::size_t i = 0; i < count; ++i) delete children[i];
}

void CFuncShaders::CCacheArray::SetCount(u32 count) {
    // Native deletion callbacks observe the old size and all old slots.
    const auto previous = children.size();
    for (std::size_t i = count; i < previous; ++i) delete children[i];
    children.resize(count, nullptr);
}

CFuncShaders::~CFuncShaders() {
    const u32 count = Count();
    for (u32 i = 0; i < count; ++i) if (functions_[i] != nullptr) functions_[i]->MwRelease();
}

void CFuncShaders::AddFuncShader(CFuncShader *function) {
    if (function == nullptr) throw std::invalid_argument("Cannot add a null shader function");
    if (std::find(functions_.begin(), functions_.end(), function) != functions_.end()) return;
    function->MwAddRef();
    functions_.push_back(function);
}

void CFuncShaders::SubFuncShader(u32 index) {
    auto *function = functions_.at(index);
    functions_.erase(functions_.begin() + index);
    if (function != nullptr) function->MwRelease();
}

CFuncShader::CCache *CFuncShaders::CreateNewCache(CPlugShader &) {
    auto *cache = new CCacheArray;
    cache->SetCount(Count());
    return cache;
}

void CFuncShaders::ComputeInternal(float phase, CPlugShader &shader, CCache *&cache) {
    if (cache == nullptr) cache = CreateNewCache(shader);
    auto &array = dynamic_cast<CCacheArray &>(*cache);
    const u32 count = Count();
    if (array.children.size() != count) array.SetCount(count);
    for (u32 i = 0; i < count; ++i) {
        if (auto *function = functions_[i]) function->Compute(phase, shader, array.children[i]);
    }
}

void CFuncShaders::ComputeFromTime(u32 timeMs, CPlugShader &shader, CCache *&cache,
                                  const InputValues &inputs) {
    if (cache == nullptr) cache = CreateNewCache(shader);
    auto &array = dynamic_cast<CCacheArray &>(*cache);
    const u32 count = Count();
    if (array.children.size() != count) array.SetCount(count);
    for (u32 i = 0; i < count; ++i) {
        if (auto *function = functions_[i]) function->ComputeFromTime(timeMs, shader, array.children[i], inputs);
    }
}

void CFuncShaders::ResetShader(CPlugShader &shader, CCache *&cache) {
    CFuncShader::ResetShader(shader, cache);
    const u32 count = Count();
    // 00599980 passes the parent cache, not the child's cache slot.
    for (u32 i = 0; i < count; ++i) if (functions_[i]) functions_[i]->ResetShader(shader, cache);
}

CFuncShaderLayerUV::CFuncShaderLayerUV() = default;
CFuncShaderLayerUV::~CFuncShaderLayerUV() = default;

void CFuncShaderLayerUV::SetSignalType(u32 type) {
    if (type == (signalFlags_ & 0xffu)) return;
    if ((signalFlags_ & 0xffu) == 5u) bitmapToCopy_ = nullptr;
    auto &p = parameters_;
    constexpr u32 one = 0x3f800000u, half = 0x3f000000u;
    switch (type) {
        case 0: p[0] = p[1] = 0; p[2] = p[3] = one; break;
        case 1: p[0] = p[1] = p[4] = p[5] = 0; p[2] = p[3] = one; break;
        case 2: p[0] = p[1] = half; p[2] = 0; p[3] = 0x43b40000u; break;
        case 3: p[0] = p[1] = 1; p[2] = 0; break;
        case 4: p[0] = p[1] = 0; p[2] = p[3] = p[4] = p[5] = one; break;
        case 5: p[4] &= ~7u; p[0] = p[1] = 1; p[5] = 0; break;
        case 6: p[0] = p[1] = one; p[2] = p[3] = half; p[4] = p[5] = 0; break;
        case 9: p[0] = 1; break;
        default: break;
    }
    signalFlags_ = (signalFlags_ & ~0xffu) | (type & 0xffu);
}

void CFuncShaderLayerUV::PreComputeWhenDirty() {
    if ((signalFlags_ & 0xffu) == 3u) NativeFunctionShaderUv::PreComputeGrid(parameters_);
    if ((signalFlags_ & 0xffu) == 5u && (bitmapToCopy_ || parameters_[5] != 0u))
        throw std::logic_error("Native animated bitmap transport is not implemented");
}

void CFuncShaderLayerUV::SetBitmapToCopy(CPlugBitmap *bitmap) {
    if ((signalFlags_ & 0xffu) != 5u) return;
    if (bitmap != nullptr) throw std::logic_error("Native animated bitmap transport is not implemented");
    bitmapToCopy_ = nullptr;
    PreComputeWhenDirty();
}

CFuncShader::CCache *CFuncShaderLayerUV::CreateNewCache(CPlugShader &shader) {
    const u32 index = shader.FindLayerIndexByName(CFastString(layerName_.c_str()));
    return new CCacheLayerUV(index != UINT32_MAX ? index : shader.GetBitmapAdrToRenderCount() - 1u);
}

void CFuncShaderLayerUV::ResetShader(CPlugShader &shader, CCache *&cache) {
    CFuncShader::ResetShader(shader, cache);
    const auto index = cache->LayerIndexWord();
    if (!index) throw std::logic_error("UV function requires a layer cache");
    auto *layer = shader.GetBitmapAdrToRenderFromId(*index);
    if (layer != nullptr && layer->texCoordTransfo_) layer->EnableTexCoordTransfo(false, true);
}

void CFuncShaderLayerUV::ComputeInternal(float phase, CPlugShader &shader, CCache *&cache) {
    phase = NativeFunctionShaderUv::Wave(phase, signalFlags_);
    if (cache == nullptr) throw std::logic_error("UV evaluation requires a cache");
    const auto index = cache->LayerIndexWord();
    if (!index) throw std::logic_error("UV function requires a layer cache");
    if (*index >= shader.GetBitmapAdrToRenderCount()) { delete cache; cache = nullptr; return; }
    auto *layer = shader.GetBitmapAdrToRenderFromId(*index);
    if (layer == nullptr) return;
    if ((signalFlags_ & 0xffu) == 5u && (layer->Bitmap() != nullptr || parameters_[5] != 0u))
        throw std::logic_error("Native animated bitmap transport is not implemented");
    if (NativeFunctionShaderUv::Transform(signalFlags_, parameters_, phase,
                                         layer->texCoordTransfo_, layer->texCoordMatrix_)) {
        if (layer->Shader() != nullptr) layer->Shader()->SetDirty(1, 1);
    }
}

CFuncShaderProxy::CFuncShaderProxy(CFuncShader *root) : function(root) {}
CFuncShaderProxy::~CFuncShaderProxy() {
    delete cache;
    delete auxiliary;
    function = nullptr;
}

void CFuncShaderProxy::CacheReset() { delete cache; cache = nullptr; }
void CFuncShaderProxy::SetFuncShader(CFuncShader *next) { function = next; CacheReset(); }
