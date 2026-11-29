#include "app/viewer/native_deferred_shadow.h"
#include "app/viewer/native_deferred_shadow_shader.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}
void Check(const foreverviewer::NativeDeferredShadowVector &actual,
           const std::array<std::uint32_t, 4> &expected) {
    for (std::size_t i = 0; i < 4; ++i)
        Require(Bits(actual[i]) == expected[i], "Native deferred-shadow constant changed");
}
}

int main() {
    using namespace foreverviewer;
    try {
        const NativeDeferredShadowMatrix identity{{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}};
        const std::array<float, 7> frustum{{0,-0.2f,-0.1f,0.2f,0.3f,0.4f,50000}};
        // Original 0099e590 / 0099d230, cases 0 and 185 in the sealed proof.
        for (unsigned count = 1; count <= 6; ++count) {
            const auto constants = BuildNativeDeferredShadowConstants(frustum,
                    std::vector<NativeDeferredShadowMatrix>(count, identity),
                    std::vector<std::array<float, 2>>(count - 1u, {{0,1}}));
            Require(constants.has_value(), "Valid cascade count rejected");
            Check(constants->depthRange, {{0x3e4ccccdu,0x47435000u,0x37a7c5acu,0x47434fcdu}});
            for (unsigned i = 0; i < 6; ++i) {
                if (i < count) {
                    Check(constants->origin[i], {{0x3e99999au,0xbdccccccu,0x3f800000u,0}});
                    Check(constants->u[i], {{0xbf000000u,0,0,0}});
                    Check(constants->v[i], {{0,0x3f000000u,0,0}});
                    Check(constants->translation[i], {{0,0,0,0x3f800000u}});
                } else {
                    Require(constants->origin[i] == NativeDeferredShadowVector{} &&
                            constants->u[i] == NativeDeferredShadowVector{} &&
                            constants->v[i] == NativeDeferredShadowVector{} &&
                            constants->translation[i] == NativeDeferredShadowVector{},
                            "Unused cascade acquired state");
                }
                Require(constants->weights[i / 2u][i % 2u * 2u] == 0.0f &&
                        constants->weights[i / 2u][i % 2u * 2u + 1u] == (i + 1u < count ? 1.0f : 0.0f),
                        "Split weights were not packed pairwise");
            }
            const auto vs = NativeDeferredShadowVertexShader(count);
            const auto ps = NativeDeferredShadowFragmentShader(count);
            Require(vs.find("#define SHADOW_COUNT " + std::to_string(count)) != std::string::npos &&
                    ps.find("#define SHADOW_COUNT " + std::to_string(count)) != std::string::npos,
                    "Shader specialization lost its cascade count");
            Require(ps.find("nativeMultiply(delta, weight)") != std::string::npos &&
                    ps.find("precise ") == std::string::npos,
                    "Native shader arithmetic or contraction policy changed");
        }
        const auto projection = BuildNativeDeferredShadowProjection(identity,1280,960);
        const std::array<std::uint32_t,16> projected{{
            0x3f000000u,0,0,0x3f00199au,0,0xbf000000u,0,0x3f002222u,
            0,0,0,0,0,0,0,0x3f800000u}};
        for (std::size_t i = 0; i < projection.size(); ++i)
            Require(Bits(projection[i]) == projected[i], "Native target half-texel projection changed");
        const auto ortho = BuildNativeDeferredShadowConstants(
                {{1,4,5,50,10,20,25}}, {identity}, {});
        Require(ortho && ortho->depthRange[0] == 25 && ortho->depthRange[1] == 75 &&
                ortho->origin[0][0] == 10 && ortho->origin[0][1] == 5,
                "Native orthographic branch changed");
        auto nativeFlagFrustum = std::array<float,7>{{0,4,5,50,10,20,25}};
        for (std::uint32_t flag : {1u, 0x80000000u}) {
            std::memcpy(&nativeFlagFrustum[0], &flag, sizeof(flag));
            const auto flagged = BuildNativeDeferredShadowConstants(nativeFlagFrustum,{identity},{});
            Require(flagged && flagged->depthRange == ortho->depthRange,
                    "Frustum flag was interpreted as a floating-point value");
        }
        Require(!BuildNativeDeferredShadowConstants(frustum,{},{}), "Empty group accepted");
        Require(!BuildNativeDeferredShadowConstants(frustum,
                std::vector<NativeDeferredShadowMatrix>(7,identity),std::vector<std::array<float,2>>(6)),
                "Unsupported shader specialization accepted");
        Require(!BuildNativeDeferredShadowConstants(frustum,{identity,identity},{}),
                "Missing split weights accepted");
        Require(NativeDeferredShadowVertexShader(0).empty() && NativeDeferredShadowFragmentShader(7).empty(),
                "Invalid shader count accepted");
        std::cout << "Native deferred-shadow tests passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
