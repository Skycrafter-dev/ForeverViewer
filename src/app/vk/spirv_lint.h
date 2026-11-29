#pragma once

// Checks generated SPIR-V for patterns that drivers disagree on, so a
// shader that renders on one vendor and not another is caught at build.

#include <cstdint>
#include <string>
#include <vector>

namespace foreverviewer::vk {

// One message per offending instruction (empty when the module is clean):
//  - a store target picked by a dynamic vector component index into a
//    shader output (gl_Position[i] = ...): NVIDIA drops such writes, RADV
//    and lavapipe keep them. Accumulate in a local and assign once.
std::vector<std::string> LintSpirv(const std::vector<std::uint32_t> &spirv);

}  // namespace foreverviewer::vk
