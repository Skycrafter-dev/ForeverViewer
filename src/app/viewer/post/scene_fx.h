#pragma once

// What the SceneFx chain hands the final composite.

#include "app/vk/gpu.h"

namespace foreverviewer {

struct SceneFxOutput {
    // The scene after depth of field and bloom.
    vk::TextureId texture{};
    // Whether the Colors effect ran: the composite then reads its target.
    bool colorsComposite = false;
};

}  // namespace foreverviewer
