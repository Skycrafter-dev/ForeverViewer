#include "app/viewer/vehicle/light_from_map_camera.h"

#include <algorithm>

namespace foreverviewer {

LightFromMapCamera MakeLightFromMapCamera(const VehicleFrame &vehicle, std::uint32_t atlasGrid,
                                          const std::array<float, 2u> &objectYRange) {
    const float lightFromMapTilePixels =
            128.0f / static_cast<float>(atlasGrid);
    // CPlugBitmapRenderLightFromMap+120 is the unarchived minimum object
    // raster size. Its constructor stores 2; +128/+132 are the separately
    // archived minimum and maximum atlas-grid dimensions. TexRender therefore
    // expands a 64-pixel cell by 1 + 1.5 / min(2, 64) = 1.75.
    constexpr float LightFromMapMinimumObjectPixels = 2.0f;
    const float lightFromMapRasterExpansion =
            1.0f + 1.5f /
                    std::min(lightFromMapTilePixels,
                             LightFromMapMinimumObjectPixels);
    // ComputeCamera_DovObjectY frames the target CHmsItem's complete solid
    // box. The dynamically refreshed physics corpus remains the source for
    // hemisphere placement, but can be smaller than this render-tree box.
    const glm::vec4 lightFromMapCenterHalf{
            vehicle.lightFromMapLocalCenter.x, vehicle.lightFromMapLocalCenter.z,
            std::max(vehicle.lightFromMapLocalHalf.x * lightFromMapRasterExpansion,
                     1e-5f),
            std::max(vehicle.lightFromMapLocalHalf.z * lightFromMapRasterExpansion,
                     1e-5f)};
    const float lightFromMapBack =
            -vehicle.lightFromMapLocalCenter.y - vehicle.lightFromMapLocalHalf.y;
    const float lightFromMapFrontBase =
            vehicle.lightFromMapLocalHalf.y - vehicle.lightFromMapLocalCenter.y;
    const float lightFromMapNear = lightFromMapBack +
            (lightFromMapFrontBase - lightFromMapBack) *
                    objectYRange[0];
    const float lightFromMapFar = lightFromMapFrontBase +
            objectYRange[1];
    constexpr float LightFromMapCameraToWhiteRatio = 0.5f;
    const float lightFromMapWhiteStart = lightFromMapFrontBase +
            LightFromMapCameraToWhiteRatio * objectYRange[1];
    const float lightFromMapWhiteDistance = std::max(
            lightFromMapFar - lightFromMapWhiteStart, 1e-4f);
    const glm::vec2 lightFromMapCameraToWhite{
            1.0f / lightFromMapWhiteDistance,
            -lightFromMapWhiteStart / lightFromMapWhiteDistance};
    const glm::vec2 lightFromMapDepthCenterHalf{
            (lightFromMapNear + lightFromMapFar) * 0.5f,
            std::max((lightFromMapFar - lightFromMapNear) * 0.5f, 1e-5f)};
    LightFromMapCamera result;
    result.centerHalf = lightFromMapCenterHalf;
    result.nearDistance = lightFromMapNear;
    result.farDistance = lightFromMapFar;
    result.depthCenterHalf = lightFromMapDepthCenterHalf;
    result.cameraToWhite = lightFromMapCameraToWhite;
    return result;
}

}  // namespace foreverviewer
