#include "app/vk/gpu.h"

#include "app/vk/cull.h"

#include <algorithm>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_set>
#include <string>
#include <type_traits>

namespace foreverviewer::vk {

// Uploads above this many bytes inside a frame stage outside its ring.
constexpr VkDeviceSize LargeUploadBytes = 1u << 20u;
// A batched draw's cull record: clip matrix, box center, half extent.
constexpr VkDeviceSize BoundsRecordBytes = 96u;
// The shared staging buffer for uploads outside frames, and how many bytes
// a load batch stages before it is submitted.
constexpr VkDeviceSize StagingChunkBytes = 32u << 20u;
// (FOREVERVIEWER_BATCH_FLUSH_MB=N: N MB; the web driver keeps staging in
// its heap, which a load's peak sizes for good.)
VkDeviceSize BatchFlushBytes() {
    static const VkDeviceSize bytes = [] {
        const char *value = std::getenv("FOREVERVIEWER_BATCH_FLUSH_MB");
        const long megabytes = value != nullptr ? std::atol(value) : 0;
        return static_cast<VkDeviceSize>(megabytes > 0 ? megabytes : 256) << 20u;
    }();
    return bytes;
}

// ----------------------------------------------------------- vertex input

void VertexInputState::Attribute(std::uint32_t location, std::uint32_t binding, VkFormat format,
                                 std::uint32_t offset) {
    for (std::uint32_t index = 0u; index < attributeCount; ++index) {
        if (attributes[index].location == location) {
            attributes[index] = {static_cast<std::uint8_t>(location), static_cast<std::uint8_t>(binding),
                                 static_cast<std::uint16_t>(offset), static_cast<std::uint32_t>(format)};
            return;
        }
    }
    if (attributeCount == MaxVertexAttributes) throw std::runtime_error("Too many vertex attributes");
    attributes[attributeCount++] = {static_cast<std::uint8_t>(location), static_cast<std::uint8_t>(binding),
                                    static_cast<std::uint16_t>(offset), static_cast<std::uint32_t>(format)};
}

void VertexInputState::RemoveAttribute(std::uint32_t location) {
    for (std::uint32_t index = 0u; index < attributeCount; ++index) {
        if (attributes[index].location != location) continue;
        attributes[index] = attributes[--attributeCount];
        attributes[attributeCount] = {};
        return;
    }
}

void VertexInputState::Binding(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset, std::uint32_t stride,
                               bool perInstance) {
    buffers[binding] = buffer;
    offsets[binding] = offset;
    strides[binding] = static_cast<std::uint16_t>(stride);
    if (perInstance) instanceBindings |= static_cast<std::uint16_t>(1u << binding);
    else instanceBindings &= static_cast<std::uint16_t>(~(1u << binding));
    bindingCount = std::max<std::uint8_t>(bindingCount, static_cast<std::uint8_t>(binding + 1u));
}

// ------------------------------------------------------------- DrawState

bool DrawState::Counting() {
    static const bool counting = std::getenv("FOREVERVIEWER_DRAW_STATS") != nullptr;
    return counting;
}

DrawState::ProgramValues &DrawState::Values() {
    if (pendingEnd_ != nullptr) WritePendingEnd();
    if (currentValues_ != nullptr && currentValuesProgram_ == program_->Id()) return *currentValues_;
    // Draws alternate between a few programs: those looked up last first.
    for (const RecentValues &recent : recentValues_) {
        if (recent.program == program_->Id() && recent.values != nullptr && recent.values->epoch == copyEpoch_) {
            currentValues_ = recent.values;
            currentValuesProgram_ = program_->Id();
            return *recent.values;
        }
    }
    auto found = values_.find(program_->Id());
    if (found == values_.end()) {
        ProgramValues values;
        values.bytes = source_ != nullptr ? source_->ValuesOf(*program_) : program_->Defaults();
        values.epoch = copyEpoch_;
        found = values_.emplace(program_->Id(), std::move(values)).first;
        ++valuesTaken_;
        NoteChanged(found->second);
        if (Counting()) ++stats_.valueCopies;
    } else if (found->second.epoch != copyEpoch_) {
        // Values from before the last CopyStateFrom: take the source's again.
        // Parts still equal keep their upload (ring spans hold for the frame).
        ProgramValues &values = found->second;
        const std::vector<std::byte> &from = source_ != nullptr ? source_->ValuesOf(*program_) : program_->Defaults();
        if (values.bytes.size() != from.size()) {
            values.bytes = from;
            values.dirty = 3u;
            ++values.largeVersion;
            values.sharedAll = values.sharedAny = true;
        } else {
            // The constants, the push constants (closing the constants) and
            // the large arrays.
            const std::size_t bounds[] = {0u, std::min<std::size_t>(program_->SmallBytes(), from.size()),
                                          std::min<std::size_t>(program_->LargeOffset(), from.size()), from.size()};
            constexpr std::uint32_t parts[] = {1u, 4u, 2u};
            for (std::uint32_t part = 0u; part < 3u; ++part) {
                const std::size_t first = bounds[part], length = bounds[part + 1u] - first;
                if (length == 0u || std::memcmp(values.bytes.data() + first, from.data() + first, length) == 0) {
                    continue;
                }
                std::memcpy(values.bytes.data() + first, from.data() + first, length);
                values.dirty |= parts[part];
                if (parts[part] == 2u) ++values.largeVersion;
                else values.sharedAll = values.sharedAny = true;
            }
        }
        values.epoch = copyEpoch_;
        values.overlay = false;
        ++valuesTaken_;
        NoteChanged(values);
        if (Counting()) ++stats_.valueCopies;
    }
    currentValues_ = &found->second;
    currentValuesProgram_ = program_->Id();
    recentValues_[recentNext_] = {program_->Id(), &found->second};
    recentNext_ = (recentNext_ + 1u) % recentValues_.size();
    return found->second;
}

void DrawState::UseProgram(const Program *program) {
    AuditWrite(AuditProgram);
    program_ = program;
    desc_.source = program;
    desc_.program = program != nullptr ? program->Id() : 0u;
}

std::byte *DrawState::Slot(const Constant &slot, std::uint32_t element) {
    if (!slot.Valid() || program_ == nullptr || element >= slot.count) return nullptr;
    ProgramValues &values = Values();
    const std::uint32_t offset = slot.offset + element * slot.arrayStride;
    if (offset >= values.bytes.size()) return nullptr;
    return values.bytes.data() + offset;
}

void DrawState::Write(std::byte *at, const void *bytes, std::size_t size) {
    if (StateAudit::On()) AuditWords(static_cast<std::size_t>(at - currentValues_->bytes.data()), size);
    if (resident_ != nullptr) {
        currentValues_->ResidentWritten(static_cast<std::size_t>(at - currentValues_->bytes.data()), size);
    }
    if (capture_ != nullptr) {
        const auto first = static_cast<std::size_t>(at - currentValues_->bytes.data()) / 4u;
        const std::size_t last = first + (size + 3u) / 4u;
        if (captureWritten_.size() * 64u < last) captureWritten_.resize((last + 63u) / 64u, 0u);
        for (std::size_t word = first; word < last; ++word) captureWritten_[word / 64u] |= 1ull << (word % 64u);
    }
    // Only a change makes the block upload again. Values are 4 to 16
    // bytes nearly always: compared (bitwise, as memcmp) and copied inline.
    const auto unchanged = [&](auto words) {
        constexpr std::size_t count = decltype(words)::value;
        std::uint32_t old[count], now[count];
        std::memcpy(old, at, sizeof old);
        std::memcpy(now, bytes, sizeof now);
        std::uint32_t differ = 0u;
        for (std::size_t word = 0u; word < count; ++word) differ |= old[word] ^ now[word];
        if (differ == 0u) return true;
        std::memcpy(at, now, sizeof now);
        return false;
    };
    bool same;
    switch (size) {
    case 4u: same = unchanged(std::integral_constant<std::size_t, 1u>{}); break;
    case 8u: same = unchanged(std::integral_constant<std::size_t, 2u>{}); break;
    case 12u: same = unchanged(std::integral_constant<std::size_t, 3u>{}); break;
    case 16u: same = unchanged(std::integral_constant<std::size_t, 4u>{}); break;
    default:
        same = std::memcmp(at, bytes, size) == 0;
        if (!same) std::memcpy(at, bytes, size);
        break;
    }
    if (same) return;
    const auto offset = static_cast<std::size_t>(at - currentValues_->bytes.data());
    if (currentValues_->overlay) currentValues_->Touch(offset, size);
    MarkChanged(*currentValues_, offset, size);
}

void DrawState::NoteChanged(ProgramValues &values) {
    ++values.version;
    if (trackChanges_ && !values.listed) {
        values.listed = true;
        changedPrograms_.push_back(program_->Id());
    }
}

void DrawState::NoteWritten(ProgramValues &values, std::uint32_t id) {
    if (values.writeEpoch == copyEpoch_) return;
    values.writeEpoch = copyEpoch_;
    if (writtenEpoch_ != copyEpoch_) {
        written_.clear();
        writtenEpoch_ = copyEpoch_;
    }
    written_.push_back(id);
}

void DrawState::MarkChanged(ProgramValues &values, std::size_t offset, std::size_t size) {
    NoteChanged(values);
    NoteWritten(values, program_->Id());
    // The parts the bytes reach: the constants, the push constants that
    // close them, the large arrays.
    const std::size_t small = program_->SmallBytes(), large = program_->LargeOffset(), end = offset + size;
    if (offset < small) values.dirty |= 1u;
    if (offset < large && end > small) values.dirty |= 4u;
    if (offset < large && program_->Instanced()) {
        // Words outside the instanced uniforms end instance-record runs
        // where they differ (see SharedUnchanged).
        const auto first = static_cast<std::uint32_t>(offset);
        const auto bytes = static_cast<std::uint32_t>(std::min(end, large) - offset);
        if (!program_->InstanceWords(first, bytes)) values.SharedWritten(*program_, first, bytes);
    }
    if (end > large) {
        values.dirty |= 2u;
        ++values.largeVersion;
    }
}

void DrawState::Set(const Constant &slot, float value) { SetFloats(slot, &value, 1u); }
void DrawState::Set(const Constant &slot, float x, float y) {
    const float values[] = {x, y};
    SetFloats(slot, values, 2u);
}
void DrawState::Set(const Constant &slot, float x, float y, float z) {
    const float values[] = {x, y, z};
    SetFloats(slot, values, 3u);
}
void DrawState::Set(const Constant &slot, float x, float y, float z, float w) {
    const float values[] = {x, y, z, w};
    SetFloats(slot, values, 4u);
}
void DrawState::Set(const Constant &slot, int value) { SetInts(slot, &value, 1u); }
void DrawState::Set(const Constant &slot, int x, int y) {
    const std::int32_t values[] = {x, y};
    SetInts(slot, values, 2u);
}
void DrawState::Set(const Constant &slot, int x, int y, int z, int w) {
    const std::int32_t values[] = {x, y, z, w};
    SetInts(slot, values, 4u);
}
void DrawState::SetUnsigned(const Constant &slot, std::uint32_t value) {
    SetInts(slot, reinterpret_cast<const std::int32_t *>(&value), 1u);
}
void DrawState::SetUnsigned(const Constant &slot, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t values[] = {x, y};
    SetInts(slot, reinterpret_cast<const std::int32_t *>(values), 2u);
}

void DrawState::SetFloats(const Constant &slot, const float *values, std::uint32_t components,
                          std::uint32_t count, std::uint32_t firstElement) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    if (!slot.Valid()) return;
    // A float written to an int or bool uniform, as glUniform1f can't; the
    // renderer always matches types, so this only guards bools set as 0/1.
    const bool integer = slot.type == ConstantType::Int || slot.type == ConstantType::Bool ||
            slot.type == ConstantType::UInt || slot.type == ConstantType::IVec2 ||
            slot.type == ConstantType::IVec3 || slot.type == ConstantType::IVec4;
    for (std::uint32_t element = 0u; element < count; ++element) {
        std::byte *at = Slot(slot, firstElement + element);
        if (at == nullptr) return;
        if (integer) {
            for (std::uint32_t component = 0u; component < components; ++component) {
                const std::int32_t value = static_cast<std::int32_t>(values[element * components + component]);
                Write(at + component * 4u, &value, 4u);
            }
        } else {
            Write(at, values + element * components, components * sizeof(float));
        }
    }
}

void DrawState::SetInts(const Constant &slot, const std::int32_t *values, std::uint32_t components,
                        std::uint32_t count, std::uint32_t firstElement) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    if (!slot.Valid()) return;
    const bool boolean = slot.type == ConstantType::Bool;
    for (std::uint32_t element = 0u; element < count; ++element) {
        std::byte *at = Slot(slot, firstElement + element);
        if (at == nullptr) return;
        for (std::uint32_t component = 0u; component < components; ++component) {
            std::int32_t value = values[element * components + component];
            if (boolean) value = value != 0 ? 1 : 0;
            Write(at + component * 4u, &value, 4u);
        }
    }
}

namespace {

}  // namespace

void DrawState::WriteMatrix(std::byte *at, const float *values, std::uint32_t size, bool transpose) {
    for (std::uint32_t column = 0u; column < size; ++column) {
        float out[4]{};
        for (std::uint32_t row = 0u; row < size; ++row) {
            out[row] = transpose ? values[row * size + column] : values[column * size + row];
        }
        Write(at + column * 16u, out, size * sizeof(float));
    }
}

void DrawState::SetMatrix4(const Constant &slot, const float *values, std::uint32_t count, bool transpose) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (std::byte *at = Slot(slot, element)) WriteMatrix(at, values + element * 16u, 4u, transpose);
    }
}

void DrawState::SetMatrix3(const Constant &slot, const float *values, std::uint32_t count, bool transpose) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (std::byte *at = Slot(slot, element)) WriteMatrix(at, values + element * 9u, 3u, transpose);
    }
}

void DrawState::SetMatrix2(const Constant &slot, const float *values, std::uint32_t count, bool transpose) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (std::byte *at = Slot(slot, element)) WriteMatrix(at, values + element * 4u, 2u, transpose);
    }
}

void DrawState::Get(const Constant &slot, float *values, std::uint32_t components) const {
    std::fill(values, values + components, 0.0f);
    if (!slot.Valid() || program_ == nullptr) return;
    const std::vector<std::byte> &bytes = ValuesOf(*program_);
    if (slot.offset + components * 4u > bytes.size()) return;
    std::memcpy(values, bytes.data() + slot.offset, components * sizeof(float));
}

std::uint32_t DrawState::TextureIndex(TextureId id, const SamplerDesc *sampling) {
    if (id == 0u || !gpu_.IsTexture(id)) return TextureTable::Unbound;
    Texture &texture = gpu_.Tex(id);
    SamplerDesc desc = sampling != nullptr ? *sampling : texture.sampling;
    // GL samples from TEXTURE_BASE_LEVEL (the view starts there) up to
    // TEXTURE_MAX_LEVEL (a LOD clamp relative to that base).
    const std::uint32_t levels = texture.image->Desc().mipLevels;
    const std::uint32_t base = std::min(texture.baseLevel, levels - 1u);
    desc.maxLod = std::min(desc.maxLod, static_cast<float>(std::min(texture.maxLevel, levels - 1u) - base));
    if (levels - base <= 1u) desc.maxLod = std::min(desc.maxLod, 0.0f);
    const VkImageView view = texture.srgb && texture.image->SrgbView() != VK_NULL_HANDLE
            ? texture.image->SrgbView() : texture.image->LevelsView(base);
    const auto find = [&](std::uint32_t count) -> std::optional<std::uint32_t> {
        for (std::uint32_t entry = 0u; entry < count; ++entry) {
            const Texture::TableEntry &known = texture.entries[entry];
            if (known.view == view && known.sampling == desc) return known.index;
        }
        return std::nullopt;
    };
    if (const auto known = find(texture.entryCount.load(std::memory_order_acquire))) return *known;
    std::lock_guard<std::mutex> lock(gpu_.textureIndexMutex_);
    const std::uint32_t count = texture.entryCount.load(std::memory_order_relaxed);
    if (const auto known = find(count)) return *known;
    const VkSampler sampler = gpu_.context_.Samplers().Get(desc);
    const std::uint32_t index = gpu_.context_.Textures().Index(view, sampler);
    // Past the entries' room the table still knows the pair (by its own
    // lookup); it is just not cached here.
    if (count < Texture::MaxTableEntries) {
        texture.entries[count] = {desc, view, index};
        texture.entryCount.store(count + 1u, std::memory_order_release);
    }
    return index;
}

std::uint32_t DrawState::BindlessIndex(TextureId texture, const SamplerDesc *sampling, std::uint8_t kind) {
    return texture == 0u ? gpu_.context_.UnboundIndex(kind) : TextureIndex(texture, sampling);
}

void DrawState::SetTexture(const Constant &slot, TextureId texture, std::uint32_t element) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    const std::int32_t index = static_cast<std::int32_t>(
            texture == 0u ? gpu_.context_.UnboundIndex(slot.textureKind) : TextureIndex(texture, nullptr));
    SetInts(slot, &index, 1u, 1u, element);
}

void DrawState::SetTexture(const Constant &slot, TextureId texture, const SamplerDesc &sampling,
                           std::uint32_t element) {
    if (suppressed_ != nullptr && program_ == suppressed_) return;
    const std::int32_t index = static_cast<std::int32_t>(
            texture == 0u ? gpu_.context_.UnboundIndex(slot.textureKind) : TextureIndex(texture, &sampling));
    SetInts(slot, &index, 1u, 1u, element);
}

void DrawState::SetTextureView(const Constant &slot, VkImageView view, VkSampler sampler, std::uint32_t element) {
    const std::int32_t index = static_cast<std::int32_t>(gpu_.context_.Textures().Index(view, sampler));
    SetInts(slot, &index, 1u, 1u, element);
}

void DrawState::Blend(bool enable, VkBlendFactor source, VkBlendFactor destination, VkBlendOp op) {
    AuditWrite(AuditBlendEnable | AuditBlendFactors);
    BlendSeparate(enable, source, destination, source, destination, op, op);
}

void DrawState::BlendSeparate(bool enable, VkBlendFactor sourceColor, VkBlendFactor destinationColor,
                              VkBlendFactor sourceAlpha, VkBlendFactor destinationAlpha, VkBlendOp colorOp,
                              VkBlendOp alphaOp, std::uint32_t attachment) {
    AuditWrite(AuditBlendEnable | AuditBlendFactors);
    for (std::uint32_t index = 0u; index < MaxColorAttachments; ++index) {
        if (attachment != ~0u && attachment != index) continue;
        AttachmentBlend &blend = desc_.blend[index];
        blend.enable = enable;
        blend.sourceColor = static_cast<std::uint8_t>(sourceColor);
        blend.destinationColor = static_cast<std::uint8_t>(destinationColor);
        blend.sourceAlpha = static_cast<std::uint8_t>(sourceAlpha);
        blend.destinationAlpha = static_cast<std::uint8_t>(destinationAlpha);
        blend.colorOp = static_cast<std::uint8_t>(colorOp);
        blend.alphaOp = static_cast<std::uint8_t>(alphaOp);
    }
}

void DrawState::ColorMask(bool red, bool green, bool blue, bool alpha, std::uint32_t attachment) {
    AuditWrite(AuditColorMask);
    const std::uint8_t mask = static_cast<std::uint8_t>((red ? VK_COLOR_COMPONENT_R_BIT : 0u) |
                                                        (green ? VK_COLOR_COMPONENT_G_BIT : 0u) |
                                                        (blue ? VK_COLOR_COMPONENT_B_BIT : 0u) |
                                                        (alpha ? VK_COLOR_COMPONENT_A_BIT : 0u));
    for (std::uint32_t index = 0u; index < MaxColorAttachments; ++index) {
        if (attachment == ~0u || attachment == index) desc_.blend[index].writeMask = mask;
    }
}

