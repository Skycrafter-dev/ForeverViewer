#include "vk/spirv_web.h"

#include <spirv-tools/optimizer.hpp>

#include "source/opt/build_module.h"
#include "source/opt/constants.h"
#include "source/opt/decoration_manager.h"
#include "source/opt/ir_builder.h"
#include "source/opt/ir_context.h"
#include "source/opt/type_manager.h"

#include "src/tint/lang/core/ir/module.h"
#include "src/tint/lang/spirv/reader/reader.h"
#include "src/tint/lang/wgsl/writer/writer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace vkweb {

namespace {

using spvtools::opt::Instruction;
using spvtools::opt::InstructionBuilder;
using spvtools::opt::IRContext;
using spv::Op;

constexpr std::uint32_t BindlessFirstBinding = 512u;
constexpr std::uint32_t PushGroup = 3u, PushBinding = 0u, NdcBinding = 1u;
constexpr auto Env = SPV_ENV_VULKAN_1_2;

template <typename E> std::uint32_t U(E value) { return static_cast<std::uint32_t>(value); }

[[noreturn]] void Fail(const std::string &what) { throw std::runtime_error(what); }

// --- optimisation: specialization, inlining, dead code

std::vector<std::uint32_t> Optimize(const std::vector<std::uint32_t> &words,
                                    const std::map<std::uint32_t, std::uint32_t> *specialization) {
    spvtools::Optimizer optimizer(Env);
    std::string messages;
    optimizer.SetMessageConsumer([&](spv_message_level_t level, const char *, const spv_position_t &,
                                     const char *message) {
        if (level <= SPV_MSG_ERROR) messages += std::string(message) + "\n";
    });
    if (specialization != nullptr) {
        std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> values;
        for (const auto &entry : *specialization) values[entry.first] = {entry.second};
        optimizer.RegisterPass(spvtools::CreateSetSpecConstantDefaultValuePass(values))
                .RegisterPass(spvtools::CreateFreezeSpecConstantValuePass())
                .RegisterPass(spvtools::CreateFoldSpecConstantOpAndCompositePass())
                .RegisterPass(spvtools::CreateUnifyConstantPass())
                .RegisterPass(spvtools::CreateInlineExhaustivePass())
                .RegisterPass(spvtools::CreateEliminateDeadFunctionsPass());
    }
    optimizer.RegisterPass(spvtools::CreateLocalSingleBlockLoadStoreElimPass())
            .RegisterPass(spvtools::CreateLocalSingleStoreElimPass())
            .RegisterPass(spvtools::CreateDeadBranchElimPass())
            .RegisterPass(spvtools::CreateBlockMergePass())
            .RegisterPass(spvtools::CreateLocalMultiStoreElimPass())
            .RegisterPass(spvtools::CreateCCPPass())
            .RegisterPass(spvtools::CreateDeadBranchElimPass())
            .RegisterPass(spvtools::CreateAggressiveDCEPass())
            .RegisterPass(spvtools::CreateBlockMergePass())
            .RegisterPass(spvtools::CreateDeadVariableEliminationPass())
            .RegisterPass(spvtools::CreateEliminateDeadConstantPass())
            .RegisterPass(spvtools::CreateRemoveUnusedInterfaceVariablesPass());
    spvtools::OptimizerOptions options;
    options.set_run_validator(false);
    std::vector<std::uint32_t> out;
    if (!optimizer.Run(words.data(), words.size(), &out, options)) Fail("spirv-opt failed: " + messages);
    return out;
}

std::unique_ptr<IRContext> Build(const std::vector<std::uint32_t> &words) {
    std::string messages;
    auto context = spvtools::BuildModule(Env, [&](spv_message_level_t, const char *, const spv_position_t &,
                                                  const char *message) { messages += message; },
                                         words.data(), words.size());
    if (!context) Fail("SPIR-V does not parse: " + messages);
    return context;
}

std::vector<std::uint32_t> Words(IRContext &context) {
    std::vector<std::uint32_t> out;
    context.module()->ToBinary(&out, false);
    return out;
}

// --- facts

bool Decoration(IRContext &context, std::uint32_t id, spv::Decoration decoration, std::uint32_t *value = nullptr) {
    for (const Instruction *inst : context.get_decoration_mgr()->GetDecorationsFor(id, false)) {
        if (inst->opcode() == Op::OpDecorate && inst->GetSingleWordInOperand(1u) == U(decoration)) {
            if (value != nullptr) *value = inst->NumInOperands() > 2u ? inst->GetSingleWordInOperand(2u) : 0u;
            return true;
        }
    }
    return false;
}

bool MemberDecoration(IRContext &context, std::uint32_t id, std::uint32_t member, spv::Decoration decoration,
                      std::uint32_t *value = nullptr) {
    for (const Instruction *inst : context.get_decoration_mgr()->GetDecorationsFor(id, false)) {
        if (inst->opcode() == Op::OpMemberDecorate && inst->GetSingleWordInOperand(1u) == member &&
            inst->GetSingleWordInOperand(2u) == U(decoration)) {
            if (value != nullptr) *value = inst->NumInOperands() > 3u ? inst->GetSingleWordInOperand(3u) : 0u;
            return true;
        }
    }
    return false;
}

void Decorate(IRContext &context, std::uint32_t id, spv::Decoration decoration,
              std::initializer_list<std::uint32_t> values = {}) {
    std::vector<spvtools::opt::Operand> operands{{SPV_OPERAND_TYPE_ID, {id}},
                                                 {SPV_OPERAND_TYPE_DECORATION, {U(decoration)}}};
    for (std::uint32_t value : values) operands.push_back({SPV_OPERAND_TYPE_LITERAL_INTEGER, {value}});
    context.AddAnnotationInst(std::make_unique<Instruction>(&context, Op::OpDecorate, 0u, 0u, operands));
}

void DecorateMember(IRContext &context, std::uint32_t id, std::uint32_t member, spv::Decoration decoration,
                    std::initializer_list<std::uint32_t> values = {}) {
    std::vector<spvtools::opt::Operand> operands{{SPV_OPERAND_TYPE_ID, {id}},
                                                 {SPV_OPERAND_TYPE_LITERAL_INTEGER, {member}},
                                                 {SPV_OPERAND_TYPE_DECORATION, {U(decoration)}}};
    for (std::uint32_t value : values) operands.push_back({SPV_OPERAND_TYPE_LITERAL_INTEGER, {value}});
    context.AddAnnotationInst(std::make_unique<Instruction>(&context, Op::OpMemberDecorate, 0u, 0u, operands));
}

void SetBinding(IRContext &context, std::uint32_t id, std::uint32_t binding) {
    for (Instruction *inst : context.get_decoration_mgr()->GetDecorationsFor(id, false)) {
        if (inst->opcode() == Op::OpDecorate && inst->GetSingleWordInOperand(1u) == U(spv::Decoration::Binding)) {
            inst->SetInOperand(2u, {binding});
            return;
        }
    }
    Decorate(context, id, spv::Decoration::Binding, {binding});
}

Instruction *Def(IRContext &context, std::uint32_t id) { return context.get_def_use_mgr()->GetDef(id); }

std::uint32_t Pointee(IRContext &context, std::uint32_t pointerType, std::uint32_t *storage = nullptr) {
    const Instruction *def = Def(context, pointerType);
    if (def == nullptr || def->opcode() != Op::OpTypePointer) return 0u;
    if (storage != nullptr) *storage = def->GetSingleWordInOperand(0u);
    return def->GetSingleWordInOperand(1u);
}

bool ConstantU32(IRContext &context, std::uint32_t id, std::uint32_t *value) {
    const Instruction *def = Def(context, id);
    if (def == nullptr || def->opcode() != Op::OpConstant) return false;
    *value = def->GetSingleWordInOperand(0u);
    return true;
}

std::vector<Instruction *> Variables(IRContext &context) {
    std::vector<Instruction *> out;
    for (Instruction &inst : context.module()->types_values()) {
        if (inst.opcode() == Op::OpVariable) out.push_back(&inst);
    }
    return out;
}

std::uint32_t StorageOf(const Instruction &var) { return var.GetSingleWordInOperand(0u); }

struct ImageFacts {
    WebBinding::Dim dim = WebBinding::Dim::D2;
    WebBinding::Sample sample = WebBinding::Sample::Float;
    bool multisampled = false, storage = false, combined = false, sampler = false;
    std::uint32_t format = 0u;
};

bool ImageOf(IRContext &context, std::uint32_t type, ImageFacts *facts) {
    const Instruction *def = Def(context, type);
    if (def == nullptr) return false;
    if (def->opcode() == Op::OpTypeSampler) {
        facts->sampler = true;
        return true;
    }
    if (def->opcode() == Op::OpTypeSampledImage) {
        facts->combined = true;
        def = Def(context, def->GetSingleWordInOperand(0u));
        if (def == nullptr) return false;
    }
    if (def->opcode() != Op::OpTypeImage) return false;
    // sampled type, dim, depth, arrayed, ms, sampled, format
    const Instruction *sampled = Def(context, def->GetSingleWordInOperand(0u));
    const std::uint32_t dim = def->GetSingleWordInOperand(1u), depth = def->GetSingleWordInOperand(2u),
                        arrayed = def->GetSingleWordInOperand(3u);
    facts->multisampled = def->GetSingleWordInOperand(4u) != 0u;
    facts->storage = def->GetSingleWordInOperand(5u) == 2u;
    facts->format = def->GetSingleWordInOperand(6u);
    if (dim == U(spv::Dim::Dim1D)) facts->dim = WebBinding::Dim::D1;
    else if (dim == U(spv::Dim::Dim3D)) facts->dim = WebBinding::Dim::D3;
    else if (dim == U(spv::Dim::Cube)) facts->dim = arrayed ? WebBinding::Dim::CubeArray : WebBinding::Dim::Cube;
    else facts->dim = arrayed ? WebBinding::Dim::D2Array : WebBinding::Dim::D2;
    if (depth == 1u) facts->sample = WebBinding::Sample::Depth;
    else if (sampled != nullptr && sampled->opcode() == Op::OpTypeInt) {
        facts->sample = sampled->GetSingleWordInOperand(1u) != 0u ? WebBinding::Sample::Sint : WebBinding::Sample::Uint;
    }
    return true;
}

std::string ImageKey(const ImageFacts &facts) {
    return std::to_string(static_cast<int>(facts.dim)) + "/" + std::to_string(static_cast<int>(facts.sample)) + "/" +
           (facts.multisampled ? "ms" : "ss") + (facts.combined ? "c" : "i");
}

// Byte offset of a constant access chain's element from its base variable.
bool ChainOffset(IRContext &context, const Instruction &chain, std::uint32_t *base, std::uint32_t *offset) {
    *base = chain.GetSingleWordInOperand(0u);
    const Instruction *var = Def(context, *base);
    if (var == nullptr || var->opcode() != Op::OpVariable) return false;
    std::uint32_t type = Pointee(context, var->type_id());
    std::uint32_t at = 0u;
    for (std::uint32_t i = 1u; i < chain.NumInOperands(); ++i) {
        std::uint32_t index = 0u;
        if (!ConstantU32(context, chain.GetSingleWordInOperand(i), &index)) return false;
        const Instruction *def = Def(context, type);
        if (def == nullptr) return false;
        if (def->opcode() == Op::OpTypeStruct) {
            std::uint32_t member = 0u;
            if (!MemberDecoration(context, type, index, spv::Decoration::Offset, &member)) return false;
            at += member;
            type = def->GetSingleWordInOperand(index);
        } else if (def->opcode() == Op::OpTypeArray || def->opcode() == Op::OpTypeRuntimeArray) {
            std::uint32_t stride = 0u;
            if (!Decoration(context, type, spv::Decoration::ArrayStride, &stride)) return false;
            at += stride * index;
            type = def->GetSingleWordInOperand(0u);
        } else if (def->opcode() == Op::OpTypeVector) {
            at += 4u * index;
            type = def->GetSingleWordInOperand(0u);
        } else {
            return false;
        }
    }
    *offset = at;
    return true;
}

// Where a uint index comes from: a load from a uniform block or the push constants.
bool TraceIndex(IRContext &context, std::uint32_t id, BindingSource *source) {
    for (int depth = 0; depth < 8; ++depth) {
        const Instruction *def = Def(context, id);
        if (def == nullptr) return false;
        if (def->opcode() == Op::OpCopyObject || def->opcode() == Op::OpBitcast) {
            id = def->GetSingleWordInOperand(0u);
            continue;
        }
        if (def->opcode() != Op::OpLoad) return false;
        const Instruction *pointer = Def(context, def->GetSingleWordInOperand(0u));
        if (pointer == nullptr ||
            (pointer->opcode() != Op::OpAccessChain && pointer->opcode() != Op::OpInBoundsAccessChain)) {
            return false;
        }
        std::uint32_t base = 0u, offset = 0u;
        if (!ChainOffset(context, *pointer, &base, &offset)) return false;
        const std::uint32_t storage = StorageOf(*Def(context, base));
        source->indexOffset = offset;
        if (storage == U(spv::StorageClass::PushConstant)) {
            source->indexInPush = true;
            return true;
        }
        if (storage != U(spv::StorageClass::Uniform)) return false;
        return Decoration(context, base, spv::Decoration::DescriptorSet, &source->indexSet) &&
               Decoration(context, base, spv::Decoration::Binding, &source->indexBinding);
    }
    return false;
}

// Whether a sampled image variable is read with a depth reference.
bool ReadWithReference(IRContext &context, std::uint32_t var) {
    std::unordered_set<std::uint32_t> values;
    std::vector<std::uint32_t> work{var};
    bool reference = false;
    while (!work.empty() && !reference) {
        const std::uint32_t id = work.back();
        work.pop_back();
        context.get_def_use_mgr()->ForEachUser(id, [&](Instruction *user) {
            switch (user->opcode()) {
            case Op::OpLoad: case Op::OpSampledImage: case Op::OpCopyObject:
                if (values.insert(user->result_id()).second) work.push_back(user->result_id());
                break;
            case Op::OpImageSampleDrefImplicitLod: case Op::OpImageSampleDrefExplicitLod:
            case Op::OpImageSampleProjDrefImplicitLod: case Op::OpImageSampleProjDrefExplicitLod:
            case Op::OpImageDrefGather:
                reference = true;
                break;
            default:
                break;
            }
        });
    }
    return reference;
}

// --- types made here

const spvtools::opt::analysis::Type *Registered(IRContext &context, const spvtools::opt::analysis::Type &type) {
    return context.get_type_mgr()->GetRegisteredType(&type);
}
std::uint32_t TypeId(IRContext &context, const spvtools::opt::analysis::Type &type) {
    return context.get_type_mgr()->GetTypeInstruction(&type);
}
std::uint32_t F32(IRContext &context) { return TypeId(context, spvtools::opt::analysis::Float(32)); }
std::uint32_t I32(IRContext &context) { return TypeId(context, spvtools::opt::analysis::Integer(32, true)); }
std::uint32_t Vector(IRContext &context, const spvtools::opt::analysis::Type &element, std::uint32_t count) {
    return TypeId(context, spvtools::opt::analysis::Vector(Registered(context, element), count));
}

// The clip-space and draw-parameter block (group 3, binding 1):
// { vec4 transform (y sign, -, -, -); ivec4 draw (first instance, vertex offset, draw index, -) }.
struct NdcBlock {
    std::uint32_t var = 0u, uniformVec4 = 0u, uniformInt = 0u;
};

NdcBlock MakeNdc(IRContext &context) {
    NdcBlock ndc;
    const std::uint32_t v4 = Vector(context, spvtools::opt::analysis::Float(32), 4u);
    const std::uint32_t iv4 = Vector(context, spvtools::opt::analysis::Integer(32, true), 4u);
    const std::uint32_t structId = context.TakeNextId();
    context.AddType(std::make_unique<Instruction>(&context, Op::OpTypeStruct, 0u, structId,
            std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_ID, {v4}}, {SPV_OPERAND_TYPE_ID, {iv4}}}));
    Decorate(context, structId, spv::Decoration::Block);
    DecorateMember(context, structId, 0u, spv::Decoration::Offset, {0u});
    DecorateMember(context, structId, 1u, spv::Decoration::Offset, {16u});
    context.InvalidateAnalyses(IRContext::kAnalysisTypes | IRContext::kAnalysisDecorations);
    const std::uint32_t pointer = context.get_type_mgr()->FindPointerToType(structId, spv::StorageClass::Uniform);
    ndc.var = context.TakeNextId();
    context.AddGlobalValue(std::make_unique<Instruction>(&context, Op::OpVariable, pointer, ndc.var,
            std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_STORAGE_CLASS, {U(spv::StorageClass::Uniform)}}}));
    Decorate(context, ndc.var, spv::Decoration::DescriptorSet, {PushGroup});
    Decorate(context, ndc.var, spv::Decoration::Binding, {NdcBinding});
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    ndc.uniformVec4 = context.get_type_mgr()->FindPointerToType(v4, spv::StorageClass::Uniform);
    ndc.uniformInt = context.get_type_mgr()->FindPointerToType(I32(context), spv::StorageClass::Uniform);
    return ndc;
}

