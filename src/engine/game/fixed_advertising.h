#pragma once

#include <string>
#include <vector>

#include "engine/core/engine_types.h"

struct CPlugTree;

struct FixedAdvertisingDefinition {
    std::vector<std::string> imagePaths;
    // CGameAdvertising::MainLoop's service-context option defaults to zero.
    bool retainAllImages = false;

    bool ContainsImage(const std::string &logicalPath) const;
};

// Direct registry-FID branch of SetSolidFlagsForFixedAds (006fab20).
// Remote DynAd pack aliases and service impression reporting are not handled.
void ApplyNativeFixedAdvertising(CPlugTree *root,
                                 const FixedAdvertisingDefinition &definition,
                                 bool occlusionQueriesSupported,
                                 bool materialMoodIsNight);