void DrawState::BlendEnable(bool enable, std::uint32_t attachment) {
    AuditWrite(AuditBlendEnable);
    for (std::uint32_t index = 0u; index < MaxColorAttachments; ++index) {
        if (attachment == ~0u || attachment == index) desc_.blend[index].enable = enable;
    }
}

void DrawState::BlendFunc(VkBlendFactor source, VkBlendFactor destination, std::uint32_t attachment) {
    AuditWrite(AuditBlendFactors);
    BlendFuncSeparate(source, destination, source, destination, attachment);
}

void DrawState::BlendFuncSeparate(VkBlendFactor sourceColor, VkBlendFactor destinationColor,
                                  VkBlendFactor sourceAlpha, VkBlendFactor destinationAlpha,
                                  std::uint32_t attachment) {
    AuditWrite(AuditBlendFactors);
    for (std::uint32_t index = 0u; index < MaxColorAttachments; ++index) {
        if (attachment != ~0u && attachment != index) continue;
        AttachmentBlend &blend = desc_.blend[index];
        blend.sourceColor = static_cast<std::uint8_t>(sourceColor);
        blend.destinationColor = static_cast<std::uint8_t>(destinationColor);
        blend.sourceAlpha = static_cast<std::uint8_t>(sourceAlpha);
        blend.destinationAlpha = static_cast<std::uint8_t>(destinationAlpha);
    }
}

void DrawState::BlendEquation(VkBlendOp colorOp, VkBlendOp alphaOp, std::uint32_t attachment) {
    AuditWrite(AuditBlendFactors);
    for (std::uint32_t index = 0u; index < MaxColorAttachments; ++index) {
        if (attachment != ~0u && attachment != index) continue;
        desc_.blend[index].colorOp = static_cast<std::uint8_t>(colorOp);
        desc_.blend[index].alphaOp = static_cast<std::uint8_t>(alphaOp);
    }
}

void DrawState::Depth(bool test, bool write, VkCompareOp compare) {
    AuditWrite(AuditDepthTest | AuditDepthWrite | AuditDepthCompare);
    desc_.depthTest = test;
    desc_.depthWrite = write;
    desc_.depthCompare = static_cast<std::uint8_t>(compare);
}

void DrawState::Cull(VkCullModeFlags mode, VkFrontFace front) {
    AuditWrite(AuditCull);
    cullEnabled_ = mode != VK_CULL_MODE_NONE;
    if (cullEnabled_) cullFace_ = mode;
    UpdateCull();
    desc_.frontFace = static_cast<std::uint8_t>(front);
}

void DrawState::PolygonOffset(bool enable, float factor, float units, float clamp) {
    AuditWrite(AuditDepthBias | AuditDepthBiasValues);
    desc_.depthBias = enable;
    depthBias_ = {units, clamp, factor};
}

void DrawState::Stencil(bool enable) {
    AuditWrite(AuditStencilTest);
    desc_.stencilTest = enable;
}

void DrawState::StencilFunction(VkCompareOp compare, std::uint32_t reference, std::uint32_t mask,
                                VkStencilFaceFlags faces) {
    AuditWrite(AuditStencilState);
    if (faces & VK_STENCIL_FACE_FRONT_BIT) desc_.front.compare = static_cast<std::uint8_t>(compare);
    if (faces & VK_STENCIL_FACE_BACK_BIT) desc_.back.compare = static_cast<std::uint8_t>(compare);
    stencil_[0] = reference;
    stencil_[1] = mask;
}

void DrawState::StencilOperation(VkStencilOp fail, VkStencilOp depthFail, VkStencilOp pass,
                                 VkStencilFaceFlags faces) {
    AuditWrite(AuditStencilState);
    for (StencilFace *face : {&desc_.front, &desc_.back}) {
        if (face == &desc_.front && !(faces & VK_STENCIL_FACE_FRONT_BIT)) continue;
        if (face == &desc_.back && !(faces & VK_STENCIL_FACE_BACK_BIT)) continue;
        face->fail = static_cast<std::uint8_t>(fail);
        face->depthFail = static_cast<std::uint8_t>(depthFail);
        face->pass = static_cast<std::uint8_t>(pass);
    }
}

void DrawState::StencilWriteMask(std::uint32_t mask) {
    AuditWrite(AuditStencilState);
    stencil_[2] = mask;
}

void DrawState::BlendConstants(float red, float green, float blue, float alpha) {
    AuditWrite(AuditBlendConstants);
    blendConstants_ = {red, green, blue, alpha};
}

void DrawState::Viewport(float x, float y, float width, float height) {
    AuditWrite(AuditViewport);
    viewport_ = {x, y, width, height};
}
void DrawState::DepthRange(float nearValue, float farValue) {
    AuditWrite(AuditDepthRange);
    depthRange_ = {nearValue, farValue};
}

void DrawState::Scissor(bool enable, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) {
    AuditWrite(AuditScissorEnable | AuditScissorBox);
    scissorEnabled_ = enable;
    if (enable) scissor_ = {x, y, width, height};
}

void DrawState::StorageBuffer(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range) {
    // Unchanged and already pushed (or still pending): nothing to do.
    StorageBinding &current = storage_[binding];
    if (current.buffer == buffer && current.offset == offset && current.range == range) return;
    current = {buffer, offset, range};
    storageDirty_ |= 1u << binding;
}

void DrawState::StorageBuffer(std::uint32_t binding, BufferId buffer, VkDeviceSize offset, VkDeviceSize range) {
    StorageBuffer(binding, gpu_.Handle(buffer), offset, range);
}

Recorder &DrawState::Target() {
    if (this == gpu_.L().state) {
        Pass &pass = gpu_.EnsurePass();
        if (recorder_ == nullptr || recorderPass_ != &pass) {
            recorder_ = &pass.Segment();
            recorderPass_ = &pass;
            storageDirty_ = ~0u;
        }
    } else if (recorder_ == nullptr) {
        throw std::runtime_error("A worker drew without a segment");
    }
    return *recorder_;
}

void DrawState::Prepare(const Program *pipelineProgram) {
    Recorder &recorder = Target();
    Pass *pass = recorderPass_ != nullptr ? recorderPass_ : gpu_.L().pass;
    if (pipelineProgram == nullptr) pipelineProgram = program_;
    if (program_ != nullptr && !program_->Specializations().empty()) {
        program_->Specialize(Values().bytes.data(), &desc_.specialized);
    } else {
        desc_.specialized = {};
    }
    // What the pipeline and the constant attributes are resolved from;
    // draws mostly repeat one of the last few. Every byte of the key is
    // assigned here or stays zero from construction (it has no padding).
    ResolveKey &key = key_;
    key.program = pipelineProgram;
    key.desc = desc_;
    DepthOnlyDesc(&key.desc);
    // The pass's attachment formats and samples (Pass::Describe).
    if (pass != nullptr) pass->Describe(&key.desc);
    key.topOrigin = topOrigin_;
    key.strides = vertices_.strides;
    key.instanceBindings = vertices_.instanceBindings;
    key.bindingCount = vertices_.bindingCount;
    key.attributes = vertices_.attributes;
    key.attributeCount = vertices_.attributeCount;
    key.constants = vertices_.constants;
    key.constantMask = vertices_.constantMask;
    key.nullBuffers = 0u;
    for (std::uint32_t binding = 0u; binding < vertices_.bindingCount; ++binding) {
        if (vertices_.buffers[binding] == VK_NULL_HANDLE) key.nullBuffers |= 1u << binding;
    }
    const std::uint64_t frameNumber = gpu_.context_.Current() != nullptr ? gpu_.context_.Current()->Number() : 0u;
    const std::uint64_t pipelinesGeneration = gpu_.context_.GetPipelines().Generation();
    Resolved *resolved = nullptr;
    const auto matches = [&](const Resolved &entry) {
        return entry.valid && entry.key.program == key.program && entry.pipelinesGeneration == pipelinesGeneration &&
                std::memcmp(&entry.key, &key, sizeof key) == 0;
    };
    if (matches(resolved_[resolvedLast_])) {
        resolved = &resolved_[resolvedLast_];
    } else {
        for (std::uint32_t index = 0u; index < ResolvedEntries; ++index) {
            if (index != resolvedLast_ && matches(resolved_[index])) {
                resolved = &resolved_[index];
                resolvedLast_ = index;
                break;
            }
        }
    }
    if (resolved != nullptr) {
        if (resolved->constantCount != 0u) {
            if (resolved->recorder != &recorder || resolved->frame != frameNumber) {
                resolved->span = recorder.Stream(resolved->constants.data(), 16u * resolved->constantCount, 16u);
                resolved->recorder = &recorder;
                resolved->frame = frameNumber;
            }
            recorder.VertexBuffer(ConstantBinding, resolved->span.buffer, resolved->span.offset);
        }
    } else {
        if (Counting()) ++stats_.resolves;
        PipelineDesc desc = desc_;
        DepthOnlyDesc(&desc);
        desc.source = pipelineProgram;
        desc.program = pipelineProgram->Id();
        if (pass != nullptr) pass->Describe(&desc);
        // Images keep GL's row order, so Vulkan's winding formula (negated
        // against GL's) sees GL's counter-clockwise as clockwise.
        // A top-origin raster flips rows back, and GL keeps the sense there too.
        if (!topOrigin_) {
            desc.frontFace = desc_.frontFace == VK_FRONT_FACE_COUNTER_CLOCKWISE ? VK_FRONT_FACE_CLOCKWISE
                                                                                : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        }
        desc.vertexBindingCount = vertices_.bindingCount;
        desc.vertexAttributeCount = vertices_.attributeCount;
        desc.instanceBindings = vertices_.instanceBindings;
        desc.vertexStrides = {};
        for (std::uint32_t binding = 0u; binding < vertices_.bindingCount; ++binding) {
            desc.vertexStrides[binding] = vertices_.strides[binding];
        }
        desc.attributes = {};
        // Attributes the program does not read are left out: GL ignores them.
        // Inputs without an array read a constant, as GL's current attribute.
        std::uint8_t used = 0u;
        std::array<float, 4 * MaxVertexAttributes> constants{};
        std::uint32_t constantCount = 0u;
        RingSpan constantSpan{};
        for (const auto &input : program_->VertexInputs()) {
            bool provided = false;
            for (std::uint32_t index = 0u; index < vertices_.attributeCount; ++index) {
                const VertexAttribute &attribute = vertices_.attributes[index];
                if (attribute.location != input.location) continue;
                if (attribute.binding < vertices_.bindingCount && vertices_.buffers[attribute.binding] == VK_NULL_HANDLE &&
                    attribute.binding != ConstantBinding) {
                    break;  // declared but never given a buffer: GL's disabled array
                }
                desc.attributes[used++] = attribute;
                provided = true;
                break;
            }
            if (provided || used == MaxVertexAttributes) continue;
            const std::array<float, 4> value = (vertices_.constantMask >> input.location) & 1u
                    ? vertices_.constants[input.location]
                    : std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};
            std::memcpy(constants.data() + 4u * constantCount, value.data(), sizeof(value));
            desc.attributes[used++] = {static_cast<std::uint8_t>(input.location),
                                       static_cast<std::uint8_t>(ConstantBinding),
                                       static_cast<std::uint16_t>(16u * constantCount),
                                       static_cast<std::uint32_t>(input.integer ? VK_FORMAT_R32G32B32A32_SINT
                                                                                : VK_FORMAT_R32G32B32A32_SFLOAT)};
            ++constantCount;
        }
        desc.vertexAttributeCount = used;
        if (constantCount != 0u) {
            // Integer inputs read the same words as integers (GL's default 0, 0, 0, 1).
            for (std::uint32_t index = 0u; index < used; ++index) {
                const VertexAttribute &attribute = desc.attributes[index];
                if (attribute.binding != ConstantBinding || attribute.format != VK_FORMAT_R32G32B32A32_SINT) continue;
                std::array<std::int32_t, 4> integers{};
                for (std::uint32_t component = 0u; component < 4u; ++component) {
                    integers[component] = static_cast<std::int32_t>(constants[attribute.offset / 4u + component]);
                }
                std::memcpy(constants.data() + attribute.offset / 4u, integers.data(), sizeof(integers));
            }
            constantSpan = recorder.Stream(constants.data(), 16u * constantCount, 16u);
            recorder.VertexBuffer(ConstantBinding, constantSpan.buffer, constantSpan.offset);
            desc.vertexBindingCount = static_cast<std::uint8_t>(MaxVertexBindings);
            desc.vertexStrides[ConstantBinding] = 0u;
            desc.instanceBindings &= static_cast<std::uint16_t>(~(1u << ConstantBinding));
        }
        std::sort(desc.attributes.begin(), desc.attributes.begin() + used,
                  [](const VertexAttribute &a, const VertexAttribute &b) { return a.location < b.location; });
        // Unused attachments' blend state stays zero so equal states hash equal.
        for (std::uint32_t index = desc.colorCount; index < MaxColorAttachments; ++index) desc.blend[index] = {};
        if (!desc.depthBias) desc.depthBias = 0u;
        // Entries are replaced in turn.
        resolvedLast_ = resolvedNext_;
        resolvedNext_ = (resolvedNext_ + 1u) % ResolvedEntries;
        resolved = &resolved_[resolvedLast_];
        resolved->valid = true;
        resolved->key = key;
        resolved->desc = desc;
        resolved->pipeline = gpu_.context_.GetPipelines().Graphics(desc);
        resolved->pipelinesGeneration = pipelinesGeneration;
        resolved->constants = constants;
        resolved->constantCount = constantCount;
        resolved->recorder = nullptr;
        if (constantCount != 0u) {
            resolved->span = constantSpan;
            resolved->recorder = &recorder;
            resolved->frame = frameNumber;
        }
    }
    const PipelineDesc &desc = resolved->desc;
    const bool counting = Counting();
    if (counting) {
        ++stats_.draws;
        static const bool rows = std::getenv("FOREVERVIEWER_DRAW_STATS_UNIFORMS") != nullptr;
        if (rows && program_ != nullptr) {
            UploadRows &counts = uploadRows_[program_];
            ++counts.draws;
            if (this == &gpu_.main_) ++counts.frameThreadDraws;
        }
    }
    recorder.BindPipeline(resolved->pipeline);

    // A whole-record variant reads its constants from the records; an
    // instance-record variant reads the others from the program's blocks
    // and push constants, bound here at its run's first draw.
    if (pipelineProgram->RecordsOf() == nullptr || !pipelineProgram->RecordCopies().empty()) {
    ProgramValues &values = Values();
    const std::uint64_t frame = gpu_.context_.Current() != nullptr ? gpu_.context_.Current()->Number() : 0u;
    const std::uint32_t largeOffset = program_->LargeOffset();
    const auto size = static_cast<std::uint32_t>(values.bytes.size());
    // The constant block's bytes (the push constants after them are pushed).
    const std::uint32_t small = std::min(pipelineProgram->PushInBlock() ? largeOffset : program_->SmallBytes(), size);
    // The ring spans hold for their frame only.
    const bool fresh = values.frame != frame;
    values.frame = frame;
    // (A variant whose push constants are in its block takes a new block
    // when they changed too: dirty bit 4.)
    const std::uint32_t blockDirty = pipelineProgram->PushInBlock() ? 5u : 1u;
    if ((values.dirty & blockDirty) || values.last.data == nullptr || fresh) {
        values.last = recorder.ConstantSpan(small);
        std::memcpy(values.last.data, values.bytes.data(), small);
        if (counting) {
            ++stats_.uploads;
            stats_.uploadBytes += small;
            static const bool rows = std::getenv("FOREVERVIEWER_DRAW_STATS_UNIFORMS") != nullptr;
            if (rows) {
                UploadRows &counts = uploadRows_[program_];
                // Rows of every part (the large arrays and push constants too).
                const auto bytes = static_cast<std::uint32_t>(values.bytes.size());
                ++counts.uploads;
                if (counts.previous.size() == bytes) {
                    counts.changes.resize(bytes / 16u, 0u);
                    for (std::uint32_t row = 0u; row < bytes / 16u; ++row) {
                        if (std::memcmp(counts.previous.data() + row * 16u, values.bytes.data() + row * 16u, 16u) != 0) {
                            ++counts.changes[row];
                        }
                    }
                }
                counts.previous.assign(values.bytes.begin(), values.bytes.begin() + bytes);
            }
        }
    }
    if (largeOffset >= size) {
        values.lastLarge = values.last;
    } else if ((values.dirty & 2u) || values.lastLarge.data == nullptr || fresh) {
        const std::byte *large = values.bytes.data() + largeOffset;
        const std::size_t largeBytes = size - largeOffset;
        if (values.recentFrame != frame) {
            for (auto &upload : values.recentLarge) upload.span = {};
            values.recentFrame = frame;
        }
        const auto reused = std::find_if(values.recentLarge.begin(), values.recentLarge.end(), [&](const auto &upload) {
            return upload.span.data != nullptr && upload.bytes.size() == largeBytes &&
                    std::memcmp(upload.bytes.data(), large, largeBytes) == 0;
        });
        if (reused != values.recentLarge.end()) {
            values.lastLarge = reused->span;
            if (counting) ++stats_.largeReused;
        } else {
            values.lastLarge = recorder.ConstantSpan(static_cast<std::uint32_t>(largeBytes));
            std::memcpy(values.lastLarge.data, large, largeBytes);
            auto &upload = values.recentLarge[values.recentLargeNext];
            values.recentLargeNext = (values.recentLargeNext + 1u) % values.recentLarge.size();
            upload.span = values.lastLarge;
            upload.bytes.assign(large, large + largeBytes);
            if (counting) {
                ++stats_.largeUploads;
                stats_.largeBytes += largeBytes;
            }
        }
    }
    if (resident_ != nullptr) {
        if (resident_->spans.empty() || resident_->spans.back().offset != values.last.offset) {
            resident_->spans.push_back({values.last.offset, small, program_, values.residentWritten});
        }
        residentSpan_ = static_cast<std::uint32_t>(resident_->spans.size() - 1u);
    }
    if (values.lastLarge.constants != values.last.constants) {
        // One descriptor set binds both: when the spans landed in different
        // ring blocks, both go again in one span (LargeOffset is aligned).
        RingSpan both = recorder.ConstantSpan(size);
        std::memcpy(both.data, values.bytes.data(), size);
        values.last = both;
        both.offset += largeOffset;
        both.data += largeOffset;
        values.lastLarge = both;
    }
    if (const std::uint32_t push = program_->PushBytes(); push != 0u && program_->PushOffset() + push <= values.bytes.size()) {
        recorder.PushConstants(values.bytes.data() + program_->PushOffset(), push);
    }
    values.dirty = 0u;
    if (recorder.BindConstants(values.last, values.lastLarge) && counting) ++stats_.constantBinds;
    }

    const auto &target = pass != nullptr ? pass->Target() : gpu_.L().target;
    if (topOrigin_) {
        recorder.Viewport(viewport_[0], viewport_[1] + viewport_[3], viewport_[2], -viewport_[3], depthRange_[0],
                          depthRange_[1]);
    } else {
        recorder.Viewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3], depthRange_[0], depthRange_[1]);
    }
    if (scissorEnabled_) {
        const std::int32_t x = std::max(scissor_[0], 0), y = std::max(scissor_[1], 0);
        const std::int32_t right = std::min<std::int32_t>(scissor_[0] + scissor_[2], target.width);
        const std::int32_t top = std::min<std::int32_t>(scissor_[1] + scissor_[3], target.height);
        recorder.Scissor(x, y, static_cast<std::uint32_t>(std::max(right - x, 0)),
                         static_cast<std::uint32_t>(std::max(top - y, 0)));
    } else {
        recorder.Scissor(0, 0, target.width, target.height);
    }
    if (desc.depthBias) recorder.DepthBias(depthBias_[0], depthBias_[1], depthBias_[2]);
    if (desc.stencilTest) {
        recorder.StencilReference(stencil_[0]);
        recorder.StencilMasks(stencil_[1], stencil_[2]);
    }
    recorder.BlendConstants(blendConstants_.data());
    recorder.LineWidth(lineWidth_);
    if ((storageDirty_ & ((1u << StorageBufferBindings) - 1u)) != 0u) {
        std::array<std::uint32_t, StorageBufferBindings> bindings{};
        std::array<VkDescriptorBufferInfo, StorageBufferBindings> infos{};
        std::uint32_t count = 0u;
        for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
            if (!(storageDirty_ & (1u << binding))) continue;
            bindings[count] = binding;
            // Every binding a program could read holds a valid buffer.
            infos[count++] = storage_[binding].buffer == VK_NULL_HANDLE
                    ? VkDescriptorBufferInfo{gpu_.Dummy(), 0u, gpu_.DummyBytes()}
                    : VkDescriptorBufferInfo{storage_[binding].buffer, storage_[binding].offset, storage_[binding].range};
        }
        recorder.StorageBuffers(count, bindings.data(), infos.data());
    }
    storageDirty_ = 0u;
    recorder.VertexBuffers(vertices_.bindingCount, vertices_.buffers.data(), vertices_.offsets.data());
}

