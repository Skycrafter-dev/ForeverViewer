#include "format/static_solid/static_solid_archive_particle_reader.h"

#include <new>
#include <cstdio>
#include <cstdlib>

#include "format/archive/archive_class_ids.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"

namespace {

template<typename Definition>
int Remember(std::map<ArchiveNodeReference::IndexType, Definition> *target,
             ArchiveNodeReference node,
             Definition definition) {
    if (target == nullptr || !node.IsValid()) return 0;
    try {
        target->insert_or_assign(node.Index(), std::move(definition));
        return 1;
    } catch (const std::bad_alloc &) {
        return 0;
    }
}

int ReadEnvelope(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context) {
    if (context.byteStream == nullptr || context.particleState == nullptr ||
        !context.currentArchiveNode.IsValid()) return 0;
    CFuncEnvelopeArchiveDefinition definition;
    for (float &value : definition.values) {
        if (!context.byteStream->ReadF32(&value)) return 0;
    }
    return context.byteStream->ReadU32(&definition.mode) &&
           context.particleState->RememberEnvelope(
                   context.currentArchiveNode, definition);
}

int ReadGradient(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context) {
    if (context.byteStream == nullptr || context.particleState == nullptr ||
        !context.currentArchiveNode.IsValid()) return 0;
    CFuncColorGradientArchiveDefinition definition;
    for (float &value : definition.values) {
        if (!context.byteStream->ReadF32(&value)) return 0;
    }
    return context.particleState->RememberGradient(
            context.currentArchiveNode, definition);
}

int ReadEmitterModel(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context) {
    if (context.byteStream == nullptr || context.nodeRefs == nullptr ||
        context.particleState == nullptr ||
        !context.currentArchiveNode.IsValid()) return 0;
    u32 reserved = 0u;
    u32 count = 0u;
    if (!context.byteStream->ReadU32(&reserved) ||
        !context.byteStream->ReadU32(&count) || count > 0x10000u) return 0;
    if (std::getenv("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "particle emitter model reserved=%u count=%u offset=%u\n",
                     reserved, count, context.byteStream->Offset());
    }
    std::vector<ArchiveNodeReference> types;
    try {
        types.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            ArchiveNodeReference ref = ArchiveNodeReference::Invalid();
            const int read = context.nodeRefs->ReadNodeRef(&ref);
            if (std::getenv("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "particle emitter type[%u] read=%d ref=%u "
                             "offset=%u\n",
                             i, read, ref.Index(),
                             context.byteStream->Offset());
            }
            if (!read || ref.IsDeferred()) {
                return 0;
            }
            types.push_back(ref);
        }
    } catch (const std::bad_alloc &) {
        return 0;
    }
    return context.particleState->RememberEmitterModel(
            context.currentArchiveNode, std::move(types));
}

