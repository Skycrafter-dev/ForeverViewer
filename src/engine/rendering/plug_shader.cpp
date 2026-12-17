#include <typeinfo>
#include <cstdlib>
#include <cstdio>
#include "engine/rendering/plug_shader.h"
#include <algorithm>
#include <stdexcept>
#include "engine/core/func_shader.h"
#include "engine/core/fast_string.h"

#include "engine/game/material_render_definition.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "engine/resources/system_pack_desc.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/rendering/native_shader_fill_value.h"
#include "engine/rendering/native_shader_geometry.h"
#include "engine/rendering/native_shader_alpha.h"
#include "engine/rendering/native_bitmap_uv.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#include <cmath>
namespace {
AssetAudience ShaderGpuParameterAudience() {
    return AssetAudience({AssetType::PlugShader, AssetType::PlugShaderPass,
                          AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP});
}
const MaterialRenderBitmapDefinition &FinalizationBitmap(const CPlugBitmapApply &layer) {
    const auto *bitmap = layer.Bitmap();
    const auto *definition = bitmap ? bitmap->ReplayRenderDefinition() : nullptr;
    if (definition == nullptr) throw std::logic_error("Shader finalization requires resolved native bitmap metadata");
    return *definition;
}
bool OpacityFormatEligible(const CPlugBitmapApply &layer) {
    if (const auto *bitmap = layer.Bitmap(); bitmap != nullptr && bitmap->Image() != nullptr)
        return (bitmap->Image()->NativeLayout().flags & 0x1cu) >= 0x10u;
    const auto &definition = FinalizationBitmap(layer);
    if (!definition.image || !definition.image->nativeBlendFromOpacityEligible.has_value())
        throw std::logic_error("Shader finalization requires native source-image opacity metadata");
    return *definition.image->nativeBlendFromOpacityEligible;
}
bool OpacityCoverage(const CPlugBitmapApply &layer) {
    if (const auto *bitmap = layer.Bitmap(); bitmap != nullptr && bitmap->Image() != nullptr)
        return (bitmap->NativeFlags()[2] & 0x01000000u) != 0u;
    const auto &definition = FinalizationBitmap(layer);
    if (!definition.archivedFlags54) throw std::logic_error("Shader finalization requires native bitmap flags54");
    return (*definition.archivedFlags54 & 0x01000000u) != 0u;
}
bool IsPrelightBitmap(const CPlugBitmapApply &layer) {
    const auto *bitmap = layer.Bitmap();
    if (bitmap != nullptr && bitmap->Image() != nullptr) {
        const auto *generated = dynamic_cast<const CPlugFileGen *>(bitmap->Image());
        return generated != nullptr && generated->GeneratorKind() == 2u;
    }
    const auto &definition = FinalizationBitmap(layer);
    return definition.fileGen && definition.fileGen->kind == 2u;
}
}
CPlugBitmapAddress::CPlugBitmapAddress(void) = default;
CPlugBitmapAddress::~CPlugBitmapAddress(void) = default;

void CPlugBitmapAddress::CreateBitmapAddress(
        CPlugShader *shader,
        CPlugBitmap *bitmap,
        unsigned long textureCoordinateSet) {
    // Replacement dirties the previous owner and applies the new bitmap's
    // defaults before CreateBitmapAddress installs its new owner (00896b70).
    SetBitmap(bitmap);
    shader_ = shader;
    NativeBitmapUv::SetTexCoordIndex(uvState_, static_cast<u32>(textureCoordinateSet));
    if (shader_ != nullptr) shader_->SetDirty(1, 1);
}

CSystemFid *CPlugBitmapAddress::ImageFid(void) const {
    CPlugBitmap *bitmap = Bitmap();
    return bitmap != nullptr && bitmap->Image() != nullptr
            ? bitmap->Image()->fid
            : nullptr;
}

void CPlugBitmapAddress::SetBumpEnvironmentScale(float scale) {
    bumpEnvironmentScale_ = scale;
}

float CPlugBitmapAddress::BumpEnvironmentScale(void) const {
    return bumpEnvironmentScale_;
}

void CPlugBitmapAddress::SetTexCoordIndex(
        unsigned long textureCoordinateSet) {
    NativeBitmapUv::SetTexCoordIndex(uvState_, static_cast<u32>(textureCoordinateSet));
    if (shader_ != nullptr) {
        shader_->SetDirty(1, 1);
        shader_->CheckGeometryRequirement();
    }
}

unsigned long CPlugBitmapAddress::TextureCoordinateSet(void) const {
    return static_cast<u32>(NativeBitmapUv::TexCoordIndex(uvState_));
}

void CPlugBitmapAddress::SetGenerateUV(u32 mode, bool local) {
    if (mode >= 24u) throw std::invalid_argument("Invalid bitmap UV generation mode");
    if ((uvState_ & 0x1ffu) == (mode | (local ? 0x100u : 0u))) return;
    if (shader_ != nullptr) shader_->SetDirty(1, 1);
    NativeBitmapUv::SetGenerateUV(uvState_, mode, local);
}

u32 CPlugBitmapAddress::UvState(void) const {
    return uvState_;
}

struct CPlugShaderPass::SGpuFxParameters {
    std::vector<CPlugMaterialCustom::SGpuFx> values;
};

CPlugShaderPass::CPlugShaderPass(void) = default;
CPlugShaderPass::~CPlugShaderPass(void) {
    DetachShader();
    SetFileGpu(0u, nullptr);
    SetFileGpu(1u, nullptr);
}

bool CPlugShaderPass::SetFileGpu(unsigned long pipeline, CPlugFileGPU *gpu, std::string *error) {
    if (error) error->clear();
    if (pipeline >= gpu_.size()) {
        if (error) *error = "Invalid shader pipeline index";
        return false;
    }
    auto &current = gpu_[pipeline];
    if (current.Get() == gpu) return true;
    if (gpu != nullptr) {
        if (!gpu->IsReady() && !gpu->Compile(1, error)) {
            archivedRenderState_ |= 0x40000u;
            return false;
        }
        gpu->MwAddReceiver(this);
    }
    if (current) current->MwSubReceiver(this);
    current.MwSetNod(gpu);
    ReplacePlugGpuFx(archivedPipelines_[pipeline], gpu ? &gpu->FxState() : nullptr,
                    gpu != nullptr && gpu->IsReady());
    if (shader_ != nullptr) {
        shader_->MwSendMessage(0x09002000u);
        shader_->SetDirty(1, 1);
    }
    return true;
}

CPlugFileGPU *CPlugShaderPass::FileGpu(unsigned long pipeline) const {
    return gpu_.at(pipeline).Get();
}

PlugGpuFxState &CPlugShaderPass::FxState(unsigned long pipeline) {
    return archivedPipelines_.at(pipeline);
}

const PlugGpuFxState &CPlugShaderPass::FxState(unsigned long pipeline) const {
    return archivedPipelines_.at(pipeline);
}

PlugGpuFxUpdate CPlugShaderPass::FxValueUpdateFromGpu(unsigned long pipeline) {
    const auto *gpu = FileGpu(pipeline);
    const auto result = UpdatePlugGpuFx(FxState(pipeline), gpu ? &gpu->FxState() : nullptr,
                                      gpu != nullptr && gpu->IsReady());
    if (result == PlugGpuFxUpdate::Invalid) {
        throw std::runtime_error("Invalid GPU custom-value migration");
    }
    if (result == PlugGpuFxUpdate::Updated && shader_ != nullptr) {
        shader_->MwSendMessage(0x09002000u);
    }
    return result;
}

