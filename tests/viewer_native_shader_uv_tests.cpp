#include "app/viewer/native_shader_uv.h"
#include "fixtures/native_cloud_rows_fixtures.h"
#include "fixtures/native_terrain_uv_fixtures.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

bool Check(bool value, const char *message) {
    if (!value) std::fprintf(stderr, "%s\n", message);
    return value;
}

} // namespace

int main() {
    using namespace foreverviewer;
    bool okay = true;
    for (const auto &fixture : NativeTerrainUvFixtures) {
        std::array<float, 12> world, inverse;
        std::array<float, 3> camera, eye;
        std::array<float, 6> xy;
        std::memcpy(world.data(), fixture.input.data() + 4, sizeof world);
        std::memcpy(inverse.data(), fixture.input.data() + 16, sizeof inverse);
        std::memcpy(camera.data(), fixture.input.data() + 28, sizeof camera);
        std::memcpy(xy.data(), fixture.input.data() + 31, sizeof xy);
        for (unsigned i = 0; i < 3; ++i) {
            const float first = i == 0 ? inverse[i * 3 + 1] * camera[1] + inverse[i * 3] * camera[0]
                    : inverse[i * 3] * camera[0] + inverse[i * 3 + 1] * camera[1];
            eye[i] = (first + inverse[i * 3 + 2] * camera[2]) + inverse[9 + i];
        }
        const auto rows = NativeTerrainUvRows(world,
                fixture.input[2] ? std::make_optional(xy) : std::nullopt,
                eye, fixture.input[1], fixture.input[3] != 0u);
        okay &= Check(std::memcmp(rows.data(), fixture.expected.data(), sizeof rows) == 0,
                "native terrain generator/bitmap transform/wrap rebase changed");
    }
    using Action = NativeShaderUvSelectionAction;
    std::optional<unsigned> selection;
    const auto applyFunction = [&](unsigned index, bool hasLayer,
                                   std::string_view layer, bool decoded,
                                   std::uint32_t flags, std::uint32_t inputId) {
        const auto action = NativeShaderUvSelectType4(
                hasLayer, layer, "Clouds", decoded, flags, inputId);
        if (action == Action::Select) selection = index;
        if (action == Action::Invalidate) selection.reset();
    };
    applyFunction(0u, true, "Clouds", true, 4u, UINT32_MAX);
    applyFunction(1u, true, "Other", false, 2u, UINT32_MAX);
    okay &= Check(selection == 0u, "unrelated UV layer replaced Clouds");
    applyFunction(2u, true, "Clouds", false, 2u, UINT32_MAX);
    okay &= Check(!selection, "unsupported later layer retained earlier transform");
    applyFunction(3u, true, "Clouds", true, 4u, UINT32_MAX);
    applyFunction(4u, true, "Clouds", true, 4u, UINT32_MAX);
    okay &= Check(selection == 4u, "last supported layer did not overwrite");
    applyFunction(5u, true, "Clouds", true, 4u, 0u);
    okay &= Check(!selection, "unevaluated named input retained earlier transform");
    applyFunction(6u, true, "Clouds", true, 4u, UINT32_MAX);
    applyFunction(7u, false, "EnvMap", false, 0u, UINT32_MAX);
    okay &= Check(!selection, "unresolved later source retained earlier transform");
    applyFunction(8u, true, "Clouds", true, 4u, UINT32_MAX);
    applyFunction(9u, true, "Clouds", true, 0x204u, UINT32_MAX);
    okay &= Check(selection == 9u, "native cosine signal was rejected");
    okay &= Check(NativeShaderUvGenerateMode(0x000f800cu) == 12u &&
                          NativeShaderUvGenerateMode(0x000f9004u) == 4u,
                  "generated UV dispatch used packed texture-coordinate flags");
    okay &= Check(NativeShaderUvTimePhase(125000u, 100.0f) == 0.25f &&
                          NativeShaderUvTimePhase(25000u, -100.0f) == 0.75f &&
                          NativeShaderUvTimePhase(100000u, -100.0f) == 1.0f,
                  "native time wrapping/sign-bit behavior changed");
    // Frozen Rally RACE trace: keyed ComputeFromTime -> ComputeInternal ->
    // live bitmap address, identical for all 58 selected nonzero transforms.
    const auto frozen = NativeShaderUvType4Transform(
            {0.0f, 0.0f}, {1.0f, 1.0f}, {0.001f, 0.001f},
            NativeShaderUvTimePhase(2590u, 100.0f));
    okay &= Check(frozen.has_value() &&
                          Bits((*frozen)[0]) == 0x3a83126fu &&
                          Bits((*frozen)[3]) == 0x3a83126fu &&
                          Bits((*frozen)[4]) == 0x3cd42c3cu &&
                          Bits((*frozen)[5]) == 0x3cd42c3cu,
                  "frozen native clock-to-address chain changed");

    const NativeShaderUvType4Parameters rallyClouds{
            {0.0f, 0.0f}, {1.0f, 1.0f}, {0.001f, 0.001f}, 100.0f, 4u};
    NativeShaderUvType4Cache cache;
    okay &= Check(!cache.Value() && !cache.SelectedAdapterTimeMs(),
                  "uninstalled UV cache exposed a value or timestamp");
    cache.Install(rallyClouds, 2590u);
    const auto installed = cache.Value();
    okay &= Check(installed && cache.SelectedAdapterTimeMs() == 2590u &&
                          Bits((*installed)[4]) == 0x3cd42c3cu,
                  "install did not eagerly compute the native cache value");
    // Render-time observation at 2600 ms does not enter this cache API. Reads
    // retain the scheme-10 result until an explicit update boundary arrives.
    okay &= Check(cache.Value() == installed &&
                          cache.SelectedAdapterTimeMs() == 2590u,
                  "cache getter recomputed from an external render clock");
    cache.Update(2600u);
    const auto updated = cache.Value();
    okay &= Check(updated && cache.SelectedAdapterTimeMs() == 2600u &&
                          Bits((*updated)[4]) == 0x3cd4fdf3u,
                  "explicit cache update did not advance to 2600 ms");
    cache.Update(2600u);
    okay &= Check(cache.Value() == updated &&
                          cache.SelectedAdapterTimeMs() == 2600u,
                  "repeated unchanged cache update was not deterministic");
    cache.Install(rallyClouds, 2590u);
    okay &= Check(cache.Value() == installed &&
                          cache.SelectedAdapterTimeMs() == 2590u,
                  "reinstall did not establish a new eager cache epoch");
    auto invalidClouds = rallyClouds;
    invalidClouds.signalFlags = 0x205u;
    cache.Install(invalidClouds, 2600u);
    okay &= Check(!cache.Value() &&
                          cache.SelectedAdapterTimeMs() == 2600u,
                  "unsupported signal flags retained a cached transform");
    cache.Update(2610u);
    okay &= Check(!cache.Value() &&
                          cache.SelectedAdapterTimeMs() == 2610u,
                  "invalid installed parameters became valid on update");
    cache.Install(rallyClouds, 2600u);
    okay &= Check(cache.Value() == updated &&
                          cache.SelectedAdapterTimeMs() == 2600u,
                  "valid reinstall did not recover the cache");

    okay &= Check(NativeShaderUvType4SupportedFlags(4u) &&
                          NativeShaderUvType4SupportedFlags(0x104u) &&
                          NativeShaderUvType4SupportedFlags(0x204u) &&
                          !NativeShaderUvType4SupportedFlags(12u),
                  "native type-4 support boundary changed");
    const auto triangular = NativeShaderUvType4Transform(
            {0.25f, -0.25f}, {2.0f, -2.0f}, {0.1f, 0.2f}, 0.25f, 0x104u);
    const auto cosine = NativeShaderUvType4Transform(
            {0.25f, -0.25f}, {2.0f, -2.0f}, {0.1f, 0.2f}, 1.0f, 0x204u);
    okay &= Check(triangular.has_value() &&
                          (*triangular)[4] == 1.25f &&
                          (*triangular)[5] == -1.25f &&
                          cosine.has_value() && (*cosine)[4] == 2.25f && (*cosine)[5] == -2.25f,
                  "native type-4 phase-shaping support changed");

    // GmIso4::Mult's GmVec3::Mult tail sums Y+X before Z. This full,
    // non-diagonal fixture is one ULP different with the former Z+X+Y order.
    const auto composed = NativeShaderUvCompose(
            {0.25f, -0.5f, 0.75f, -1.25f, 1.5f, -1.75f,
             2.25f, -2.5f, 2.75f, 3.0f, -78.9f, 123.456f},
            {-0.3f, 10.0f, 1.0f, 0.6f, -0.7f, 0.8f,
             -0.9f, 1.1f, -1.2f, 3.0f, -4.0f, 5.0f});
    okay &= Check(Bits(composed[9]) == 0xc425dc6bu,
                  "native non-diagonal translation association changed");
    const auto xy = NativeShaderUvType4Transform(
            {0.0f, 0.0f}, {1.0f, 1.0f}, {0.001f, 0.001f},
            NativeShaderUvTimePhase(2600u, 100.0f));
    const auto rows = NativeProjectedCloudUvRows(
            {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
             0.0f, 0.0f, 1.0f, 736.0f, 24.0f, 704.0f}, *xy);
    constexpr std::uint32_t NativeRallyRows[2][4]{
            {0x00000000, 0xba395d22, 0x3a395d22, 0x3f01bfc9},
            {0x3a560a29, 0x39d60a29, 0xb9d60a29, 0x3eb2dbbb}};
    for (unsigned row = 0; row < 2; ++row) {
        for (unsigned column = 0; column < 4; ++column) {
            if (Bits(rows[row][column]) != NativeRallyRows[row][column]) {
                std::fprintf(stderr, "native row %u,%u: %08x != %08x\n",
                             row, column, Bits(rows[row][column]),
                             NativeRallyRows[row][column]);
                okay = false;
            }
        }
    }
    for (const auto &fixture : NativeCloudRowsFixtures) {
        std::array<float, 12> world;
        std::array<float, 6> transform;
        std::memcpy(world.data(), fixture.input.data(), sizeof world);
        std::memcpy(transform.data(), fixture.input.data() + 12, sizeof transform);
        const auto actual = NativeProjectedCloudUvRows(world, transform);
        okay &= Check(std::memcmp(actual.data(), fixture.expected.data(), sizeof actual) == 0,
                "original projected-cloud loader fixture differs");
    }
    return okay ? 0 : 1;
}
