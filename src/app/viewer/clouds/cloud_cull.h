#pragma once

// The frame's clouds for visibility tests: each leaf's root, bounds and
// pose, and the hierarchy over them (when every cloud has bounds).

#include "app/viewer/native_cloud_visibility.h"

#include <optional>
#include <vector>

namespace foreverviewer {

struct CloudCull {
    std::vector<NativeCloudVisibility::Leaf> leaves;
    std::optional<NativeCloudVisibility::Hierarchy> hierarchy;
};

}  // namespace foreverviewer