namespace {
// FOREVERVIEWER_BATCH_STATS: draws by how they went, printed at exit.
struct BatchStats {
    std::atomic<std::uint64_t> batched{0u}, runs{0u}, commands{0u}, instanced{0u}, noVariant{0u}, unbatched{0u};
    // Why runs ended (temporary diagnostics).
    std::array<std::atomic<std::uint64_t>, 35> breaks{};
    std::mutex mutex;
    std::unordered_map<const Program *, std::uint64_t> noVariantPrograms;
    // Per program: draws continuing a run, and how often each 16-byte row
    // of the record changed from the run's previous draw.
    struct RowChanges {
        std::uint64_t draws = 0u;
        std::vector<std::uint64_t> rows;
        // The uniforms in each row (the program is gone at exit).
        std::vector<std::string> names;
        std::string program;
    };
    std::unordered_map<const Program *, RowChanges> rowChanges;
    // Instance-record runs ended by a shared constant: by uniform name.
    std::map<std::string, std::uint64_t> sharedBreaks;
    // Runs (any break) and shared-constants-only breaks per pass target,
    // and the constant that made each shared-only break.
    std::map<std::string, std::uint64_t> targetRuns, targetSharedOnly, sharedOnlyBreaks;
    ~BatchStats();
};
const bool batchStatsEnabled = std::getenv("FOREVERVIEWER_BATCH_STATS") != nullptr;
// FOREVERVIEWER_INSTANCING=0: every batched draw gets its own command.
const bool instancingEnabled = [] {
    const char *value = std::getenv("FOREVERVIEWER_INSTANCING");
    return value == nullptr || std::strcmp(value, "0") != 0;
}();
BatchStats batchStats;
BatchStats::~BatchStats() {
    if (!batchStatsEnabled) return;
    std::fprintf(stderr, "batch: batched %llu runs %llu commands %llu | not batched: instanced %llu no-variant %llu "
                 "outside %llu\n",
                 static_cast<unsigned long long>(batched.load()), static_cast<unsigned long long>(runs.load()),
                 static_cast<unsigned long long>(commands.load()),
                 static_cast<unsigned long long>(instanced.load()), static_cast<unsigned long long>(noVariant.load()),
                 static_cast<unsigned long long>(unbatched.load()));
    static const char *names[35] = {"first", "full", "large", "recorder", "kind/program", "desc", "fixed", "scissor",
                                    "bias", "stencil", "storage", "vertex-layout", "vertex-buffers", "attributes",
                                    "constants", "index", "vb0", "vb1", "vb2", "vb3", "vb4", "vb5", "vb6", "vb7",
                                    "vb8", "vb9", "vb10", "vb11", "vb12", "vb13", "vb14", "vb15",
                                    "shared-constants", "large-constants", "shared-constants only"};
    for (std::size_t index = 0u; index < breaks.size(); ++index) {
        if (breaks[index].load() != 0u) {
            std::fprintf(stderr, "batch: run break %s %llu\n", names[index],
                         static_cast<unsigned long long>(breaks[index].load()));
        }
    }
    for (const auto &[unused, changes] : rowChanges) {
        std::fprintf(stderr, "batch: %s: %llu draws in runs; record rows changing within runs:\n",
                     changes.program.c_str(), static_cast<unsigned long long>(changes.draws));
        for (std::size_t row = 0u; row < changes.rows.size(); ++row) {
            if (changes.rows[row] == 0u) continue;
            const std::string &names = changes.names[row];
            std::fprintf(stderr, "batch:   row %zu %.1f%%%s\n", row,
                         100.0 * static_cast<double>(changes.rows[row]) / static_cast<double>(changes.draws),
                         names.c_str());
        }
    }
    for (const auto &[name, count] : sharedBreaks) {
        std::fprintf(stderr, "batch: shared-constants break %s %llu\n", name.c_str(),
                     static_cast<unsigned long long>(count));
    }
    for (const auto &[name, count] : sharedOnlyBreaks) {
        std::fprintf(stderr, "batch: shared-constants only break %s %llu\n", name.c_str(),
                     static_cast<unsigned long long>(count));
    }
    for (const auto &[target, count] : targetRuns) {
        const auto only = targetSharedOnly.find(target);
        std::fprintf(stderr, "batch: target %s runs %llu, shared-constants only %llu\n", target.c_str(),
                     static_cast<unsigned long long>(count),
                     static_cast<unsigned long long>(only != targetSharedOnly.end() ? only->second : 0u));
    }
    for (const auto &[program, count] : noVariantPrograms) {
        std::fprintf(stderr, "batch: no variant %s draws %llu\n", program->Name().c_str(),
                     static_cast<unsigned long long>(count));
    }
}
}  // namespace

void DrawState::Batch(bool on) {
    if (!on) FlushBatch();
    batching_ = on;
}

void DrawState::CullInto(Culler *culler, CullPass *pass, std::uint32_t view) {
    culler_ = pass != nullptr ? culler : nullptr;
    cullPass_ = culler_ != nullptr ? pass : nullptr;
    cullView_ = view;
}

void DrawState::Bounds(const std::array<float, 4> &center, const std::array<float, 4> &half, std::uint32_t flags) {
    std::copy(center.begin(), center.end(), bounds_.begin() + 16);
    std::copy(half.begin(), half.end(), bounds_.begin() + 20);
    boundsFlags_ = flags;
}

void DrawState::Bounds(const float *clip, const std::array<float, 4> &center, const std::array<float, 4> &half,
                       std::uint32_t flags) {
    std::copy(clip, clip + 16, bounds_.begin());
    Bounds(center, half, flags | CullRecordClip);
}

std::uint32_t DrawState::RecordCullFlags() const {
    std::uint32_t flags = boundsFlags_;
    if (flags == 0u) return 0u;
    // How the pipeline maps the clip position to the window.
    if (topOrigin_) flags |= CullFlipY;
    if (desc_.zeroToOneDepth != 0u) {
        // A draw mapping its own 0..w depth to -w..w for a 0..1 pipeline
        // has no mapping the cull knows.
        if ((flags & CullDepthDirect) != 0u) flags &= ~CullOcclusion;
        flags |= CullDepthDirect;
    }
    // Occlusion only where a hidden draw changes nothing (LESS/LEQUAL
    // depth test, stencil kept where the stencil or depth test fails, no
    // bias or clamp) and maps to the view's window: depth range 0..1, the
    // pass's size and an origin at most a pixel off (the Hi-Z test reads a
    // pixel more on each side).
    const Pass *pass = recorderPass_ != nullptr ? recorderPass_ : gpu_.L().pass;
    const bool stencilKept = desc_.stencilTest == 0u ||
            (desc_.front.fail == VK_STENCIL_OP_KEEP && desc_.front.depthFail == VK_STENCIL_OP_KEEP &&
             desc_.back.fail == VK_STENCIL_OP_KEEP && desc_.back.depthFail == VK_STENCIL_OP_KEEP);
    const bool occludable = desc_.depthTest != 0u &&
            (desc_.depthCompare == VK_COMPARE_OP_LESS || desc_.depthCompare == VK_COMPARE_OP_LESS_OR_EQUAL) &&
            stencilKept && desc_.depthBias == 0u && desc_.depthClamp == 0u && depthRange_[0] == 0.0f &&
            depthRange_[1] == 1.0f && pass != nullptr && std::abs(viewport_[0]) <= 1.0f &&
            std::abs(viewport_[1]) <= 1.0f && viewport_[2] == static_cast<float>(pass->Target().width) &&
            viewport_[3] == static_cast<float>(pass->Target().height);
    if (!occludable) flags &= ~CullOcclusion;
    return flags;
}

void DrawState::DiscardFrame() {
    pendingEnd_ = nullptr;
    run_ = BatchRun{};
    recorder_ = nullptr;
    recorderPass_ = nullptr;
}

void DrawState::FlushBatch() {
    if (run_.count == 0u) return;
    if (run_.cullPass != nullptr) {
        CullRun cull;
        cull.commands = run_.commandBuffer;
        cull.commandsOffset = run_.commandOffset;
        cull.count = run_.commandCount;
        cull.records = run_.boundsSpan.buffer;
        cull.recordsOffset = run_.boundsSpan.offset;
        cull.recordStride = BoundsRecordBytes / 16u;
        cull.boundsOffset = 4u;
        cull.flags = run_.flagsSpan.buffer;
        cull.flagsOffset = run_.flagsSpan.offset;
        cull.view = run_.cullView;
        const CullOutput kept = culler_->Add(run_.cullPass, cull);
        if (kept.counts != VK_NULL_HANDLE && culler_->CountDraws()) {
            run_.recorder->DrawIndexedIndirectCount(kept.buffer, kept.offset, kept.counts, kept.countsOffset,
                                                    run_.commandCount, sizeof(VkDrawIndexedIndirectCommand));
        } else {
            run_.recorder->DrawIndexedIndirect(kept.buffer, kept.offset, run_.commandCount,
                                               sizeof(VkDrawIndexedIndirectCommand));
        }
    } else if (resident_ != nullptr) {
        // One logged draw per run (Recorder::BeginLog): later frames write
        // the run's commands, those they draw packed at the start, and draw
        // that many.
        if (run_.indexed) {
            run_.recorder->DrawIndexedIndirect(run_.commandBuffer, run_.commandOffset, run_.commandCount,
                                               sizeof(VkDrawIndexedIndirectCommand));
        } else {
            run_.recorder->DrawIndirect(run_.commandBuffer, run_.commandOffset, run_.commandCount,
                                        sizeof(VkDrawIndirectCommand));
        }
        ResidentRecording::Run run;
        run.records = run_.recordsOffset;
        run.recordBytes = run_.recordBytes;
        run.commands = run_.commandOffset;
        run.draws = run_.commandCount;
        run.span = run_.span;
        run.indexed = run_.indexed;
        resident_->runs.push_back(run);
    } else if (run_.indexed) {
        run_.recorder->DrawIndexedIndirect(run_.commandBuffer, run_.commandOffset, run_.commandCount,
                                           sizeof(VkDrawIndexedIndirectCommand));
    } else {
        run_.recorder->DrawIndirect(run_.commandBuffer, run_.commandOffset, run_.commandCount,
                                    sizeof(VkDrawIndirectCommand));
    }
    if (batchStatsEnabled) batchStats.commands.fetch_add(run_.commandCount, std::memory_order_relaxed);
    recordArena_.used += static_cast<VkDeviceSize>(run_.count) * run_.recordBytes;
    if (run_.cullPass != nullptr) {
        boundsArena_.used += static_cast<VkDeviceSize>(run_.count) * BoundsRecordBytes;
        flagsArena_.used += static_cast<VkDeviceSize>(run_.count) * 4u;
    }
    commandArena_.used += static_cast<VkDeviceSize>(run_.commandCount) *
            (run_.indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand));
    run_.count = 0u;
    run_.commandCount = 0u;
}

// Whether a draw now would draw with the pending run's state (all but the
// constants before the large arrays).
bool DrawState::SameRun(bool indexed) const {
    const Saved &state = run_.state;
    const auto broke = [](std::size_t reason) {
        if (batchStatsEnabled) batchStats.breaks[reason].fetch_add(1u, std::memory_order_relaxed);
        return false;
    };
    if (run_.indexed != indexed || state.program != program_) return broke(4);
    if (!(state.desc == desc_)) return broke(5);
    if (state.topOrigin != topOrigin_ || state.viewport != viewport_ || state.depthRange != depthRange_ ||
        state.scissorEnabled != scissorEnabled_ || state.blendConstants != blendConstants_ ||
        state.lineWidth != lineWidth_) {
        return broke(6);
    }
    if (scissorEnabled_ && state.scissor != scissor_) return broke(7);
    if (desc_.depthBias && state.depthBias != depthBias_) return broke(8);
    if (desc_.stencilTest && state.stencil != stencil_) return broke(9);
    for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
        if (state.storageBuffers[binding] != storage_[binding].buffer ||
            state.storage[binding][0] != storage_[binding].offset || state.storage[binding][1] != storage_[binding].range) {
            return broke(10);
        }
    }
    const VertexInputState &a = state.vertices, &b = vertices_;
    if (a.bindingCount != b.bindingCount || a.attributeCount != b.attributeCount ||
        a.instanceBindings != b.instanceBindings || a.constantMask != b.constantMask) {
        return broke(11);
    }
    for (std::uint32_t binding = 0u; binding < b.bindingCount; ++binding) {
        if (a.buffers[binding] != b.buffers[binding] || a.offsets[binding] != b.offsets[binding] ||
            a.strides[binding] != b.strides[binding]) {
            broke(16u + binding);
            return broke(12);
        }
    }
    if (std::memcmp(a.attributes.data(), b.attributes.data(), sizeof(VertexAttribute) * b.attributeCount) != 0) {
        return broke(13);
    }
    for (std::uint32_t mask = b.constantMask; mask != 0u; mask &= mask - 1u) {
#if defined(_MSC_VER) && !defined(__clang__)
        unsigned long lowest = 0;
        _BitScanForward(&lowest, mask);
        const auto location = static_cast<std::uint32_t>(lowest);
#else
        const auto location = static_cast<std::uint32_t>(__builtin_ctz(mask));
#endif
        if (a.constants[location] != b.constants[location]) return broke(14);
    }
    if (indexed && (a.indexBuffer != b.indexBuffer || a.indexOffset != b.indexOffset || a.indexType != b.indexType)) {
        return broke(15);
    }
    return true;
}

// Whether the shared constants written since the run's first draw (or
// the last check) still hold the values that draw had.
std::string DrawState::StatsTarget() const {
    const Pass *pass = recorderPass_ != nullptr ? recorderPass_ : gpu_.L().pass;
    if (pass == nullptr) return "none";
    const PassTarget &target = pass->Target();
    return std::to_string(target.width) + "x" + std::to_string(target.height) + " colors " +
            std::to_string(target.colorCount) + (target.depth != nullptr ? " depth" : "");
}

void DrawState::NoteSharedBreak(std::size_t at) const {
    std::string name = "?";
    for (const auto &[uniform, constant] : program_->Uniforms()) {
        if (uniform.find('[') != std::string::npos) continue;
        const std::uint32_t size = constant.arrayStride != 0u ? constant.arrayStride * constant.count
                : constant.matrixStride != 0u ? constant.matrixStride * 4u : 4u;
        if (at >= constant.offset && at < constant.offset + size) {
            name = program_->Name() + "." + uniform;
            break;
        }
    }
    std::lock_guard lock(batchStats.mutex);
    ++batchStats.sharedBreaks[name];
    lastSharedBreak_ = name;
}

bool DrawState::ResidentSharedUnchanged(const ProgramValues &values, const Program &records) const {
    const std::size_t size = std::min(run_.shared.size(), values.bytes.size());
    for (std::size_t at = 0u; at + 4u <= size; at += 4u) {
        if (records.InstanceWord(static_cast<std::uint32_t>(at))) continue;
        if (std::memcmp(run_.shared.data() + at, values.bytes.data() + at, 4u) != 0) return false;
    }
    return true;
}

bool DrawState::SharedUnchanged(ProgramValues &values) const {
    if (!values.sharedAny) return true;
    const std::size_t size = run_.shared.size();
    if (size > values.bytes.size()) return false;
    // Only the words outside the instanced uniforms: those are the run's.
    const auto differs = [&](std::size_t at) {
        if (std::memcmp(run_.shared.data() + at, values.bytes.data() + at, 4u) == 0) return false;
        if (batchStatsEnabled) NoteSharedBreak(at);
        return true;
    };
    if (values.sharedAll) {
        for (std::size_t at = 0u; at + 4u <= size; at += 4u) {
            if (!program_->InstanceWord(static_cast<std::uint32_t>(at)) && differs(at)) return false;
        }
    } else {
        for (std::size_t index = 0u; index < values.sharedWritten.size(); ++index) {
            for (std::uint64_t bits = values.sharedWritten[index]; bits != 0u; bits &= bits - 1u) {
                const std::size_t at = 4u * (64u * index + static_cast<std::size_t>(__builtin_ctzll(bits)));
                if (at + 4u > size) continue;
                if (differs(at)) return false;
            }
        }
    }
    std::fill(values.sharedWritten.begin(), values.sharedWritten.end(), 0u);
    values.sharedAll = values.sharedAny = false;
    return true;
}