const IRContext::Analysis Preserved = IRContext::kAnalysisDefUse | IRContext::kAnalysisInstrToBlockMapping;

// --- the pipeline's stages

std::uint8_t StageBit(ShaderStage stage) {
    return stage == ShaderStage::Vertex ? 1u : stage == ShaderStage::Fragment ? 2u : 4u;
}

struct BindlessUse {
    std::uint32_t chain = 0u;
    std::string key;
    BindingSource source;
    ImageFacts facts;
    // Folded into an array texture: its key and this read's layer.
    std::string foldKey;
    std::uint32_t layer = 0u;
};

struct Stage {
    ShaderStage kind = ShaderStage::Vertex;
    std::unique_ptr<IRContext> context;
    std::vector<BindlessUse> bindless;
    std::uint32_t entry = 0u;
    NdcBlock ndc;
};

struct Plan {
    std::vector<WebBinding> bindings;
    std::map<std::string, std::uint32_t> bindlessBinding;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> byPoint;
    bool usesNdc = false;
    bool usesDrawParameters = false;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<std::uint32_t, std::uint32_t>> samplerMappings;
    // Inter-stage locations: (location, component) -> location on the web.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> locations;

    // The stage being lowered (its bit marks the bindings it adds).
    std::uint8_t stage = 0u;

    WebBinding &Add(const WebBinding &binding) {
        const auto point = std::make_pair(binding.group, binding.binding);
        const auto found = byPoint.find(point);
        if (found != byPoint.end()) {
            WebBinding &existing = bindings[found->second];
            existing.comparison = existing.comparison || binding.comparison;
            existing.stages |= stage;
            if (binding.type == WebBinding::Type::StorageBuffer) existing.type = binding.type;
            return existing;
        }
        byPoint[point] = bindings.size();
        bindings.push_back(binding);
        bindings.back().stages |= stage;
        return bindings.back();
    }
};

void AddTexture(Plan &plan, std::uint32_t group, std::uint32_t binding, const ImageFacts &facts,
                const BindingSource &source, bool comparison) {
    WebBinding texture;
    texture.group = group;
    texture.binding = binding;
    texture.type = facts.storage ? WebBinding::Type::StorageTexture : WebBinding::Type::Texture;
    texture.dim = facts.dim;
    texture.sample = facts.sample;
    texture.multisampled = facts.multisampled;
    texture.storageFormat = facts.format;
    texture.source = source;
    plan.Add(texture);
    if (facts.combined) {
        WebBinding sampler;
        sampler.group = group;
        sampler.binding = binding + 1u;
        sampler.type = WebBinding::Type::Sampler;
        sampler.comparison = comparison;
        sampler.texture = binding;
        sampler.source = source;
        plan.Add(sampler);
        plan.samplerMappings[{group, binding}] = {group, binding + 1u};
    }
}

void Analyze(Stage &stage, const PipelineOptions &options) {
    IRContext &context = *stage.context;
    for (const Instruction &entry : context.module()->entry_points()) {
        stage.entry = entry.GetSingleWordInOperand(1u);
        break;
    }
    for (Instruction *var : Variables(context)) {
        std::uint32_t set = 0u, binding = 0u;
        if (!Decoration(context, var->result_id(), spv::Decoration::DescriptorSet, &set) ||
            !Decoration(context, var->result_id(), spv::Decoration::Binding, &binding)) {
            continue;
        }
        if (std::find(options.bindlessTables.begin(), options.bindlessTables.end(), set << 16u | binding) ==
            options.bindlessTables.end()) {
            continue;
        }
        context.get_def_use_mgr()->ForEachUser(var, [&](Instruction *user) {
            if (user->opcode() != Op::OpAccessChain && user->opcode() != Op::OpInBoundsAccessChain) return;
            if (user->NumInOperands() != 2u) Fail("bindless access with several indices");
            BindlessUse use;
            use.chain = user->result_id();
            if (!TraceIndex(context, user->GetSingleWordInOperand(1u), &use.source)) {
                Fail("a bindless texture index that is not a constant of the draw");
            }
            use.source.kind = BindingSource::Kind::Bindless;
            use.source.set = set;
            use.source.binding = binding;
            if (!ImageOf(context, Pointee(context, user->type_id()), &use.facts)) Fail("bindless table of an unknown type");
            use.key = (use.source.indexInPush ? std::string("p") : "u" + std::to_string(use.source.indexSet) + "." +
                       std::to_string(use.source.indexBinding)) + "@" + std::to_string(use.source.indexOffset) +
                      ":" + std::to_string(set) + "." + std::to_string(binding) + ":" + ImageKey(use.facts);
            stage.bindless.push_back(use);
        });
    }
}

