#pragma once

#include <memory>

struct CPlugVisual;
struct CPlugVisualIndexedTriangles;

// Identity-transform AddMerge used by CPlugTree_PackShaderRecur. The result
// owns its geometry; unsupported streams, skinning and UV layouts return null.
std::unique_ptr<CPlugVisual> MergeNativeBrotherVisuals(
        const CPlugVisualIndexedTriangles &destination,
        const CPlugVisualIndexedTriangles &source,
        int prelightTexCoordIndex);
