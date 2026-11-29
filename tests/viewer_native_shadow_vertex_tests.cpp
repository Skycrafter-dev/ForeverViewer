#include "app/viewer/native_shadow_caster_constants.h"
#include "fixtures/native_shadow_vertex_fixtures.h"

#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
template<std::size_t N>
std::array<float, N> Floats(const std::uint32_t *source) {
    std::array<float, N> result{};
    std::memcpy(result.data(), source, sizeof(result));
    return result;
}
template<class T>
void Check(const T &actual, const std::uint32_t *expected, const char *message) {
    if (std::memcmp(&actual, expected, sizeof actual)) throw std::runtime_error(message);
}
}

int main() {
    try {
        using namespace foreverviewer;
        for (const auto &fixture : NativeShadowVertexFixtures::Cases) {
            const auto &input = fixture.input;
            const auto &expected = fixture.expected;
            const float nearZ = Floats<1>(input.data()+8)[0];
            const auto depth = BuildNativeShadowCasterDepthPlane(input[0] != 0, Floats<6>(input.data()+2),
                input[1] & 0x10000u ? std::optional<float>(nearZ) : std::nullopt);
            Check(depth, expected.data(), "Native volume custom depth plane changed");
            const auto modelView = Floats<12>(input.data()+9);
            const auto projection = Floats<16>(input.data()+21);
            const auto vertex = BuildNativeShadowCasterVertexConstants(modelView, projection, Floats<4>(input.data()+37));
            Check(vertex, expected.data()+4, "Native retained model-view or custom plane transform changed");
            const auto derived = BuildNativeShadowCasterVertexConstants(modelView, projection, depth);
            Check(derived, expected.data()+24, "Derived native depth-to-vertex chain changed");
        }
        std::cout << NativeShadowVertexFixtures::Cases.size()
            << " original-native depth and vertex register fixtures passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
