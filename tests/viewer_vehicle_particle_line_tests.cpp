#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/vehicle_particle_line.h"

#include <cmath>
#include <cstdio>
#include <numeric>
#include <vector>

namespace {

bool Check(bool value, const char *message) {
    if (!value) std::fprintf(stderr, "%s\n", message);
    return value;
}

bool Near(float left, float right) {
    return std::fabs(left - right) <= 1.0e-4f;
}

}  // namespace

int main() {
    if (!Check(Near(foreverviewer::NativeVehicleParticleLineAnisotropy(
                            4u, 16.0f),
                    4.0f),
               "native line anisotropy changed")) {
        return 1;
    }
    if (!Check(Near(foreverviewer::NativeVehicleParticleLineAnisotropy(
                            8u, 4.0f),
                    4.0f),
               "line anisotropy exceeded the device maximum")) {
        return 1;
    }
    constexpr auto triangleCorners =
            foreverviewer::NativeVehicleParticleLineTriangleCorners();
    // Captured native GPU indices and CPU vertex order. Compare triangle
    // membership rather than pinning an independently guessed viewer stream.
    constexpr std::array<std::uint32_t, 6u> nativeIndices{0, 1, 2, 1, 3, 2};
    constexpr std::array<std::uint32_t, 4u> viewerToNative{1, 0, 2, 3};
    for (std::size_t triangle = 0; triangle < 2; ++triangle) {
        const auto offset = triangle * 3;
        bool reversed = false;
        for (std::size_t first = 0; first < 3; ++first) {
            reversed |= viewerToNative[triangleCorners[offset]] == nativeIndices[offset + first] &&
                    viewerToNative[triangleCorners[offset + 1]] == nativeIndices[offset + (first + 2) % 3] &&
                    viewerToNative[triangleCorners[offset + 2]] == nativeIndices[offset + (first + 1) % 3];
        }
        if (!Check(reversed,
                   "native line diagonal or GL_FRONT winding changed")) return 1;
    }
    bool okay = true;
    constexpr auto oppositeWidths = foreverviewer::NativeVehicleParticleLineEndpointHalfWidths(
            {{{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}}}, 0.2f);
    okay &= Check(Near(oppositeWidths[0][0], oppositeWidths[1][0]),
                  "opposed endpoint bases twisted a deposited strip");
    constexpr auto unequalWidths = foreverviewer::NativeVehicleParticleLineEndpointHalfWidths(
            {{{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}}}, 0.2f, 0.3f);
    okay &= Check(Near(unequalWidths[0][0], 0.2f) &&
                  Near(unequalWidths[1][0], 0.3f),
                  "link discarded the successor's deposited width");
    constexpr auto standardWidths = foreverviewer::NativeVehicleParticleLineEndpointHalfWidths(
            {{{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}}}, 0.2f, 0.3f, false);
    okay &= Check(Near(standardWidths[1][0], -0.3f),
                  "multistate alignment leaked into a standard particle");
    okay &= Check(!foreverviewer::NativeVehicleParticleMarkIsAlive(99u, 100u, 500u) &&
                  foreverviewer::NativeVehicleParticleMarkIsAlive(100u, 100u, 500u) &&
                  foreverviewer::NativeVehicleParticleMarkIsAlive(600u, 100u, 500u) &&
                  !foreverviewer::NativeVehicleParticleMarkIsAlive(601u, 100u, 500u),
                  "multistate mark lifetime boundaries changed");
    okay &= Check(foreverviewer::NativeDxtUsesDirect3dRows(
                          "Clouds\\Media\\Texture\\Image\\Cumulus02.dds") &&
                          !foreverviewer::NativeDxtUsesDirect3dRows(
                                  "Clouds\\Media\\Texture\\Image\\"
                                  "Cumulus01.dds"),
                  "native cloud atlas compressed-row selection changed");
    std::vector<unsigned char> dxt5Rows(32u);
    std::iota(dxt5Rows.begin(), dxt5Rows.end(), 0u);
    okay &= Check(foreverviewer::NativeDxtFlipVertical(
                          &dxt5Rows, 4u, 8u, 0x35545844u) &&
                          dxt5Rows == std::vector<unsigned char>{
                              16u, 17u, 113u, 81u, 97u, 65u, 33u, 49u,
                              24u, 25u, 26u, 27u, 31u, 30u, 29u, 28u,
                              0u, 1u, 112u, 80u, 96u, 64u, 32u, 48u,
                              8u, 9u, 10u, 11u, 15u, 14u, 13u, 12u},
                  "DXT5 particle rows did not match the native descriptor");
    // Original DDS_Blocks_InvertY (00878d50) preserves unused tail rows;
    // DDS_InvertY (00878f10) does not visit an odd middle block row.
    const std::array<std::vector<unsigned char>, 3u> nativeTwoRows{{
            {0, 1, 2, 3, 5, 4, 6, 7},
            {2, 3, 0, 1, 4, 5, 6, 7, 8, 9, 10, 11, 13, 12, 14, 15},
            {0, 1, 64, 32, 48, 5, 6, 7, 8, 9, 10, 11, 13, 12, 14, 15}}};
    const std::array<std::uint32_t, 3u> formats{{0x31545844u, 0x33545844u, 0x35545844u}};
    for (std::size_t format = 0; format < formats.size(); ++format) {
        const std::size_t blockBytes = format == 0 ? 8u : 16u;
        for (std::uint32_t height : {1u, 2u, 3u}) {
            std::vector<unsigned char> data(blockBytes);
            std::iota(data.begin(), data.end(), 0u);
            const auto original = data;
            okay &= Check(foreverviewer::NativeDxtFlipVertical(&data, 4u, height, formats[format]) &&
                                  data == (height == 2u ? nativeTwoRows[format] : original),
                          "compressed mip-tail rows differ from native execution");
        }
        std::vector<unsigned char> data(3u * blockBytes);
        std::iota(data.begin(), data.end(), 0u);
        const auto original = data;
        okay &= Check(foreverviewer::NativeDxtFlipVertical(&data, 4u, 12u, formats[format]) &&
                              std::equal(data.begin() + blockBytes, data.begin() + 2u * blockBytes,
                                         original.begin() + blockBytes) && data != original,
                      "native inversion changed the odd middle block row");
    }
    const float fixedStart =
            foreverviewer::NativeVehicleParticleLineFixedStart(
                    643.9954f, -1.4590f, 1.0f);
    okay &= Check(Near(fixedStart, 642.5364f),
                  "line fixed start was not recovered");
    okay &= Check(
            Near(foreverviewer::NativeVehicleParticleLineExtendedVector(
                         fixedStart, 644.7259f, 1.0f),
                 -2.1895f),
            "live line endpoint did not preserve its deposited start");
    okay &= Check(
            Near(foreverviewer::NativeVehicleParticleLineExtendedVector(
                         fixedStart, 644.7259f, 0.0f),
                 0.0f),
            "zero line scale must not divide");
    okay &= Check(
            Near(foreverviewer::NativeVehicleParticleLineStartTextureV(
                         11.2921705f, 0.8182030f, 1.0f),
                 10.4739675f),
            "line texture V must continue across the deposited distance");
    okay &= Check(
            Near(foreverviewer::NativeVehicleParticleLineStartTextureV(
                         7.5f, 2.0f, 0.25f),
                 7.0f),
            "line texture scale was not applied");
    okay &= Check(
            Near(foreverviewer::NativeVehicleParticleLineEndTextureV(
                         10.4739675f, 0.8182030f, 1.0f),
                 11.2921705f),
            "extended endpoint did not advance texture V");
    constexpr auto textureCoordinates =
            foreverviewer::NativeVehicleParticleLineTextureCoordinates(
                    10.4739675f, 11.2921705f);
    okay &= Check(
            textureCoordinates ==
                    std::array<std::array<float, 2u>, 4u>{{
                            {1.0f, 10.4739675f},
                            {0.0f, 10.4739675f},
                            {0.0f, 11.2921705f},
                            {1.0f, 11.2921705f}}},
            "line texture U did not preserve native cross-strip orientation");
    okay &= Check(
            Near(foreverviewer::NativeVehicleParticleLineHalfWidth(0.2f),
                 0.2f),
            "captured line size was not treated as half-width");
    const auto widthAxis =
            foreverviewer::NativeVehicleParticleLineWidthAxis(
                    {0.7305f, -0.3662f, 0.0423f},
                    {0.447117f, 0.894427f, 0.009297f},
                    {0.0575404f, -0.0257006f, -0.998011f});
    okay &= Check(Near(widthAxis[0], -0.05040f) &&
                          Near(widthAxis[1], 0.01481f) &&
                          Near(widthAxis[2], 0.99862f),
                  "line width did not stay in the captured contact plane");
    const auto zeroLineAxis =
            foreverviewer::NativeVehicleParticleLineWidthAxis(
                    {0.0f, 0.0f, 0.0f},
                    {0.447117f, 0.894427f, 0.009297f},
                    {0.0575404f, -0.0257006f, -0.998011f});
    okay &= Check(Near(zeroLineAxis[0], -0.0575404f) &&
                          Near(zeroLineAxis[1], 0.0257006f) &&
                          Near(zeroLineAxis[2], 0.998011f),
                  "zero-length line did not retain the surface-right width");
    constexpr auto initialEndpointRights =
            foreverviewer::NativeVehicleParticleLineInitialEndpointRights(
                    {0.0566493f, -0.0438002f, -0.9974330f});
    constexpr auto extendedEndpointRights =
            foreverviewer::NativeVehicleParticleLineExtendedEndpointRights(
                    initialEndpointRights,
                    {0.0690235f, -0.0430891f, -0.9966842f});
    constexpr auto endpointHalfWidths =
            foreverviewer::NativeVehicleParticleLineEndpointHalfWidths(
                    extendedEndpointRights, 0.2f);
    okay &= Check(
            Near(endpointHalfWidths[0][0], 0.0113299f) &&
                    Near(endpointHalfWidths[0][1], -0.0087600f) &&
                    Near(endpointHalfWidths[0][2], -0.1994866f) &&
                    Near(endpointHalfWidths[1][0], 0.0138047f) &&
                    Near(endpointHalfWidths[1][1], -0.0086178f) &&
                    Near(endpointHalfWidths[1][2], -0.1993368f),
            "line quad did not retain distinct endpoint orientations");
    const auto endpointColors =
            foreverviewer::NativeVehicleParticleLineVertexColors(
                    0x10203040u, 0x50607080u);
    okay &= Check(endpointColors[0] == 0x10203040u &&
                          endpointColors[1] == 0x10203040u &&
                          endpointColors[2] == 0x50607080u &&
                          endpointColors[3] == 0x50607080u,
                  "line quad did not preserve both captured endpoint colors");
    return okay ? 0 : 1;
}
