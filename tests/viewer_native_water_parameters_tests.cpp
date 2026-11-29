#include "app/viewer/native_water_parameters.h"

#include <iostream>

int main() {
    using namespace foreverviewer;
    using forevervalidator::experimental::PhysicsSandboxShaderPass;
    unsigned failed = 0;
    const auto check = [&](bool value, const char *name) {
        if (!value) { std::cerr << name << '\n'; ++failed; }
    };
    const std::array<float, 4> defaults{0.05f, 0.01f, 1.0f, 0.1f};
    check(NativeWaterParameters({}) == defaults, "authored shader defaults");
    PhysicsSandboxShaderPass pass;
    pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\SeaTransPC3.VHlsl.Txt";
    pass.vertexProgram.loads = {{"BumpScaleUV", {1, 1, 1, 2}}, {"BumpSpeedUV", {1, 1, 1, 0}}};
    pass.vertexProgram.values = {{0.031f, 0, 0, 0}, {99, 99, 99, 99}, {0.02f, 0, 0, 0}};
    pass.pixelProgram.loads = {{"BumpScalePC3", {1, 1, 1, 0}}, {"RefracPertubPC3", {1, 1, 1, 1}}};
    pass.pixelProgram.values = {{0.1f, 0, 0, 0}, {0.15f, 0, 0, 0}};
    check(NativeWaterParameters({pass}) == std::array<float, 4>{0.02f, 0.031f, 0.1f, 0.15f},
          "effective load offsets, not array positions or material names");
    pass.vertexProgram.loads[0].descriptorWords[3] = 100;
    check(NativeWaterParameters({pass})[0] == defaults[0], "invalid offset fallback");
    pass.vertexProgram.sourcePath = "unrelated.VHlsl.Txt";
    check(NativeWaterParameters({pass}) == defaults, "unrelated pass excluded");
    std::cout << "Water parameter binding: " << failed << " failures\n";
    return failed ? 1 : 0;
}
