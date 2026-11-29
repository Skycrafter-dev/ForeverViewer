#include "engine/resources/plug_file_gpu.h"

#include <stdexcept>

namespace {
thread_local const CPlugFileGPU::FactoryScope *currentFactory = nullptr;
bool IsSupportedFileClass(u32 classId) {
    return classId == 0x09074000u || classId == 0x09077000u || classId == 0x09045000u;
}
}

CPlugFileGPU::FactoryScope::FactoryScope(Factory factory)
    : factory_(std::move(factory)), previous_(currentFactory) { currentFactory = this; }
CPlugFileGPU::FactoryScope::~FactoryScope() { currentFactory = previous_; }

std::unique_ptr<CPlugFileGPU> CPlugFileGPU::Create(u32 classId, CSystemFid *origin) {
    if (!IsSupportedFileClass(classId) || currentFactory == nullptr || !currentFactory->factory_) return nullptr;
    auto gpu = currentFactory->factory_(classId, origin);
    if (gpu == nullptr || gpu->ClassId() != classId || !gpu->parameters_) return nullptr;
    return gpu;
}

CPlugFileGPU::CPlugFileGPU(u32 classId, std::optional<PlugGpuParameterContext> parameters)
    : classId_(classId), parameters_(std::move(parameters)) {
    if (IsSupportedFileClass(classId)) compileState_.version = 0x101u;
}

int CPlugFileGPU::Import(CSystemFid *source) {
    if (!IsSupportedFileClass(classId_) || !parameters_)
        throw std::logic_error("GPU file import requires a supported backend and explicit parameter context");
    const int result = CPlugFileText::Import(source);
    if (result != 0) {
        runtimeGenerated_ = false;
        std::vector<CMwId> userDefines;
        for (const auto &user : parameters_->vertexUsers) userDefines.push_back(user.id);
        // Import discovers declarations; it does not compile or clear an old program.
        if (!sourceState_.Update(classId_, Text().View(), userDefines))
            throw std::logic_error("Unsupported GPU source discovery");
    }
    return result;
}

void CPlugFileGPU::ApplyFidParameters(const CSystemFidParameters *current,
        CSystemFidParameters *collected, CFastBuffer<SManuallyLoadedFid> &) {
    if (current == nullptr || collected == nullptr || !parameters_ || !IsSupportedFileClass(classId_) ||
        !ApplyPlugGpuParameters(classId_, sourceState_, compileState_.definitions,
                               *current, *collected, *parameters_))
        throw std::logic_error("Unsupported GPU parameter finalization");
    // Psh::ApplyFidParameters (0089b7a0) immediately calls Compile(1, 0).
    if (classId_ == 0x09045000u) Compile(1);
}

bool CPlugFileGPU::CanFidParameterize(const CMwId &parameter) const {
    if (!parameters_)
        throw std::logic_error("GPU parameter queries require explicit parameter context");
    return CanParameterizePlugGpu(classId_, sourceState_, parameter, *parameters_);
}

u32 CPlugFileGPU::FindSamplerIndex(const CMwId &name) const {
    for (u32 i = 0u; i < samplerNames_.size(); ++i)
        if (samplerNames_[i] == name) return i;
    return 0xffffffffu;
}

void CPlugFileGPU::Publish(u32 bytecodeVersion, PlugGpuFxState fx, PlugGpuGeometry geometry,
        std::vector<CMwId> samplerNames) {
    // 008dce60 zero-extends the emitted token's LOW WORD, not its stage tag
    // or the profile-policy version. Receivers see the fully published state.
    compileState_.version = bytecodeVersion & 0xffffu;
    ready_ = true;
    fx_ = std::move(fx);
    geometry_ = geometry;
    samplerNames_ = std::move(samplerNames);
    MwSendMessage(ChangedMessage);
}

void CPlugFileGPU::PublishAssemblyPixel(PlugGpuFxState fx, std::vector<CMwId> samplerNames,
        u32 outputAlphaTextureApplyIndex) {
    // Psh::CopyFromFilePsh (0089bd60) retains the parsed source version.
    // It publishes compact declaration order, not a sampler-slot-sized array.
    ready_ = true;
    fx_ = std::move(fx);
    samplerNames_ = std::move(samplerNames);
    outputAlphaTextureApplyIndex_ = outputAlphaTextureApplyIndex;
    MwSendMessage(ChangedMessage);
}
