#include "app/viewer/native_water_eye.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {
struct Fixture {
    std::array<std::uint32_t, 15> input;
    std::array<std::uint32_t, 3> eye;
};
// Unmodified 2.12.0 NUScaleSetInverse -> SetMult, PC24: live Desert,
// live Rally, and nonuniform/sheared diagnostic input respectively.
constexpr Fixture Fixtures[] = {
    {{{0x3f800000u,0,0,0,0x3f800000u,0,0,0,0x3f800000u,
       0x440ccbaeu,0x415ff9b6u,0x4433fc44u,0x4323b333u,0x4383c000u,0x44140000u}},
     {{0xc3c7bdc2u,0x43798065u,0xc2ffe220u}}},
    {{{0x393702d4u,0,0xbf800000u,0,0x3f800000u,0,0x3f800000u,0,0x393702d4u,
       0x4425003au,0x41e00000u,0x441d0022u,0x4430eccdu,0x420c6667u,0x442c0000u}},
     {{0x42700670u,0x40e33338u,0xc23ebe80u}}},
    {{{0x3cebdeacu,0xc584a277u,0x46ea9f4bu,0x3e06a1e9u,0xc5449d93u,0xc71e8ce8u,
       0x3e60e003u,0xc5e99cd6u,0xc83e1891u,0x45d735f1u,0x45ef2df8u,0xc521625bu,
       0xc54febf2u,0x460d48bcu,0x45455f76u}},
     {{0x46874fe1u,0xbd401340u,0xbd15f18cu}}}
};

foreverviewer::NativeWaterEyeContext Context(const std::array<float, 15> &input) {
    NativeVisualTransform::Pose pose;
    std::copy_n(input.begin(), 12, pose.begin());
    return foreverviewer::MakeNativeWaterEyeContext(pose, {input[12], input[13], input[14]});
}
}

int main(int argc, char **argv) {
    if (argc == 4 && std::string(argv[1]) == "--stream") {
        std::ifstream input(argv[2], std::ios::binary);
        std::ofstream output(argv[3], std::ios::binary);
        if (!input || !output) return 1;
        std::array<float, 15> row;
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
            const auto context = Context(row);
            for (int i = 0; i < 3; ++i)
                output.write(reinterpret_cast<const char *>(&context.eyeInVisual[i]), sizeof(float));
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c)
                output.write(reinterpret_cast<const char *>(&context.visualToWorld[c][r]), sizeof(float));
        }
        return input.eof() && input.gcount() == 0 && output ? 0 : 2;
    }
    for (const auto &fixture : Fixtures) {
        std::array<float, 15> input;
        std::memcpy(input.data(), fixture.input.data(), sizeof input);
        const auto context = Context(input);
        for (int r = 0; r < 3; ++r) {
            if (std::memcmp(&context.eyeInVisual[r], &fixture.eye[r], sizeof(float))) return 3;
            for (int c = 0; c < 3; ++c)
                if (std::memcmp(&context.visualToWorld[c][r], &input[r*3+c], sizeof(float))) return 4;
        }
    }
    for (int mode = 0; mode < 70; ++mode) for (int coordinates = 0; coordinates < 5; ++coordinates) {
        if (foreverviewer::NativeWaterUsesVertexEye(mode, coordinates) !=
                ((mode == 20 || mode == 30 || mode == 33) && coordinates >= 1 && coordinates <= 3)) return 5;
    }
    if (argc != 2) return 6;
    std::ifstream input(argv[1]);
    if (!input) return 6;
    const std::string renderer(std::istreambuf_iterator<char>(input), {});
    for (const auto *token : {
        "vWaterEyeVector = uWaterVisualToWorld * (uWaterEyeInVisual - waterPosition);",
        "uVisualProjectionCoordinates >= 2 ? aPackedWorldPosition : localPosition;",
        "vec3 eyeVector = uNativeWaterEye ? vWaterEyeVector : uCameraPosition - vWorldPosition;",
        "vec3 positionToEye = normalize(eyeVector);",
        "0.000003 * dot(eyeVector, eyeVector)",
        "NativeWaterUsesVertexEye(materialMode, visualCoordinates)",
        "MakeNativeWaterEyeContext(waterWorld, instanceCameraPosition)",
        "visualCoordinates == 3 ? *worldPackedPositionFrames_[instanceIndex]"}) {
        if (renderer.find(token) == std::string::npos) return 7;
    }
    std::cout << "Native water local eye constants, frame routing and vertex transport passed.\n";
}