CPlugFileGPU *CPlugShaderPass::LoadFileGpuWithParams(
        CSystemFid *source, const std::vector<CMwId> *additionalSkips) {
    CSystemFidParameters parameters(CSystemFidParameters::Empty);
    const auto add = [&](const std::vector<CMwId> &skips) {
        for (const auto &id : skips) {
            // CPlugFileGPU::s_Param_InfluencedClassIds, 00bb4004.
            SPlugGpuParamSkipSampler parameter(id, SPlugGpuParamSkipSampler::EKind::ShaderPass,
                    AssetAudience({AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP}));
            parameters.GetParamValue(parameter);
            parameter.skip = true;
            parameters.AddParam(parameter);
        }
    };
    add(archivedSamplerSkips_);
    if (additionalSkips != nullptr) add(*additionalSkips);
    std::unique_ptr<CSystemFidParameters::Scope> scope;
    if (!archivedSamplerSkips_.empty() || (additionalSkips != nullptr && !additionalSkips->empty()))
        scope = std::make_unique<CSystemFidParameters::Scope>(parameters, 1);
    CMwNod *raw = nullptr;
    // 008c8790 consumes the output even when Import returns zero.
    CSystemArchiveNod::LoadFromFid(raw, source, CSystemArchiveNod::Archive_Default);
    auto *gpu = dynamic_cast<CPlugFileGPU *>(raw);
    // FOREVERVIEWER_TRACE_ARCHIVE_LOAD (diagnostic): a pass program that loads nothing usable.
    if ((raw == nullptr || gpu == nullptr) && std::getenv("FOREVERVIEWER_TRACE_ARCHIVE_LOAD") != nullptr) {
        CFastString name;
        if (auto *file = dynamic_cast<CSystemFidFile *>(source)) file->FileName().GetUtf8(name, 0);
        std::fprintf(stderr, "pass-program %s loaded %s\n", name.String(), raw == nullptr ? "nothing" : typeid(*raw).name());
    }
    if (raw != nullptr && gpu == nullptr) {
        CMwNodRef<CMwNod> abandoned(raw);
        throw std::runtime_error("Shader source did not load a GPU resource");
    }
    return gpu;
}

void CPlugShaderPass::LoadGpuFromFiles(const std::vector<CMwId> *additionalSkips) {
    static const bool trace = std::getenv("FOREVERVIEWER_TRACE_ARCHIVE_LOAD") != nullptr;
    for (unsigned long pipeline = 0u; pipeline < gpu_.size(); ++pipeline) {
        CSystemFid *source = archivedPipelines_[pipeline].source;
        if (source != nullptr) {
            CMwNodRef<CPlugFileGPU> loaded(LoadFileGpuWithParams(source, additionalSkips));
            std::string compileError;
            if (!SetFileGpu(pipeline, loaded.Get(), &compileError) && trace)
                std::fprintf(stderr, "pass-load pass=%p pipeline=%lu compile failed: %s\n", static_cast<void *>(this),
                        pipeline, compileError.c_str());
        } else if (FileGpu(pipeline) == nullptr) {
            continue;
        }
        FxValueUpdateFromGpu(pipeline);
        if (source != nullptr && gpuFxParameters_ != nullptr) ApplyFidParamGpuFxs(pipeline);
    }
}

void CPlugShaderPass::ApplyFidParameters(
        const CSystemFidParameters *currentParameters,
        CSystemFidParameters *collectedParameters,
        CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) {
    CPlug::ApplyFidParameters(currentParameters, collectedParameters, manuallyLoadedFids);
    if (currentParameters == nullptr || collectedParameters == nullptr)
        throw std::invalid_argument("Shader-pass parameters require current and collected containers");
    std::vector<const CPlugMaterialCustom::SGpuFx *> values;
    currentParameters->VisitParameters([&](const auto &parameter) {
        if (parameter.Category() == CSystemFidParameters::SParam::ECategory::GpuFx) {
            const auto *value = dynamic_cast<const CPlugMaterialCustom::SGpuFx *>(&parameter);
            if (value == nullptr) throw std::runtime_error("Unsupported shader-pass GPU parameter");
            values.push_back(value);
        }
    });
    // 008c9010 does not resize or clear the retained collection when empty.
    if (values.empty()) return;
    if (gpuFxParameters_ == nullptr) gpuFxParameters_ = std::make_unique<SGpuFxParameters>();
    gpuFxParameters_->values.resize(values.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        gpuFxParameters_->values[i].CopyFrom(*values[i]);
        collectedParameters->AddParam(*values[i]);
    }
}

void CPlugShaderPass::ApplyFidParamGpuFxs(unsigned long pipeline) {
    const auto *gpu = FileGpu(pipeline);
    if (gpu == nullptr || gpuFxParameters_ == nullptr) return;
    auto &values = FxState(pipeline).values;
    for (const auto &parameter : gpuFxParameters_->values) {
        const auto &loads = gpu->FxState().loads;
        const auto load = std::find_if(loads.begin(), loads.end(), [&](const auto &candidate) {
            return candidate.name == parameter.Id();
        });
        if (load == loads.end() || parameter.IsDefault()) continue;
        const std::size_t offset = load->fields >> 19u;
        const std::size_t count = std::min<std::size_t>(
                ((load->fields >> 3u) & 7u) * ((load->fields >> 9u) & 0x3ffu), parameter.RegisterCount());
        if (offset > values.size() || count > values.size() - offset)
            throw std::runtime_error("Shader-pass GPU parameter exceeds its reflected value storage");
        for (std::size_t i = 0; i < count; ++i) values[offset + i] = parameter.RegisterAt(i);
    }
}

void CPlugShaderPass::OnNodLoaded(void) {
    for (unsigned long pipeline = 0u; pipeline < gpu_.size(); ++pipeline) {
        if (const auto *gpu = FileGpu(pipeline))
            archivedPipelines_[pipeline].source = dynamic_cast<CSystemFidFile *>(gpu->fid);
    }
}

void CPlugShaderPass::SetSourceFid(unsigned long pipeline, CSystemFid *source) {
    archivedPipelines_.at(pipeline).source = source;
}

CSystemFid *CPlugShaderPass::SourceFid(unsigned long pipeline) const {
    return archivedPipelines_.at(pipeline).source;
}

void CPlugShaderPass::SetSamplerSkips(std::vector<CMwId> skips) {
    archivedSamplerSkips_ = std::move(skips);
}

void CPlugShaderPass::MwReceiveMessage(u32 *message, CMwNod *sender, u32 *) {
    if (message != nullptr && *message == CPlugFileGPU::ChangedMessage) {
        FxValueUpdateFromGpu(sender != gpu_[0u].Get());
        if (shader_ != nullptr) shader_->SetDirty(1, 1);
    }
}

void CPlugShaderPass::AttachShader(
        CPlugShader *shader,
        unsigned long passIndex) {
    shader_ = shader;
    passIndex_ = passIndex;
    archivedRenderState_ = (archivedRenderState_ & ~0x3fc00u) |
            ((static_cast<u32>(passIndex) << 10u) & 0x3fc00u);
}

void CPlugShaderPass::DetachShader(void) {
    for (CMwNodRef<CPlugBitmapAddress> &address : bitmapAddresses_) {
        if (address->Shader() == shader_) {
            address->CreateBitmapAddress(
                    nullptr,
                    address->Bitmap(),
                    address->TextureCoordinateSet());
        }
    }
    shader_ = nullptr;
    passIndex_ = 0ul;
}

CPlugShader *CPlugShaderPass::Shader(void) const { return shader_; }

void CPlugShaderPass::AddBitmapAddress(CPlugBitmapAddress *address) {
    if (address == nullptr) {
        return;
    }
    const auto found = std::find_if(
            bitmapAddresses_.begin(),
            bitmapAddresses_.end(),
            [address](const CMwNodRef<CPlugBitmapAddress> &candidate) {
                return candidate.Get() == address;
            });
    if (found == bitmapAddresses_.end()) {
        if (shader_ != nullptr) {
            address->CreateBitmapAddress(
                    shader_, address->Bitmap(), address->TextureCoordinateSet());
        }
        bitmapAddresses_.emplace_back(address);
    }
}