bool DrawState::BatchDraw(bool indexed, std::uint32_t count, std::uint32_t first, std::int32_t vertexOffset,
                          std::uint32_t instances, std::uint32_t firstInstance) {
    // Records are found by firstInstance: draws that step instances
    // through vertex buffers keep theirs.
    if (!batching_) {
        if (batchStatsEnabled) batchStats.unbatched.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    if (resident_ != nullptr) {
        // Anything not recorded as a run's record would draw in every frame.
        const Program *variant = program_->Resident();
        if (instances != 1u || firstInstance != 0u || vertices_.instanceBindings != 0u ||
            (indexed && vertices_.indexBuffer == VK_NULL_HANDLE) || variant == nullptr) {
            resident_->failed = true;
            return false;
        }
    }
    if (instances != 1u || firstInstance != 0u || vertices_.instanceBindings != 0u ||
        (indexed && vertices_.indexBuffer == VK_NULL_HANDLE)) {
        if (batchStatsEnabled) batchStats.instanced.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    const Program *records = resident_ != nullptr ? program_->Resident() : program_->Records();
    if (records == nullptr) {
        if (batchStatsEnabled) {
            batchStats.noVariant.fetch_add(1u, std::memory_order_relaxed);
            std::lock_guard lock(batchStats.mutex);
            ++batchStats.noVariantPrograms[program_];
        }
        return false;
    }
    if (batchStatsEnabled) batchStats.batched.fetch_add(1u, std::memory_order_relaxed);
    ProgramValues &values = Values();
    const std::uint64_t frame = gpu_.context_.Current() != nullptr ? gpu_.context_.Current()->Number() : 0u;
    // A new frame's ring: new arenas.
    if (arenaFrame_ != frame) {
        recordArena_ = {};
        commandArena_ = {};
        largeArena_ = {};
        boundsArena_ = {};
        flagsArena_ = {};
        largeValues_ = nullptr;
        arenaFrame_ = frame;
    }
    const VkDeviceSize alignment = gpu_.GetDevice().Properties().limits.minStorageBufferOffsetAlignment;
    // Instance records (Program::RecordCopies): the record holds the
    // instanced uniforms only, the run's draws share the rest, bound as
    // uniform blocks when the run starts.
    const bool split = !records->RecordCopies().empty();
    // The large arrays' record (both kinds of records name one): written
    // again when they changed.
    const std::uint32_t largeBytes = program_->LargeRecordBytes();
    bool newLargeArena = false;
    if (largeBytes != 0u && (largeValues_ != &values || largeVersion_ != values.largeVersion)) {
        VkDeviceSize at = (largeArena_.used + largeBytes - 1u) / largeBytes * largeBytes;
        if (at + largeBytes > largeArena_.size) {
            constexpr VkDeviceSize LargeArenaBytes = 256u << 10u;
            largeArena_.size = std::max<VkDeviceSize>(LargeArenaBytes, largeBytes);
            largeArena_.span = Target().Stream(nullptr, largeArena_.size, alignment);
            at = 0u;
            newLargeArena = true;
        }
        std::memcpy(largeArena_.span.data + at, values.bytes.data() + program_->LargeOffset(), largeBytes);
        if (resident_ != nullptr) {
            resident_->larges.push_back({largeArena_.span.offset + at, largeBytes, program_, values.residentWritten});
        }
        largeIndex_ = static_cast<std::uint32_t>(at / largeBytes);
        largeArena_.used = at + largeBytes;
        largeValues_ = &values;
        largeVersion_ = values.largeVersion;
    }
    // The pipeline's specialization follows the constants (as in Prepare).
    if (!program_->Specializations().empty()) program_->Specialize(values.bytes.data(), &desc_.specialized);
    const bool same = [&] {
        const auto broke = [](std::size_t reason) {
            if (batchStatsEnabled) batchStats.breaks[reason].fetch_add(1u, std::memory_order_relaxed);
            return false;
        };
        if (run_.count == 0u) return broke(0);
        if (run_.count == run_.capacity || (resident_ != nullptr && resident_->runPerDraw)) return broke(1);
        if (newLargeArena) return broke(2);
        if (recorder_ != run_.recorder) return broke(3);
        if (run_.cullPass != (indexed ? cullPass_ : nullptr) || run_.cullView != cullView_) return broke(3);
        if (resident_ != nullptr) {
            if (run_.values != &values || !ResidentSharedUnchanged(values, *records)) return broke(32);
        } else if (split && (run_.values != &values || !SharedUnchanged(values))) {
            // Statistics: whether the run would have broken without them
            // (SameRun counts its own reason when it would).
            if (batchStatsEnabled && SameRun(indexed)) {
                std::lock_guard lock(batchStats.mutex);
                ++batchStats.sharedOnlyBreaks[run_.values != &values ? std::string("(other values)") : lastSharedBreak_];
                ++batchStats.targetSharedOnly[StatsTarget()];
                broke(34);
            }
            return broke(32);
        }
        return SameRun(indexed);
    }();
    if (batchStatsEnabled && !same) {
        std::lock_guard lock(batchStats.mutex);
        ++batchStats.targetRuns[StatsTarget()];
    }
    if (batchStatsEnabled) {
        // Which record rows the run's draws change (FOREVERVIEWER_BATCH_STATS).
        const std::size_t bytes = std::min<std::size_t>(program_->LargeOffset(), values.bytes.size());
        if (same && statsPrevious_.size() == bytes) {
            std::lock_guard lock(batchStats.mutex);
            auto &changes = batchStats.rowChanges[program_];
            if (changes.rows.empty()) {
                changes.rows.resize((bytes + 15u) / 16u);
                changes.names.resize(changes.rows.size());
                changes.program = program_->Name();
                for (const auto &[name, constant] : program_->Uniforms()) {
                    if (name.find('[') != std::string::npos) continue;
                    const std::uint32_t size = constant.arrayStride != 0u ? constant.arrayStride * constant.count
                            : constant.matrixStride != 0u ? constant.matrixStride * 4u : 4u;
                    for (std::size_t row = constant.offset / 16u;
                         row < changes.rows.size() && 16u * row < constant.offset + size; ++row) {
                        changes.names[row] += " " + name;
                    }
                }
            }
            ++changes.draws;
            for (std::size_t row = 0u; row * 16u < bytes; ++row) {
                const std::size_t length = std::min<std::size_t>(16u, bytes - row * 16u);
                if (std::memcmp(statsPrevious_.data() + row * 16u, values.bytes.data() + row * 16u, length) != 0) {
                    ++changes.rows[row];
                }
            }
        }
        statsPrevious_.assign(values.bytes.begin(), values.bytes.begin() + static_cast<std::ptrdiff_t>(bytes));
    }
    if (!same) {
        FlushBatch();
        if (batchStatsEnabled) batchStats.runs.fetch_add(1u, std::memory_order_relaxed);
        Prepare(records);
        const std::uint32_t recordBytes = records->RecordBytes();
        const VkDeviceSize commandBytes = indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand);
        recordArena_.used = (recordArena_.used + alignment - 1u) / alignment * alignment;
        commandArena_.used = (commandArena_.used + 3u) / 4u * 4u;
        constexpr VkDeviceSize RecordArenaBytes = 512u << 10u;
        constexpr VkDeviceSize CommandArenaBytes = 32u << 10u;
        if (recordArena_.used + recordBytes > recordArena_.size) {
            recordArena_.size = std::max<VkDeviceSize>(RecordArenaBytes, recordBytes);
            recordArena_.span = Target().Stream(nullptr, recordArena_.size, alignment);
            recordArena_.used = 0u;
        }
        if (commandArena_.used + commandBytes > commandArena_.size) {
            commandArena_.size = CommandArenaBytes;
            commandArena_.span = Target().Stream(nullptr, commandArena_.size, 16u);
            commandArena_.used = 0u;
        }
        run_.recorder = recorder_;
        run_.indexed = indexed;
        run_.commandBytes = indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand);
        run_.recordBytes = recordBytes;
        // Where the large record's index goes: after the constants, or in
        // an instance record's last 16 bytes.
        run_.constantBytes = split ? recordBytes - 16u : program_->RecordBytes();
        run_.large = largeBytes != 0u;
        run_.copies = split ? &records->RecordCopies() : nullptr;
        run_.values = &values;
        if (split) {
            const std::size_t shared = std::min<std::size_t>(program_->LargeOffset(), values.bytes.size());
            run_.shared.assign(values.bytes.begin(), values.bytes.begin() + static_cast<std::ptrdiff_t>(shared));
            std::fill(values.sharedWritten.begin(), values.sharedWritten.end(), 0u);
            values.sharedAll = values.sharedAny = false;
        }
        run_.largeVersion = values.largeVersion;
        run_.records = recordArena_.span.data + recordArena_.used;
        run_.commands = commandArena_.span.data + commandArena_.used;
        run_.commandBuffer = commandArena_.span.buffer;
        run_.commandOffset = commandArena_.span.offset + commandArena_.used;
        run_.capacity = static_cast<std::uint32_t>(std::min<VkDeviceSize>(
                (recordArena_.size - recordArena_.used) / recordBytes,
                (commandArena_.size - commandArena_.used) / commandBytes));
        run_.cullPass = indexed ? cullPass_ : nullptr;
        run_.cullView = cullView_;
        if (run_.cullPass != nullptr) {
            // Bounds and flags of as many records as the run can hold.
            constexpr VkDeviceSize BoundsArenaBytes = 2048u * BoundsRecordBytes;
            boundsArena_.used = (boundsArena_.used + 15u) / 16u * 16u;
            if (boundsArena_.used + BoundsRecordBytes > boundsArena_.size) {
                boundsArena_.size = BoundsArenaBytes;
                boundsArena_.span = Target().Stream(nullptr, boundsArena_.size, 16u);
                boundsArena_.used = 0u;
            }
            if (flagsArena_.used + 4u > flagsArena_.size) {
                flagsArena_.size = 2048u * 4u;
                flagsArena_.span = Target().Stream(nullptr, flagsArena_.size, 16u);
                flagsArena_.used = 0u;
            }
            run_.bounds = boundsArena_.span.data + boundsArena_.used;
            run_.boundsSpan = {boundsArena_.span.buffer, boundsArena_.span.offset + boundsArena_.used, run_.bounds};
            run_.flags = flagsArena_.span.data + flagsArena_.used;
            run_.flagsSpan = {flagsArena_.span.buffer, flagsArena_.span.offset + flagsArena_.used, run_.flags};
            run_.capacity = static_cast<std::uint32_t>(std::min<VkDeviceSize>(
                    {run_.capacity, (boundsArena_.size - boundsArena_.used) / BoundsRecordBytes,
                     (flagsArena_.size - flagsArena_.used) / 4u}));
        }
        run_.state = Save();
        run_.recordsOffset = recordArena_.span.offset + recordArena_.used;
        run_.span = residentSpan_;
        recorder_->StorageBuffer(RecordBinding, recordArena_.span.buffer, recordArena_.span.offset + recordArena_.used,
                                 recordArena_.size - recordArena_.used);
        if (largeBytes != 0u) {
            recorder_->StorageBuffer(LargeRecordBinding, largeArena_.span.buffer, largeArena_.span.offset,
                                     largeArena_.size);
        }
        // A resident variant's frame uniforms: the recording's buffer of the
        // program (one per program, written with the values now).
        if (resident_ != nullptr && records->FrameBytes() != 0u) {
            auto frame = std::find_if(resident_->frames.begin(), resident_->frames.end(),
                                      [&](const ResidentRecording::Frame &entry) { return entry.program == program_; });
            if (frame == resident_->frames.end()) {
                const RingSpan span = Target().Stream(nullptr, records->FrameBytes(), 16u);
                std::memcpy(span.data, values.bytes.data(), std::min<std::size_t>(records->FrameBytes(), values.bytes.size()));
                resident_->frames.push_back({span.offset, records->FrameBytes(), program_, span.buffer});
                frame = resident_->frames.end() - 1;
            }
            recorder_->StorageBuffer(FrameBinding, frame->buffer, frame->offset, frame->bytes);
            storageDirty_ |= 1u << FrameBinding;
        }
        // Later draws bind their own buffers there again.
        storageDirty_ |= 1u << RecordBinding | 1u << LargeRecordBinding;
        if (indexed) recorder_->IndexBuffer(vertices_.indexBuffer, vertices_.indexOffset, vertices_.indexType);
    }
    std::byte *record = run_.records + static_cast<std::size_t>(run_.count) * run_.recordBytes;
    if (run_.copies != nullptr) {
        for (const RecordCopy &copy : *run_.copies) std::memcpy(record + copy.to, values.bytes.data() + copy.from, copy.size);
        if (run_.large) std::memcpy(record + run_.constantBytes, &largeIndex_, sizeof largeIndex_);
    } else {
        std::memcpy(record, values.bytes.data(), run_.constantBytes);
        if (run_.large) std::memcpy(record + run_.constantBytes, &largeIndex_, sizeof largeIndex_);
    }
    if (run_.cullPass != nullptr) {
        std::memcpy(run_.bounds + static_cast<std::size_t>(run_.count) * BoundsRecordBytes, bounds_.data(),
                    BoundsRecordBytes);
        const std::uint32_t flags = RecordCullFlags();
        std::memcpy(run_.flags + static_cast<std::size_t>(run_.count) * 4u, &flags, 4u);
    }
    // A draw of the same mesh as the run's last command is its next
    // instance: the command's records are consecutive and end here, and
    // instances rasterize in order, as the separate draws did. The
    // commands are only written (mapped memory may be write-combined):
    // the last one is kept here too. Culled runs drop a command when all
    // its instances' records are culled. Only instance records: whole
    // records may name different textures, which one draw's invocations
    // must not index non-uniformly.
    BatchRun::Command &last = run_.last;
    if (resident_ != nullptr) {
        resident_->draws.push_back({static_cast<std::uint32_t>(resident_->runs.size()), run_.count, count, first,
                                    vertexOffset});
    }
    if (instancingEnabled && resident_ == nullptr && run_.copies != nullptr && run_.commandCount != 0u &&
        last.count == count &&
        last.first == first && last.vertexOffset == vertexOffset) {
        ++last.instances;
        // instanceCount is the second word of both command kinds.
        std::memcpy(run_.commands + static_cast<std::size_t>(run_.commandCount - 1u) * run_.commandBytes + 4u,
                    &last.instances, sizeof last.instances);
    } else {
        last = {count, first, vertexOffset, 1u};
        std::byte *at = run_.commands + static_cast<std::size_t>(run_.commandCount++) * run_.commandBytes;
        if (indexed) {
            const VkDrawIndexedIndirectCommand command{count, 1u, first, vertexOffset, run_.count};
            std::memcpy(at, &command, sizeof command);
        } else {
            const VkDrawIndirectCommand command{count, 1u, first, run_.count};
            std::memcpy(at, &command, sizeof command);
        }
    }
    ++run_.count;
    return true;
}

namespace {

constexpr std::uint32_t InstanceStatsKeys = 4u;
struct InstanceStatsTotals {
    std::mutex mutex;
    std::array<std::unordered_set<std::uint64_t>, InstanceStatsKeys> keys;
    long draws = 0, adjacent = 0;
};

InstanceStatsTotals *InstanceStatsOn() {
    static InstanceStatsTotals *const totals =
            std::getenv("FOREVERVIEWER_INSTANCE_STATS") != nullptr ? new InstanceStatsTotals : nullptr;
    return totals;
}

std::uint64_t HashBytes(std::uint64_t hash, const void *bytes, std::size_t size) {
    const auto *at = static_cast<const unsigned char *>(bytes);
    for (std::size_t index = 0u; index < size; ++index) hash = (hash ^ at[index]) * 1099511628211ull;
    return hash;
}

}  // namespace

bool DrawState::TakeInstanceStats(InstanceStats *stats) {
    InstanceStatsTotals *totals = InstanceStatsOn();
    if (totals == nullptr) return false;
    std::lock_guard<std::mutex> lock(totals->mutex);
    *stats = {totals->draws, totals->adjacent, static_cast<long>(totals->keys[0].size()),
              static_cast<long>(totals->keys[1].size()), static_cast<long>(totals->keys[2].size()),
              static_cast<long>(totals->keys[3].size())};
    totals->draws = totals->adjacent = 0;
    for (auto &keys : totals->keys) keys.clear();
    return true;
}

void DrawState::NoteInstanceStats(bool indexed, std::uint32_t count, std::uint32_t first, std::int32_t vertexOffset,
                                  std::uint32_t instances) {
    InstanceStatsTotals *totals = InstanceStatsOn();
    if (totals == nullptr) return;
    constexpr std::uint64_t Basis = 14695981039346656037ull;
    // Parts: the pipeline key without the constant attributes, those, the
    // vertex buffer offsets, the large arrays, the rest.
    ResolveKey key = resolved_[resolvedLast_].key;
    const auto attributeConstants = key.constants;
    key.constants = {};
    std::array<std::uint64_t, 5> parts{};
    parts[0] = HashBytes(Basis, &key, sizeof key);
    parts[1] = HashBytes(Basis, attributeConstants.data(), sizeof attributeConstants);
    parts[2] = HashBytes(Basis, vertices_.offsets.data(), sizeof(VkDeviceSize) * vertices_.bindingCount);
    // The large arrays are not part of a record: they must be the same.
    const ProgramValues &values = Values();
    parts[3] = HashBytes(Basis, &values.lastLarge.data, sizeof values.lastLarge.data);
    std::uint64_t hash = HashBytes(Basis, vertices_.buffers.data(), sizeof(VkBuffer) * vertices_.bindingCount);
    if (indexed) {
        hash = HashBytes(hash, &vertices_.indexBuffer, sizeof vertices_.indexBuffer);
        hash = HashBytes(hash, &vertices_.indexOffset, sizeof vertices_.indexOffset);
        hash = HashBytes(hash, &vertices_.indexType, sizeof vertices_.indexType);
    }
    hash = HashBytes(hash, viewport_.data(), sizeof viewport_);
    hash = HashBytes(hash, depthRange_.data(), sizeof depthRange_);
    hash = HashBytes(hash, &scissorEnabled_, sizeof scissorEnabled_);
    if (scissorEnabled_) hash = HashBytes(hash, scissor_.data(), sizeof scissor_);
    hash = HashBytes(hash, depthBias_.data(), sizeof depthBias_);
    hash = HashBytes(hash, stencil_.data(), sizeof stencil_);
    hash = HashBytes(hash, blendConstants_.data(), sizeof blendConstants_);
    for (const auto &binding : storage_) {
        hash = HashBytes(hash, &binding.buffer, sizeof binding.buffer);
        hash = HashBytes(hash, &binding.offset, sizeof binding.offset);
    }
    const std::uint32_t args[4] = {indexed ? 1u : 0u, count, first, static_cast<std::uint32_t>(vertexOffset)};
    hash = HashBytes(hash, args, sizeof args);
    // Draws of several instances already are instanced.
    if (instances != 1u) hash = HashBytes(hash, &draws_, sizeof draws_);
    parts[4] = hash;
    // Keys: all parts, then all but one of parts 1-3.
    std::array<std::uint64_t, InstanceStatsKeys> keys{};
    for (std::uint32_t variant = 0u; variant < InstanceStatsKeys; ++variant) {
        std::uint64_t combined = Basis;
        for (std::uint32_t part = 0u; part < parts.size(); ++part) {
            if (variant != 0u && part == variant) continue;
            combined = HashBytes(combined, &parts[part], sizeof parts[part]);
        }
        keys[variant] = combined;
    }
    std::lock_guard<std::mutex> lock(totals->mutex);
    ++totals->draws;
    if (keys[0] == lastInstanceKey_) ++totals->adjacent;
    for (std::uint32_t variant = 0u; variant < InstanceStatsKeys; ++variant) totals->keys[variant].insert(keys[variant]);
    lastInstanceKey_ = keys[0];
}

bool DrawState::TermsHold(const std::vector<DepthOnlyRule::Term> &terms) {
    const std::vector<std::byte> &bytes = Values().bytes;
    for (const DepthOnlyRule::Term &term : terms) {
        if (!term.constant.Valid() || term.constant.offset + 4u > bytes.size()) return false;
        std::int32_t value = 0;
        std::memcpy(&value, bytes.data() + term.constant.offset, 4u);
        if ((value == term.value) != term.equal) return false;
    }
    return true;
}

void DrawState::SetDerived() {
    if (derived_ == nullptr || program_ != derived_->program || !derived_->target.Valid()) return;
    const std::int32_t value = TermsHold(derived_->terms) ? 1 : 0;
    SetInts(derived_->target, &value, 1u);
}