int ReadParticleType011(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        CMotionParticleTypeArchiveDefinition *definition) {
    if (context.byteStream == nullptr || context.nodeRefs == nullptr ||
        definition == nullptr) return 0;
    u32 ignored = 0u;
    float ignoredFloat = 0.0f;
    if (!context.nodeRefs->ReadNodeRef(&definition->material)) return 0;
    if (definition->material.IsInvalid() &&
        !context.nodeRefs->ReadNodeRef(&definition->shader)) return 0;
    if (!context.byteStream->ReadF32(&definition->sizeAspectRatio) ||
        !context.byteStream->ReadF32(&definition->textureScale[0]) ||
        !context.byteStream->ReadF32(&definition->textureScale[1])) return 0;
    for (std::size_t i = 0u; i < 4u; ++i) {
        if (!context.byteStream->ReadF32(&definition->angleValues[i])) return 0;
    }
    if (!context.nodeRefs->ReadNodeRef(&definition->colorGradient) ||
        !context.byteStream->ReadU32(&definition->colorMode) ||
        !context.byteStream->ReadBool(&ignored)) return 0;
    definition->premultiplyAlpha = ignored != 0u;
    if (!context.byteStream->ReadU32(&definition->maximumParticleCount)) {
        return 0;
    }
    std::array<float *, 13u> scalarFields{{
            &definition->emissionRate,
            &definition->lifetimeMean, &definition->lifetimeSpread,
            &definition->sizeMean, &definition->sizeSpread,
            &definition->speedMean, &definition->speedSpread,
            &definition->weightMean, &definition->weightSpread,
            &definition->timeScaleMean, &definition->timeScaleSpread,
            &definition->alpha, &definition->alphaSpread}};
    for (float *field : scalarFields) {
        if (!context.byteStream->ReadF32(field)) return 0;
    }
    if (!context.nodeRefs->ReadNodeRef(&definition->sizeEnvelopeX) ||
        !context.nodeRefs->ReadNodeRef(&definition->alphaEnvelope) ||
        !context.byteStream->ReadU32(&definition->simulationKind)) return 0;
    if (!context.byteStream->ReadU32(&ignored) ||
        !context.byteStream->ReadU32(&definition->renderKind) ||
        !context.byteStream->ReadU32(&ignored) ||
        !context.byteStream->ReadU32(&definition->emissionMode) ||
        !context.byteStream->ReadF32(&definition->emissionDistance) ||
        !context.byteStream->ReadF32(&ignoredFloat) ||
        !context.byteStream->ReadU32(&ignored) ||
        !context.byteStream->ReadF32(&definition->trailTextureScale) ||
        !context.byteStream->ReadU32(&definition->standardRenderKind) ||
        !context.byteStream->ReadF32(&ignoredFloat) ||
        !context.byteStream->ReadF32(&definition->frictionMean) ||
        !context.byteStream->ReadF32(&definition->frictionSpread) ||
        !context.nodeRefs->ReadNodeRef(&definition->sizeEnvelopeY) ||
        !context.byteStream->ReadBool(&ignored)) return 0;
    definition->separateSizeEnvelopeY = ignored != 0u;
    if (!context.byteStream->ReadBool(&ignored)) return 0;
    definition->sizeUsesEmitterScale = ignored != 0u;
    if (!context.byteStream->ReadU32(
                &definition->trailRadialSegmentCount) ||
        !context.byteStream->ReadU32(&ignored)) return 0;
    return 1;
}

int ReadParticleType(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 chunkId) {
    if (context.byteStream == nullptr || context.particleState == nullptr ||
        !context.currentArchiveNode.IsValid()) return 0;
    CMotionParticleTypeArchiveDefinition definition;
    const auto found = context.particleState->particleTypes.find(
            context.currentArchiveNode.Index());
    if (found != context.particleState->particleTypes.end()) {
        definition = found->second;
    }
    u32 value = 0u;
    switch (chunkId) {
        case 0x0805a011u:
            if (!ReadParticleType011(context, &definition)) return 0;
            break;
        case 0x0805a013u:
            if (!context.byteStream->ReadU32(&definition.splashPartCount) ||
                !context.byteStream->ReadF32(&definition.splashRadiusMean) ||
                !context.byteStream->ReadF32(&definition.splashRadiusSpread) ||
                !context.byteStream->ReadF32(&definition.splashAngleMean) ||
                !context.byteStream->ReadF32(&definition.splashAngleSpread) ||
                !context.byteStream->ReadF32(
                        &definition.splashMomentumMinimum) ||
                !context.byteStream->ReadF32(
                        &definition.splashMomentumMaximum) ||
                !context.byteStream->ReadF32(&definition.splashSpeedMean) ||
                !context.byteStream->ReadF32(&definition.splashSpeedSpread))
                return 0;
            break;
        case 0x0805a014u:
            if (!context.byteStream->ReadBool(&value)) return 0;
            break;
        case 0x0805a015u:
            if (!context.byteStream->ReadBool(&value)) return 0;
            definition.sizeUsesEmitterIntensity = value != 0u;
            if (!context.byteStream->ReadBool(&value)) return 0;
            definition.colorUsesEmitterIntensity = value != 0u;
            if (!context.byteStream->ReadBool(&value)) return 0;
            definition.alphaUsesEmitterIntensity = value != 0u;
            for (std::size_t i = 0u; i < 3u; ++i) {
                if (!context.byteStream->ReadF32(
                            &definition.positionValues[i])) return 0;
            }
            break;
        case 0x0805a016u:
            if (!context.byteStream->ReadF32(
                        &definition.sizeEmissionZoneScale) ||
                !context.byteStream->ReadU32(&definition.positionKind))
                return 0;
            break;
        case 0x0805a017u:
            if (!context.byteStream->ReadF32(
                        &definition.frictionIntensityMinimum) ||
                !context.byteStream->ReadBool(&value)) return 0;
            definition.frictionUsesEmitterIntensity = value != 0u;
            break;
        case 0x0805a018u:
            if (!context.nodeRefs->ReadNodeRef(
                        &definition.intensityEnvelope))
                return 0;
            break;
        case 0x0805a019u:
            if (context.cmwIdState == nullptr ||
                !context.cmwIdState->ReadSkip(*context.byteStream)) return 0;
            break;
        case 0x0805a01au: {
            ArchiveNodeReference ignoredRef = ArchiveNodeReference::Invalid();
            if (!context.nodeRefs->ReadNodeRef(&ignoredRef)) return 0;
            break;
        }
        case 0x0805a01bu:
            if (!context.byteStream->ReadBool(&value) ||
                !context.byteStream->Skip(sizeof(u32))) return 0;
            definition.linkToEmitter = value != 0u;
            break;
        case 0x0805a01cu:
            if (!context.byteStream->ReadU32(&definition.atlasMode) ||
                !context.byteStream->ReadU32(&definition.atlasColumns) ||
                !context.byteStream->ReadU32(&definition.atlasRows) ||
                !context.byteStream->ReadU32(&definition.atlasFixedFrame)) return 0;
            break;
        case 0x0805a01du:
            if (!context.byteStream->ReadF32(&definition.angleValues[4]) ||
                !context.byteStream->ReadF32(&definition.angleValues[5]))
                return 0;
            break;
        case 0x0805a01eu:
        case 0x0805a021u:
            if (!context.byteStream->Skip(sizeof(float))) return 0;
            break;
        case 0x0805a022u:
            if (!context.byteStream->ReadBool(&value)) return 0;
            definition.sortSprites = value != 0u;
            break;
        case 0x0805a01fu:
            if (!context.byteStream->ReadF32(
                        &definition.lineSpeedScale)) return 0;
            break;
        case 0x0805a020u:
            if (!context.byteStream->Skip(4u * sizeof(u32) +
                                          2u * sizeof(float))) return 0;
            break;
        case 0x0805a023u:
            if (!context.byteStream->ReadBool(&value)) return 0;
            break;
        default:
            return 0;
    }
    return context.particleState->RememberParticleType(
            context.currentArchiveNode, definition);
}

}  // namespace