// Retypes the access chains rooted at `root` for `storage`.
void RetypeChains(IRContext &context, std::uint32_t root, spv::StorageClass storage) {
    std::vector<std::uint32_t> work{root};
    while (!work.empty()) {
        const std::uint32_t id = work.back();
        work.pop_back();
        std::vector<Instruction *> chains;
        context.get_def_use_mgr()->ForEachUser(id, [&](Instruction *user) {
            if (user->opcode() == Op::OpAccessChain || user->opcode() == Op::OpInBoundsAccessChain ||
                user->opcode() == Op::OpCopyObject) {
                if (user->GetSingleWordInOperand(0u) == id) chains.push_back(user);
            }
        });
        for (Instruction *chain : chains) {
            const std::uint32_t pointee = Pointee(context, chain->type_id());
            chain->SetResultType(context.get_type_mgr()->FindPointerToType(pointee, storage));
            work.push_back(chain->result_id());
        }
    }
}

// Moves a variable to another storage class (a new variable takes its uses).
std::uint32_t Restorage(IRContext &context, Instruction *var, spv::StorageClass storage) {
    const std::uint32_t pointee = Pointee(context, var->type_id());
    const std::uint32_t pointer = context.get_type_mgr()->FindPointerToType(pointee, storage);
    const std::uint32_t id = context.TakeNextId();
    std::vector<spvtools::opt::Operand> operands{{SPV_OPERAND_TYPE_STORAGE_CLASS, {U(storage)}}};
    if (var->NumInOperands() > 1u) operands.push_back({SPV_OPERAND_TYPE_ID, {var->GetSingleWordInOperand(1u)}});
    context.AddGlobalValue(std::make_unique<Instruction>(&context, Op::OpVariable, pointer, id, operands));
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    const std::uint32_t old = var->result_id();
    context.ReplaceAllUsesWith(old, id);
    context.KillInst(Def(context, old));
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    RetypeChains(context, id, storage);
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    return id;
}

NdcBlock &Ndc(Stage &stage, Plan &plan) {
    if (stage.ndc.var == 0u) {
        stage.ndc = MakeNdc(*stage.context);
        plan.usesNdc = true;
        WebBinding ndc;
        ndc.group = PushGroup;
        ndc.binding = NdcBinding;
        ndc.type = WebBinding::Type::UniformBuffer;
        ndc.source.kind = BindingSource::Kind::Ndc;
        plan.Add(ndc);
    }
    return stage.ndc;
}

// The array form of a 2D image type (for folded reads).
std::uint32_t ArrayImageType(IRContext &context, std::uint32_t sampledImageType, bool *combined) {
    const Instruction *def = Def(context, sampledImageType);
    *combined = def->opcode() == Op::OpTypeSampledImage;
    const Instruction *image = *combined ? Def(context, def->GetSingleWordInOperand(0u)) : def;
    std::vector<spvtools::opt::Operand> operands;
    for (std::uint32_t i = 0; i < image->NumInOperands(); ++i) operands.push_back(image->GetInOperand(i));
    operands[3] = {SPV_OPERAND_TYPE_LITERAL_INTEGER, {1u}};  // arrayed
    // An existing equal type, or a new one.
    std::uint32_t arrayImage = 0u;
    for (Instruction &inst : context.module()->types_values()) {
        if (inst.opcode() != Op::OpTypeImage || inst.NumInOperands() != operands.size()) continue;
        bool same = true;
        for (std::uint32_t i = 0; i < operands.size() && same; ++i) same = inst.GetInOperand(i) == operands[i];
        if (same) arrayImage = inst.result_id();
    }
    if (arrayImage == 0u) {
        arrayImage = context.TakeNextId();
        context.AddType(std::make_unique<Instruction>(&context, Op::OpTypeImage, 0u, arrayImage, operands));
    }
    if (!*combined) return arrayImage;
    std::uint32_t sampled = 0u;
    for (Instruction &inst : context.module()->types_values()) {
        if (inst.opcode() == Op::OpTypeSampledImage && inst.GetSingleWordInOperand(0u) == arrayImage) sampled = inst.result_id();
    }
    if (sampled == 0u) {
        sampled = context.TakeNextId();
        context.AddType(std::make_unique<Instruction>(&context, Op::OpTypeSampledImage, 0u, sampled,
                std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_ID, {arrayImage}}}));
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    return sampled;
}

// A read of a folded image: its coordinate gets the layer.
void FoldRead(IRContext &context, std::uint32_t arrayVar, std::uint32_t arrayType, std::uint32_t layer, Instruction *load) {
    InstructionBuilder builder(&context, load, Preserved);
    const std::uint32_t loaded = builder.AddLoad(arrayType, arrayVar)->result_id();
    std::vector<Instruction *> users;
    context.get_def_use_mgr()->ForEachUser(load, [&](Instruction *user) { users.push_back(user); });
    const std::uint32_t f32 = F32(context);
    const std::uint32_t v3 = Vector(context, spvtools::opt::analysis::Float(32), 3u);
    auto *constants = context.get_constant_mgr();
    for (Instruction *user : users) {
        InstructionBuilder at(&context, user, Preserved);
        switch (user->opcode()) {
        case Op::OpImageSampleImplicitLod: case Op::OpImageSampleExplicitLod:
        case Op::OpImageSampleDrefImplicitLod: case Op::OpImageSampleDrefExplicitLod: {
            const std::uint32_t coordinate = user->GetSingleWordInOperand(1u);
            const std::uint32_t x = at.AddCompositeExtract(f32, coordinate, {0u})->result_id();
            const std::uint32_t y = at.AddCompositeExtract(f32, coordinate, {1u})->result_id();
            const std::uint32_t layered = at.AddCompositeConstruct(v3, {x, y,
                    constants->GetFloatConstId(static_cast<float>(layer))})->result_id();
            user->SetInOperand(1u, {layered});
            break;
        }
        case Op::OpImageSampleProjDrefImplicitLod: case Op::OpImageSampleProjDrefExplicitLod: {
            const std::uint32_t coordinate = user->GetSingleWordInOperand(1u);
            const std::uint32_t q = at.AddCompositeExtract(f32, coordinate, {2u})->result_id();
            const std::uint32_t x = at.AddBinaryOp(f32, Op::OpFDiv, at.AddCompositeExtract(f32, coordinate, {0u})->result_id(), q)
                                            ->result_id();
            const std::uint32_t y = at.AddBinaryOp(f32, Op::OpFDiv, at.AddCompositeExtract(f32, coordinate, {1u})->result_id(), q)
                                            ->result_id();
            const std::uint32_t dref = at.AddBinaryOp(f32, Op::OpFDiv, user->GetSingleWordInOperand(2u), q)->result_id();
            const std::uint32_t layered = at.AddCompositeConstruct(v3, {x, y,
                    constants->GetFloatConstId(static_cast<float>(layer))})->result_id();
            user->SetInOperand(1u, {layered});
            user->SetInOperand(2u, {dref});
            user->SetOpcode(user->opcode() == Op::OpImageSampleProjDrefImplicitLod ? Op::OpImageSampleDrefImplicitLod
                                                                                   : Op::OpImageSampleDrefExplicitLod);
            break;
        }
        default:
            Fail("a folded texture read other than by sampling");
        }
        user->SetInOperand(0u, {loaded});
    }
    context.KillInst(load);
}