bool DrawState::DepthOnlyAllows() {
    const DepthOnlyRule &rule = *depthOnly_;
    // A pre-pass takes LESS too (it tests LEQUAL: DepthOnlyDesc).
    const bool compareAllowed = desc_.depthCompare == VK_COMPARE_OP_LESS_OR_EQUAL ||
            (rule.forcedValue != 0u && desc_.depthCompare == VK_COMPARE_OP_LESS);
    if (program_ != rule.program || desc_.depthTest == 0u || desc_.depthWrite == 0u ||
        !compareAllowed || desc_.stencilTest != 0u || desc_.alphaToCoverage != 0u ||
        desc_.logicOp != 0u) {
        return false;
    }
    for (const AttachmentBlend &blend : desc_.blend) {
        if (blend.enable != 0u) return false;
    }
    return TermsHold(rule.terms);
}

void DrawState::DepthOnlyDesc(PipelineDesc *desc) const {
    if (depthOnly_ == nullptr) return;
    if (depthOnly_->forcedValue != 0u) {
        if (program_ == nullptr) return;
        desc->depthCompare = static_cast<std::uint8_t>(VK_COMPARE_OP_LESS_OR_EQUAL);
        for (const Specialization &specialization : program_->Specializations()) {
            if (specialization.offset == depthOnly_->forced.offset &&
                specialization.bit == Specialization::WholeWord) {
                desc->specialized[specialization.word] = depthOnly_->forcedValue;
            }
        }
        return;
    }
    for (AttachmentBlend &blend : desc->blend) blend.writeMask = 0u;
    desc->fragmentless = 1u;
}

void DrawState::AuditWords(std::size_t offset, std::size_t size) {
    if (program_ == nullptr) return;
    AuditSync();
    std::vector<std::uint8_t> &words = auditWords_[program_];
    const std::size_t last = (offset + size + 3u) / 4u;
    if (words.size() < last) words.resize(last, 0u);
    for (std::size_t word = offset / 4u; word < last; ++word) words[word] = 1u;
    std::vector<std::uint64_t> &writers = auditWordWriters_[program_];
    if (writers.size() < last) writers.resize(last, 0u);
    for (std::size_t word = offset / 4u; word < last; ++word) writers[word] = auditGeneration_;
}

void DrawState::AuditTake(const DrawState &other, bool merge) {
    if (!StateAudit::On()) return;
    AuditSync();
    // The values (copied or adopted) are other's: so are their writers.
    auditFieldWriters_ = other.auditFieldWriters_;
    auditWordWriters_ = other.auditWordWriters_;
    const bool current = other.auditGeneration_ == auditGeneration_;
    if (!merge) {
        auditFields_ = current ? other.auditFields_ : 0u;
        if (current) auditWords_ = other.auditWords_;
        else auditWords_.clear();
        return;
    }
    if (!current) return;
    auditFields_ |= other.auditFields_;
    for (const auto &[program, words] : other.auditWords_) {
        std::vector<std::uint8_t> &mine = auditWords_[program];
        if (mine.size() < words.size()) mine.resize(words.size(), 0u);
        for (std::size_t word = 0u; word < words.size(); ++word) mine[word] |= words[word];
    }
}

namespace {

// The constant words a uniform's values occupy (each element, each matrix
// column), as DrawState writes them.
template <typename Visit>
void ForEachConstantWord(const Constant &slot, const Visit &visit) {
    std::uint32_t columns = 1u, rows = 1u;
    switch (slot.type) {
    case ConstantType::Vec2: case ConstantType::IVec2: case ConstantType::UVec2: rows = 2u; break;
    case ConstantType::Vec3: case ConstantType::IVec3: case ConstantType::UVec3: rows = 3u; break;
    case ConstantType::Vec4: case ConstantType::IVec4: case ConstantType::UVec4: rows = 4u; break;
    case ConstantType::Mat2: columns = rows = 2u; break;
    case ConstantType::Mat3: columns = rows = 3u; break;
    case ConstantType::Mat4: columns = rows = 4u; break;
    default: break;
    }
    const std::uint32_t columnStride = slot.matrixStride != 0u ? slot.matrixStride : 16u;
    for (std::uint32_t element = 0u; element < std::max(slot.count, 1u); ++element) {
        const std::uint32_t base = slot.offset + element * slot.arrayStride;
        for (std::uint32_t column = 0u; column < columns; ++column) {
            for (std::uint32_t row = 0u; row < rows; ++row) visit((base + column * columnStride) / 4u + row);
        }
    }
}

}  // namespace

void DrawState::AuditDraw() {
    if (!StateAudit::On() || program_ == nullptr) return;
    AuditSync();
    std::uint32_t reads = AuditProgram | AuditTopology | AuditPolygonMode | AuditCull | AuditVertexInput |
            AuditColorMask | AuditViewport | AuditDepthRange | AuditZeroToOne | AuditClipPlanes | AuditProvoking |
            AuditTopOrigin | AuditAlphaToCoverage | AuditDepthClamp | AuditDepthTest | AuditBlendEnable |
            AuditStencilTest | AuditScissorEnable | AuditDepthBias;
    if (desc_.depthTest != 0u) reads |= AuditDepthWrite | AuditDepthCompare;
    if (desc_.depthBias != 0u) reads |= AuditDepthBiasValues;
    if (desc_.stencilTest != 0u) reads |= AuditStencilState;
    for (const AttachmentBlend &blend : desc_.blend) {
        if (blend.enable != 0u) reads |= AuditBlendFactors | AuditBlendConstants;
    }
    if (scissorEnabled_) reads |= AuditScissorBox;
    if (desc_.topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST || desc_.topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP)
        reads |= AuditLineWidth;
    const std::uint32_t carried = reads & ~auditFields_ & ~auditReportedFields_;
    if (carried != 0u) {
        StateAudit::ReadFields(carried, auditFieldWriters_.data());
        auditReportedFields_ |= carried;
    }
    static const std::vector<std::uint8_t> none;
    const auto found = auditWords_.find(program_);
    const std::vector<std::uint8_t> &words = found != auditWords_.end() ? found->second : none;
    static const std::vector<std::uint64_t> noWriters;
    const auto foundWriters = auditWordWriters_.find(program_);
    const std::vector<std::uint64_t> &writers = foundWriters != auditWordWriters_.end() ? foundWriters->second : noWriters;
    for (const auto &[name, slot] : program_->Uniforms()) {
        bool written = true;
        std::uint64_t writer = 0u;
        ForEachConstantWord(slot, [&](std::uint32_t word) {
            const bool here = word < words.size() && words[word] != 0u;
            written = written && here;
            if (!here && word < writers.size()) writer = std::max(writer, writers[word]);
        });
        if (!written && auditReported_.insert(&slot).second) StateAudit::ReadConstant(*program_, name, writer);
    }
}

void DrawState::Draw(std::uint32_t vertices, std::uint32_t firstVertex, std::uint32_t instances,
                     std::uint32_t firstInstance) {
    if (program_ == nullptr || vertices == 0u || instances == 0u) return;
    SetDerived();
    if (depthOnly_ != nullptr && !DepthOnlyAllows()) {
        if (capture_ != nullptr) CaptureDraw(false, vertices, firstVertex, 0, instances, firstInstance);
        return;
    }
    AuditDraw();
    if (BatchDraw(false, vertices, firstVertex, 0, instances, firstInstance)) {
        ++draws_;
        if (capture_ != nullptr) CaptureDraw(false, vertices, firstVertex, 0, instances, firstInstance);
        return;
    }
    FlushBatch();
    Prepare();
    recorder_->Draw(vertices, instances, firstVertex, firstInstance);
    NoteInstanceStats(false, vertices, firstVertex, 0, instances);
    ++draws_;
    if (capture_ != nullptr) CaptureDraw(false, vertices, firstVertex, 0, instances, firstInstance);
}

void DrawState::DrawIndexed(std::uint32_t indices, std::uint32_t firstIndex, std::int32_t vertexOffset,
                            std::uint32_t instances, std::uint32_t firstInstance) {
    if (program_ == nullptr || indices == 0u || instances == 0u) return;
    SetDerived();
    if (depthOnly_ != nullptr && !DepthOnlyAllows()) {
        if (capture_ != nullptr) CaptureDraw(true, indices, firstIndex, vertexOffset, instances, firstInstance);
        return;
    }
    AuditDraw();
    if (BatchDraw(true, indices, firstIndex, vertexOffset, instances, firstInstance)) {
        ++draws_;
        if (capture_ != nullptr) CaptureDraw(true, indices, firstIndex, vertexOffset, instances, firstInstance);
        return;
    }
    FlushBatch();
    Prepare();
    recorder_->IndexBuffer(vertices_.indexBuffer, vertices_.indexOffset, vertices_.indexType);
    recorder_->DrawIndexed(indices, instances, firstIndex, vertexOffset, firstInstance);
    NoteInstanceStats(true, indices, firstIndex, vertexOffset, instances);
    ++draws_;
    if (capture_ != nullptr) CaptureDraw(true, indices, firstIndex, vertexOffset, instances, firstInstance);
}

void DrawState::Capture(std::vector<CapturedDraw> *draws) {
    capture_ = draws;
    captureWritten_.clear();
}

namespace {

// Equal captured states and words, kept once (see CapturedDraw). Entries
// whose last user went are dropped as the tables grow.
template <typename T>
class Interned {
public:
    std::shared_ptr<const T> Get(T &&value, std::uint64_t hash, bool (*equal)(const T &, const T &)) {
        std::lock_guard lock(mutex_);
        // Entries whose last user went are dropped on the way: objects
        // made again and again (captures retried) share a hash.
        auto [entry, last] = entries_.equal_range(hash);
        while (entry != last) {
            std::shared_ptr<const T> kept = entry->second.lock();
            if (!kept) {
                entry = entries_.erase(entry);
                continue;
            }
            if (equal(*kept, value)) return kept;
            ++entry;
        }
        if (entries_.size() >= 2u * pruned_ + 1024u) {
            for (auto entry = entries_.begin(); entry != entries_.end();) {
                entry = entry->second.expired() ? entries_.erase(entry) : std::next(entry);
            }
            pruned_ = entries_.size();
        }
        auto made = std::make_shared<const T>(std::move(value));
        entries_.emplace(hash, made);
        return made;
    }

private:
    std::mutex mutex_;
    std::unordered_multimap<std::uint64_t, std::weak_ptr<const T>> entries_;
    std::size_t pruned_ = 0u;
};

std::uint64_t HashWords(std::uint64_t hash, const void *bytes, std::size_t size) {
    const auto *at = static_cast<const unsigned char *>(bytes);
    for (std::size_t index = 0u; index + 8u <= size; index += 8u) {
        std::uint64_t word;
        std::memcpy(&word, at + index, 8u);
        hash = (hash ^ word) * 0x100000001b3ull;
        hash ^= hash >> 29u;
    }
    for (std::size_t index = size & ~std::size_t(7); index < size; ++index) hash = (hash ^ at[index]) * 0x100000001b3ull;
    return hash;
}

std::atomic<std::uint64_t> wordsSerial{0u};

}  // namespace

void DrawState::CaptureDraw(bool indexed, std::uint32_t count, std::uint32_t first, std::int32_t vertexOffset,
                            std::uint32_t instances, std::uint32_t firstInstance) {
    CapturedDraw draw;
    static_assert(std::is_trivially_copyable_v<Saved>);
    {
        // Compared as bytes: padding may make equal states differ, never
        // different ones equal.
        static Interned<Saved> states;
        Saved state;
        std::memset(&state, 0, sizeof state);
        const Saved now = Save();
        std::memcpy(&state, &now, sizeof state);
        const std::uint64_t hash = HashWords(0xcbf29ce484222325ull, &state, sizeof state);
        draw.state = states.Get(std::move(state), hash, [](const Saved &a, const Saved &b) {
            return std::memcmp(&a, &b, sizeof a) == 0;
        });
    }
    draw.indexed = indexed;
    draw.count = count;
    draw.first = first;
    draw.vertexOffset = vertexOffset;
    draw.instances = instances;
    draw.firstInstance = firstInstance;
    draw.generation = gpu_.ResourceGeneration();
    const std::vector<std::byte> &bytes = Values().bytes;
    const std::size_t words = std::min(captureWritten_.size() * 64u, bytes.size() / 4u);
    // Runs of written words, those of instanced uniforms apart.
    CapturedDraw::Words shared, instancedWords;
    const auto instance = [&](std::size_t word) { return program_->InstanceWord(static_cast<std::uint32_t>(4u * word)); };
    for (std::size_t word = 0u; word < words;) {
        if ((captureWritten_[word / 64u] >> (word % 64u) & 1u) == 0u) {
            ++word;
            continue;
        }
        const std::size_t start = word;
        const bool instanced = instance(word);
        while (word < words && (captureWritten_[word / 64u] >> (word % 64u) & 1u) != 0u && instance(word) == instanced) {
            ++word;
        }
        auto &runs = instanced ? instancedWords.runs : shared.runs;
        auto &values = instanced ? instancedWords.words : shared.words;
        runs.emplace_back(static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(word - start));
        const std::size_t at = values.size();
        values.resize(at + (word - start));
        std::memcpy(values.data() + at, bytes.data() + start * 4u, (word - start) * 4u);
    }
    {
        static Interned<CapturedDraw::Words> sharedWords;
        std::uint64_t hash = HashWords(0xcbf29ce484222325ull, shared.runs.data(), shared.runs.size() * 8u);
        hash = HashWords(hash, shared.words.data(), shared.words.size() * 4u);
        // A serial per object made: Get keeps an equal one or makes this one.
        shared.serial = ++wordsSerial;
        std::size_t at = 0u;
        for (const auto &[first, count] : shared.runs) {
            const std::size_t end = first + count;
            if (shared.mask.size() * 64u < end) shared.mask.resize((end + 63u) / 64u, 0u);
            if (shared.dense.size() < end) shared.dense.resize(end, 0u);
            for (std::size_t word = first; word < end; ++word) {
                shared.mask[word / 64u] |= 1ull << (word % 64u);
                shared.dense[word] = shared.words[at++];
            }
        }
        draw.shared = sharedWords.Get(std::move(shared), hash, [](const CapturedDraw::Words &a, const CapturedDraw::Words &b) {
            return a.runs == b.runs && a.words == b.words;
        });
        draw.sharedSerial = draw.shared->serial;
    }
    CapturedDraw::InstanceWords &packed = draw.instance;
    if (instancedWords.runs.size() <= packed.MaxRuns && instancedWords.words.size() <= packed.MaxWords &&
        (instancedWords.runs.empty() || instancedWords.runs.back().first + instancedWords.runs.back().second <= 0xffffu)) {
        packed.runCount = static_cast<std::uint8_t>(instancedWords.runs.size());
        packed.wordCount = static_cast<std::uint8_t>(instancedWords.words.size());
        for (std::size_t run = 0u; run < instancedWords.runs.size(); ++run) {
            packed.runs[run] = {static_cast<std::uint16_t>(instancedWords.runs[run].first),
                                 static_cast<std::uint16_t>(instancedWords.runs[run].second)};
        }
        std::copy(instancedWords.words.begin(), instancedWords.words.end(), packed.words.begin());
    } else {
        packed.more = std::make_shared<const CapturedDraw::Words>(std::move(instancedWords));
    }
    captureWritten_.clear();
    capture_->push_back(std::move(draw));
}

bool DrawState::ResidentBatchable(const CapturedDraw &draw) {
    if (draw.end) return true;
    const Saved &state = *draw.state;
    return state.program != nullptr && state.program->Resident() != nullptr && draw.instances == 1u &&
            draw.firstInstance == 0u && state.vertices.instanceBindings == 0u &&
            (!draw.indexed || state.vertices.indexBuffer != VK_NULL_HANDLE);
}

void DrawState::CaptureEnd() {
    if (capture_ == nullptr || program_ == nullptr) return;
    CaptureDraw(false, 0u, 0u, 0, 0u, 0u);
    CapturedDraw &end = capture_->back();
    end.end = true;
    if (capture_->size() < 2u) {
        end.endFields = 0xffffu;
        return;
    }
    const CapturedDraw &last = (*capture_)[capture_->size() - 2u];
    // Nothing changed after the last draw: nothing to set again.
    if (end.state == last.state && end.shared->runs.empty() && end.instance.Empty()) {
        capture_->pop_back();
        return;
    }
    // What changed, for ReplayEnd to set only that.
    using D = CapturedDraw;
    const Saved &a = *last.state, &b = *end.state;
    end.endBase = &a;
    const auto differs = [](const auto &x, const auto &y) { return std::memcmp(&x, &y, sizeof x) != 0; };
    std::uint16_t fields = 0u;
    if (a.program != b.program) fields |= D::EndProgram;
    if (differs(a.vertices, b.vertices)) fields |= D::EndVertices;
    if (differs(a.viewport, b.viewport) || differs(a.depthRange, b.depthRange)) fields |= D::EndViewport;
    if (a.scissorEnabled != b.scissorEnabled || differs(a.scissor, b.scissor)) fields |= D::EndScissor;
    if (differs(a.depthBias, b.depthBias)) fields |= D::EndDepthBias;
    if (differs(a.stencil, b.stencil)) fields |= D::EndStencil;
    if (differs(a.blendConstants, b.blendConstants)) fields |= D::EndBlendConstants;
    if (differs(a.lineWidth, b.lineWidth)) fields |= D::EndLineWidth;
    if (a.topOrigin != b.topOrigin) fields |= D::EndTopOrigin;
    if (a.cullEnabled != b.cullEnabled || a.cullFace != b.cullFace) fields |= D::EndCull;
    const auto *descA = reinterpret_cast<const unsigned char *>(&a.desc);
    const auto *descB = reinterpret_cast<const unsigned char *>(&b.desc);
    for (std::size_t at = 0u; at < sizeof(PipelineDesc); ++at) {
        if (descA[at] == descB[at]) continue;
        if (end.descPatchCount == end.descPatches.size()) {
            fields |= D::EndDesc;
            end.descPatchCount = 0u;
            break;
        }
        end.descPatches[end.descPatchCount++] = {static_cast<std::uint16_t>(at), descB[at]};
    }
    end.endFields = fields;
}

void DrawState::ReplayEnd(const CapturedDraw &end) {
    // After the instance's last draw (Replay) only values and bounds
    // changed: the state is set again where the code changed it after.
    if (end.state.get() != replayState_) {
        if (end.endBase != replayState_) {
            ReplayState(*end.state);
        } else {
            using D = CapturedDraw;
            const Saved &state = *end.state;
            const std::uint16_t fields = end.endFields;
            if (fields & D::EndProgram) program_ = state.program;
            if (fields & D::EndDesc) {
                desc_ = state.desc;
            } else {
                auto *desc = reinterpret_cast<unsigned char *>(&desc_);
                for (std::uint32_t patch = 0u; patch < end.descPatchCount; ++patch) {
                    desc[end.descPatches[patch].first] = end.descPatches[patch].second;
                }
            }
            if (fields & D::EndVertices) vertices_ = state.vertices;
            if (fields & D::EndViewport) {
                viewport_ = state.viewport;
                depthRange_ = state.depthRange;
            }
            if (fields & D::EndScissor) {
                scissorEnabled_ = state.scissorEnabled;
                scissor_ = state.scissor;
            }
            if (fields & D::EndDepthBias) depthBias_ = state.depthBias;
            if (fields & D::EndStencil) stencil_ = state.stencil;
            if (fields & D::EndBlendConstants) blendConstants_ = state.blendConstants;
            if (fields & D::EndLineWidth) lineWidth_ = state.lineWidth;
            if (fields & D::EndTopOrigin) topOrigin_ = state.topOrigin;
            if (fields & D::EndCull) {
                cullEnabled_ = state.cullEnabled;
                cullFace_ = state.cullFace;
            }
            replayState_ = &state;
        }
    }
    if (pendingEnd_ != nullptr) WritePendingEnd();
    pendingEnd_ = &end;
}

