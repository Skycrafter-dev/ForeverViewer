#include "app/viewer/native_shadow_texture.h"
#include "fixtures/native_shadow_texture_fixtures.h"

#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() {
    try {
        using namespace foreverviewer;
        using Format = NativeFloatingShadowTextureFormat;
        for (const auto &fixture : NativeShadowTextureFixtures::Requests) {
            const auto &input = fixture.input;
            const auto request = BuildNativeFloatingShadowTextureRequest(
                {input[0], input[1], input[2], input[3]}, static_cast<std::int32_t>(input[4]), input[5]);
            Check(request.has_value(), "Native floating allocation was rejected");
            const std::array<std::uint32_t, 5> actual{request->width, request->height,
                static_cast<std::uint32_t>(request->precision), request->cachedCascade,
                static_cast<std::uint32_t>(request->cascadeIndex)};
            Check(actual == fixture.expected, "Native allocation request differs");
        }
        for (const auto &fixture : NativeShadowTextureFixtures::Formats) {
            std::vector<std::uint32_t> queries;
            const auto selected = FindNativeFloatingShadowTextureFormat(
                static_cast<NativeShadowTexturePrecision>(fixture[0]), [&](Format format) {
                    queries.push_back(static_cast<std::uint32_t>(format));
                    const unsigned bit = format == Format::R16Float ? 1u : format == Format::R32Float ? 2u : 4u;
                    return (fixture[1] & bit) != 0u;
                });
            Check(bool(selected) == bool(fixture[2]), "Unsupported native format accepted");
            if (selected) Check(static_cast<std::uint32_t>(*selected) == fixture[3], "Native format fallback differs");
            Check(queries.size() == fixture[4], "Native capability query count differs");
            for (std::size_t i = 0; i < queries.size(); ++i)
                Check(queries[i] == fixture[5+i], "Native capability query order differs");
        }
        for (std::uint32_t flags = 0; flags < 256u; ++flags) {
            const auto request = BuildNativeFloatingShadowTextureRequest({2048,1024,1280,0}, -1, flags);
            Check(bool(request) == ((flags & 3u) == 2u && !(flags & 0x80u)), "Non-floating target contract accepted");
        }
        for (const auto precision : {0u,3u,0xffffffffu}) {
            const auto selected = FindNativeFloatingShadowTextureFormat(
                static_cast<NativeShadowTexturePrecision>(precision), [](Format) -> bool {
                    throw std::runtime_error("Invalid precision queried capabilities");
                });
            Check(!selected, "Invalid precision accepted");
        }
        std::cout << NativeShadowTextureFixtures::Requests.size() << " native allocation fixtures, "
            << NativeShadowTextureFixtures::Formats.size() << " ordered format fixtures and input guards passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