void LowerBindless(Stage &stage, Plan &plan) {
    IRContext &context = *stage.context;
    std::map<std::string, std::uint32_t> variables;
    std::map<std::string, std::uint32_t> variableTypes;
    std::set<std::uint32_t> tables;
    for (const BindlessUse &use : stage.bindless) {
        Instruction *chain = Def(context, use.chain);
        tables.insert(chain->GetSingleWordInOperand(0u));
        const std::string &key = use.foldKey.empty() ? use.key : use.foldKey;
        std::uint32_t var = 0u;
        const auto found = variables.find(key);
        if (found == variables.end()) {
            std::uint32_t pointerType = chain->type_id();
            if (!use.foldKey.empty()) {
                bool combined = false;
                const std::uint32_t arrayType = ArrayImageType(context, Pointee(context, chain->type_id()), &combined);
                variableTypes[key] = arrayType;
                pointerType = context.get_type_mgr()->FindPointerToType(arrayType, spv::StorageClass::UniformConstant);
            }
            var = context.TakeNextId();
            context.AddGlobalValue(std::make_unique<Instruction>(&context, Op::OpVariable, pointerType, var,
                    std::vector<spvtools::opt::Operand>{
                            {SPV_OPERAND_TYPE_STORAGE_CLASS, {U(spv::StorageClass::UniformConstant)}}}));
            Decorate(context, var, spv::Decoration::DescriptorSet, {use.source.set});
            Decorate(context, var, spv::Decoration::Binding, {plan.bindlessBinding.at(key)});
            context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
            variables[key] = var;
        } else {
            var = found->second;
        }
        if (use.facts.combined && ReadWithReference(context, use.chain)) {
            plan.bindings[plan.byPoint.at({use.source.set, plan.bindlessBinding.at(key) + 1u})].comparison = true;
        }
        if (use.foldKey.empty()) {
            context.ReplaceAllUsesWith(use.chain, var);
        } else {
            std::vector<Instruction *> loads;
            context.get_def_use_mgr()->ForEachUser(chain, [&](Instruction *user) {
                if (user->opcode() != Op::OpLoad) Fail("a folded texture used other than loaded");
                loads.push_back(user);
            });
            for (Instruction *load : loads) FoldRead(context, var, variableTypes.at(key), use.layer, load);
        }
        context.KillInst(Def(context, use.chain));
    }
    for (std::uint32_t table : tables) {
        context.KillNamesAndDecorates(table);
        context.KillInst(Def(context, table));
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

void LowerDescriptors(Stage &stage, Plan &plan) {
    IRContext &context = *stage.context;
    for (Instruction *var : Variables(context)) {
        const std::uint32_t id = var->result_id(), storage = StorageOf(*var);
        std::uint32_t set = 0u, binding = 0u;
        if (!Decoration(context, id, spv::Decoration::DescriptorSet, &set) ||
            !Decoration(context, id, spv::Decoration::Binding, &binding)) {
            continue;
        }
        const std::uint32_t type = Pointee(context, var->type_id());
        if (binding >= BindlessFirstBinding) continue;  // made by LowerBindless
        if (set >= PushGroup) Fail("descriptor set 3 is the push constants' on the web");
        BindingSource source;
        source.kind = BindingSource::Kind::Descriptor;
        source.set = set;
        source.binding = binding;
        const std::uint32_t web = binding * 2u;
        SetBinding(context, id, web);
        const Instruction *typeDef = Def(context, type);
        if (typeDef != nullptr && (typeDef->opcode() == Op::OpTypeArray || typeDef->opcode() == Op::OpTypeRuntimeArray)) {
            Fail("arrays of descriptors have no WebGPU form");
        }
        ImageFacts facts;
        if (storage == U(spv::StorageClass::UniformConstant) && ImageOf(context, type, &facts)) {
            if (facts.sampler) {
                WebBinding sampler;
                sampler.group = set;
                sampler.binding = web;
                sampler.type = WebBinding::Type::Sampler;
                sampler.source = source;
                plan.Add(sampler);
            } else {
                AddTexture(plan, set, web, facts, source, facts.combined && ReadWithReference(context, id));
                if (facts.storage) {
                    const bool readable = !Decoration(context, id, spv::Decoration::NonReadable);
                    const bool writable = !Decoration(context, id, spv::Decoration::NonWritable);
                    plan.bindings[plan.byPoint.at({set, web})].storageAccess = readable && writable ? 2u : readable ? 1u : 0u;
                }
            }
            continue;
        }
        WebBinding buffer;
        buffer.group = set;
        buffer.binding = web;
        buffer.source = source;
        if (storage == U(spv::StorageClass::Uniform)) {
            buffer.type = Decoration(context, type, spv::Decoration::BufferBlock) ? WebBinding::Type::StorageBuffer
                                                                                 : WebBinding::Type::UniformBuffer;
        } else if (storage == U(spv::StorageClass::StorageBuffer)) {
            bool readOnly = Decoration(context, id, spv::Decoration::NonWritable);
            const Instruction *structDef = Def(context, type);
            if (!readOnly && structDef != nullptr && structDef->opcode() == Op::OpTypeStruct) {
                readOnly = true;
                for (std::uint32_t member = 0; member < structDef->NumInOperands(); ++member) {
                    readOnly = readOnly && MemberDecoration(context, type, member, spv::Decoration::NonWritable);
                }
            }
            buffer.type = readOnly ? WebBinding::Type::ReadOnlyStorageBuffer : WebBinding::Type::StorageBuffer;
        } else {
            continue;
        }
        plan.Add(buffer);
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

// WGSL wants struct members in offset order; the layer's push constants are
// laid out by where they sit in the constant bytes.
void SortMembers(IRContext &context, std::uint32_t structType) {
    Instruction *def = Def(context, structType);
    const std::uint32_t count = def->NumInOperands();
    std::vector<std::pair<std::uint32_t, std::uint32_t>> order;  // (offset, old index)
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t offset = 0u;
        if (!MemberDecoration(context, structType, i, spv::Decoration::Offset, &offset)) return;
        order.push_back({offset, i});
    }
    if (std::is_sorted(order.begin(), order.end())) return;
    std::stable_sort(order.begin(), order.end());
    std::vector<std::uint32_t> newIndex(count);
    std::vector<spvtools::opt::Operand> members;
    for (std::uint32_t i = 0; i < count; ++i) {
        newIndex[order[i].second] = i;
        members.push_back(def->GetInOperand(order[i].second));
    }
    def->SetInOperands(std::move(members));
    // Member decorations and names follow their members.
    for (Instruction &inst : context.annotations()) {
        if (inst.opcode() == Op::OpMemberDecorate && inst.GetSingleWordInOperand(0u) == structType) {
            inst.SetInOperand(1u, {newIndex[inst.GetSingleWordInOperand(1u)]});
        }
    }
    for (Instruction &inst : context.module()->debugs2()) {
        if (inst.opcode() == Op::OpMemberName && inst.GetSingleWordInOperand(0u) == structType) {
            inst.SetInOperand(1u, {newIndex[inst.GetSingleWordInOperand(1u)]});
        }
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    // Access chains into variables of the type, and extracts from its values.
    std::vector<Instruction *> chains, extracts;
    context.module()->ForEachInst([&](Instruction *inst) {
        if ((inst->opcode() == Op::OpAccessChain || inst->opcode() == Op::OpInBoundsAccessChain) &&
            inst->NumInOperands() > 1u) {
            const Instruction *base = Def(context, inst->GetSingleWordInOperand(0u));
            if (base != nullptr && Pointee(context, base->type_id()) == structType) chains.push_back(inst);
        }
        if ((inst->opcode() == Op::OpCompositeExtract || inst->opcode() == Op::OpCompositeInsert)) {
            const std::uint32_t composite = inst->GetSingleWordInOperand(inst->opcode() == Op::OpCompositeExtract ? 0u : 1u);
            const Instruction *value = Def(context, composite);
            if (value != nullptr && value->type_id() == structType) extracts.push_back(inst);
        }
    });
    for (Instruction *chain : chains) {
        std::uint32_t index = 0u;
        if (!ConstantU32(context, chain->GetSingleWordInOperand(1u), &index)) Fail("dynamic index into a block");
        const Instruction *constant = Def(context, chain->GetSingleWordInOperand(1u));
        const bool isSigned = Def(context, constant->type_id())->GetSingleWordInOperand(1u) != 0u;
        chain->SetInOperand(1u, {isSigned ? context.get_constant_mgr()->GetSIntConstId(static_cast<int>(newIndex[index]))
                                          : context.get_constant_mgr()->GetUIntConstId(newIndex[index])});
    }
    for (Instruction *extract : extracts) {
        const std::uint32_t at = extract->opcode() == Op::OpCompositeExtract ? 1u : 2u;
        extract->SetInOperand(at, {newIndex[extract->GetSingleWordInOperand(at)]});
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

void SortBlocks(Stage &stage) {
    IRContext &context = *stage.context;
    std::set<std::uint32_t> structs;
    for (Instruction *var : Variables(context)) {
        const std::uint32_t storage = StorageOf(*var);
        if (storage != U(spv::StorageClass::PushConstant) && storage != U(spv::StorageClass::Uniform) &&
            storage != U(spv::StorageClass::StorageBuffer)) {
            continue;
        }
        const std::uint32_t type = Pointee(context, var->type_id());
        const Instruction *def = Def(context, type);
        if (def != nullptr && def->opcode() == Op::OpTypeStruct) structs.insert(type);
    }
    for (std::uint32_t type : structs) SortMembers(context, type);
}

void LowerPush(Stage &stage, Plan &plan) {
    IRContext &context = *stage.context;
    for (Instruction *var : Variables(context)) {
        if (StorageOf(*var) != U(spv::StorageClass::PushConstant)) continue;
        const std::uint32_t structType = Pointee(context, var->type_id());
        const std::uint32_t id = Restorage(context, var, spv::StorageClass::StorageBuffer);
        Decorate(context, id, spv::Decoration::DescriptorSet, {PushGroup});
        Decorate(context, id, spv::Decoration::Binding, {PushBinding});
        const Instruction *structDef = Def(context, structType);
        for (std::uint32_t member = 0; member < structDef->NumInOperands(); ++member) {
            if (!MemberDecoration(context, structType, member, spv::Decoration::NonWritable)) {
                DecorateMember(context, structType, member, spv::Decoration::NonWritable);
            }
        }
        context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
        WebBinding push;
        push.group = PushGroup;
        push.binding = PushBinding;
        push.type = WebBinding::Type::ReadOnlyStorageBuffer;
        push.source.kind = BindingSource::Kind::Push;
        plan.Add(push);
        return;
    }
}

// gl_BaseInstance, gl_BaseVertex, gl_DrawID: read from the draw block.
void LowerDrawParameters(Stage &stage, Plan &plan) {
    IRContext &context = *stage.context;
    std::vector<std::pair<Instruction *, std::uint32_t>> builtins;
    for (Instruction *var : Variables(context)) {
        std::uint32_t builtin = 0u;
        if (!Decoration(context, var->result_id(), spv::Decoration::BuiltIn, &builtin)) continue;
        if (builtin == U(spv::BuiltIn::BaseInstance)) builtins.push_back({var, 0u});
        else if (builtin == U(spv::BuiltIn::BaseVertex)) builtins.push_back({var, 1u});
        else if (builtin == U(spv::BuiltIn::DrawIndex)) builtins.push_back({var, 2u});
    }
    if (!builtins.empty()) plan.usesDrawParameters = true;
    for (auto &[var, component] : builtins) {
        const NdcBlock ndc = Ndc(stage, plan);
        const std::uint32_t varId = var->result_id();
        std::vector<Instruction *> loads;
        context.get_def_use_mgr()->ForEachUser(varId, [&](Instruction *user) {
            if (user->opcode() == Op::OpLoad) loads.push_back(user);
        });
        for (Instruction *load : loads) {
            InstructionBuilder builder(&context, load, Preserved);
            const std::uint32_t one = context.get_constant_mgr()->GetSIntConstId(1);
            const std::uint32_t index = context.get_constant_mgr()->GetSIntConstId(static_cast<int>(component));
            Instruction *chain = builder.AddAccessChain(ndc.uniformInt, ndc.var, {one, index});
            Instruction *value = builder.AddLoad(I32(context), chain->result_id());
            std::uint32_t result = value->result_id();
            if (load->type_id() != I32(context)) {
                result = builder.AddUnaryOp(load->type_id(), Op::OpBitcast, result)->result_id();
            }
            context.ReplaceAllUsesWith(load->result_id(), result);
            context.KillInst(load);
        }
        context.KillNamesAndDecorates(varId);
        context.KillInst(Def(context, varId));
        context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    }
    if (!builtins.empty()) {
        context.RemoveCapability(spv::Capability::DrawParameters);
        context.RemoveExtension(spvtools::Extension::kSPV_KHR_shader_draw_parameters);
    }
}

// Clip space: y up (sign from the draw block), GL's -1..1 depth to 0..1.
void LowerPosition(Stage &stage, Plan &plan, const PipelineOptions &options) {
    if (stage.kind != ShaderStage::Vertex) return;
    IRContext &context = *stage.context;
    std::uint32_t positionVar = 0u, member = ~0u;
    for (Instruction *var : Variables(context)) {
        if (StorageOf(*var) != U(spv::StorageClass::Output)) continue;
        std::uint32_t builtin = 0u;
        if (Decoration(context, var->result_id(), spv::Decoration::BuiltIn, &builtin) &&
            builtin == U(spv::BuiltIn::Position)) {
            positionVar = var->result_id();
        }
        const std::uint32_t type = Pointee(context, var->type_id());
        const Instruction *def = Def(context, type);
        if (def != nullptr && def->opcode() == Op::OpTypeStruct) {
            for (std::uint32_t i = 0; i < def->NumInOperands(); ++i) {
                if (MemberDecoration(context, type, i, spv::Decoration::BuiltIn, &builtin) &&
                    builtin == U(spv::BuiltIn::Position)) {
                    positionVar = var->result_id();
                    member = i;
                }
            }
        }
    }
    if (positionVar == 0u) return;
    const NdcBlock ndc = Ndc(stage, plan);
    const std::uint32_t f32 = F32(context);
    const std::uint32_t v4 = Vector(context, spvtools::opt::analysis::Float(32), 4u);
    const std::uint32_t outputV4 = context.get_type_mgr()->FindPointerToType(v4, spv::StorageClass::Output);
    std::vector<Instruction *> returns;
    for (spvtools::opt::Function &function : *context.module()) {
        if (function.result_id() != stage.entry) continue;
        for (spvtools::opt::BasicBlock &block : function) {
            Instruction *terminator = block.terminator();
            if (terminator->opcode() == Op::OpReturn) returns.push_back(terminator);
        }
    }
    for (Instruction *ret : returns) {
        InstructionBuilder builder(&context, ret, Preserved);
        auto *constants = context.get_constant_mgr();
        std::uint32_t pointer = positionVar;
        if (member != ~0u) {
            pointer = builder.AddAccessChain(outputV4, positionVar, {constants->GetSIntConstId(static_cast<int>(member))})
                              ->result_id();
        }
        const std::uint32_t position = builder.AddLoad(v4, pointer)->result_id();
        const std::uint32_t transformPtr =
                builder.AddAccessChain(ndc.uniformVec4, ndc.var, {constants->GetSIntConstId(0)})->result_id();
        const std::uint32_t transform = builder.AddLoad(v4, transformPtr)->result_id();
        // x' = x * sx + w * ox, y' = y * sy + w * oy: the viewport the draw
        // asked for, inside the one WebGPU allows, with y up.
        const std::uint32_t sx = builder.AddCompositeExtract(f32, transform, {0u})->result_id();
        const std::uint32_t ox = builder.AddCompositeExtract(f32, transform, {1u})->result_id();
        const std::uint32_t sy = builder.AddCompositeExtract(f32, transform, {2u})->result_id();
        const std::uint32_t oy = builder.AddCompositeExtract(f32, transform, {3u})->result_id();
        const std::uint32_t x = builder.AddCompositeExtract(f32, position, {0u})->result_id();
        const std::uint32_t y = builder.AddCompositeExtract(f32, position, {1u})->result_id();
        const std::uint32_t wPos = builder.AddCompositeExtract(f32, position, {3u})->result_id();
        const std::uint32_t xs = builder.AddBinaryOp(f32, Op::OpFMul, x, sx)->result_id();
        const std::uint32_t xo = builder.AddBinaryOp(f32, Op::OpFMul, wPos, ox)->result_id();
        const std::uint32_t newX = builder.AddBinaryOp(f32, Op::OpFAdd, xs, xo)->result_id();
        const std::uint32_t ys = builder.AddBinaryOp(f32, Op::OpFMul, y, sy)->result_id();
        const std::uint32_t yo = builder.AddBinaryOp(f32, Op::OpFMul, wPos, oy)->result_id();
        const std::uint32_t newY = builder.AddBinaryOp(f32, Op::OpFAdd, ys, yo)->result_id();
        std::uint32_t result = builder.AddNaryOp(v4, Op::OpCompositeInsert, {newX, position, 0u})->result_id();
        result = builder.AddNaryOp(v4, Op::OpCompositeInsert, {newY, result, 1u})->result_id();
        if (options.negativeOneToOneDepth) {
            const std::uint32_t z = builder.AddCompositeExtract(f32, position, {2u})->result_id();
            const std::uint32_t w = builder.AddCompositeExtract(f32, position, {3u})->result_id();
            const std::uint32_t sum = builder.AddBinaryOp(f32, Op::OpFAdd, z, w)->result_id();
            const std::uint32_t half = constants->GetFloatConstId(0.5f);
            const std::uint32_t scaled = builder.AddBinaryOp(f32, Op::OpFMul, sum, half)->result_id();
            result = builder.AddNaryOp(v4, Op::OpCompositeInsert, {scaled, result, 2u})->result_id();
        }
        builder.AddStore(pointer, result);
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

// Inter-stage variables at (location, component) pairs get plain locations.
struct IoVar {
    std::uint32_t id = 0u, location = 0u, component = 0u;
};

std::vector<IoVar> InterfaceVars(IRContext &context, spv::StorageClass storage) {
    std::vector<IoVar> out;
    for (Instruction *var : Variables(context)) {
        if (StorageOf(*var) != U(storage)) continue;
        IoVar io;
        io.id = var->result_id();
        if (!Decoration(context, io.id, spv::Decoration::Location, &io.location)) continue;
        Decoration(context, io.id, spv::Decoration::Component, &io.component);
        out.push_back(io);
    }
    return out;
}

void Relocate(Stage &stage, const Plan &plan, spv::StorageClass storage) {
    IRContext &context = *stage.context;
    for (const IoVar &io : InterfaceVars(context, storage)) {
        const auto found = plan.locations.find({io.location, io.component});
        if (found == plan.locations.end()) continue;
        for (Instruction *inst : context.get_decoration_mgr()->GetDecorationsFor(io.id, false)) {
            if (inst->opcode() == Op::OpDecorate && inst->GetSingleWordInOperand(1u) == U(spv::Decoration::Location)) {
                inst->SetInOperand(2u, {found->second});
            }
        }
        context.get_decoration_mgr()->RemoveDecorationsFrom(io.id, [](const Instruction &inst) {
            return inst.opcode() == Op::OpDecorate && inst.GetSingleWordInOperand(1u) == U(spv::Decoration::Component);
        });
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

// Vertex inputs WebGPU has no format for: read as a uint, decoded here.
void LowerVertexInputs(Stage &stage, const PipelineOptions &options, std::vector<std::uint32_t> *live) {
    if (stage.kind != ShaderStage::Vertex) return;
    IRContext &context = *stage.context;
    for (const IoVar &io : InterfaceVars(context, spv::StorageClass::Input)) {
        std::uint32_t builtin = 0u;
        if (!Decoration(context, io.id, spv::Decoration::BuiltIn, &builtin)) live->push_back(io.location);
    }
    std::sort(live->begin(), live->end());
    for (const IoVar &io : InterfaceVars(context, spv::StorageClass::Input)) {
        const auto decode = options.vertexDecode.find(io.location);
        if (decode == options.vertexDecode.end() || decode->second != DecodeSnorm1010102) continue;
        Instruction *var = Def(context, io.id);
        const std::uint32_t floatType = Pointee(context, var->type_id());
        const Instruction *floatDef = Def(context, floatType);
        const std::uint32_t count = floatDef->opcode() == Op::OpTypeVector ? floatDef->GetSingleWordInOperand(1u) : 1u;
        const spvtools::opt::analysis::Integer u32(32, false), s32(32, true);
        const std::uint32_t uintType = TypeId(context, u32), intType = TypeId(context, s32), f32 = F32(context);
        const std::uint32_t pointer = context.get_type_mgr()->FindPointerToType(uintType, spv::StorageClass::Input);
        const std::uint32_t replacement = context.TakeNextId();
        context.AddGlobalValue(std::make_unique<Instruction>(&context, Op::OpVariable, pointer, replacement,
                std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_STORAGE_CLASS, {U(spv::StorageClass::Input)}}}));
        Decorate(context, replacement, spv::Decoration::Location, {io.location});
        context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
        for (Instruction &entry : context.module()->entry_points()) {
            entry.AddOperand({SPV_OPERAND_TYPE_ID, {replacement}});
        }
        // Loads of the input, whole or one component (through access chains).
        std::vector<std::pair<Instruction *, std::int32_t>> loads;
        std::vector<Instruction *> chains;
        context.get_def_use_mgr()->ForEachUser(io.id, [&](Instruction *user) {
            if (user->opcode() == Op::OpLoad) loads.push_back({user, -1});
            else if (user->opcode() == Op::OpAccessChain || user->opcode() == Op::OpInBoundsAccessChain) chains.push_back(user);
            else if (user->opcode() != Op::OpEntryPoint && user->opcode() != Op::OpDecorate && user->opcode() != Op::OpName) {
                Fail("unexpected use of a decoded vertex input");
            }
        });
        for (Instruction *chain : chains) {
            std::uint32_t component = 0u;
            if (chain->NumInOperands() != 2u || !ConstantU32(context, chain->GetSingleWordInOperand(1u), &component)) {
                Fail("dynamic access into a decoded vertex input");
            }
            context.get_def_use_mgr()->ForEachUser(chain, [&](Instruction *user) {
                if (user->opcode() != Op::OpLoad) Fail("unexpected use of a decoded vertex input component");
                loads.push_back({user, static_cast<std::int32_t>(component)});
            });
        }
        for (const auto &[load, component] : loads) {
            InstructionBuilder builder(&context, load, Preserved);
            auto *constants = context.get_constant_mgr();
            const std::uint32_t bits = builder.AddLoad(uintType, replacement)->result_id();
            const std::uint32_t signedBits = builder.AddUnaryOp(intType, Op::OpBitcast, bits)->result_id();
            std::vector<std::uint32_t> parts;
            const std::uint32_t shifts[4] = {0u, 10u, 20u, 30u}, widths[4] = {10u, 10u, 10u, 2u};
            for (std::uint32_t c = 0; c < count; ++c) {
                if (component >= 0 && c != static_cast<std::uint32_t>(component)) continue;
                const std::uint32_t left = builder.AddBinaryOp(intType, Op::OpShiftLeftLogical, signedBits,
                        constants->GetUIntConstId(32u - shifts[c] - widths[c]))->result_id();
                const std::uint32_t value = builder.AddBinaryOp(intType, Op::OpShiftRightArithmetic, left,
                        constants->GetUIntConstId(32u - widths[c]))->result_id();
                const std::uint32_t asFloat = builder.AddUnaryOp(f32, Op::OpConvertSToF, value)->result_id();
                const float scale = 1.0f / static_cast<float>((1u << (widths[c] - 1u)) - 1u);
                const std::uint32_t scaled = builder.AddBinaryOp(f32, Op::OpFMul, asFloat,
                        constants->GetFloatConstId(scale))->result_id();
                const std::uint32_t minusOne = constants->GetFloatConstId(-1.0f);
                const std::uint32_t below = builder.AddBinaryOp(TypeId(context, spvtools::opt::analysis::Bool()),
                        Op::OpFOrdLessThan, scaled, minusOne)->result_id();
                parts.push_back(builder.AddSelect(f32, below, minusOne, scaled)->result_id());
            }
            const std::uint32_t result = parts.size() == 1u ? parts[0]
                    : builder.AddCompositeConstruct(floatType, parts)->result_id();
            context.ReplaceAllUsesWith(load->result_id(), result);
            context.KillInst(load);
        }
        for (Instruction *chain : chains) context.KillInst(chain);
        context.KillNamesAndDecorates(io.id);
        context.KillInst(Def(context, io.id));
        context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    }
}

// 8-bit storage (the texture kernels): bytes of uint8_t arrays become
// words of the uint array at the same binding (WGSL has no 8-bit types).
void LowerBytes(Stage &stage) {
    IRContext &context = *stage.context;
    bool any = false;
    for (Instruction &capability : context.capabilities()) {
        if (capability.GetSingleWordInOperand(0u) == U(spv::Capability::StorageBuffer8BitAccess)) any = true;
    }
    if (!any) return;
    const spvtools::opt::analysis::Integer u32(32, false);
    const std::uint32_t uintType = TypeId(context, u32);
    // Byte and word arrays by binding.
    struct Pair {
        std::uint32_t bytes = 0u, words = 0u;
        std::uint32_t wordsStruct = 0u;
    };
    std::map<std::pair<std::uint32_t, std::uint32_t>, Pair> pairs;
    for (Instruction *var : Variables(context)) {
        if (StorageOf(*var) != U(spv::StorageClass::StorageBuffer)) continue;
        std::uint32_t set = 0u, binding = 0u;
        if (!Decoration(context, var->result_id(), spv::Decoration::DescriptorSet, &set) ||
            !Decoration(context, var->result_id(), spv::Decoration::Binding, &binding)) {
            continue;
        }
        const std::uint32_t structType = Pointee(context, var->type_id());
        const Instruction *structDef = Def(context, structType);
        const Instruction *array = Def(context, structDef->GetSingleWordInOperand(0u));
        const Instruction *element = Def(context, array->GetSingleWordInOperand(0u));
        const std::uint32_t width = element->opcode() == Op::OpTypeInt ? element->GetSingleWordInOperand(0u) : 0u;
        Pair &pair = pairs[{set, binding}];
        if (width == 8u) pair.bytes = var->result_id();
        else if (width == 32u) {
            pair.words = var->result_id();
            pair.wordsStruct = structType;
        }
    }
    for (auto &[point, pair] : pairs) {
        if (pair.bytes == 0u) continue;
        if (pair.words == 0u) {
            // A word array of its own at the binding.
            const std::uint32_t runtime = context.TakeNextId();
            context.AddType(std::make_unique<Instruction>(&context, Op::OpTypeRuntimeArray, 0u, runtime,
                    std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_ID, {uintType}}}));
            Decorate(context, runtime, spv::Decoration::ArrayStride, {4u});
            pair.wordsStruct = context.TakeNextId();
            context.AddType(std::make_unique<Instruction>(&context, Op::OpTypeStruct, 0u, pair.wordsStruct,
                    std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_ID, {runtime}}}));
            Decorate(context, pair.wordsStruct, spv::Decoration::Block);
            DecorateMember(context, pair.wordsStruct, 0u, spv::Decoration::Offset, {0u});
            context.InvalidateAnalyses(IRContext::kAnalysisTypes | IRContext::kAnalysisDecorations);
            const std::uint32_t pointer =
                    context.get_type_mgr()->FindPointerToType(pair.wordsStruct, spv::StorageClass::StorageBuffer);
            pair.words = context.TakeNextId();
            context.AddGlobalValue(std::make_unique<Instruction>(&context, Op::OpVariable, pointer, pair.words,
                    std::vector<spvtools::opt::Operand>{{SPV_OPERAND_TYPE_STORAGE_CLASS,
                                                          {U(spv::StorageClass::StorageBuffer)}}}));
            Decorate(context, pair.words, spv::Decoration::DescriptorSet, {point.first});
            Decorate(context, pair.words, spv::Decoration::Binding, {point.second});
            context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
        }
        // Writes go through atomics (bytes of one word from several invocations).
        const std::uint32_t wordPointer = context.get_type_mgr()->FindPointerToType(uintType, spv::StorageClass::StorageBuffer);
        std::vector<Instruction *> chains;
        context.get_def_use_mgr()->ForEachUser(pair.bytes, [&](Instruction *user) {
            if (user->opcode() == Op::OpAccessChain || user->opcode() == Op::OpInBoundsAccessChain) chains.push_back(user);
        });
        auto *constants = context.get_constant_mgr();
        const std::uint32_t device = constants->GetUIntConstId(U(spv::Scope::Device));
        const std::uint32_t relaxed = constants->GetUIntConstId(0u);
        // Loads first (a stored byte may be a loaded one), then stores.
        std::unordered_map<std::uint32_t, std::uint32_t> loadedBytes;  // uchar load -> uint value
        for (int phase = 0; phase < 2; ++phase) {
            for (Instruction *chain : chains) {
                if (chain->NumInOperands() != 3u) Fail("unexpected byte access");
                const std::uint32_t index = chain->GetSingleWordInOperand(2u);
                std::vector<Instruction *> users;
                context.get_def_use_mgr()->ForEachUser(chain, [&](Instruction *user) { users.push_back(user); });
                for (Instruction *user : users) {
                    const bool load = user->opcode() == Op::OpLoad;
                    if (!load && user->opcode() != Op::OpStore) Fail("unexpected use of a byte pointer");
                    if ((phase == 0) != load) continue;
                    InstructionBuilder builder(&context, user, Preserved);
                    const std::uint32_t indexType = Def(context, index)->type_id();
                    std::uint32_t byteIndex = index;
                    if (indexType != uintType) byteIndex = builder.AddUnaryOp(uintType, Op::OpBitcast, index)->result_id();
                    const std::uint32_t wordIndex = builder.AddBinaryOp(uintType, Op::OpShiftRightLogical, byteIndex,
                            constants->GetUIntConstId(2u))->result_id();
                    const std::uint32_t lane = builder.AddBinaryOp(uintType, Op::OpBitwiseAnd, byteIndex,
                            constants->GetUIntConstId(3u))->result_id();
                    const std::uint32_t shift = builder.AddBinaryOp(uintType, Op::OpShiftLeftLogical, lane,
                            constants->GetUIntConstId(3u))->result_id();
                    const std::uint32_t word = builder.AddAccessChain(wordPointer, pair.words,
                            {constants->GetSIntConstId(0), wordIndex})->result_id();
                    if (load) {
                        const std::uint32_t value = builder.AddLoad(uintType, word)->result_id();
                        const std::uint32_t shifted = builder.AddBinaryOp(uintType, Op::OpShiftRightLogical, value, shift)
                                                              ->result_id();
                        const std::uint32_t byte = builder.AddBinaryOp(uintType, Op::OpBitwiseAnd, shifted,
                                constants->GetUIntConstId(255u))->result_id();
                        loadedBytes[user->result_id()] = byte;
                        // Widening uses take the word's byte.
                        std::vector<Instruction *> converts;
                        context.get_def_use_mgr()->ForEachUser(user, [&](Instruction *use) { converts.push_back(use); });
                        for (Instruction *convert : converts) {
                            if (convert->opcode() == Op::OpStore) continue;  // a byte copy: the store's phase
                            if (convert->opcode() != Op::OpUConvert && convert->opcode() != Op::OpSConvert &&
                                convert->opcode() != Op::OpBitcast) {
                                Fail("a byte used other than widened");
                            }
                            std::uint32_t result = byte;
                            if (convert->type_id() != uintType) {
                                InstructionBuilder at(&context, convert, Preserved);
                                result = at.AddUnaryOp(convert->type_id(), Op::OpBitcast, byte)->result_id();
                            }
                            context.ReplaceAllUsesWith(convert->result_id(), result);
                            context.KillInst(convert);
                        }
                        continue;  // the load itself goes once its stores are rewritten
                    }
                    // The stored byte: a narrowing, a constant, or a loaded byte.
                    const std::uint32_t stored = user->GetSingleWordInOperand(1u);
                    Instruction *narrow = Def(context, stored);
                    std::uint32_t wide = 0u;
                    if (narrow->opcode() == Op::OpUConvert || narrow->opcode() == Op::OpSConvert) {
                        wide = narrow->GetSingleWordInOperand(0u);
                        if (Def(context, wide)->type_id() != uintType) {
                            wide = builder.AddUnaryOp(uintType, Op::OpBitcast, wide)->result_id();
                        }
                    } else if (narrow->opcode() == Op::OpConstant) {
                        wide = constants->GetUIntConstId(narrow->GetSingleWordInOperand(0u) & 255u);
                    } else if (loadedBytes.count(stored)) {
                        wide = loadedBytes[stored];
                    } else {
                        Fail("a byte stored from other than a narrowing");
                    }
                    const std::uint32_t byte = builder.AddBinaryOp(uintType, Op::OpBitwiseAnd, wide,
                            constants->GetUIntConstId(255u))->result_id();
                    const std::uint32_t placed = builder.AddBinaryOp(uintType, Op::OpShiftLeftLogical, byte, shift)->result_id();
                    const std::uint32_t mask = builder.AddBinaryOp(uintType, Op::OpShiftLeftLogical,
                            constants->GetUIntConstId(255u), shift)->result_id();
                    const std::uint32_t keep = builder.AddUnaryOp(uintType, Op::OpNot, mask)->result_id();
                    builder.AddNaryOp(uintType, Op::OpAtomicAnd, {word, device, relaxed, keep});
                    builder.AddNaryOp(uintType, Op::OpAtomicOr, {word, device, relaxed, placed});
                    context.KillInst(user);
                    if (narrow->opcode() == Op::OpUConvert || narrow->opcode() == Op::OpSConvert) {
                        bool used = false;
                        context.get_def_use_mgr()->ForEachUser(narrow, [&](Instruction *) { used = true; });
                        if (!used) context.KillInst(narrow);
                    }
                }
            }
        }
        // The byte loads, now unused, and the chains.
        for (Instruction *chain : chains) {
            std::vector<Instruction *> users;
            context.get_def_use_mgr()->ForEachUser(chain, [&](Instruction *user) { users.push_back(user); });
            for (Instruction *user : users) context.KillInst(user);
            context.KillInst(chain);
        }
        context.KillNamesAndDecorates(pair.bytes);
        context.KillInst(Def(context, pair.bytes));
        context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    }
    context.RemoveCapability(spv::Capability::StorageBuffer8BitAccess);
    context.RemoveCapability(spv::Capability::StorageBuffer16BitAccess);
    context.RemoveCapability(spv::Capability::Int8);
    context.RemoveCapability(spv::Capability::Int16);
    context.RemoveExtension(spvtools::Extension::kSPV_KHR_8bit_storage);
    context.RemoveExtension(spvtools::Extension::kSPV_KHR_16bit_storage);
    // Leftover 8-bit types (now unused) and their constants.
    std::vector<Instruction *> dead;
    for (Instruction &inst : context.module()->types_values()) {
        if (inst.opcode() == Op::OpTypeInt && (inst.GetSingleWordInOperand(0u) == 8u || inst.GetSingleWordInOperand(0u) == 16u)) {
            dead.push_back(&inst);
        }
    }
    // (with the types built on them: arrays, structs, pointers, constants)
    std::function<void(Instruction *)> kill = [&](Instruction *type) {
        std::vector<Instruction *> users;
        context.get_def_use_mgr()->ForEachUser(type, [&](Instruction *user) { users.push_back(user); });
        for (Instruction *user : users) {
            switch (user->opcode()) {
            case Op::OpTypeRuntimeArray: case Op::OpTypeArray: case Op::OpTypeStruct: case Op::OpTypePointer:
            case Op::OpTypeVector: case Op::OpConstant: case Op::OpConstantComposite:
                kill(user);
                break;
            default:
                break;
            }
        }
        context.KillNamesAndDecorates(type);
        context.KillInst(type);
    };
    for (Instruction *type : dead) kill(type);
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

// Outputs no later stage reads become private (dead code then).
bool DemoteUnreadOutputs(Stage &stage, const Plan &plan) {
    IRContext &context = *stage.context;
    bool changed = false;
    for (const IoVar &io : InterfaceVars(context, spv::StorageClass::Output)) {
        if (plan.locations.count({io.location, io.component})) continue;
        Instruction *var = Def(context, io.id);
        context.KillNamesAndDecorates(io.id);
        Restorage(context, var, spv::StorageClass::Private);
        changed = true;
    }
    return changed;
}

// --- SPIR-V 1.3 for Tint

void ExpandCopyLogical(IRContext &context, Instruction *copy) {
    InstructionBuilder builder(&context, copy, Preserved);
    std::function<std::uint32_t(std::uint32_t, std::uint32_t, std::uint32_t)> convert =
            [&](std::uint32_t value, std::uint32_t from, std::uint32_t to) -> std::uint32_t {
        if (from == to) return value;
        const Instruction *toDef = Def(context, to), *fromDef = Def(context, from);
        std::vector<std::uint32_t> parts;
        if (toDef->opcode() == Op::OpTypeArray) {
            std::uint32_t length = 0u;
            ConstantU32(context, toDef->GetSingleWordInOperand(1u), &length);
            for (std::uint32_t i = 0; i < length; ++i) {
                const std::uint32_t element = builder.AddCompositeExtract(fromDef->GetSingleWordInOperand(0u), value, {i})
                                                      ->result_id();
                parts.push_back(convert(element, fromDef->GetSingleWordInOperand(0u), toDef->GetSingleWordInOperand(0u)));
            }
        } else if (toDef->opcode() == Op::OpTypeStruct) {
            for (std::uint32_t i = 0; i < toDef->NumInOperands(); ++i) {
                const std::uint32_t element = builder.AddCompositeExtract(fromDef->GetSingleWordInOperand(i), value, {i})
                                                      ->result_id();
                parts.push_back(convert(element, fromDef->GetSingleWordInOperand(i), toDef->GetSingleWordInOperand(i)));
            }
        } else {
            Fail("OpCopyLogical between unrelated types");
        }
        return builder.AddCompositeConstruct(to, parts)->result_id();
    };
    const std::uint32_t source = copy->GetSingleWordInOperand(0u);
    const std::uint32_t result = convert(source, Def(context, source)->type_id(), copy->type_id());
    context.ReplaceAllUsesWith(copy->result_id(), result);
    context.KillInst(copy);
}

// isnan/isinf from the bits (WGSL has no NaN values to test for).
void LowerNanTests(Stage &stage) {
    IRContext &context = *stage.context;
    std::vector<Instruction *> tests;
    context.module()->ForEachInst([&](Instruction *inst) {
        if (inst->opcode() == Op::OpIsNan || inst->opcode() == Op::OpIsInf) tests.push_back(inst);
    });
    for (Instruction *test : tests) {
        InstructionBuilder builder(&context, test, Preserved);
        const std::uint32_t value = test->GetSingleWordInOperand(0u);
        const Instruction *type = Def(context, Def(context, value)->type_id());
        const std::uint32_t count = type->opcode() == Op::OpTypeVector ? type->GetSingleWordInOperand(1u) : 1u;
        const spvtools::opt::analysis::Integer u32(32, false);
        const std::uint32_t uintType = count == 1u ? TypeId(context, u32) : Vector(context, u32, count);
        auto *constants = context.get_constant_mgr();
        auto splat = [&](std::uint32_t bits) {
            const std::uint32_t scalar = constants->GetUIntConstId(bits);
            if (count == 1u) return scalar;
            const std::vector<std::uint32_t> parts(count, scalar);
            return builder.AddCompositeConstruct(uintType, parts)->result_id();
        };
        const std::uint32_t bits = builder.AddUnaryOp(uintType, Op::OpBitcast, value)->result_id();
        const std::uint32_t magnitude = builder.AddBinaryOp(uintType, Op::OpBitwiseAnd, bits, splat(0x7fffffffu))
                                                ->result_id();
        const Op compare = test->opcode() == Op::OpIsNan ? Op::OpUGreaterThan : Op::OpIEqual;
        const std::uint32_t result = builder.AddBinaryOp(test->type_id(), compare, magnitude, splat(0x7f800000u))
                                             ->result_id();
        context.ReplaceAllUsesWith(test->result_id(), result);
        context.KillInst(test);
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

// umulExtended: the 64-bit product from 16-bit halves (Tint has none).
void LowerMulExtended(Stage &stage) {
    IRContext &context = *stage.context;
    // Carries and borrows too.
    std::vector<Instruction *> carries;
    context.module()->ForEachInst([&](Instruction *inst) {
        if (inst->opcode() == Op::OpISubBorrow || inst->opcode() == Op::OpIAddCarry) carries.push_back(inst);
    });
    for (Instruction *inst : carries) {
        InstructionBuilder b(&context, inst, Preserved);
        auto *k = context.get_constant_mgr();
        const std::uint32_t a = inst->GetSingleWordInOperand(0u), c = inst->GetSingleWordInOperand(1u);
        const std::uint32_t u = Def(context, a)->type_id();
        const std::uint32_t boolType = TypeId(context, spvtools::opt::analysis::Bool());
        const bool subtract = inst->opcode() == Op::OpISubBorrow;
        const std::uint32_t value = b.AddBinaryOp(u, subtract ? Op::OpISub : Op::OpIAdd, a, c)->result_id();
        const std::uint32_t overflow = subtract ? b.AddBinaryOp(boolType, Op::OpULessThan, a, c)->result_id()
                                                : b.AddBinaryOp(boolType, Op::OpULessThan, value, a)->result_id();
        const std::uint32_t flag = b.AddSelect(u, overflow, k->GetUIntConstId(1u), k->GetUIntConstId(0u))->result_id();
        const std::uint32_t result = b.AddCompositeConstruct(inst->type_id(), {value, flag})->result_id();
        context.ReplaceAllUsesWith(inst->result_id(), result);
        context.KillInst(inst);
    }
    std::vector<Instruction *> products;
    context.module()->ForEachInst([&](Instruction *inst) {
        if (inst->opcode() == Op::OpUMulExtended || inst->opcode() == Op::OpSMulExtended) products.push_back(inst);
    });
    for (Instruction *product : products) {
        InstructionBuilder b(&context, product, Preserved);
        auto *k = context.get_constant_mgr();
        const std::uint32_t a = product->GetSingleWordInOperand(0u), c = product->GetSingleWordInOperand(1u);
        const std::uint32_t u = Def(context, a)->type_id();
        if (Def(context, u)->opcode() != Op::OpTypeInt) Fail("vector umulExtended");
        const std::uint32_t mask = k->GetUIntConstId(0xffffu), sixteen = k->GetUIntConstId(16u);
        auto op = [&](Op code, std::uint32_t x, std::uint32_t y) { return b.AddBinaryOp(u, code, x, y)->result_id(); };
        const std::uint32_t al = op(Op::OpBitwiseAnd, a, mask), ah = op(Op::OpShiftRightLogical, a, sixteen);
        const std::uint32_t cl = op(Op::OpBitwiseAnd, c, mask), ch = op(Op::OpShiftRightLogical, c, sixteen);
        const std::uint32_t low = op(Op::OpIMul, al, cl), m1 = op(Op::OpIMul, ah, cl), m2 = op(Op::OpIMul, al, ch);
        const std::uint32_t high = op(Op::OpIMul, ah, ch);
        const std::uint32_t mid = op(Op::OpIAdd, op(Op::OpIAdd, op(Op::OpShiftRightLogical, low, sixteen),
                                                  op(Op::OpBitwiseAnd, m1, mask)),
                                     op(Op::OpBitwiseAnd, m2, mask));
        const std::uint32_t hi = op(Op::OpIAdd, op(Op::OpIAdd, high, op(Op::OpShiftRightLogical, m1, sixteen)),
                                    op(Op::OpIAdd, op(Op::OpShiftRightLogical, m2, sixteen),
                                       op(Op::OpShiftRightLogical, mid, sixteen)));
        const std::uint32_t lo = op(Op::OpIMul, a, c);
        std::uint32_t highWord = hi;
        if (product->opcode() == Op::OpSMulExtended) {
            // Signed: the unsigned high word less b where a < 0 and a where b < 0.
            const std::uint32_t boolType = TypeId(context, spvtools::opt::analysis::Bool());
            const std::uint32_t signedType = Def(context, product->type_id())->GetSingleWordInOperand(0u);
            auto negative = [&](std::uint32_t x) {
                const std::uint32_t asSigned = signedType == u ? x : b.AddUnaryOp(signedType, Op::OpBitcast, x)->result_id();
                return b.AddBinaryOp(boolType, Op::OpSLessThan, asSigned,
                                     context.get_constant_mgr()->GetSIntConstId(0))->result_id();
            };
            const bool isSigned = Def(context, u)->GetSingleWordInOperand(1u) != 0u;
            const std::uint32_t zero = isSigned ? k->GetSIntConstId(0) : k->GetUIntConstId(0u);
            const std::uint32_t lessB = b.AddSelect(u, negative(a), c, zero)->result_id();
            const std::uint32_t lessA = b.AddSelect(u, negative(c), a, zero)->result_id();
            highWord = op(Op::OpISub, op(Op::OpISub, hi, lessB), lessA);
        }
        const std::uint32_t result = b.AddCompositeConstruct(product->type_id(), {lo, highWord})->result_id();
        context.ReplaceAllUsesWith(product->result_id(), result);
        context.KillInst(product);
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
}

void To13(Stage &stage) {
    IRContext &context = *stage.context;
    std::vector<Instruction *> copies, selects;
    context.module()->ForEachInst([&](Instruction *inst) {
        if (inst->opcode() == Op::OpCopyLogical) copies.push_back(inst);
        if (inst->opcode() == Op::OpSelect) selects.push_back(inst);
    });
    for (Instruction *copy : copies) ExpandCopyLogical(context, copy);
    for (Instruction *select : selects) {
        const Instruction *condition = Def(context, select->GetSingleWordInOperand(0u));
        const Instruction *resultType = Def(context, select->type_id());
        if (resultType->opcode() != Op::OpTypeVector) {
            if (resultType->opcode() != Op::OpTypeInt && resultType->opcode() != Op::OpTypeFloat &&
                resultType->opcode() != Op::OpTypeBool) {
                Fail("OpSelect of composites");
            }
            continue;
        }
        if (Def(context, condition->type_id())->opcode() == Op::OpTypeVector) continue;
        const std::uint32_t count = resultType->GetSingleWordInOperand(1u);
        const std::uint32_t boolVector = Vector(context, spvtools::opt::analysis::Bool(), count);
        InstructionBuilder builder(&context, select, Preserved);
        const std::vector<std::uint32_t> parts(count, condition->result_id());
        select->SetInOperand(0u, {builder.AddCompositeConstruct(boolVector, parts)->result_id()});
    }
    context.InvalidateAnalysesExceptFor(IRContext::kAnalysisNone);
    // WGSL has no write-only buffers: NonReadable goes (the buffer is read-write).
    {
        std::vector<Instruction *> nonReadable;
        for (Instruction &inst : context.annotations()) {
            const bool member = inst.opcode() == Op::OpMemberDecorate;
            if ((inst.opcode() == Op::OpDecorate || member) &&
                inst.GetSingleWordInOperand(member ? 2u : 1u) == U(spv::Decoration::NonReadable)) {
                const Instruction *target = Def(context, inst.GetSingleWordInOperand(0u));
                // Storage images keep it (write-only storage textures exist).
                if (target != nullptr && target->opcode() == Op::OpVariable && StorageOf(*target) == U(spv::StorageClass::UniformConstant)) {
                    continue;
                }
                nonReadable.push_back(&inst);
            }
        }
        for (Instruction *inst : nonReadable) context.KillInst(inst);
    }
    // Conservative depth modes are hints WGSL cannot state.
    {
        std::vector<Instruction *> modes;
        for (Instruction &mode : context.module()->execution_modes()) {
            const std::uint32_t value = mode.GetSingleWordInOperand(1u);
            if (value == U(spv::ExecutionMode::DepthGreater) || value == U(spv::ExecutionMode::DepthLess) ||
                value == U(spv::ExecutionMode::DepthUnchanged)) {
                modes.push_back(&mode);
            }
        }
        for (Instruction *mode : modes) context.KillInst(mode);
    }
    // NonWritable on function and private variables (constant arrays) is 1.4.
    for (Instruction *var : Variables(context)) {
        if (StorageOf(*var) == U(spv::StorageClass::Private)) {
            context.get_decoration_mgr()->RemoveDecorationsFrom(var->result_id(), [](const Instruction &inst) {
                return inst.GetSingleWordInOperand(1u) == U(spv::Decoration::NonWritable);
            });
        }
    }
    std::vector<std::uint32_t> functionVars;
    context.module()->ForEachInst([&](Instruction *inst) {
        if (inst->opcode() == Op::OpVariable && StorageOf(*inst) == U(spv::StorageClass::Function)) {
            functionVars.push_back(inst->result_id());
        }
    });
    for (std::uint32_t id : functionVars) {
        context.get_decoration_mgr()->RemoveDecorationsFrom(id, [](const Instruction &inst) {
            return inst.GetSingleWordInOperand(1u) == U(spv::Decoration::NonWritable);
        });
    }
    // Interfaces: inputs and outputs only.
    for (Instruction &entry : context.module()->entry_points()) {
        std::vector<spvtools::opt::Operand> operands;
        for (std::uint32_t i = 0; i < entry.NumInOperands(); ++i) {
            if (i < 3u) {
                operands.push_back(entry.GetInOperand(i));
                continue;
            }
            const Instruction *var = Def(context, entry.GetSingleWordInOperand(i));
            if (var != nullptr && var->opcode() == Op::OpVariable &&
                (StorageOf(*var) == U(spv::StorageClass::Input) || StorageOf(*var) == U(spv::StorageClass::Output))) {
                operands.push_back(entry.GetInOperand(i));
            }
        }
        entry.SetInOperands(std::move(operands));
    }
    for (auto capability : {spv::Capability::RuntimeDescriptorArray, spv::Capability::ShaderNonUniform,
                            spv::Capability::SampledImageArrayNonUniformIndexing,
                            spv::Capability::SampledImageArrayDynamicIndexing}) {
        context.RemoveCapability(capability);
    }
    context.RemoveExtension(spvtools::Extension::kSPV_EXT_descriptor_indexing);
    std::vector<Instruction *> nonUniform;
    for (Instruction &inst : context.annotations()) {
        if (inst.opcode() == Op::OpDecorate && inst.GetSingleWordInOperand(1u) == U(spv::Decoration::NonUniform)) {
            nonUniform.push_back(&inst);
        }
    }
    for (Instruction *inst : nonUniform) context.KillInst(inst);
    context.module()->set_version(0x00010300u);
}

}  // namespace

PipelineShaders TranslatePipeline(const std::vector<StageInput> &inputs, const PipelineOptions &options) {
    const auto start = std::chrono::steady_clock::now();
    PipelineShaders out;
    try {
        std::vector<Stage> stages;
        for (const StageInput &input : inputs) {
            Stage stage;
            stage.kind = input.stage;
            stage.context = Build(Optimize(std::vector<std::uint32_t>(input.words, input.words + input.wordCount),
                                           &options.specialization));
            stages.push_back(std::move(stage));
        }
        Plan plan;
        // Inter-stage locations: what the fragment stage reads, in order.
        for (Stage &stage : stages) {
            if (stage.kind != ShaderStage::Fragment) continue;
            std::vector<std::pair<std::uint32_t, std::uint32_t>> keys;
            for (const IoVar &io : InterfaceVars(*stage.context, spv::StorageClass::Input)) {
                keys.push_back({io.location, io.component});
            }
            std::sort(keys.begin(), keys.end());
            for (const auto &key : keys) plan.locations.emplace(key, static_cast<std::uint32_t>(plan.locations.size()));
        }
        for (Stage &stage : stages) {
            if (stage.kind == ShaderStage::Vertex && DemoteUnreadOutputs(stage, plan)) {
                stage.context = Build(Optimize(Words(*stage.context), nullptr));
            }
        }
        for (Stage &stage : stages) Analyze(stage, options);
        // Over WebGPU's per-stage texture limit: fold reads of index arrays
        // (equal image types, evenly spaced indices) into array textures.
        std::map<std::string, std::vector<std::uint32_t>> folds;  // fold key -> layer offsets
        for (Stage &stage : stages) {
            for (;;) {
                std::set<std::string> textures;
                for (const BindlessUse &use : stage.bindless) textures.insert(use.foldKey.empty() ? use.key : use.foldKey);
                if (textures.size() <= options.maxTexturesPerStage) break;
                if (std::getenv("FVW_FOLD_LOG") != nullptr) {
                    std::fprintf(stderr, "vkweb: folding: %zu textures, limit %u\n", textures.size(), options.maxTexturesPerStage);
                }
                // Groups: same block, table and image type.
                std::map<std::string, std::set<std::uint32_t>> groups;
                for (const BindlessUse &use : stage.bindless) {
                    if (!use.foldKey.empty() || use.facts.dim != WebBinding::Dim::D2 || use.facts.multisampled) continue;
                    const std::string group = (use.source.indexInPush ? std::string("p") : "u" + std::to_string(use.source.indexSet) +
                            "." + std::to_string(use.source.indexBinding)) + ":" + std::to_string(use.source.set) + "." +
                            std::to_string(use.source.binding) + ":" + ImageKey(use.facts);
                    groups[group].insert(use.source.indexOffset);
                }
                std::string best;
                std::vector<std::uint32_t> bestRun;
                for (const auto &[group, offsets] : groups) {
                    // The longest run of evenly spaced offsets.
                    std::vector<std::uint32_t> list(offsets.begin(), offsets.end());
                    for (std::size_t first = 0; first + 1u < list.size(); ++first) {
                        const std::uint32_t stride = list[first + 1u] - list[first];
                        std::vector<std::uint32_t> run{list[first]};
                        for (std::size_t k = first + 1u; k < list.size() && list[k] - run.back() == stride; ++k) {
                            run.push_back(list[k]);
                        }
                        if (run.size() > bestRun.size()) {
                            bestRun = run;
                            best = group;
                        }
                    }
                }
                if (bestRun.size() < 2u) break;
                const std::string foldKey = "fold:" + best + "@" + std::to_string(bestRun.front());
                for (BindlessUse &use : stage.bindless) {
                    if (!use.foldKey.empty()) continue;
                    const std::string group = (use.source.indexInPush ? std::string("p") : "u" + std::to_string(use.source.indexSet) +
                            "." + std::to_string(use.source.indexBinding)) + ":" + std::to_string(use.source.set) + "." +
                            std::to_string(use.source.binding) + ":" + ImageKey(use.facts);
                    if (group != best) continue;
                    const auto at = std::find(bestRun.begin(), bestRun.end(), use.source.indexOffset);
                    if (at == bestRun.end()) continue;
                    use.foldKey = foldKey;
                    use.layer = static_cast<std::uint32_t>(at - bestRun.begin());
                }
                folds[foldKey] = bestRun;
            }
        }
        std::uint32_t next = BindlessFirstBinding;
        for (const Stage &stage : stages) {
            plan.stage = StageBit(stage.kind);
            for (const BindlessUse &use : stage.bindless) {
                const std::string &key = use.foldKey.empty() ? use.key : use.foldKey;
                if (plan.bindlessBinding.count(key)) {
                    // Already made by another stage: this one reads it too.
                    const std::uint32_t binding = plan.bindlessBinding[key];
                    plan.bindings[plan.byPoint.at({use.source.set, binding})].stages |= plan.stage;
                    if (use.facts.combined) plan.bindings[plan.byPoint.at({use.source.set, binding + 1u})].stages |= plan.stage;
                    continue;
                }
                plan.bindlessBinding[key] = next;
                if (use.foldKey.empty()) {
                    AddTexture(plan, use.source.set, next, use.facts, use.source, false);
                } else {
                    ImageFacts facts = use.facts;
                    facts.dim = WebBinding::Dim::D2Array;
                    BindingSource source = use.source;
                    source.layerOffsets = folds.at(use.foldKey);
                    AddTexture(plan, use.source.set, next, facts, source, false);
                }
                next += 2u;
            }
        }
        for (Stage &stage : stages) {
            plan.stage = StageBit(stage.kind);
            LowerBytes(stage);
            LowerVertexInputs(stage, options, &out.vertexInputs);
            LowerBindless(stage, plan);
            SortBlocks(stage);
            LowerDescriptors(stage, plan);
            LowerPush(stage, plan);
            LowerDrawParameters(stage, plan);
            LowerPosition(stage, plan, options);
            Relocate(stage, plan, stage.kind == ShaderStage::Vertex ? spv::StorageClass::Output
                                                                    : spv::StorageClass::Input);
            LowerNanTests(stage);
            LowerMulExtended(stage);
            To13(stage);
        }
        tint::spirv::reader::Options readerOptions;
        for (const auto &mapping : plan.samplerMappings) {
            readerOptions.sampler_mappings[tint::BindingPoint{mapping.first.first, mapping.first.second}] =
                    tint::BindingPoint{mapping.second.first, mapping.second.second};
        }
        for (std::size_t i = 0; i < stages.size(); ++i) {
            const std::vector<std::uint32_t> words = Words(*stages[i].context);
            auto ir = tint::spirv::reader::ReadIR(words, readerOptions);
            if (ir != tint::Success) {
                Fail("Tint could not read stage " + std::to_string(i) + ": " + ir.Failure().reason);
            }
            tint::wgsl::writer::Options writerOptions;
            // GL shaders sample in non-uniform control flow (as the GL and Vulkan allow).
            writerOptions.allow_non_uniform_derivatives = true;
            writerOptions.allowed_features = tint::wgsl::AllowedFeatures::Everything();
            auto wgsl = tint::wgsl::writer::WgslFromIR(ir.Get(), writerOptions);
            if (wgsl != tint::Success) {
                Fail("Tint could not write stage " + std::to_string(i) + ": " + wgsl.Failure().reason);
            }
            out.wgsl.push_back(wgsl->wgsl);
        }
        if (std::getenv("FVW_FOLD_LOG") != nullptr) {
            for (std::uint8_t bit : {std::uint8_t(1u), std::uint8_t(2u)}) {
                std::uint32_t count = 0u;
                for (const WebBinding &binding : plan.bindings) {
                    if (binding.type == WebBinding::Type::Texture && (binding.stages & bit)) ++count;
                }
                if (count > options.maxTexturesPerStage) {
                    std::string spec;
                    for (const auto &entry : options.specialization) {
                        spec += " --spec " + std::to_string(entry.first) + "=" + std::to_string(entry.second);
                    }
                    std::fprintf(stderr, "vkweb: over the limit after folding (stage bit %u):%s\n", bit, spec.c_str());
                }
            }
        }
        out.bindings = plan.bindings;
        out.usesNdc = plan.usesNdc;
        out.usesDrawParameters = plan.usesDrawParameters;
        out.ok = true;
    } catch (const std::exception &error) {
        out.error = error.what();
    }
    out.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return out;
}

}  // namespace vkweb
