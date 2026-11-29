#pragma once

#include "engine/rendering/native_water_geometry.h"

#include <optional>

class CPlugTree;
class StaticSceneModelCollection;
struct GmIso4;

std::optional<NativeWaterGeometry::Plane> NativeWaterCorpusPlane(
        CPlugTree &root, const GmIso4 &location);

NativeWaterGeometry::PlaneTable BuildNativeSceneWaterPlanes(
        const StaticSceneModelCollection &models, float tileHeight);