void CGameCtnReplayStaticSolidArchiveParticleState::Reset() {
    envelopes.clear();
    gradients.clear();
    particleTypes.clear();
    emitterModels.clear();
}

int CGameCtnReplayStaticSolidArchiveParticleState::RememberEnvelope(
        ArchiveNodeReference node,
        const CFuncEnvelopeArchiveDefinition &definition) {
    return Remember(&envelopes, node, definition);
}

int CGameCtnReplayStaticSolidArchiveParticleState::RememberGradient(
        ArchiveNodeReference node,
        const CFuncColorGradientArchiveDefinition &definition) {
    return Remember(&gradients, node, definition);
}

int CGameCtnReplayStaticSolidArchiveParticleState::RememberParticleType(
        ArchiveNodeReference node,
        const CMotionParticleTypeArchiveDefinition &definition) {
    return Remember(&particleTypes, node, definition);
}

int CGameCtnReplayStaticSolidArchiveParticleState::RememberEmitterModel(
        ArchiveNodeReference node,
        std::vector<ArchiveNodeReference> particleTypesIn) {
    return Remember(&emitterModels, node, std::move(particleTypesIn));
}

int CGameCtnReplayStaticSolidArchiveParticleReader::ParseChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId,
        u32 chunkId) {
    const u32 start = context.byteStream != nullptr
            ? context.byteStream->Offset() : 0u;
    int result = 0;
    if (classId == TMNF_CLASS_CFuncEnvelope &&
        chunkId == TMNF_CLASS_CFuncEnvelope) result = ReadEnvelope(context);
    else if (classId == TMNF_CLASS_CFuncColorGradient &&
        chunkId == TMNF_CLASS_CFuncColorGradient) result = ReadGradient(context);
    else if (classId == TMNF_CLASS_CMotionParticleEmitterModel &&
        chunkId == TMNF_CLASS_CMotionParticleEmitterModel)
        result = ReadEmitterModel(context);
    else if (classId == TMNF_CLASS_CMotionParticleType)
        result = ReadParticleType(context, chunkId);
    if (std::getenv("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "particle chunk class=%08x id=%08x start=%u end=%u ok=%d\n",
                     classId, chunkId, start,
                     context.byteStream != nullptr
                             ? context.byteStream->Offset() : 0u,
                     result);
    }
    return result;
}