void DrawState::WritePendingEnd() {
    const CapturedDraw &end = *pendingEnd_;
    pendingEnd_ = nullptr;
    // Its words are the end state's program's.
    const Program *program = program_;
    program_ = end.state->program;
    ReplayWords(end, false);
    program_ = program;
}

bool DrawState::EndCovered(const CapturedDraw &end, const CapturedDraw &draw) {
    if (end.state->program != draw.state->program || end.instance.more != nullptr || draw.instance.more != nullptr) {
        return false;
    }
    const CapturedDraw::Words &endShared = *end.shared, &drawShared = *draw.shared;
    if (endShared.mask.size() > drawShared.mask.size()) return false;
    for (std::size_t block = 0u; block < endShared.mask.size(); ++block) {
        if ((endShared.mask[block] & ~drawShared.mask[block]) != 0u) return false;
    }
    for (std::uint32_t run = 0u; run < end.instance.runCount; ++run) {
        const std::uint32_t first = end.instance.runs[run].first, last = first + end.instance.runs[run].second;
        bool inside = false;
        for (std::uint32_t other = 0u; other < draw.instance.runCount && !inside; ++other) {
            const std::uint32_t from = draw.instance.runs[other].first;
            inside = first >= from && last <= from + draw.instance.runs[other].second;
        }
        if (!inside) return false;
    }
    return true;
}

void DrawState::BeginReplay(const CapturedDraw &draw) {
    // The last instance's words after its draw that this draw writes
    // anyway need not be written first (the values end the same).
    if (pendingEnd_ != nullptr && EndCovered(*pendingEnd_, draw)) pendingEnd_ = nullptr;
    ReplayState(*draw.state);
    ReplayWords(draw, true);
}

void DrawState::ReplayState(const Saved &state) {
    // Everything but the storage buffers, which world draws leave as the
    // pass has them.
    replayState_ = &state;
    program_ = state.program;
    desc_ = state.desc;
    vertices_ = state.vertices;
    viewport_ = state.viewport;
    depthRange_ = state.depthRange;
    scissorEnabled_ = state.scissorEnabled;
    scissor_ = state.scissor;
    depthBias_ = state.depthBias;
    stencil_ = state.stencil;
    blendConstants_ = state.blendConstants;
    lineWidth_ = state.lineWidth;
    topOrigin_ = state.topOrigin;
    cullEnabled_ = state.cullEnabled;
    cullFace_ = state.cullFace;
}

void DrawState::ReplayWords(const CapturedDraw &draw, bool overlay) {
    ProgramValues &values = Values();
    // As Write (replays never capture): a run that differs is copied and
    // marked changed.
    const std::size_t size = values.bytes.size();
    const auto apply = [&](const auto *runs, std::size_t runCount, const std::uint32_t *words) {
        std::size_t at = 0u;
        for (std::size_t run = 0u; run < runCount; ++run) {
            const std::uint32_t first = runs[run].first, count = runs[run].second;
            if ((first + count) * 4u > size) break;
            const std::uint32_t *from = words + at;
            at += count;
            std::byte *to = values.bytes.data() + first * 4u;
            if (resident_ != nullptr) values.ResidentWritten(first * 4u, count * 4u);
            if (std::memcmp(to, from, count * 4u) != 0) {
                std::memcpy(to, from, count * 4u);
                MarkChanged(values, first * 4u, count * 4u);
                if (!overlay && values.overlay) values.Touch(first * 4u, count * 4u);
            }
        }
    };
    const auto applyWords = [&](const CapturedDraw::Words &words) {
        apply(words.runs.data(), words.runs.size(), words.words.data());
    };
    const auto applyInstance = [&](const CapturedDraw::InstanceWords &words) {
        if (words.more != nullptr) applyWords(*words.more);
        else apply(words.runs.data(), words.runCount, words.words.data());
    };
    // Words written after a draw (CaptureEnd) are written as Write would.
    if (!overlay) {
        applyWords(*draw.shared);
        applyInstance(draw.instance);
        return;
    }
    // Draws of one material write the same words but for the instanced
    // uniforms. When this draw's equal the last replayed draw's, the values
    // hold them already except those written since.
    const CapturedDraw::Words &shared = *draw.shared;
    if (values.overlay && values.overlaySerial == draw.sharedSerial) {
        // Only the words written since, as spans of consecutive words.
        const std::size_t blocks = std::min(values.touched.size(), shared.mask.size());
        for (std::size_t block = 0u; values.touchedAny && block < blocks; ++block) {
            std::uint64_t bits = values.touched[block] & shared.mask[block];
            while (bits != 0u) {
                const auto start = static_cast<std::uint32_t>(__builtin_ctzll(bits));
                std::uint32_t end = start + 1u;
                while (end < 64u && (bits >> end & 1u) != 0u) ++end;
                bits &= end == 64u ? ~(~0ull << start) : ~(((1ull << (end - start)) - 1u) << start);
                const std::size_t first = 64u * block + start, count = end - start;
                if ((first + count) * 4u > size) break;
                std::byte *to = values.bytes.data() + first * 4u;
                const std::uint32_t *from = shared.dense.data() + first;
                if (resident_ != nullptr) values.ResidentWritten(first * 4u, count * 4u);
                if (std::memcmp(to, from, count * 4u) != 0) {
                    std::memcpy(to, from, count * 4u);
                    MarkChanged(values, first * 4u, count * 4u);
                }
            }
        }
    } else {
        applyWords(shared);
        values.overlaySerial = draw.sharedSerial;
        values.overlay = true;
    }
    applyInstance(draw.instance);
    if (values.touchedAny) {
        std::fill(values.touched.begin(), values.touched.end(), 0u);
        values.touchedAny = false;
    }
}

void DrawState::EndReplay(const CapturedDraw &draw, std::int32_t vertexOffset) {
    if (draw.indexed) {
        DrawIndexed(draw.count, draw.first, draw.vertexOffset + vertexOffset, draw.instances, draw.firstInstance);
    } else {
        Draw(draw.count, draw.first, draw.instances, draw.firstInstance);
    }
}

void DrawState::DrawIndexedIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count,
                                    std::uint32_t stride) {
    if (program_ == nullptr || count == 0u) return;
    SetDerived();
    AuditDraw();
    FlushBatch();
    Prepare();
    recorder_->IndexBuffer(vertices_.indexBuffer, vertices_.indexOffset, vertices_.indexType);
    recorder_->DrawIndexedIndirect(buffer, offset, count, stride);
    ++draws_;
}

void DrawState::DrawIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    if (program_ == nullptr || count == 0u) return;
    SetDerived();
    AuditDraw();
    FlushBatch();
    Prepare();
    recorder_->DrawIndirect(buffer, offset, count, stride);
    ++draws_;
}

void DrawState::DrawIndexedIndirectCount(VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer,
                                         VkDeviceSize countOffset, std::uint32_t maxCount, std::uint32_t stride) {
    if (program_ == nullptr || maxCount == 0u) return;
    SetDerived();
    AuditDraw();
    FlushBatch();
    Prepare();
    recorder_->IndexBuffer(vertices_.indexBuffer, vertices_.indexOffset, vertices_.indexType);
    recorder_->DrawIndexedIndirectCount(buffer, offset, countBuffer, countOffset, maxCount, stride);
    ++draws_;
}

RingSpan DrawState::Stream(const void *bytes, std::size_t size, VkDeviceSize alignment) {
    // Streamed bytes may be bound as storage buffers.
    alignment = std::max(alignment, gpu_.GetDevice().Properties().limits.minStorageBufferOffsetAlignment);
    return Target().Stream(bytes, size, alignment);
}

void DrawState::ClearColor(float red, float green, float blue, float alpha, std::uint32_t attachment) {
    FlushBatch();
    Gpu::Lane &lane = gpu_.L();
    const PassTarget &target = lane.target;
    const bool whole = !scissorEnabled_;
    if (whole && this == lane.state && lane.pass == nullptr) {
        PassClear clear;
        clear.clearColors = 1u << attachment;
        clear.colors[attachment] = {red, green, blue, alpha};
        gpu_.EnsurePass(&clear);
        return;
    }
    Recorder &recorder = Target();
    VkRect2D rect{{0, 0}, {target.width, target.height}};
    if (recorderPass_ != nullptr) rect.extent = {recorderPass_->Target().width, recorderPass_->Target().height};
    if (scissorEnabled_) {
        rect.offset = {std::max(scissor_[0], 0), std::max(scissor_[1], 0)};
        rect.extent = {static_cast<std::uint32_t>(std::max(scissor_[2], 0)),
                       static_cast<std::uint32_t>(std::max(scissor_[3], 0))};
    }
    recorder.ClearColor(attachment, {red, green, blue, alpha}, rect);
}

void DrawState::ClearDepthStencil(bool depth, float value, bool stencil, std::uint32_t stencilValue) {
    FlushBatch();
    Gpu::Lane &lane = gpu_.L();
    const bool whole = !scissorEnabled_;
    if (whole && this == lane.state && lane.pass == nullptr) {
        PassClear clear;
        clear.clearDepth = depth;
        clear.depth = value;
        clear.clearStencil = stencil;
        clear.stencil = stencilValue;
        gpu_.EnsurePass(&clear);
        return;
    }
    Recorder &recorder = Target();
    VkRect2D rect{{0, 0}, {recorderPass_->Target().width, recorderPass_->Target().height}};
    if (scissorEnabled_) {
        rect.offset = {std::max(scissor_[0], 0), std::max(scissor_[1], 0)};
        rect.extent = {static_cast<std::uint32_t>(std::max(scissor_[2], 0)),
                       static_cast<std::uint32_t>(std::max(scissor_[3], 0))};
    }
    recorder.ClearDepthStencil(depth, value, stencil, stencilValue, rect);
}

void DrawState::BeginQuery(std::uint32_t query) {
    FlushBatch();
    Target().BeginQuery(query, true);
}
void DrawState::EndQuery(std::uint32_t query) {
    FlushBatch();
    Target().EndQuery(query);
}

void DrawState::ForgetDeadPrograms() {
    const std::uint64_t destroyed = Program::Destroyed();
    if (destroyed == programsDestroyedSeen_) return;
    programsDestroyedSeen_ = destroyed;
    for (auto entry = values_.begin(); entry != values_.end();) {
        entry = Program::Alive(entry->first) ? std::next(entry) : values_.erase(entry);
    }
    currentValues_ = nullptr;
    currentValuesProgram_ = 0u;
    recentValues_ = {};
    changedPrograms_.clear();
    changesLost_ = true;
    // The stats name programs by address.
    uploadRows_.clear();
    largeValues_ = nullptr;
}

const std::vector<std::byte> &DrawState::ValuesOf(const Program &program) const {
    const auto found = values_.find(program.Id());
    if (found != values_.end() && found->second.epoch == copyEpoch_) return found->second.bytes;
    return source_ != nullptr ? source_->ValuesOf(program) : program.Defaults();
}

void DrawState::CopyStateFrom(const DrawState &other) {
    AuditTake(other, false);
    FlushBatch();
    if (pendingEnd_ != nullptr) WritePendingEnd();
    // The values are new objects: their large records too.
    largeValues_ = nullptr;
    program_ = other.program_;
    // Values are copied per program as draws first use them.
    ++copyEpoch_;
    currentValues_ = nullptr;
    source_ = &other;
    desc_ = other.desc_;
    vertices_ = other.vertices_;
    viewport_ = other.viewport_;
    depthRange_ = other.depthRange_;
    scissorEnabled_ = other.scissorEnabled_;
    scissor_ = other.scissor_;
    depthBias_ = other.depthBias_;
    stencil_ = other.stencil_;
    blendConstants_ = other.blendConstants_;
    lineWidth_ = other.lineWidth_;
    topOrigin_ = other.topOrigin_;
    cullEnabled_ = other.cullEnabled_;
    cullFace_ = other.cullFace_;
    storage_ = other.storage_;
    storageDirty_ = ~0u;
}

void DrawState::AdoptStateFrom(DrawState &other) {
    AuditTake(other, true);
    FlushBatch();
    if (other.pendingEnd_ != nullptr) other.WritePendingEnd();
    program_ = other.program_;
    desc_ = other.desc_;
    vertices_ = other.vertices_;
    viewport_ = other.viewport_;
    depthRange_ = other.depthRange_;
    scissorEnabled_ = other.scissorEnabled_;
    scissor_ = other.scissor_;
    depthBias_ = other.depthBias_;
    stencil_ = other.stencil_;
    blendConstants_ = other.blendConstants_;
    lineWidth_ = other.lineWidth_;
    topOrigin_ = other.topOrigin_;
    cullEnabled_ = other.cullEnabled_;
    cullFace_ = other.cullFace_;
    storage_ = other.storage_;
    storageDirty_ = ~0u;
    // The values other wrote since its CopyStateFrom (those it noted).
    if (other.writtenEpoch_ == other.copyEpoch_) {
        for (const std::uint32_t id : other.written_) {
            const auto found = other.values_.find(id);
            if (found == other.values_.end()) continue;
            const ProgramValues &from = found->second;
            if (from.epoch != other.copyEpoch_ || from.writeEpoch != other.copyEpoch_) continue;
            TakeValues(id, from);
        }
    }
    currentValues_ = nullptr;
    recentValues_ = {};
}

void DrawState::TakeValues(std::uint32_t id, const ProgramValues &from) {
    auto found = values_.find(id);
    if (found == values_.end()) {
        found = values_.emplace(id, ProgramValues{}).first;
        ++valuesTaken_;
    } else if (found->second.epoch != copyEpoch_) {
        ++valuesTaken_;
    } else if (found->second.bytes == from.bytes) {
        return;
    }
    ProgramValues &values = found->second;
    values.bytes = from.bytes;
    values.epoch = copyEpoch_;
    NoteWritten(values, id);
    values.dirty = 3u;
    ++values.largeVersion;
    values.sharedAll = values.sharedAny = true;
    values.overlay = false;
    ++values.version;
    if (trackChanges_ && !values.listed) {
        values.listed = true;
        changedPrograms_.push_back(id);
    }
}

void DrawState::KeepValuesOf(const DrawState &other) {
    AuditTake(other, false);
    FlushBatch();
    ++copyEpoch_;
    source_ = nullptr;
    currentValues_ = nullptr;
    recentValues_ = {};
    keptValuesTaken_ = other.valuesTaken_;
    for (const auto &[id, from] : other.values_) {
        if (from.epoch != other.copyEpoch_) continue;
        ProgramValues &to = values_[id];
        to.bytes = from.bytes;
        to.epoch = copyEpoch_;
    }
}

void DrawState::RestoreFrom(DrawState &snapshot, const Saved &saved) {
    FlushBatch();
    // The snapshot's values come back: so do its marks (the fields' are
    // saved's, Restore).
    const std::uint32_t restoredFields = saved.auditGeneration == StateAudit::Generation() ? saved.auditFields : 0u;
    AuditTake(snapshot, false);
    Restore(saved);
    if (StateAudit::On()) auditFields_ = restoredFields;
    // Programs this state had no values for then (entries made current
    // since) read again what they read then: the defaults (a state with a
    // source_ is not kept). Their entries go stale; their bytes are taken
    // again on first use, keeping the uploads of parts still equal.
    if (valuesTaken_ != snapshot.keptValuesTaken_) {
        for (auto &[id, values] : values_) {
            if (values.epoch != copyEpoch_) continue;
            const auto kept = snapshot.values_.find(id);
            if (kept != snapshot.values_.end() && kept->second.epoch == snapshot.copyEpoch_) continue;
            values.epoch = StaleEpoch;
            ++values.version;
            if (trackChanges_ && !values.listed) {
                values.listed = true;
                changedPrograms_.push_back(id);
            }
        }
    }
    for (const auto &[id, from] : snapshot.values_) {
        if (from.epoch != snapshot.copyEpoch_) continue;
        TakeValues(id, from);
    }
    currentValues_ = nullptr;
    recentValues_ = {};
}

void DrawState::SnapshotOf(DrawState &other) {
    AuditTake(other, false);
    FlushBatch();
    if (pendingEnd_ != nullptr) WritePendingEnd();
    if (other.pendingEnd_ != nullptr) other.WritePendingEnd();
    largeValues_ = nullptr;
    program_ = other.program_;
    source_ = nullptr;
    currentValues_ = nullptr;
    recentValues_ = {};
    desc_ = other.desc_;
    vertices_ = other.vertices_;
    viewport_ = other.viewport_;
    depthRange_ = other.depthRange_;
    scissorEnabled_ = other.scissorEnabled_;
    scissor_ = other.scissor_;
    depthBias_ = other.depthBias_;
    stencil_ = other.stencil_;
    blendConstants_ = other.blendConstants_;
    lineWidth_ = other.lineWidth_;
    topOrigin_ = other.topOrigin_;
    cullEnabled_ = other.cullEnabled_;
    cullFace_ = other.cullFace_;
    storage_ = other.storage_;
    storageDirty_ = ~0u;
    // Programs other has no values for read their defaults, as from other.
    const auto copy = [&](std::uint32_t id, ProgramValues &from) {
        from.listed = false;
        if (from.epoch != other.copyEpoch_) {
            // other reads them from its own source, or (none) the defaults:
            // so does this state then.
            if (other.source_ == nullptr) {
                const auto found = values_.find(id);
                if (found != values_.end()) {
                    found->second.epoch = StaleEpoch;
                    found->second.copiedVersion = ~std::uint64_t(0);
                }
            }
            return;
        }
        ProgramValues &to = values_[id];
        if (to.copiedVersion == from.version && to.bytes.size() == from.bytes.size()) return;
        to.bytes = from.bytes;
        to.overlay = false;
        to.copiedVersion = from.version;
        to.epoch = copyEpoch_;
    };
    if (other.changesLost_ || !other.trackChanges_) {
        values_.clear();
        for (auto &[id, from] : other.values_) copy(id, from);
        other.changesLost_ = !other.trackChanges_;
    } else {
        for (const std::uint32_t id : other.changedPrograms_) {
            const auto found = other.values_.find(id);
            if (found != other.values_.end()) copy(id, found->second);
        }
    }
    other.changedPrograms_.clear();
}

// -------------------------------------------------------------------- Gpu

Gpu::Gpu(Context &context) : context_(context), main_(*this), snapshot_(*this), kernels_(context.GetDevice()) {
    main_.trackChanges_ = true;
    lane_.state = &main_;
    textures_.push_back(nullptr);  // id 0: none
    buffers_.emplace_back();
    // FOREVERVIEWER_LOUD_DUMMY (diagnostic): 64 KB of 1e4 (what reads it
    // shows in the image).
    static const bool loudDummy = std::getenv("FOREVERVIEWER_LOUD_DUMMY") != nullptr;
    dummyBytes_ = loudDummy ? 65536u : 4096u;
    dummy_ = Buffer(context.Memory(), dummyBytes_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemoryUse::Upload);
    std::memset(dummy_.Mapped(), 0, dummyBytes_);
    if (loudDummy) {
        auto *words = reinterpret_cast<float *>(dummy_.Mapped());
        for (std::size_t word = 0u; word < dummyBytes_ / 4u; ++word) words[word] = 1.0e4f;
    }
    dummy_.Flush();
    if (context.GetDevice().Capabilities().bufferDeviceAddress) {
        constexpr VkDeviceSize TableEntries = 1u << 16u;
        bufferTable_ = Buffer(context.Memory(), TableEntries * 16u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemoryUse::Upload);
        std::memset(bufferTable_.Mapped(), 0, TableEntries * 16u);
        bufferTable_.Flush();
    }
}

