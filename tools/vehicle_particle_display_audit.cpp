#include "format/config/system_config_display_gbx_reader.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), {});
    forevervalidator::config::SystemConfigDisplay d;
    std::string error;
    if (!forevervalidator::config::DecodeSystemConfigDisplayGbx(bytes.data(), bytes.size(), &d, &error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << "profile=" << d.activeProfileName << '\n';
#define FIELD(name) std::cout << #name "=" << d.name << '\n'
    FIELD(screenWidth); FIELD(screenHeight); FIELD(antiAliasQuality);
    FIELD(textureQuality); FIELD(shaderQuality); FIELD(anisotropicFilterQuality);
    FIELD(shadowQuality); FIELD(lightMapQuality); FIELD(lightMapCompute);
    FIELD(lightFromMap); FIELD(vehicleQuality); FIELD(vehicleParticleQuality);
    FIELD(postProcessQuality); FIELD(waterGeometry); FIELD(stadiumWaterGeometry);
    FIELD(treeAlwaysHighQuality); FIELD(postProcessEffects); FIELD(colorEffects);
    FIELD(motionBlur); FIELD(bloom); FIELD(backgroundQuality);
#undef FIELD
}