void CPlugShaderPass::RemoveBitmapAddress(CPlugBitmapAddress *address) {
    bitmapAddresses_.erase(
            std::remove_if(
                    bitmapAddresses_.begin(),
                    bitmapAddresses_.end(),
                    [address](const CMwNodRef<CPlugBitmapAddress> &candidate) {
                        return candidate.Get() == address;
                    }),
            bitmapAddresses_.end());
}

const CPlugBitmapAddress *CPlugShaderPass::FirstBitmapAddress(void) const {
    return bitmapAddresses_.empty() ? nullptr : bitmapAddresses_.front().Get();
}

CPlugBitmapAddress *CPlugShaderPass::FirstMutableBitmapAddress(void) {
    return bitmapAddresses_.empty() ? nullptr : bitmapAddresses_.front().Get();
}

unsigned long CPlugShader::SRequirement::TextureCoordinateCount(void) const {
    return renderStateWords_[1u] & 0x0fu;
}

void CPlugShader::SRequirement::SetTextureCoordinateCount(
        unsigned long count) {
    renderStateWords_[1u] = (renderStateWords_[1u] & ~0x0fu) |
                           (static_cast<u32>(count) & 0x0fu);
}

bool CPlugShader::SRequirement::RequiresVertexNormal(void) const {
    return (geometryDeclarations_ & 0x40u) != 0u;
}

void CPlugShader::SRequirement::SetRequiresVertexNormal(bool required) {
    geometryDeclarations_ = (geometryDeclarations_ & ~0x40u) | (required ? 0x40u : 0u);
}

bool CPlugShader::SRequirement::RequiresVertexColor(void) const {
    return (geometryDeclarations_ & 0x200u) != 0u;
}

void CPlugShader::SRequirement::SetRequiresVertexColor(bool required) {
    geometryDeclarations_ = (geometryDeclarations_ & ~0x200u) | (required ? 0x200u : 0u);
}

bool CPlugShader::SRequirement::RequiresFirstTangent(void) const {
    return (geometryDeclarations_ & 0x08000000u) != 0u;
}

void CPlugShader::SRequirement::SetRequiresFirstTangent(bool required) {
    geometryDeclarations_ = (geometryDeclarations_ & ~0x08000000u) | (required ? 0x08000000u : 0u);
}

bool CPlugShader::SRequirement::RequiresSecondTangent(void) const {
    return (geometryDeclarations_ & 0x20000000u) != 0u;
}

void CPlugShader::SRequirement::SetRequiresSecondTangent(bool required) {
    geometryDeclarations_ = (geometryDeclarations_ & ~0x20000000u) | (required ? 0x20000000u : 0u);
}

u32 CPlugShader::SRequirement::GeometryDeclarations(void) const {
    return geometryDeclarations_;
}

void CPlugShader::SRequirement::SetGeometryDeclarations(u32 declarations) {
    geometryDeclarations_ = declarations;
}

bool CPlugShader::SRequirement::operator==(
        const SRequirement &other) const {
    return HasSameRenderState(other) && geometryDeclarations_ == other.geometryDeclarations_;
}

bool CPlugShader::SRequirement::operator!=(
        const SRequirement &other) const {
    return !(*this == other);
}

bool CPlugShader::SRequirement::HasSameRenderState(
        const SRequirement &other) const {
    return renderStateWords_ == other.renderStateWords_;
}

CPlugShader::CPlugShader(void) {
    requirement_.renderStateWords_ = {0xb003f800u, 0x0000fff0u};
}
CPlugShader::SPass::SPass(const SPass &other) {
    if (other.owned) throw std::logic_error("Copying an archive-owned shader pass is not implemented");
    reference = other.reference;
}
CPlugShader::SPass &CPlugShader::SPass::operator=(const SPass &other) {
    if (owned || other.owned) throw std::logic_error("Copying an archive-owned shader pass is not implemented");
    reference = other.reference;
    return *this;
}
bool CPlugShader::HasOwnedPasses() const {
    return std::any_of(passes_.begin(), passes_.end(), [](const SPass &pass) { return bool(pass.owned); });
}
CPlugShader::CPlugShader(const CPlugShader &other)
    : CPlug(other), requirement_(other.requirement_), passes_(other.passes_),
      archivePassOwnership_(other.archivePassOwnership_),
      archiveFlags_(other.archiveFlags_), visibleId_(other.visibleId_),
      replayRenderDefinition_(other.replayRenderDefinition_) {
    // Retain the pre-existing value-copy API for function-free shaders. Native
    // function/cache cloning has not been qualified and must not silently alias.
    if (other.functionProxy_ || (other.customShaders_ && !other.customShaders_->IsEmpty()))
        throw std::logic_error("Copying a shader function or custom graph is not implemented");
    if (other.customShaders_) customShaders_ = std::make_unique<SShaderCustom>();
}
CPlugShader &CPlugShader::operator=(const CPlugShader &other) {
    if (this == &other) return *this;
    if (functionProxy_ || other.functionProxy_ || HasOwnedPasses() || other.HasOwnedPasses() ||
        (customShaders_ && !customShaders_->IsEmpty()) || (other.customShaders_ && !other.customShaders_->IsEmpty()))
        throw std::logic_error("Copying an owned shader graph is not implemented");
    CPlug::operator=(other);
    requirement_ = other.requirement_;
    passes_ = other.passes_;
    archivePassOwnership_ = other.archivePassOwnership_;
    archiveFlags_ = other.archiveFlags_;
    visibleId_ = other.visibleId_;
    ClearCustomShaders();
    if (other.customShaders_) customShaders_ = std::make_unique<SShaderCustom>();
    replayRenderDefinition_ = other.replayRenderDefinition_;
    return *this;
}
CPlugShader::~CPlugShader(void) {
    SetFuncShader(nullptr);
    ClearCustomShaders();
    ClearPasses(true);
}

CPlugShader::SShaderCustom::~SShaderCustom() {
    // 0086e360/0046bd50 release backwards without clearing earlier raw slots.
    for (std::size_t index = shaders.size(); index != 0u;)
        if (auto *shader = shaders[--index]) shader->MwRelease();
}
bool CPlugShader::SShaderCustom::IsEmpty() const {
    return std::all_of(shaders.begin(), shaders.end(), [](const auto *shader) { return shader == nullptr; });
}
void CPlugShader::ClearCustomShaders() {
    // Child release observers can still see the container (0086e470).
    delete customShaders_.get();
    customShaders_.release();
}
bool CPlugShader::HasCustomShaders() const { return customShaders_ != nullptr; }
CPlugShader *CPlugShader::CustomShader(u32 renderPath) const {
    return customShaders_ && renderPath < customShaders_->shaders.size() ? customShaders_->shaders[renderPath] : nullptr;
}
u32 CPlugShader::CustomShaderCreationMask() const { return customShaders_ ? customShaders_->creationMask : 0u; }

CPlugShader::SRequirement &CPlugShader::Requirement(void) {
    return requirement_;
}

const CPlugShader::SRequirement &CPlugShader::Requirement(void) const {
    return requirement_;
}

void CPlugShader::AddPass(CPlugShaderPass *pass) {
    if (pass == nullptr) {
        return;
    }
    const auto found = std::find_if(
            passes_.begin(),
            passes_.end(),
            [pass](const SPass &candidate) {
                return candidate.Get() == pass;
            });
    if (found == passes_.end()) {
        pass->AttachShader(this, static_cast<unsigned long>(passes_.size()));
        passes_.emplace_back(pass);
        SetDirty(1, 1);
    }
}

unsigned long CPlugShader::GetPassToRenderCount(void) const {
    return static_cast<unsigned long>(passes_.size());
}

