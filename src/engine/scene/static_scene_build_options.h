#pragma once

#include <memory>

struct FixedAdvertisingDefinition;

struct StaticSceneBuildOptions {
    // CPlugSolid::ApplyFidParameters samples this independent display gate.
    bool treeAlwaysHighQuality = false;
    std::shared_ptr<const FixedAdvertisingDefinition> fixedAdvertising;
    bool advertisingOcclusionQueriesSupported = false;
    bool materialMoodIsNight = false;
    // Only the blocks the map's author placed: the decoration (its
    // geometry, clouds, and its base scene's fog, ambient cube, and shadow
    // far point) is not loaded, and automatic terrain is dropped. The
    // mood's sun, sky, and light-map settings still apply.
    bool authoredBlocksOnly = false;
};