std::uint32_t Gpu::BufferTableIndex(VkBuffer buffer) {
    std::shared_lock lock(bufferTableMutex_);
    const auto found = bufferTableIndices_.find(buffer);
    return found != bufferTableIndices_.end() ? found->second : 0u;
}

void Gpu::AddToBufferTable(VkBuffer buffer, VkDeviceSize size) {
    if (!bufferTable_ || buffer == VK_NULL_HANDLE) return;
    const VkDeviceAddress address = BufferAddress(buffer);
    if (address == 0u) return;
    std::unique_lock lock(bufferTableMutex_);
    std::uint32_t index = 0u;
    if (!freeTableIndices_.empty()) {
        index = freeTableIndices_.back();
        freeTableIndices_.pop_back();
    } else if (nextTableIndex_ < bufferTable_.Size() / 16u) {
        index = nextTableIndex_++;
    } else {
        return;  // (Full: the buffer is read no way but its own.)
    }
    const std::array<std::uint32_t, 4> entry{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32u),
                                             static_cast<std::uint32_t>(size), static_cast<std::uint32_t>(size >> 32u)};
    std::memcpy(bufferTable_.Mapped() + 16u * index, entry.data(), 16u);
    bufferTable_.Flush(16u * index, 16u);
    bufferTableIndices_[buffer] = index;
}

void Gpu::RemoveFromBufferTable(VkBuffer buffer) {
    std::unique_lock lock(bufferTableMutex_);
    const auto found = bufferTableIndices_.find(buffer);
    if (found == bufferTableIndices_.end()) return;
    std::memset(bufferTable_.Mapped() + 16u * found->second, 0, 16u);
    bufferTable_.Flush(16u * found->second, 16u);
    freeTableIndices_.push_back(found->second);
    bufferTableIndices_.erase(found);
}

Gpu::~Gpu() {
    context_.Drain();
    culler_.reset();
    for (std::size_t id = 0u; id < textures_.size(); ++id) {
        const auto &texture = textures_[id];
        if (!texture) continue;
        for (std::uint32_t entry = 0u; entry < texture->entryCount.load(); ++entry) {
            context_.Textures().ReleaseView(texture->entries[entry].view);
        }
    }
}

TextureId Gpu::CreateTexture(const ImageDesc &desc, const char *name) {
    auto texture = std::make_unique<Texture>();
    ++uploadStats_.textures;
    ImageDesc made = desc;
    made.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    texture->image = std::make_unique<Image>(context_.Memory(), made, name);
    texture->maxLevel = made.mipLevels - 1u;
    if (made.mipLevels <= 1u) {
        texture->sampling.mipmaps = false;
    }
    // Every image not in a pass is kept readable by shaders.
    Image &image = *texture->image;
    if (Frame *frame = context_.Current(); frame != nullptr) {
        image.Transition(Outside(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    } else {
        Batch([&](VkCommandBuffer commands) { image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); });
    }
    TextureId id = 0u;
    if (!freeTextures_.empty()) {
        id = freeTextures_.back();
        freeTextures_.pop_back();
        textures_[id] = std::move(texture);
    } else {
        id = static_cast<TextureId>(textures_.size());
        textures_.push_back(std::move(texture));
    }
    return id;
}

void Gpu::DestroyTexture(TextureId id) {
    resourceGeneration_.fetch_add(1u, std::memory_order_relaxed);
    if (!IsTexture(id)) return;
    std::shared_ptr<Texture> texture(textures_[id].release());
    context_.GetDevice().Keep(texture);
    TextureTable &table = context_.Textures();
    context_.Retire([texture, &table] {
        for (std::uint32_t entry = 0u; entry < texture->entryCount.load(); ++entry) {
            table.ReleaseView(texture->entries[entry].view);
        }
    });
    freeTextures_.push_back(id);
}

std::vector<std::pair<std::string, VkDeviceSize>> Gpu::TextureMemoryByName() const {
    std::unordered_map<std::string, VkDeviceSize> bytes;
    for (std::size_t id = 0u; id < textures_.size(); ++id) {
        const auto &texture = textures_[id];
        if (texture && texture->image) bytes[texture->image->Name()] += texture->image->MemoryBytes();
    }
    std::vector<std::pair<std::string, VkDeviceSize>> sorted(bytes.begin(), bytes.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    return sorted;
}

bool Gpu::IsTexture(TextureId id) const { return id != 0u && id < textures_.size() && textures_[id]; }
Texture &Gpu::Tex(TextureId id) {
    if (id >= textures_.size()) throw std::out_of_range("Texture id");
    return *textures_[id];
}
const Texture &Gpu::Tex(TextureId id) const {
    if (id >= textures_.size()) throw std::out_of_range("Texture id");
    return *textures_[id];
}

void Gpu::Upload(TextureId id, std::uint32_t level, std::uint32_t layer, std::uint32_t x, std::uint32_t y,
                 std::uint32_t width, std::uint32_t height, const void *bytes, std::size_t size) {
    Image &image = ImageOf(id);
    ++uploadStats_.uploads;
    uploadStats_.bytes += size;
    const auto record = [&](VkCommandBuffer commands, VkBuffer staging, VkDeviceSize offset) {
        image.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.bufferOffset = offset;
        copy.imageSubresource = {image.Aspect() & ~VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT), level,
                                 layer, 1u};
        copy.imageOffset = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 0};
        copy.imageExtent = {width, height, 1u};
        if (image.Desc().kind == ImageKind::Tex3D) {
            copy.imageSubresource.baseArrayLayer = 0u;
            copy.imageOffset.z = static_cast<std::int32_t>(layer);
        }
        vkCmdCopyBufferToImage(commands, staging, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
        image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    if (Frame *frame = context_.Current(); frame != nullptr) {
        VkCommandBuffer commands = Outside();
        if (size <= LargeUploadBytes) {
            const RingSpan span = frame->Data().Allocate(size, 16u);
            std::memcpy(span.data, bytes, size);
            record(commands, span.buffer, span.offset);
            return;
        }
        // Large uploads (a scene loading) would fill the frame's ring: a
        // staging buffer of their own, freed with the frame.
        auto staging = std::make_shared<Buffer>(context_.Memory(), size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                                MemoryUse::Upload);
        std::memcpy(staging->Mapped(), bytes, size);
        staging->Flush();
        record(commands, staging->Handle(), 0u);
        frame->Defer([staging]() {});
        return;
    }
    const VkDeviceSize texel = std::max<VkDeviceSize>(FormatBlockBytes(image.Desc().format), 1u);
    const Staged staged = Stage(bytes, size, texel % 16u == 0u ? texel : texel * 16u);
    Batch([&](VkCommandBuffer commands) { record(commands, staged.buffer->Handle(), staged.offset); }, staged.buffer);
}

Gpu::Staged Gpu::Allocate(Arena &arena, VkDeviceSize size, VkDeviceSize alignment, MemoryUse use) {
    const VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    Staged staged;
    if (size > StagingChunkBytes) {
        staged.buffer = std::make_shared<Buffer>(context_.Memory(), size, usage, use);
        return staged;
    }
    // Only this arena holds the buffer: every piece of work using it has run.
    if (arena.buffer && arena.buffer.use_count() == 1) arena.used = 0u;
    VkDeviceSize offset = (arena.used + alignment - 1u) / alignment * alignment;
    if (!arena.buffer || offset + size > arena.buffer->Size()) {
        if (!arena.buffer || arena.buffer.use_count() > 1) {
            arena.buffer = std::make_shared<Buffer>(context_.Memory(), StagingChunkBytes, usage, use);
        }
        offset = 0u;
    }
    staged.buffer = arena.buffer;
    staged.offset = offset;
    arena.used = offset + size;
    return staged;
}

void Gpu::CountBatchBytes(VkDeviceSize size) {
    // Staging and scratch the open load batch holds: past the limit, the
    // batch runs first (its memory is then reused).
    Device &device = context_.GetDevice();
    if (context_.Current() != nullptr) return;
    if (!device.BatchOpen()) batchBytes_ = 0u;
    if (batchBytes_ + size > BatchFlushBytes() && batchBytes_ != 0u) {
        device.FlushBatch();
        batchBytes_ = 0u;
    }
    batchBytes_ += size;
}

Gpu::Staged Gpu::Stage(const void *bytes, VkDeviceSize size, VkDeviceSize alignment) {
    CountBatchBytes(size);
    Staged staged = Allocate(staging_, size, alignment, MemoryUse::Upload);
    std::memcpy(staged.buffer->Mapped() + staged.offset, bytes, size);
    staged.buffer->Flush(staged.offset, size);
    return staged;
}

Gpu::Bytes Gpu::StageBytes(const void *bytes, VkDeviceSize size) {
    const Staged staged = Stage(bytes, size, 16u);
    return {staged.buffer, staged.offset};
}

Gpu::Bytes Gpu::Scratch(VkDeviceSize size) {
    CountBatchBytes(size);
    const Staged staged = Allocate(scratch_, std::max<VkDeviceSize>(size, 4u), 16u, MemoryUse::Device);
    return {staged.buffer, staged.offset};
}

std::vector<std::byte> Gpu::ReadBytes(const Bytes &bytes, VkDeviceSize size) {
    Buffer readback(context_.Memory(), size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::Readback);
    const auto record = [&](VkCommandBuffer commands) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1u,
                             &barrier, 0u, nullptr, 0u, nullptr);
        const VkBufferCopy copy{bytes.offset, 0u, size};
        vkCmdCopyBuffer(commands, bytes.Handle(), readback.Handle(), 1u, &copy);
    };
    if (context_.Current() != nullptr) {
        record(Outside());
        context_.Flush();
    } else {
        Immediate(record);
    }
    readback.Invalidate();
    std::vector<std::byte> out(size);
    std::memcpy(out.data(), readback.Mapped(), size);
    return out;
}

void Gpu::Record(const std::function<void(VkCommandBuffer)> &record,
                 std::initializer_list<std::shared_ptr<void>> keep) {
    if (Frame *frame = context_.Current(); frame != nullptr) {
        record(Outside());
        for (const auto &kept : keep) {
            if (kept) frame->Defer([kept]() {});
        }
        return;
    }
    Device &device = context_.GetDevice();
    device.Batch(record);
    for (const auto &kept : keep) device.Keep(kept);
}

void Gpu::CopyToTexture(VkCommandBuffer commands, TextureId id, std::uint32_t level, std::uint32_t layer,
                        VkBuffer buffer, VkDeviceSize offset, std::uint32_t width, std::uint32_t height) {
    Image &image = ImageOf(id);
    ++uploadStats_.uploads;
    image.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.bufferOffset = offset;
    copy.imageSubresource = {image.Aspect() & ~VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT), level, layer, 1u};
    copy.imageExtent = {width, height, 1u};
    if (image.Desc().kind == ImageKind::Tex3D) {
        copy.imageSubresource.baseArrayLayer = 0u;
        copy.imageOffset.z = static_cast<std::int32_t>(layer);
    }
    vkCmdCopyBufferToImage(commands, buffer, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void Gpu::CopyLevelsToTexture(VkCommandBuffer commands, TextureId id, std::uint32_t layer, VkBuffer buffer,
                              const std::vector<LevelCopy> &levels) {
    if (levels.empty()) return;
    Image &image = ImageOf(id);
    uploadStats_.uploads += levels.size();
    std::vector<VkBufferImageCopy> copies(levels.size());
    for (std::size_t index = 0u; index < levels.size(); ++index) {
        VkBufferImageCopy &copy = copies[index];
        copy.bufferOffset = levels[index].offset;
        copy.imageSubresource = {image.Aspect() & ~VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT), levels[index].level,
                                 layer, 1u};
        copy.imageExtent = {levels[index].width, levels[index].height, 1u};
        if (image.Desc().kind == ImageKind::Tex3D) {
            copy.imageSubresource.baseArrayLayer = 0u;
            copy.imageOffset.z = static_cast<std::int32_t>(layer);
        }
    }
    image.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(commands, buffer, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<std::uint32_t>(copies.size()), copies.data());
    image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void Gpu::Batch(const std::function<void(VkCommandBuffer)> &record, std::shared_ptr<void> keep) {
    context_.GetDevice().Batch(record, std::move(keep));
}

void Gpu::GenerateMipmaps(TextureId id) { GenerateMipmaps(&id, 1u); }

void Gpu::GenerateMipmaps(const TextureId *ids, std::size_t count) {
    const auto record = [&](VkCommandBuffer commands) {
        std::uint32_t maximumLevels = 0u;
        for (std::size_t index = 0u; index < count; ++index) {
            Image &image = ImageOf(ids[index]);
            image.Transition(commands, VK_IMAGE_LAYOUT_GENERAL);
            maximumLevels = std::max(maximumLevels, image.Desc().mipLevels);
        }
        std::vector<VkImageMemoryBarrier> barriers;
        barriers.reserve(count);
        for (std::uint32_t level = 1u; level < maximumLevels; ++level) {
            barriers.clear();
            for (std::size_t index = 0u; index < count; ++index) {
                Image &image = ImageOf(ids[index]);
                const ImageDesc &desc = image.Desc();
                if (level >= desc.mipLevels) continue;
                const std::uint32_t layers = desc.kind == ImageKind::Cube ? 6u : desc.layers;
                VkImageBlit blit{};
                blit.srcSubresource = {image.Aspect(), level - 1u, 0u, layers};
                blit.srcOffsets[1] = {static_cast<std::int32_t>(image.Width(level - 1u)),
                                      static_cast<std::int32_t>(image.Height(level - 1u)), 1};
                blit.dstSubresource = {image.Aspect(), level, 0u, layers};
                blit.dstOffsets[1] = {static_cast<std::int32_t>(image.Width(level)),
                                      static_cast<std::int32_t>(image.Height(level)), 1};
                vkCmdBlitImage(commands, image.Handle(), VK_IMAGE_LAYOUT_GENERAL, image.Handle(),
                               VK_IMAGE_LAYOUT_GENERAL, 1u, &blit, VK_FILTER_LINEAR);
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = image.Handle();
                barrier.subresourceRange = {image.Aspect(), level, 1u, 0u, layers};
                barriers.push_back(barrier);
            }
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                                 nullptr, 0u, nullptr, static_cast<std::uint32_t>(barriers.size()), barriers.data());
        }
        for (std::size_t index = 0u; index < count; ++index) {
            Image &image = ImageOf(ids[index]);
            image.AssumeLayout(VK_IMAGE_LAYOUT_GENERAL);
            image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    };
    if (context_.Current() != nullptr) record(Outside());
    else Batch(record);
}

void Gpu::CopyImage(Image &source, std::uint32_t sourceLevel, std::uint32_t sourceLayer, std::int32_t sourceX,
                    std::int32_t sourceY, Image &destination, std::uint32_t destinationLevel,
                    std::uint32_t destinationLayer, std::int32_t destinationX, std::int32_t destinationY,
                    std::uint32_t width, std::uint32_t height, VkImageAspectFlags aspect) {
    const auto record = [&](VkCommandBuffer commands) {
        const VkImageLayout sourceAfter = source.Layout();
        const VkImageLayout destinationAfter = destination.Layout();
        if (&source == &destination) {
            source.Transition(commands, VK_IMAGE_LAYOUT_GENERAL);
        } else {
            source.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            destination.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        }
        VkImageCopy copy{};
        copy.srcSubresource = {aspect != 0u ? aspect : source.Aspect(), sourceLevel, sourceLayer, 1u};
        copy.srcOffset = {sourceX, sourceY, 0};
        copy.dstSubresource = {aspect != 0u ? aspect : destination.Aspect(), destinationLevel, destinationLayer, 1u};
        copy.dstOffset = {destinationX, destinationY, 0};
        copy.extent = {width, height, 1u};
        vkCmdCopyImage(commands, source.Handle(), source.Layout(), destination.Handle(), destination.Layout(), 1u,
                       &copy);
        const auto settle = [&](Image &image, VkImageLayout before) {
            image.Transition(commands, (image.Desc().usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
                                               before == VK_IMAGE_LAYOUT_UNDEFINED
                                       ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : before);
        };
        settle(source, sourceAfter);
        if (&source != &destination) settle(destination, destinationAfter);
    };
    if (context_.Current() != nullptr) record(Outside());
    else Batch(record);
}

void Gpu::Blit(Image &source, std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1,
               Image &destination, std::int32_t dx0, std::int32_t dy0, std::int32_t dx1, std::int32_t dy1,
               VkFilter filter, VkImageAspectFlags aspect) {
    const auto record = [&](VkCommandBuffer commands) {
        source.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        destination.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit blit{};
        blit.srcSubresource = {aspect, 0u, 0u, 1u};
        blit.srcOffsets[0] = {x0, y0, 0};
        blit.srcOffsets[1] = {x1, y1, 1};
        blit.dstSubresource = {aspect, 0u, 0u, 1u};
        blit.dstOffsets[0] = {dx0, dy0, 0};
        blit.dstOffsets[1] = {dx1, dy1, 1};
        vkCmdBlitImage(commands, source.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.Handle(),
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &blit, filter);
        source.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        destination.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    if (context_.Current() != nullptr) record(Outside());
    else Batch(record);
}

void Gpu::CopyReversedRows(Image &source, Image &destination) {
    std::vector<VkImageCopy> regions;
    const auto &desc = source.Desc();
    for (std::uint32_t level = 0u; level < desc.mipLevels; ++level) {
        const std::uint32_t width = std::max(desc.width >> level, 1u), height = std::max(desc.height >> level, 1u);
        for (std::uint32_t layer = 0u; layer < desc.layers; ++layer)
            for (std::uint32_t row = 0u; row < height; ++row) {
                VkImageCopy region{};
                region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1u};
                region.dstSubresource = region.srcSubresource;
                region.srcOffset = {0, static_cast<std::int32_t>(row), 0};
                region.dstOffset = {0, static_cast<std::int32_t>(height - 1u - row), 0};
                region.extent = {width, 1u, 1u};
                regions.push_back(region);
            }
    }
    const auto record = [&](VkCommandBuffer commands) {
        source.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        destination.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyImage(commands, source.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.Handle(),
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<std::uint32_t>(regions.size()), regions.data());
        source.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        destination.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    if (context_.Current() != nullptr) record(Outside());
    else Batch(record);
}

void Gpu::Resolve(Image &source, Image &destination) {
    const auto record = [&](VkCommandBuffer commands) {
        source.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        destination.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageResolve resolve{};
        resolve.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
        resolve.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
        resolve.extent = {source.Width(), source.Height(), 1u};
        vkCmdResolveImage(commands, source.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.Handle(),
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &resolve);
        source.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        destination.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    if (context_.Current() != nullptr) record(Outside());
    else Batch(record);
}

std::vector<std::byte> Gpu::Read(Image &image, std::uint32_t level, std::uint32_t layer, std::int32_t x,
                                 std::int32_t y, std::uint32_t width, std::uint32_t height,
                                 VkImageAspectFlags aspect) {
    VkFormat format = image.Desc().format;
    std::uint32_t texel = FormatBlockBytes(format);
    if (aspect == VK_IMAGE_ASPECT_STENCIL_BIT) texel = 1u;
    else if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT && (format == VK_FORMAT_D24_UNORM_S8_UINT ||
                                                      format == VK_FORMAT_X8_D24_UNORM_PACK32)) texel = 4u;
    else if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT && format == VK_FORMAT_D32_SFLOAT_S8_UINT) texel = 4u;
    else if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT && format == VK_FORMAT_D16_UNORM_S8_UINT) texel = 2u;
    const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * texel;
    Buffer readback(context_.Memory(), size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::Readback);
    const auto record = [&](VkCommandBuffer commands) {
        image.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {aspect, level, layer, 1u};
        copy.imageOffset = {x, y, 0};
        copy.imageExtent = {width, height, 1u};
        vkCmdCopyImageToBuffer(commands, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Handle(),
                               1u, &copy);
        image.Transition(commands, (image.Desc().usage & VK_IMAGE_USAGE_SAMPLED_BIT)
                                           ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                           : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    };
    if (context_.Current() != nullptr) {
        record(Outside());
        context_.Flush();
    } else {
        Immediate(record);
    }
    readback.Invalidate();
    std::vector<std::byte> bytes(size);
    std::memcpy(bytes.data(), readback.Mapped(), size);
    return bytes;
}

VkDeviceAddress Gpu::BufferAddress(VkBuffer buffer) {
    if (buffer == VK_NULL_HANDLE || !GetDevice().Capabilities().bufferDeviceAddress) return 0u;
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = buffer;
    return vkGetBufferDeviceAddress(GetDevice().Handle(), &info);
}

BufferId Gpu::CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use, const void *initial) {
    auto buffer = std::make_unique<GpuBuffer>();
    buffer->usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    // (Every buffer can be read by address: batched draws pull their vertex
    // streams so.)
    if (GetDevice().Capabilities().bufferDeviceAddress)
        buffer->usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    buffer->use = use;
    buffer->buffer = Buffer(context_.Memory(), std::max<VkDeviceSize>(size, 16u), buffer->usage, use);
    BufferId id = 0u;
    if (!freeBuffers_.empty()) {
        id = freeBuffers_.back();
        freeBuffers_.pop_back();
        buffers_[id] = std::move(buffer);
    } else {
        id = static_cast<BufferId>(buffers_.size());
        buffers_.push_back(std::move(buffer));
    }
    AddToBufferTable(buffers_[id]->buffer.Handle(), buffers_[id]->buffer.Size());
    if (initial != nullptr && size != 0u) UpdateBuffer(id, 0u, initial, size);
    return id;
}

void Gpu::DestroyBuffer(BufferId id) {
    resourceGeneration_.fetch_add(1u, std::memory_order_relaxed);
    if (id == 0u || id >= buffers_.size() || !buffers_[id]) return;
    std::shared_ptr<GpuBuffer> buffer(buffers_[id].release());
    context_.GetDevice().Keep(buffer);
    main_.ForgetBuffer(buffer->buffer.Handle());
    for (const auto &worker : workers_) worker->ForgetBuffer(buffer->buffer.Handle());
    // (Its table entry lives while the GPU may still read it.)
    const VkBuffer handle = buffer->buffer.Handle();
    context_.Retire([this, buffer, handle] { RemoveFromBufferTable(handle); });
    freeBuffers_.push_back(id);
}

GpuBuffer &Gpu::Buf(BufferId id) { return *buffers_.at(id); }

void Gpu::UpdateBuffer(BufferId id, VkDeviceSize offset, const void *bytes, VkDeviceSize size) {
    GpuBuffer &buffer = Buf(id);
    if (size == 0u) return;
    if (buffer.buffer.Mapped() != nullptr) {
        std::memcpy(buffer.buffer.Mapped() + offset, bytes, size);
        buffer.buffer.Flush(offset, size);
        return;
    }
    if (Frame *frame = context_.Current(); frame != nullptr) {
        VkCommandBuffer commands = Outside();
        if (size <= LargeUploadBytes) {
            frame->UploadBuffer(buffer.buffer.Handle(), offset, bytes, size);
            return;
        }
        auto staging = std::make_shared<Buffer>(context_.Memory(), size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                                MemoryUse::Upload);
        std::memcpy(staging->Mapped(), bytes, size);
        staging->Flush();
        const VkBufferCopy copy{0u, offset, size};
        vkCmdCopyBuffer(commands, staging->Handle(), buffer.buffer.Handle(), 1u, &copy);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
                VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                     VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0u, 1u, &barrier, 0u, nullptr, 0u, nullptr);
        frame->Defer([staging]() {});
        return;
    }
    const Staged staged = Stage(bytes, size, 16u);
    Batch([&](VkCommandBuffer commands) {
        const VkBufferCopy copy{staged.offset, offset, size};
        vkCmdCopyBuffer(commands, staged.buffer->Handle(), buffer.buffer.Handle(), 1u, &copy);
        // A later copy in the batch may write the same bytes.
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1u,
                             &barrier, 0u, nullptr, 0u, nullptr);
    }, staged.buffer);
}