const CPlugShaderPass *CPlugShader::GetPassToRender(
        unsigned long index) const {
    return index < passes_.size() ? passes_[index].Get() : nullptr;
}

void CPlugShader::CheckGeometryRequirement(void) {
    // 0086dd80: all passes contribute declarations, but the first vertex GPU
    // alone selects programmable versus fixed-function bitmap handling.
    requirement_.SetTextureCoordinateCount(0u);
    requirement_.SetGeometryDeclarations(1u);
    for (const auto &pass : passes_) {
        auto *vertex = pass->FileGpu(0u);
        if (vertex == nullptr) continue;
        if ((vertex->Geometry().inputs & 1u) == 0u) vertex->Compile(1, nullptr);
        requirement_.SetGeometryDeclarations(requirement_.GeometryDeclarations() | vertex->Geometry().inputs);
    }
    const u32 gpuCount = PlugVDclsTexCoordCount(requirement_.GeometryDeclarations());
    const auto *vertex = passes_.empty() ? nullptr : passes_.front()->FileGpu(0u);
    if (GetBitmapAdrToRenderCount() == 0u && vertex == nullptr) return;
    const u32 count = GetBitmapAdrToRenderCount();
    for (u32 i = 0u; i < count; ++i) {
        const auto *address = GetBitmapAdrToRenderFromId(i);
        if (address == nullptr) continue;
        const auto source = NativeBitmapUv::Source(address->UvState());
        if (vertex == nullptr && (source == 2u || source == 3u)) requirement_.SetRequiresVertexNormal(true);
        const auto index = NativeBitmapUv::TexCoordIndex(address->UvState());
        if (index >= static_cast<std::int32_t>(RequiredTexCoordCount()))
            requirement_.SetTextureCoordinateCount(static_cast<u32>(index) + 1u);
    }
    if (vertex != nullptr) {
        if (count != 0u && gpuCount == RequiredTexCoordCount()) return;
        for (u32 i = 0u; i < count; ++i) {
            auto *address = GetBitmapAdrToRenderFromId(i);
            if (address == nullptr) continue;
            const u32 index = static_cast<u32>(NativeBitmapUv::TexCoordIndex(address->UvState()));
            // The second comparison is unsigned. SetTexCoordIndex re-enters
            // this method through its owner, even when the index is unchanged.
            if (index != 0xffffffffu && (index >= gpuCount || index == RequiredTexCoordCount() - 1u))
                address->SetTexCoordIndex(gpuCount - 1u);
        }
        requirement_.SetTextureCoordinateCount(gpuCount);
    } else {
        for (u32 i = 0u; i < RequiredTexCoordCount(); ++i)
            requirement_.SetGeometryDeclarations(requirement_.GeometryDeclarations() | (0x800u << (2u * i)));
    }
}

std::array<u32, 2> CPlugShader::Blending(void) const { return {1u, 0u}; }

void CPlugShader::ComputeRequireAlphaBlending(void) {
    auto &words = requirement_.renderStateWords_;
    if ((words[0] & 0x100u) == 0u) return;
    const auto blend = Blending();
    words[0] = NativeShaderAlpha::Base(words[0], words[1], blend[0], blend[1]);
}

void CPlugShader::OnNodLoaded(void) {
    CPlug::OnNodLoaded();
    requirement_.renderStateWords_[0] &= ~0x40000000u;
    visibleId_ = (visibleId_ & ~1u) | ((~(visibleId_ >> 2u)) & 1u);
    if (dynamic_cast<CPlugShaderApply *>(this) == nullptr) {
        for (std::size_t i = 0; i < passes_.size(); ++i) {
            passes_[i]->AttachShader(this, i);
            passes_[i]->LoadGpuFromFiles();
        }
    }
    CheckGeometryRequirement();
    archiveFlags_ = requirement_.renderStateWords_[1];
    ComputeRequireAlphaBlending();
    requirement_.renderStateWords_[0] |= 0x8000u;
    SetDirty(1, 1);
    if (auto *function = GetFuncShader()) function->ConvertOldChunks(*this);
}

u32 CPlugShader::GetBitmapAdrToRenderCount(void) const {
    // Compatibility view for pass-backed bitmap users. The native ShaderApply
    // archive graph remains guarded until its sampler collection is loaded.
    return GetRenderBeforeCount();
}

CPlugBitmapAddress *CPlugShader::GetBitmapAdrToRenderFromId(u32 index) {
    return GetRenderBeforeAt(index);
}

u32 CPlugShader::FindLayerIndexByName(const CMwId &name) {
    const auto count = GetBitmapAdrToRenderCount();
    for (u32 i = 0; i < count; ++i) {
        const auto *layer = GetBitmapAdrToRenderFromId(i);
        if (layer != nullptr && layer->SamplerName() == name) return i;
    }
    return UINT32_MAX;
}

u32 CPlugShader::FindLayerIndexByName(const CFastString &name) {
    const auto count = GetBitmapAdrToRenderCount();
    for (u32 i = 0; i < count; ++i) {
        CFastString candidate;
        if (!GetLayerName(i, candidate)) continue;
        if (candidate.Length() == name.Length() && candidate.CompareNoCase(name.Param(), 0) == 0) return i;
    }
    return UINT32_MAX;
}

bool CPlugShader::GetLayerName(u32 index, CFastString &name) {
    const auto *layer = GetBitmapAdrToRenderFromId(index);
    if (layer == nullptr) return false;
    layer->SamplerName().GetName(name);
    return true;
}

void CPlugShader::SetFuncShader(CFuncShader *function) {
    if (function != nullptr) {
        if (functionProxy_) functionProxy_->SetFuncShader(function);
        else functionProxy_ = std::make_unique<CFuncShaderProxy>(function);
    } else {
        delete functionProxy_.get();
        functionProxy_.release();
    }
}

CFuncShader *CPlugShader::GetFuncShader(void) const {
    return functionProxy_ ? functionProxy_->function.Get() : nullptr;
}

void CPlugShaderGeneric::CheckGeometryRequirement(void) {
    CPlugShader::CheckGeometryRequirement();
    const auto *pass = GetPassToRender(0u);
    const auto *vertex = pass == nullptr ? nullptr : pass->FileGpu(0u);
    if (vertex != nullptr && !vertex->IsFixedFunction()) return;
    const auto &diffuse = material_.diffuseColor;
    Requirement().SetGeometryDeclarations(Requirement().GeometryDeclarations() |
            NativeShaderGeometry::MaterialDeclarations(archivedMaterialFlags_, diffuse.x, diffuse.y, diffuse.z));
}

void CPlugShader::ClearPasses(bool detachOwned) {
    // Native DeleteAll keeps the count and raw slots visible to every child
    // destructor. AddPass's pre-existing reference ownership stays separate.
    for (auto &pass : passes_) {
        if (pass.owned) {
            if (detachOwned) pass->DetachShader();
            delete pass.owned.get();
        } else if (pass.reference) pass->DetachShader();
    }
    for (auto &pass : passes_) pass.owned.release();
    passes_.clear();
}
void CPlugShader::RemovePasses(void) {
    ClearPasses(false);
    if (!archivePassOwnership_) SetDirty(1, 1);
}

u32 CPlugShader::RequiredTexCoordCount(void) const {
    return static_cast<u32>(requirement_.TextureCoordinateCount());
}

bool CPlugShader::RequiresVertexNormal(void) const {
    return requirement_.RequiresVertexNormal();
}

bool CPlugShader::RequiresVertexColor(void) const {
    return requirement_.RequiresVertexColor();
}

bool CPlugShader::RequiresFirstTangent(void) const {
    return requirement_.RequiresFirstTangent();
}

bool CPlugShader::RequiresSecondTangent(void) const {
    return requirement_.RequiresSecondTangent();
}

bool CPlugShader::RequiresShadowTexCoords(void) const {
    return RequiresFirstTangent();
}

