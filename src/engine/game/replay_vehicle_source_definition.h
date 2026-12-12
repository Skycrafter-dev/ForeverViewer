#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/game/replay_vehicle_simulation_definition.h"

class CPlugMaterial;

struct VehicleVisualTargetDefinition {
    std::string treeId;
    bool absoluteTransform = false;

    bool IsValid() const {
        return !treeId.empty();
    }
};

struct VehicleVisualWheelDefinition {
    VehicleVisualTargetDefinition wheel;
    VehicleVisualTargetDefinition secondary;
    VehicleVisualTargetDefinition armTarget;
    VehicleVisualTargetDefinition guard;
    std::uint32_t simulationWheelIndex = 0u;
    bool followsSurfaceRotation = true;
};

struct VehicleVisualArmDefinition {
    VehicleVisualTargetDefinition visual;
    VehicleVisualTargetDefinition firstEndpoint;
    VehicleVisualTargetDefinition secondEndpoint;
    bool scalesToEndpoints = false;
    bool followsWheelRotation = false;
    std::uint32_t simulationWheelIndex = 0u;
};

struct VehicleVisualLightDefinition {
    VehicleVisualTargetDefinition visual;
    bool includesBrakeInput = false;
};

struct VehicleVisualVehicleDefinition {
    std::uint32_t quality = 0u;
    std::array<VehicleVisualTargetDefinition, 4u> targets;
    std::vector<VehicleVisualWheelDefinition> wheels;
    std::vector<VehicleVisualArmDefinition> arms;
    std::vector<VehicleVisualLightDefinition> lights;
};

struct VehicleParticleEmitterDefinition {
    // SEmitParams::Reset; vehicle emitters retain this independently of frame.
    std::array<float, 3u> zoneScale{1.0f, 1.0f, 1.0f};
    std::uint32_t kind = 0u;
    std::array<std::string, 3u> particleModelPaths;
    std::int32_t materialGroupIndex = -1;
    bool requiresWheelSliding = false;
    bool requiresAllWheelsSliding = false;
    std::int32_t simulationWheelIndex = -1;
    std::int32_t visualTargetIndex = -1;
    // CSceneVehicleEmitter+0x38 -> CMotionEmitterParticles+0x7c.
    std::uint32_t sourceValue = 1u;
    bool eventMode = false;
    std::array<float, 12u> frame{
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 1.0f,
            0.0f, 0.0f, 0.0f};
    std::array<float, 6u> localFreeValues{};
    bool orientFromHorizontalVelocity = false;
    float baseRate = 1.0f;
    std::array<float, 3u> absoluteVelocityRate{};
    float groundedRate = 0.0f;
    std::array<float, 3u> baseDirection{};
    std::array<float, 3u> velocityDirectionScale{};
    std::array<float, 3u> groundedVelocityDirectionScale{};
};

struct VehicleParticleMaterialGroupDefinition {
    std::vector<std::uint32_t> materialIds;
};

struct VehicleParticleEnvelopeDefinition {
    std::array<float, 8u> values{};
    std::uint32_t mode = 0u;
};

struct VehicleParticleColorGradientDefinition {
    std::array<float, 14u> values{};
};

struct VehicleParticleTypeDefinition {
    std::string materialPath;
    std::string shaderPath;
    std::shared_ptr<CPlugMaterial> material;
    std::uint32_t renderKind = 0u;
    bool multiState = false;
    std::uint32_t simulationKind = 0u;
    std::uint32_t standardRenderKind = 0u;
    std::uint32_t multistateRenderKind = 0u;
    bool linkToEmitter = false;
    bool sortSprites = false;
    std::uint32_t atlasMode = 0u;
    std::uint32_t atlasColumns = 1u;
    std::uint32_t atlasRows = 1u;
    std::uint32_t atlasFixedFrame = 0u;
    std::uint32_t maximumParticleCount = 200u;
    std::uint32_t positionKind = 0u;
    std::uint32_t emissionMode = 0u;
    std::uint32_t colorMode = 0u;
    std::uint32_t splashPartCount = 400u;
    std::array<float, 2u> textureScale{{1.0f, 1.0f}};
    // Birth position followed by the emitter-zone scale.
    std::array<float, 6u> positionValues{{0.0f, 0.0f, 0.0f,
                                          1.0f, 1.0f, 1.0f}};
    std::array<float, 6u> angleValues{};
    float emissionRate = 0.05f;
    float emissionDistance = 2.0f;
    float trailTextureScale = 1.0f;
    float lineSpeedScale = 1.0f;
    std::uint32_t trailRadialSegmentCount = 6u;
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
    VehicleParticleEnvelopeDefinition alphaEnvelope;
    VehicleParticleEnvelopeDefinition sizeEnvelopeX;
    VehicleParticleEnvelopeDefinition sizeEnvelopeY;
    VehicleParticleEnvelopeDefinition intensityEnvelope;
    VehicleParticleColorGradientDefinition colorGradient;
};

struct VehicleParticleModelDefinition {
    std::vector<VehicleParticleTypeDefinition> particleTypes;
};

struct VehicleParticleModelAssetDefinition {
    std::string sourcePath;
    VehicleParticleModelDefinition model;
};

// Typed values decoded from the default vehicle node. Archive routing and
// chunk identifiers stay in the format reader that creates this object.
struct ReplayVehicleSourceDefinition {
    std::optional<VehicleInitialParameters> initialParameters;
    std::array<std::optional<VehicleWheelContactSettings>,
               OfficialVehicleWheelCount> wheelContactSettings;
    std::vector<VehicleVisualVehicleDefinition> visualVehicles;
    std::vector<VehicleParticleMaterialGroupDefinition>
            particleMaterialGroups;
    std::vector<VehicleParticleEmitterDefinition> particleEmitters;
    std::vector<VehicleParticleModelAssetDefinition> particleModels;
    std::optional<VehicleMaterialSetDefinition> materials;
    // The vehicle's CSceneVehicleEnvironment material lists (CSceneVehicle
    // +0x28c, +0x298): the open-air set, then the underground ("Under")
    // set, each in the same part order. The vehicle draws the second while
    // the underground blend is past half (see the GameUnder constants).
    std::array<std::vector<std::string>, 2> environmentMaterialPaths;
    // The underground set's materials, resolved when the visual is installed.
    std::vector<std::shared_ptr<CPlugMaterial>> undergroundMaterials;

    bool HasCompleteWheelContactSettings() const {
        for (const auto &settings : wheelContactSettings) {
            if (!settings.has_value()) {
                return false;
            }
        }
        return true;
    }

    bool HasCompleteMaterialSet() const {
        return materials.has_value() &&
               materials->fakeContactTexture.has_value() &&
               materials->fakeContactTexture->HasExpectedShape();
    }
};
