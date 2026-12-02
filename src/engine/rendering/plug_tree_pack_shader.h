#pragma once

struct CPlugTree;

// Replays the sprite MIP-distance side effect of native
// CPlugTree_PackShaderRecur without merging the cloned tree geometry.
void ApplyNativePackBrotherShaderMipDistances(
        CPlugTree *tree,
        bool treeAlwaysHighQuality);

// Applies supported native sibling merges to a prototype, retaining source
// geometry shared with other prototypes. Returns the number of merged siblings.
unsigned ApplyNativePackBrotherShaders(CPlugTree *tree, bool treeAlwaysHighQuality);