bool CPlugShader::RequiresLightTexCoords(void) const {
    return RequiresSecondTangent();
}

bool CPlugShader::RequiresGeneratedTexCoords(void) const {
    return RequiresShadowTexCoords() || RequiresLightTexCoords();
}

u32 CPlugShader::GetRenderBeforeCount(void) const {
    return static_cast<u32>(GetPassToRenderCount());
}

const CPlugBitmapAddress *CPlugShader::RenderBeforeAddress(u32 index) const {
    if (const auto *apply = dynamic_cast<const CPlugShaderApply *>(this)) return apply->GetLayer(index);
    const CPlugShaderPass *pass = GetPassToRender(index);
    return pass != nullptr ? pass->FirstBitmapAddress() : nullptr;
}

CPlugBitmapAddress *CPlugShader::GetRenderBeforeAt(u32 index) {
    if (index >= passes_.size()) {
        return nullptr;
    }
    return passes_[index]->FirstMutableBitmapAddress();
}

int CPlugShader::RenderBeforeEntryMatchesPackDesc(
        u32 index,
        const CSystemPackDesc &packDesc) const {
    const CPlugBitmapAddress *address = RenderBeforeAddress(index);
    return address != nullptr && packDesc.ReferencesFid(address->ImageFid());
}

void CPlugShader::SetDirty(int dirty, int visionDirty) {
    auto &flags = requirement_.renderStateWords_[0];
    flags = (flags & ~0x30000u) | (dirty != 0 ? 0x10000u : 0u) | (visionDirty != 0 ? 0x20000u : 0u);
}

bool CPlugShader::IsDirty(void) const {
    return (requirement_.renderStateWords_[0] & 0x10000u) != 0u;
}

bool CPlugShader::IsVisionDirty(void) const {
    return (requirement_.renderStateWords_[0] & 0x20000u) != 0u;
}

void CPlugShader::ApplyFidParameters(
        const CSystemFidParameters *currentParameters,
        CSystemFidParameters *collectedParameters,
        CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) {
    CPlug::ApplyFidParameters(currentParameters, collectedParameters, manuallyLoadedFids);
    if (currentParameters == nullptr || collectedParameters == nullptr)
        throw std::invalid_argument("Shader parameters require current and collected containers");
    CPlugMaterialCustom::SParamShaderFlags parameter;
    currentParameters->GetParamValue(parameter);
    collectedParameters->AddParam(parameter);
    auto &words = requirement_.renderStateWords_;
    if (!parameter.IsDefault()) {
        const auto values = TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Encode(parameter);
        const u32 controls = values[0];
        if ((controls & 1u) != 0u) {
            const u32 mask = values[2] & 0xffffu;
            visibleId_ = (visibleId_ & ~mask) | ((values[2] >> 16u) & mask);
        }
        words[1] = (words[1] & ~0x10000u) | ((controls << 15u) & 0x10000u);
        const u32 mask = ((controls & 0x10000000u) ? 0x03f80000u : 0u) |
                ((controls & 4u) ? 0x400u : 0u) | ((controls & 8u) ? 0x2000u : 0u) |
                ((controls & 0x20u) ? 0x40000000u : 0u) | ((controls & 0x40u) ? 0x200u : 0u) |
                ((controls & 0x80u) ? 0x80000000u : 0u);
        words[0] = (words[0] & ~mask) | (values[3] & mask);
        const u32 secondaryMask = ((controls & 0x10u) ? 0xfff0u : 0u) |
                ((controls & 0x200u) ? 0x40000u : 0u);
        words[1] = (words[1] & ~secondaryMask) | (values[4] & secondaryMask);
    }
    CSystemFidParameters::SParam_Id fill(CMwId::CreateFromLocalName("FillValue"), 0u,
                                         ShaderGpuParameterAudience(), 0);
    currentParameters->GetParamValue(fill);
    collectedParameters->AddParam(fill);
    const bool changed = ((words[1] & 0x20000u) != 0u) != (fill.value != 0u);
    words = ApplyNativeShaderFillValueParameter(words[0], words[1], fill.value);
    archiveFlags_ = words[1];
    if (changed) SetDirty(1, 1);
    CPlugMaterialCustom::SParamFuncShader functions;
    currentParameters->GetParamValue(functions);
    collectedParameters->AddParam(functions);
    const auto functionCount = functions.Fids().size();
    for (std::size_t i = 0; i < functionCount; ++i) {
        auto *incoming = functions.LoadFunction(i);
        if (incoming == nullptr)
            throw std::logic_error("Native function override requires a loaded function");
        const auto names = incoming->LayerNames();
        auto *current = GetFuncShader();
        // 00870170 removes old bindings before validating the incoming layers.
        for (const auto &name : names) {
            if (current == nullptr) break;
            CFuncShader::RemoveByLayerName_IsLayerFound(current, CMwId::CreateFromLocalName(name.c_str()));
        }
        for (const auto &name : names) {
            if (FindLayerIndexByName(CFastString(SStringParam(name))) == UINT32_MAX) incoming = nullptr;
        }
        if (current == nullptr) {
            SetFuncShader(incoming);
        } else if (incoming != nullptr) {
            if (auto *group = dynamic_cast<CFuncShaders *>(current)) {
                if (group == incoming) throw std::logic_error("Function override would create a recursive graph");
                group->AddFuncShader(incoming);
            } else {
                auto combined = std::make_unique<CFuncShaders>();
                combined->AddFuncShader(current);
                combined->AddFuncShader(incoming);
                SetFuncShader(combined.get());
                combined.release();
            }
        }
    }
    // 00870170 reports bound GPU FIDs, not the pass's archived source FIDs.
    for (const auto &pass : passes_) {
        for (unsigned long stage = 0; stage < 2; ++stage) {
            const auto *gpu = pass->FileGpu(stage);
            if (gpu != nullptr && gpu->fid != nullptr)
                manuallyLoadedFids.push_back({gpu->fid, 0u});
        }
    }
}

namespace {
bool ShaderPassCanParameterize(const CPlugShaderPass *pass, const CMwId &parameter, bool vertexOnly = false) {
    if (pass == nullptr) return false;
    const auto *vertex = pass->FileGpu(0u);
    const auto *pixel = pass->FileGpu(1u);
    const bool vertexCan = vertex != nullptr && vertex->CanFidParameterize(parameter);
    const bool pixelCan = pixel != nullptr && pixel->CanFidParameterize(parameter);
    return vertexCan && (vertexOnly || pixelCan);
}
}

bool CPlugShader::ParamId_CanParameterize(const CMwId &parameter) const {
    if (GetPassToRenderCount() != 1u ||
        (parameter == CMwId::CreateFromLocalName("LightFromMap") && (VisibleId() & 0x1000u) == 0u))
        return false;
    return ShaderPassCanParameterize(GetPassToRender(0u), parameter,
                                     parameter == CMwId::CreateFromLocalName("PlaneDToAlpha"));
}

bool CPlugShader::ParamId_CanShadow(void) const {
    const auto count = GetPassToRenderCount();
    return CPlugMaterial::SupportedDevice().device >= PlugRenderDevice_PC3 && count != 0u &&
            ShaderPassCanParameterize(GetPassToRender(count - 1u), CMwId::CreateFromLocalName("Shadow"));
}

bool CPlugShader::ParamId_CanShadowMask(void) const {
    return CPlugMaterial::SupportedDevice().device >= PlugRenderDevice_PC3 && GetPassToRenderCount() == 1u &&
            ShaderPassCanParameterize(GetPassToRender(0u), CMwId::CreateFromLocalName("ShadowMask"));
}

bool CPlugShader::ParamId_CanProject(void) const {
    return CPlugMaterial::SupportedDevice().device >= PlugRenderDevice_PC3 && GetPassToRenderCount() == 1u &&
            ShaderPassCanParameterize(GetPassToRender(0u), CMwId::CreateFromLocalName("Projector"));
}

