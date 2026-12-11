#pragma once

#include <array>
#include <memory>
#include <string>

#include "engine/core/engine_types.h"

class CPlugMaterial;

// A CSceneMobilLeaves model (the falling leaves of a CMotionManagerLeaves):
// the archive's 0x0a05e003 values, by their object offsets.
struct SceneLeavesModel {
    std::string managerPath;
    std::string shaderPath;
    std::shared_ptr<CPlugMaterial> material;
    float sizeMean = 0.05f;              // +58
    float sizeSpread = 0.03f;            // +5c
    u32 leafCount = 100u;                // +60
    u32 emitterCapacity = 20u;           // +64
    float fallSpeedMean = 1.0f;          // +68
    float fallSpeedSpread = 0.5f;        // +6c
    float spinRateA = 4.0f;              // +70
    float spinRateB = 4.0f;              // +74
    float swingFrequencyMean = 0.5f;     // +78
    float swingFrequencySpread = 0.5f;   // +7c
    float swingRadiusMean = 1.0f;        // +80
    float swingRadiusSpread = 1.0f;      // +84
    float lifetimeMs = 3500.0f;          // +94
    float radius = 50.0f;                // +98
    float bend = 0.2f;                   // +9c
};

// A CMotionEmitterLeaves of a block mobil: the ellipsoid (in the mobil's
// space) its leaves start in, and the model they belong to.
struct SceneLeafEmitter {
    std::array<float, 3> offset{};
    std::array<float, 3> radii{1.0f, 1.0f, 1.0f};
    std::shared_ptr<const SceneLeavesModel> model;
};

