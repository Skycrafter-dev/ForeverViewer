#ifndef TMNF_STATIC_SOLID_ARCHIVE_PARTICLE_READER_H
#define TMNF_STATIC_SOLID_ARCHIVE_PARTICLE_READER_H

#include <array>
#include <map>
#include <vector>

#include "engine/core/engine_types.h"
#include "format/archive/archive_node_reference.h"

struct CGameCtnReplayStaticSolidArchiveChunkDispatchContext;

struct CFuncEnvelopeArchiveDefinition {
    std::array<float, 8u> values{};
    u32 mode = 0u;
};

struct CFuncColorGradientArchiveDefinition {
    std::array<float, 14u> values{{
            1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}};
};

struct CMotionParticleTypeArchiveDefinition {
    ArchiveNodeReference material = ArchiveNodeReference::Invalid();
    ArchiveNodeReference shader = ArchiveNodeReference::Invalid();
    ArchiveNodeReference alphaEnvelope = ArchiveNodeReference::Invalid();
    ArchiveNodeReference colorGradient = ArchiveNodeReference::Invalid();
    ArchiveNodeReference sizeEnvelopeX = ArchiveNodeReference::Invalid();
    ArchiveNodeReference sizeEnvelopeY = ArchiveNodeReference::Invalid();
    ArchiveNodeReference intensityEnvelope = ArchiveNodeReference::Invalid();
    u32 renderKind = 0u;
    u32 standardRenderKind = 0u;
    u32 simulationKind = 0u;
    u32 atlasMode = 0u;
    u32 atlasColumns = 1u;
    u32 atlasRows = 1u;
    u32 atlasFixedFrame = 0u;
    bool linkToEmitter = false;
    bool sortSprites = false;
    u32 maximumParticleCount = 200u;
    u32 positionKind = 0u;
    u32 emissionMode = 0u;
    u32 colorMode = 0u;
    float emissionRate = 0.05f;
    float emissionDistance = 2.0f;
    float trailTextureScale = 1.0f;
    float lineSpeedScale = 1.0f;
    u32 trailRadialSegmentCount = 6u;
    u32 splashPartCount = 400u;
    std::array<float, 2u> textureScale{{1.0f, 1.0f}};
    std::array<float, 6u> positionValues{{0.0f, 0.0f, 0.0f,
                                          1.0f, 1.0f, 1.0f}};
    std::array<float, 6u> angleValues{};
    float lifetimeMean = 1.0f;
    float lifetimeSpread = 0.0f;
    float sizeMean = 0.5f;
    float sizeSpread = 0.0f;
    float sizeAspectRatio = 1.0f;
    float sizeEmissionZoneScale = 1.0f;
    float speedMean = 1.0f;
    float speedSpread = 0.0f;
    float rotationMean = 0.0f;
    float rotationSpread = 0.0f;
    float weightMean = 0.0f;
    float weightSpread = 0.0f;
    float alpha = 1.0f;
    float alphaSpread = 0.0f;
    float timeScaleMean = 1.0f;
    float timeScaleSpread = 0.5f;
    float frictionMean = 1.0f;
    float frictionSpread = 0.5f;
    float splashRadiusMean = 1.0f;
    float splashRadiusSpread = 0.3f;
    float splashAngleMean = 60.0f;
    float splashAngleSpread = 20.0f;
    float splashMomentumMinimum = 0.3f;
    float splashMomentumMaximum = 0.7f;
    float splashSpeedMean = 15.0f;
    float splashSpeedSpread = 7.0f;
    bool separateSizeEnvelopeY = false;
    bool sizeUsesEmitterScale = true;
    bool sizeUsesEmitterIntensity = false;
    bool premultiplyAlpha = false;
    bool colorUsesEmitterIntensity = false;
    bool alphaUsesEmitterIntensity = false;
    bool frictionUsesEmitterIntensity = false;
    float frictionIntensityMinimum = 0.0f;

    constexpr bool IsMultiState() const { return simulationKind == 1u; }
    constexpr u32 ResolvedRenderKind() const {
        return IsMultiState() ? renderKind : standardRenderKind;
    }
};

class CGameCtnReplayStaticSolidArchiveParticleState {
public:
    void Reset();
    int RememberEnvelope(ArchiveNodeReference node,
                         const CFuncEnvelopeArchiveDefinition &definition);
    int RememberGradient(ArchiveNodeReference node,
                         const CFuncColorGradientArchiveDefinition &definition);
    int RememberParticleType(
            ArchiveNodeReference node,
            const CMotionParticleTypeArchiveDefinition &definition);
    int RememberEmitterModel(ArchiveNodeReference node,
                             std::vector<ArchiveNodeReference> particleTypes);

    std::map<ArchiveNodeReference::IndexType,
             CFuncEnvelopeArchiveDefinition> envelopes;
    std::map<ArchiveNodeReference::IndexType,
             CFuncColorGradientArchiveDefinition> gradients;
    std::map<ArchiveNodeReference::IndexType,
             CMotionParticleTypeArchiveDefinition> particleTypes;
    std::map<ArchiveNodeReference::IndexType,
             std::vector<ArchiveNodeReference>> emitterModels;
};

struct CGameCtnReplayStaticSolidArchiveParticleReader {
    static int ParseChunk(
            const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
            u32 classId,
            u32 chunkId);
};

#endif