void CPlugShader::SetArchiveFlags(u32 flags) {
    archiveFlags_ = flags;
}

u32 CPlugShader::ArchiveFlags(void) const {
    return archiveFlags_;
}

void CPlugShader::SetVisibleId(u32 visibleId) {
    visibleId_ = visibleId;
}

u32 CPlugShader::VisibleId(void) const {
    return visibleId_;
}

void CPlugShader::SetReplayRenderDefinition(
        const MaterialRenderDefinition &definition) {
    replayRenderDefinition_ =
            std::make_shared<const MaterialRenderDefinition>(definition);
    SetArchiveFlags(definition.ShaderFlags());
    SetVisibleId(definition.EffectiveShaderVisibleId().value_or(definition.ShaderVisibleId()));
}

void CPlugShader::SetReplayRenderDefinition(std::shared_ptr<const MaterialRenderDefinition> definition) {
    if (!definition) return;
    SetArchiveFlags(definition->ShaderFlags());
    SetVisibleId(definition->EffectiveShaderVisibleId().value_or(definition->ShaderVisibleId()));
    replayRenderDefinition_ = std::move(definition);
}

const MaterialRenderDefinition *CPlugShader::ReplayRenderDefinition(void) const {
    return replayRenderDefinition_.get();
}

CPlugBitmapRender *CPlugShader::FindBitmapRenderByClassId(
        unsigned long classId,
        CPlugBitmap **outBitmap,
        CPlugBitmapAddress **outAddress) {
    for (u32 layerIndex = 0u;
         layerIndex < GetRenderBeforeCount(); ++layerIndex) {
        CPlugBitmapAddress *address = GetRenderBeforeAt(layerIndex);
        CPlugBitmap *bitmap = address != nullptr ? address->Bitmap() : nullptr;
        CPlugBitmapRender *render =
                bitmap != nullptr &&
                        bitmap->PixelUpdateKind() ==
                                CPlugBitmap::PixelUpdate_Render
                ? bitmap->RenderPayload()
                : nullptr;
        if (render == nullptr || !render->MwIsKindOf(classId)) {
            continue;
        }
        if (outBitmap != nullptr) {
            *outBitmap = bitmap;
        }
        if (outAddress != nullptr) {
            *outAddress = address;
        }
        return render;
    }
    return nullptr;
}

CPlugShaderGeneric::CPlugShaderGeneric(void) = default;
CPlugShaderGeneric::~CPlugShaderGeneric(void) = default;

void CPlugShaderGeneric::SetMaterial(const SMaterial &material) {
    material_ = material;
    SetDirty(1, 1);
}

const CPlugShaderGeneric::SMaterial &CPlugShaderGeneric::Material(void) const {
    return material_;
}

bool CPlugShaderGeneric::ParamId_CanPreLightV(void) const {
    if (const auto *pass = GetPassToRender(0u)) {
        if (const auto *vertex = pass->FileGpu(0u))
            return vertex->CanFidParameterize(CMwId::CreateFromLocalName("PreLightV"));
    }
    // 008e7ce0 uses relative tolerance. Against zero its interval is exactly
    // zero; the x87 unordered branches also count NaNs as unequal.
    const auto nonzero = [](float x, float y, float z) {
        return !(x == 0.0f && y == 0.0f && z == 0.0f);
    };
    return ((archivedMaterialFlags_ & 1u) != 0u &&
            nonzero(material_.classicLighting.x, material_.classicLighting.y, material_.classicLighting.z)) ||
           ((archivedMaterialFlags_ & 4u) != 0u &&
            nonzero(material_.diffuseColor.x, material_.diffuseColor.y, material_.diffuseColor.z));
}

void CPlugShaderGeneric::ApplyFidParameters(
        const CSystemFidParameters *currentParameters,
        CSystemFidParameters *collectedParameters,
        CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) {
    CPlugShader::ApplyFidParameters(currentParameters, collectedParameters, manuallyLoadedFids);
    if (!ParamId_CanPreLightV()) return;
    CSystemFidParameters::SParam_Id prelight(CMwId::CreateFromLocalName("PreLightV"), 0u,
                                             ShaderGpuParameterAudience(), 0);
    currentParameters->GetParamValue(prelight);
    collectedParameters->AddParam(prelight);
    if (prelight.value == 0u) return;
    // SetLighting(0,0), then SetEmissive(0,zero,0). Disabling emission keeps
    // its stored color. Diffuse also retains sub-epsilon RGB when unchanged.
    if ((archivedMaterialFlags_ & 5u) != 0u) {
        archivedMaterialFlags_ &= ~5u;
        SetDirty(1, 1);
    }
    if ((archivedMaterialFlags_ & 0x60u) != 0u) {
        archivedMaterialFlags_ &= ~0x60u;
        SetDirty(1, 1);
    }
    auto &diffuse = material_.diffuseColor;
    if (std::fabs(diffuse.x) < 0.00001f && std::fabs(diffuse.y) < 0.00001f &&
        std::fabs(diffuse.z) < 0.00001f) {
        if (diffuse.w != 1.0f) {
            diffuse.w = 1.0f;
            SetDirty(IsDirty(), 1);
        }
    } else {
        diffuse = {0.0f, 0.0f, 0.0f, 1.0f};
        SetDirty(1, 1);
    }
}

namespace {
CPlugBitmap *applyDefaultBitmap = nullptr;
struct ApplyDefaultBitmap final : CPlugBitmap {
    ~ApplyDefaultBitmap() override { applyDefaultBitmap = nullptr; }
};
CPlugBitmap *DefaultApplyBitmap() {
    if (applyDefaultBitmap != nullptr) return applyDefaultBitmap;
    auto bitmap = std::make_unique<ApplyDefaultBitmap>();
    bitmap->GenerateChecker(0u);
    // 00844650 defaults, followed by 00845e20 SetImage/SetDirty(1).
    MaterialRenderBitmapDefinition definition;
    definition.bitmapClassId = TMNF_CLASS_CPlugBitmap;
    definition.archivedFlags4c = 0x15d00000u | 0x40000u;
    definition.archivedFlags50 = 0x1e440003u;
    definition.archivedFlags54 = 0x02000a00u;
    definition.fileGen.emplace();
    definition.fileGen->integerParameters = {0u};
    auto image = std::make_shared<MaterialRenderImageDefinition>();
    image->width = 2u; image->height = 2u;
    image->nativeBlendFromOpacityEligible = false; // GenChecker(0): native RGB8, flags 0x800d.
    const auto &rgb = bitmap->Image()->PixelBytes();
    for (std::size_t i = 0; i < rgb.size(); i += 3u)
        image->rgbaPixels.insert(image->rgbaPixels.end(), {rgb[i], rgb[i + 1u], rgb[i + 2u], 255u});
    definition.image = std::move(image);
    bitmap->SetReplayRenderDefinition(definition);
    applyDefaultBitmap = bitmap.release();
    return applyDefaultBitmap;
}
}
namespace { thread_local const u32 *currentShadowQuality = nullptr; }
CPlugShaderApply::ShadowQualityScope::ShadowQualityScope(u32 quality)
    : quality_(quality), previous_(currentShadowQuality) { currentShadowQuality = &quality_; }
CPlugShaderApply::ShadowQualityScope::~ShadowQualityScope() { currentShadowQuality = previous_; }
u32 CPlugShaderApply::ShadowQuality() { return currentShadowQuality ? *currentShadowQuality : s_ShadowQuality; }
u32 CPlugShaderApply::s_ShadowQuality = 1u;
CPlugShaderApply::CPlugShaderApply(void) : defaultBitmap_(DefaultApplyBitmap()) {}
CPlugShaderApply::~CPlugShaderApply(void) {
    ClearPasses(false);
    RemoveTextureApplys();
}