void Gpu::ResizeBuffer(BufferId id, VkDeviceSize size, const void *initial) {
    GpuBuffer &buffer = Buf(id);
    if (buffer.buffer.Size() < size || buffer.buffer.Size() > size * 4u + 65536u) {
        auto old = std::make_shared<Buffer>(std::move(buffer.buffer));
        context_.GetDevice().Keep(old);
        context_.Retire([old] {});
        buffer.buffer = Buffer(context_.Memory(), std::max<VkDeviceSize>(size, 16u), buffer.usage, buffer.use);
    }
    if (initial != nullptr && size != 0u) UpdateBuffer(id, 0u, initial, size);
}

Frame &Gpu::BeginFrame() {
    if (context_.Current() != nullptr) AbandonFrame();
    main_.ForgetDeadPrograms();
    for (auto &worker : workers_) worker->ForgetDeadPrograms();
    Frame &frame = context_.BeginFrame();
    lane_.pass = nullptr;
    main_.recorder_ = nullptr;
    main_.recorderPass_ = nullptr;
    return frame;
}

void Gpu::EndFrame(VkSemaphore wait, VkPipelineStageFlags waitStage, VkSemaphore signal) {
    EndPass();
    context_.EndFrame(wait, waitStage, signal);
    if (DrawState::Counting()) ReportDrawStats();
}

void Gpu::ReportDrawStats() {
    static const int every = std::max(1, std::atoi(std::getenv("FOREVERVIEWER_DRAW_STATS")));
    ++statsFrames_;
    if (statsFrames_ < static_cast<std::uint64_t>(every)) return;
    DrawState::Stats total{};
    const auto add = [&](DrawState &state) {
        const DrawState::Stats &counts = state.Counts();
        total.draws += counts.draws;
        total.resolves += counts.resolves;
        total.uploads += counts.uploads;
        total.uploadBytes += counts.uploadBytes;
        total.largeUploads += counts.largeUploads;
        total.largeBytes += counts.largeBytes;
        total.largeReused += counts.largeReused;
        total.constantBinds += counts.constantBinds;
        total.valueCopies += counts.valueCopies;
        state.Counts() = {};
    };
    add(main_);
    {
        std::lock_guard<std::mutex> lock(workersMutex_);
        for (auto &worker : workers_) add(*worker);
    }
    const double frames = static_cast<double>(statsFrames_);
    std::fprintf(stderr,
                 "draw stats per frame: draws %.0f pipeline resolves %.0f, "
                 "uploads %.0f (%.0f KB) large %.0f (%.0f KB, %.0f reused), constant binds %.0f, value copies %.0f\n",
                 total.draws / frames, total.resolves / frames,
                 total.uploads / frames, total.uploadBytes / frames / 1024.0,
                 total.largeUploads / frames, total.largeBytes / frames / 1024.0, total.largeReused / frames,
                 total.constantBinds / frames,
                 total.valueCopies / frames);
    statsFrames_ = 0u;
    // Programs by uploads, with the uniforms whose rows changed most.
    std::unordered_map<const Program *, DrawState::UploadRows> rows;
    const auto merge = [&](DrawState &state) {
        for (auto &[program, counts] : state.RowCounts()) {
            DrawState::UploadRows &into = rows[program];
            into.uploads += counts.uploads;
            into.draws += counts.draws;
            into.frameThreadDraws += counts.frameThreadDraws;
            counts.draws = counts.frameThreadDraws = 0u;
            into.changes.resize(std::max(into.changes.size(), counts.changes.size()), 0u);
            for (std::size_t row = 0u; row < counts.changes.size(); ++row) into.changes[row] += counts.changes[row];
            counts.uploads = 0u;
            std::fill(counts.changes.begin(), counts.changes.end(), 0u);
        }
    };
    merge(main_);
    {
        std::lock_guard<std::mutex> lock(workersMutex_);
        for (auto &worker : workers_) merge(*worker);
    }
    std::vector<std::pair<const Program *, const DrawState::UploadRows *>> order;
    for (const auto &[program, counts] : rows) order.emplace_back(program, &counts);
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
        return a.second->uploads + a.second->draws > b.second->uploads + b.second->draws;
    });
    for (std::size_t index = 0u; index < order.size() && index < 12u; ++index) {
        const Program &program = *order[index].first;
        const DrawState::UploadRows &counts = *order[index].second;
        if (counts.uploads + counts.draws == 0u) break;
        std::string changed;
        std::vector<std::pair<double, std::string>> uniforms;
        for (const auto &[name, slot] : program.Uniforms()) {
            if (name.find('[') != std::string::npos) continue;
            std::uint64_t most = 0u;
            const std::uint32_t span = slot.count * std::max(slot.arrayStride, 16u);
            for (std::uint32_t row = slot.offset / 16u; row < (slot.offset + span + 15u) / 16u && row < counts.changes.size();
                 ++row) {
                most = std::max(most, counts.changes[row]);
            }
            if (counts.uploads != 0u && most * 20u >= counts.uploads) uniforms.emplace_back(static_cast<double>(most) / counts.uploads, name);
        }
        std::sort(uniforms.rbegin(), uniforms.rend());
        for (const auto &[share, name] : uniforms) {
            char text[96];
            std::snprintf(text, sizeof text, " %s %.0f%%", name.c_str(), 100.0 * share);
            changed += text;
        }
        std::fprintf(stderr, "  %-32s draws %7.1f (frame thread %7.1f), uploads %7.1f of %u B; changed:%s\n",
                     program.Name().c_str(), static_cast<double>(counts.draws) / frames,
                     static_cast<double>(counts.frameThreadDraws) / frames, static_cast<double>(counts.uploads) / frames,
                     program.SmallBytes(), changed.c_str());
    }
}

namespace {
thread_local Gpu::Lane *threadLane = nullptr;
}

Gpu::Lane &Gpu::L() {
    Lane *lane = threadLane;
    return lane != nullptr ? *lane : lane_;
}

DrawState &Gpu::Main() { return *L().state; }

void Gpu::EnterLane(Lane *lane, Frame::Slot *slot) {
    threadLane = lane;
    Frame::EnterSlot(slot);
}

void Gpu::SetTarget(const PassTarget &target) {
    Lane &lane = L();
    if (lane.pass != nullptr && std::memcmp(&target, &lane.target, sizeof(PassTarget)) != 0) EndPass();
    lane.target = target;
}

Pass &Gpu::EnsurePass(const PassClear *clear) {
    Lane &lane = L();
    if (lane.pass != nullptr) return *lane.pass;
    Frame *frame = context_.Current();
    if (frame == nullptr) throw std::runtime_error("Drawing outside a frame");
    if (lane.cullNext) {
        // Recorded outside the pass, before it begins.
        lane.cullNext = false;
        lane.cullPass = Culling().Reserve(lane.cullHiz);
    }
    lane.pass = &frame->BeginPass(lane.target, clear != nullptr ? *clear : PassClear{});
    return *lane.pass;
}

Culler &Gpu::Culling() {
    if (!culler_) culler_ = std::make_unique<Culler>(*this);
    return *culler_;
}

namespace {

// FOREVERVIEWER_PASS_DUMP=PREFIX with FOREVERVIEWER_PASS_DUMP_FRAME=N writes,
// for each pass of frame N (Frame::Number), its first 8-bit color
// attachment (PREFIX-<pass>-<name>.ppm) and its depth (.pgm, top 8 bits),
// read back as each pass ends.
void DumpPass(Gpu &gpu, const PassTarget &target) {
    static const char *const prefix = std::getenv("FOREVERVIEWER_PASS_DUMP");
    if (prefix == nullptr) return;
    static const char *const frameValue = std::getenv("FOREVERVIEWER_PASS_DUMP_FRAME");
    const std::uint64_t frame = frameValue != nullptr ? std::strtoull(frameValue, nullptr, 10) : 30u;
    Frame *current = gpu.CurrentFrame();
    if (current == nullptr || current->Number() != frame) return;
    static std::uint32_t passes = 0u;
    const std::uint32_t index = passes++;
    const auto write = [&](Image &image, std::uint32_t level, std::uint32_t layer, bool depth) {
        const std::uint32_t width = image.Width(level), height = image.Height(level);
        const auto bytes = gpu.Read(image, level, layer, 0, 0, width, height,
                                depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
        const VkFormat format = image.Desc().format;
        const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
        char name[512];
        std::snprintf(name, sizeof name, "%s-%03u-%s%s.%s", prefix, index, image.Name().c_str(),
                      depth ? "-depth" : "", depth ? "pgm" : "ppm");
        for (char *c = name + std::strlen(prefix); *c != 0; ++c) {
            if (*c == ' ' || *c == '/') *c = '_';
        }
        std::FILE *out = std::fopen(name, "wb");
        if (out == nullptr) return;
        std::fprintf(out, "%s\n%u %u\n255\n", depth ? "P5" : "P6", width, height);
        std::vector<unsigned char> row(static_cast<std::size_t>(width) * (depth ? 1u : 3u));
        for (std::uint32_t y = height; y-- > 0u;) {
            const auto *texels = reinterpret_cast<const unsigned char *>(bytes.data()) + std::size_t(y) * width * 4u;
            for (std::uint32_t x = 0u; x < width; ++x) {
                const unsigned char *t = texels + x * 4u;
                if (depth) {
                    if (format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
                        float value = 0.0f;
                        std::memcpy(&value, t, 4u);
                        row[x] = static_cast<unsigned char>(std::clamp(value, 0.0f, 1.0f) * 255.0f);
                    } else {
                        row[x] = t[2];
                    }
                } else {
                    row[x * 3u] = t[bgra ? 2 : 0];
                    row[x * 3u + 1u] = t[1];
                    row[x * 3u + 2u] = t[bgra ? 0 : 2];
                }
            }
            std::fwrite(row.data(), 1u, row.size(), out);
        }
        std::fclose(out);
    };
    if (target.colorCount != 0u && target.colors[0] != nullptr) {
        const VkFormat format = target.colors[0]->Desc().format;
        if ((format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_B8G8R8A8_UNORM ||
             format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB) &&
            target.colors[0]->Desc().samples == VK_SAMPLE_COUNT_1_BIT) {
            write(*target.colors[0], target.colorLevels[0], target.colorLayers[0], false);
        }
    }
    if (target.depth != nullptr && target.depth->Desc().samples == VK_SAMPLE_COUNT_1_BIT &&
        target.depth->Desc().format != VK_FORMAT_D16_UNORM) {
        write(*target.depth, target.depthLevel, target.depthLayer, true);
    }
}

}  // namespace

void Gpu::AbandonPass() noexcept {
    main_.DiscardFrame();
    for (auto &worker : workers_) worker->DiscardFrame();
    Frame *frame = context_.Current();
    if (frame != nullptr && lane_.pass != nullptr) {
        try {
            frame->EndPass(*lane_.pass);
        } catch (...) {
            frame->DiscardPass();
        }
    }
    lane_.pass = nullptr;
}

void Gpu::AbandonFrame() noexcept {
    AbandonPass();
    context_.AbandonFrame();
}

void Gpu::EndPass() {
    Lane &lane = L();
    if (lane.pass == nullptr) return;
    Pass *pass = lane.pass;
    lane.state->FlushBatch();
    // The workers drew in the frame's own lane's passes (other lanes draw
    // with their state only).
    const bool own = &lane == &lane_;
    if (own) {
        for (auto &worker : workers_) worker->FlushBatch();
    }
    const PassTarget target = pass->Target();
    context_.Current()->EndPass(*pass);
    lane.pass = nullptr;
    if (lane.cullPass != nullptr) {
        culler_->Close(lane.cullPass);
        lane.cullPass = nullptr;
    }
    lane.state->recorder_ = nullptr;
    lane.state->recorderPass_ = nullptr;
    if (own) {
        for (auto &worker : workers_) {
            worker->recorder_ = nullptr;
            worker->recorderPass_ = nullptr;
        }
    }
    DumpPass(*this, target);
    context_.KickIfDue();
}

VkCommandBuffer Gpu::Outside() {
    EndPass();
    if (context_.Current() == nullptr) throw std::runtime_error("Recording outside a frame");
    return context_.Current()->Commands();
}

void Gpu::Dispatch(const Program &program, const DrawState &values,
                   std::initializer_list<StorageImageBinding> storageImages,
                   std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ) {
    VkCommandBuffer commands = BindCompute(program, values, storageImages);
    vkCmdDispatch(commands, groupsX, groupsY, groupsZ);
    for (const StorageImageBinding &binding : storageImages)
        binding.image->Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void Gpu::DispatchIndirect(const Program &program, const DrawState &values, VkBuffer buffer,
                           VkDeviceSize offset) {
    vkCmdDispatchIndirect(BindCompute(program, values, {}), buffer, offset);
}

VkCommandBuffer Gpu::BindCompute(const Program &program, const DrawState &values,
                                 std::initializer_list<StorageImageBinding> storageImages) {
    VkCommandBuffer commands = Outside();
    Frame &frame = *context_.Current();
    const VkPipelineLayout layout = context_.Layout().Handle();
    for (const StorageImageBinding &binding : storageImages)
        binding.image->Transition(commands, VK_IMAGE_LAYOUT_GENERAL);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, context_.GetPipelines().Compute(program));
    const VkDescriptorSet table = context_.Textures().Set();
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0u, 1u, &table, 0u, nullptr);
    const std::vector<std::byte> &bytes = values.ValuesOf(program);
    const RingSpan span = frame.Data().Allocate(bytes.size(), context_.ConstantAlignment());
    std::memcpy(span.data, bytes.data(), bytes.size());
    const std::array<std::uint32_t, 2> dynamicOffsets{static_cast<std::uint32_t>(span.offset),
                                                      static_cast<std::uint32_t>(span.offset + program.LargeOffset())};
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 1u, 1u, &span.constants, 2u,
                            dynamicOffsets.data());
    for (const StorageImageBinding &binding : storageImages) {
        if (binding.slot < 0) continue;
        VkDescriptorImageInfo info{VK_NULL_HANDLE, binding.image->SubView(binding.level, 0u),
                                   VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstBinding = StorageImageFirstBinding + static_cast<std::uint32_t>(binding.slot);
        write.descriptorCount = 1u;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        write.pImageInfo = &info;
        context_.GetDevice().cmdPushDescriptorSet(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 2u, 1u, &write);
    }
    for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
        const DrawState::StorageBinding &storage = values.storage_[binding];
        if (storage.buffer == VK_NULL_HANDLE) continue;
        VkDescriptorBufferInfo info{storage.buffer, storage.offset, storage.range};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstBinding = binding;
        write.descriptorCount = 1u;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &info;
        context_.GetDevice().cmdPushDescriptorSet(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 2u, 1u, &write);
    }
    return commands;
}

Pass *DrawState::CurrentPassOf(Gpu &gpu) { return gpu.L().pass; }

DrawState &Gpu::Worker(std::uint32_t worker) {
    std::lock_guard<std::mutex> lock(workersMutex_);
    while (workers_.size() <= worker) {
        workers_.push_back(std::make_unique<DrawState>(*this));
        workers_.back()->Derive(derived_);
        workers_.back()->DepthOnly(depthOnly_);
    }
    return *workers_[worker];
}

}  // namespace foreverviewer::vk