CMwNod *CPlugShaderApply::MwNewCPlugShaderApply(void) {
    return new CPlugShaderApply();
}

void CPlugShaderApply::RemoveLayers(void) {
    RemoveTextureApplys();
}

CPlugBitmapApply *CPlugShaderApply::AddTextureApply(CPlugBitmap *bitmap, u32 operation, u32 coordinate) {
    SetDirty(1, 1);
    if (coordinate != 0xffffffffu && coordinate >= RequiredTexCoordCount())
        Requirement().SetTextureCoordinateCount(coordinate + 1u);
    auto layer = std::make_unique<CPlugBitmapApply>();
    layer->CreateBitmapApply(this, bitmap, coordinate, operation, 0u);
    auto *result = layer.get();
    layers_.push_back(std::move(layer));
    return result;
}

void CPlugShaderApply::RemoveTextureApplyAt(u32 index) {
    if (index >= layers_.size()) throw std::out_of_range("Invalid shader layer index");
    // Destruction precedes compaction; callbacks still see the old layer list.
    delete layers_[index].get();
    layers_[index].release();
    layers_.erase(layers_.begin() + index);
    SetDirty(1, 1);
}

void CPlugShaderApply::RemoveTextureApplys(void) {
    // Keep each native array slot intact while its destructor runs.
    for (auto &layer : layers_) delete layer.get();
    for (auto &layer : layers_) layer.release();
    layers_.clear();
    SetDirty(1, 1);
}

CPlugBitmapApply *CPlugShaderApply::GetLayer(u32 index) const {
    return index < layers_.size() ? layers_[index].get() : nullptr;
}

CPlugBitmapApply *CPlugShaderApply::GetTextureApplyOutputAlpha(void) const {
    if (layers_.empty()) return nullptr;
    const auto *pass = GetPassToRender(0u);
    const auto *pixel = pass == nullptr ? nullptr : pass->FileGpu(1u);
    const u32 index = pixel == nullptr ? 0xffffffffu : pixel->OutputAlphaTextureApplyIndex();
    return GetLayer(index < layers_.size() ? index : 0u);
}

std::array<u32, 2> CPlugShaderApply::Blending(void) const {
    return {archivedApplyFields_[0] & 31u, (archivedApplyFields_[0] >> 5u) & 31u};
}

void CPlugShaderApply::ComputeRequireAlphaBlending(void) {
    std::optional<u32> bitmapFlags;
    if (NativeShaderAlpha::NeedsBitmapFlags(archivedApplyFields_[0])) {
        if (const auto *layer = GetTextureApplyOutputAlpha()) {
            const auto *bitmap = layer->Bitmap();
            bitmapFlags = bitmap != nullptr && bitmap->Image() != nullptr
                    ? std::optional<u32>(bitmap->NativeFlags()[0]) : FinalizationBitmap(*layer).archivedFlags4c;
        }
    }
    auto &words = requirement_.renderStateWords_;
    words[0] = NativeShaderAlpha::Apply(words[0], words[1], archivedApplyFields_[0], bitmapFlags);
}

void CPlugShaderApply::SetBlending(u32 source, u32 destination) {
    if (Blending() == std::array<u32, 2>{source, destination}) return;
    auto &apply = archivedApplyFields_[0];
    apply = (apply & ~0x3ffu) | (source & 31u) | ((destination & 31u) << 5u);
    ComputeRequireAlphaBlending(); SetDirty(1, 1);
}

void CPlugShaderApply::SetBlendOpPC2(u32 operation) {
    auto &apply = archivedApplyFields_[0];
    if (((apply >> 10u) & 7u) == operation) return;
    apply = (apply & ~0x1c00u) | ((operation << 10u) & 0x1c00u);
    ComputeRequireAlphaBlending(); SetDirty(1, 1);
}

void CPlugShaderApply::SetBlendFromOpacityMap(bool enabled) {
    auto &apply = archivedApplyFields_[0];
    if (((apply & 0x400000u) != 0u) == enabled) return;
    apply ^= 0x400000u;
    if (enabled) BlendFromOpacityMapUpdate();
    else { SetBlendOpPC2(0u); SetBlending(1u, 0u); }
    SetDirty(1, 1);
}

void CPlugShaderApply::ApplyFidParameters(
        const CSystemFidParameters *currentParameters,
        CSystemFidParameters *collectedParameters,
        CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) {
    CPlugShaderGeneric::ApplyFidParameters(currentParameters, collectedParameters, manuallyLoadedFids);
    CPlugMaterialCustom::SParamShaderFlags parameter;
    currentParameters->GetParamValue(parameter);
    collectedParameters->AddParam(parameter);
    if (!parameter.IsDefault()) {
        const auto values = TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Encode(parameter);
        const u32 controls = values[0];
        if ((controls & 0x100u) != 0u) {
            archivedApplyFields_[0] = (archivedApplyFields_[0] & 0xfbc03fffu) |
                    (((controls & 0x3fc00u) | 0x300000u) << 4u);
            archivedApplyFields_[1] = (archivedApplyFields_[1] & 0xff800000u) |
                    ((controls >> 18u) & 0xffu) | ((values[1] & 0x7fffu) << 8u);
        }
        if ((controls & 0x0c000000u) != 0u)
            archivedApplyFields_[0] = (archivedApplyFields_[0] & 0xffffe000u) | 0x21u;
    }
    const auto value = [&](const char *name) {
        CSystemFidParameters::SParam_Id id(CMwId::CreateFromLocalName(name), 0u, ShaderGpuParameterAudience(), 0);
        currentParameters->GetParamValue(id); collectedParameters->AddParam(id);
        return static_cast<u32>(id.value);
    };
    const auto pixel = [&](u32 index) { return GetPassToRender(index)->FileGpu(1u); };
    const auto configure = [](CPlugBitmapApply &layer, u32 filtering, bool local) {
        layer.SetUseBitmapDefaults(false); layer.SetFiltering(filtering);
        layer.SetTexAddress(2u, 2u, 0u); layer.SetMipMapLodBias(0.0f);
        layer.SetGenerateUV(19u, local);
    };
    const auto layerAt = [&](u32 index, u32 oldCount) {
        return index < oldCount ? GetLayer(index) : AddTextureApply(defaultBitmap_, 1u, UINT32_MAX);
    };
    if (ParamId_CanShadow()) {
        const u32 count = value("Shadow"), oldCount = GetBitmapAdrToRenderCount();
        if (count != 0u) {
            u32 offset = 0u;
            for (u32 p = 0; p + 1u < GetPassToRenderCount(); ++p)
                if (const auto *gpu = pixel(p)) offset += static_cast<u32>(gpu->SamplerNames().size());
            for (u32 i = 0; i < count; ++i) {
                if (i >= 7u) throw std::out_of_range("Native shadow sampler table has seven entries");
                const auto name = CMwId::CreateFromLocalName(("GbxShadow" + std::to_string(i)).c_str());
                const u32 index = pixel(GetPassToRenderCount() - 1u)->FindSamplerIndex(name);
                if (index == UINT32_MAX) break;
                configure(*layerAt(offset + index, oldCount), ShadowQuality() == 1u, true);
            }
        }
    }
    if (ParamId_CanShadowMask()) {
        const u32 count = value("ShadowMask"), oldCount = GetBitmapAdrToRenderCount();
        if (count != 0u) {
            configure(*layerAt(pixel(0u)->FindSamplerIndex(CMwId::CreateFromLocalName("GbxShadowSlopeZ")), oldCount), 1u, false);
            for (u32 i = 0; i < count; ++i) {
                if (i >= 7u) throw std::out_of_range("Native shadow-mask sampler table has seven entries");
                const auto name = CMwId::CreateFromLocalName(("GbxShadowMask" + std::to_string(i)).c_str());
                const u32 index = pixel(0u)->FindSamplerIndex(name);
                if (index == UINT32_MAX) break;
                configure(*layerAt(index, oldCount), 1u, true);
            }
        }
    }
    if (ParamId_CanProject()) {
        const u32 projector = value("Projector"), oldCount = GetBitmapAdrToRenderCount();
        if (projector != 0u)
            configure(*layerAt(pixel(0u)->FindSamplerIndex(CMwId::CreateFromLocalName("Projector")), oldCount),
                      (projector & 0x400u) == 0u, true);
    }
    const auto firstPixelCan = [&](const char *name) {
        if (GetPassToRenderCount() == 0u) return false;
        const auto id = CMwId::CreateFromLocalName(name);
        if (const auto *vertex = GetPassToRender(0u)->FileGpu(0u)) (void)vertex->CanFidParameterize(id);
        return pixel(0u) != nullptr && pixel(0u)->CanFidParameterize(id);
    };
    const auto prune = [&] {
        const auto count = pixel(0u)->SamplerNames().size();
        if (layers_.empty() || count == 0u)
            throw std::logic_error("Native parameter layer pruning would underflow");
        while (layers_.size() > count) RemoveTextureApplyAt(static_cast<u32>(layers_.size() - 1u));
    };
    if (firstPixelCan("Opacity") && value("Opacity") != 0u) { prune(); SetBlendFromOpacityMap(false); }
    for (const auto *name : {"SpecIntens", "LightFromMap"})
        if (ParamId_CanParameterize(CMwId::CreateFromLocalName(name)) && value(name) != 0u)
            SetBlendFromOpacityMap(false);
    if (firstPixelCan("LightOcc")) { value("LightOcc"); prune(); }
    const auto placeholder = CMwId::CreateFromLocalName("Layer ?");
    for (u32 i = 0; i < layers_.size(); ++i) {
        auto &layer = *layers_[i]; layer.shader_ = this;
        if (layer.SamplerName() == placeholder && (layer.SamplerFlags() & 0x400u) != 0u) {
            // 00869e20 appends a single byte, not a decimal layer number.
            const char name[]{'L', 'a', 'y', 'e', 'r', ' ', static_cast<char>((i + 48u) & 0xffu), '\0'};
            layer.SetSamplerName(CMwId::CreateFromLocalName(name));
        }
    }
    if (GetPassToRenderCount() != 0u && pixel(0u) != nullptr) {
        u32 ordinal = 0u;
        for (u32 p = 0; p < GetPassToRenderCount(); ++p) {
            const auto *gpu = pixel(p);
            if (gpu == nullptr) continue;
            for (const auto &name : gpu->SamplerNames()) {
                if (name.IsInvalid()) continue;
                if (ordinal >= layers_.size()) AddTextureApply(defaultBitmap_, 1u, 0u);
                auto &layer = *layers_[ordinal++];
                if ((layer.SamplerFlags() & 0x400u) != 0u) layer.SetSamplerName(name);
            }
        }
    }
}

void CPlugShaderApply::BlendFromOpacityMapUpdate(void) {
    auto &apply = archivedApplyFields_[0];
    if ((apply & 0x400000u) == 0u) return;
    const auto *layer = GetTextureApplyOutputAlpha();
    apply &= ~0x08000000u;
    const bool eligible = layer != nullptr && OpacityFormatEligible(*layer);
    if (eligible && OpacityCoverage(*layer)) apply |= 0x08000000u;
    SetBlendOpPC2(0u);
    SetBlending(eligible ? 4u : 1u, eligible ? 5u : 0u);
}

void CPlugShaderApply::OnNodLoaded(void) {
    visibleId_ &= ~0x1000u;
    std::vector<CMwId> skips;
    if (passes_.size() == 1u) {
        for (const auto &layer : layers_) {
            if (layer->Bitmap() == nullptr) continue;
            if (IsPrelightBitmap(*layer)) skips.push_back(layer->SamplerName());
        }
    }
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        passes_[i]->AttachShader(this, i);
        passes_[i]->LoadGpuFromFiles(&skips);
    }
    if (!passes_.empty()) {
        std::size_t layerIndex = 0;
        bool prefixMatches = true;
        for (std::size_t i = 0; i + 1u < passes_.size() && prefixMatches; ++i) {
            const auto *pixel = passes_[i]->FileGpu(1u);
            if (passes_[i]->FileGpu(0u) == nullptr || pixel == nullptr) { prefixMatches = false; break; }
            for (const auto &name : pixel->SamplerNames()) {
                if (name.IsInvalid()) continue;
                if (layerIndex >= layers_.size()) throw std::logic_error("Native pass prefix exceeds its shader layers");
                auto &layer = *layers_[layerIndex];
                if (layer.SamplerName().IsInvalid()) layer.SetSamplerName(name);
                if (layer.SamplerName() != name) { prefixMatches = false; break; }
                ++layerIndex;
            }
        }
        const auto *pixel = passes_.back()->FileGpu(1u);
        if (prefixMatches && passes_.back()->FileGpu(0u) != nullptr && pixel != nullptr && pixel->Version() >= 0x200u) {
            std::size_t sampler = 0;
            const auto &names = pixel->SamplerNames();
            while (layerIndex < layers_.size()) {
                auto &layer = *layers_[layerIndex];
                while (sampler < names.size() && names[sampler].IsInvalid()) ++sampler;
                if (sampler < names.size() && layer.SamplerName().IsInvalid()) layer.SetSamplerName(names[sampler]);
                if (sampler < names.size() && layer.SamplerName() == names[sampler]) { ++sampler; ++layerIndex; continue; }
                auto *function = GetFuncShader();
                if (function != nullptr) {
                    CFuncShader::RemoveByLayerName_IsLayerFound(function, layer.SamplerName());
                    if (function == nullptr) SetFuncShader(nullptr);
                }
                RemoveTextureApplyAt(layerIndex);
            }
        }
    }
    CPlugShader::OnNodLoaded();
    const auto prelight = CMwId::CreateFromLocalName("PreLightGen");
    const auto prelightTangent = CMwId::CreateFromLocalName("PreLightGenTx");
    for (const auto &layer : layers_) {
        layer->shader_ = this;
        if (layer->SamplerName() == prelight || layer->SamplerName() == prelightTangent) visibleId_ |= 0x1000u;
    }
    const auto apply = archivedApplyFields_[0];
    if ((apply & 0x400000u) != 0u) BlendFromOpacityMapUpdate();
    else if ((apply & 0x3ffu) == 0xa4u && (apply & 0x1c00u) == 0u) {
        const auto *layer = GetTextureApplyOutputAlpha();
        if (layer != nullptr && OpacityFormatEligible(*layer) && OpacityCoverage(*layer))
            archivedApplyFields_[0] = apply | 0x08000000u;
    }
}

u32 CPlugShaderApply::GetBitmapAdrToRenderCount(void) const { return static_cast<u32>(layers_.size()); }
CPlugBitmapAddress *CPlugShaderApply::GetBitmapAdrToRenderFromId(u32 index) { return GetLayer(index); }
u32 CPlugShaderApply::GetRenderBeforeCount(void) const { return GetBitmapAdrToRenderCount(); }
CPlugBitmapAddress *CPlugShaderApply::GetRenderBeforeAt(u32 index) { return GetLayer(index); }

float CPlugShaderApply::DefaultApplyValue(void) const {
    return defaultApplyValue_;
}

unsigned char CPlugShaderApply::PrimaryAlphaReference(void) const {
    return primaryAlphaReference_;
}

unsigned char CPlugShaderApply::SecondaryAlphaReference(void) const {
    return secondaryAlphaReference_;
}

GxBGRAColor CPlugShaderApply::TextureOperationConstant(void) const {
    return textureOperationConstant_;
}
