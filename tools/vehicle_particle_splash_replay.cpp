#include "app/viewer/vehicle_particle_random.h"

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
float Real(const std::string &word) {
    const auto bits = static_cast<std::uint32_t>(std::stoul(word, nullptr, 16));
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
}

// Parameters are the installed particle type's archived splash count/radius
// values, not image-derived settings. EmitOnePart's logger sees the RNG after
// GenerateSplashPart's four calls and GroupEmitParticles' momentum call.
int main(int argc, char **argv) {
    if (argc != 5) {
        std::cerr << "Usage: splash-replay LOG COUNT RADIUS_MEAN RADIUS_SPREAD\n";
        return 2;
    }
    std::ifstream input(argv[1]);
    if (!input) return 3;
    const unsigned count = std::stoul(argv[2]);
    if (!count) return 4;
    const float mean = std::stof(argv[3]), spread = std::stof(argv[4]);
    std::unordered_map<unsigned, std::uint32_t> states;
    struct Batch { std::array<float, 3> origin; unsigned index = 0; };
    std::unordered_map<std::string, Batch> batches;
    unsigned births = 0, mismatches = 0;
    for (std::string line; std::getline(input, line);) {
        std::istringstream row(line);
        std::vector<std::string> v;
        for (std::string word; row >> word;) v.push_back(word);
        if (v.empty()) continue;
        if (v[0] == "FV_PARTICLE_RANDOM_STATE") {
            states[std::stoul(v.at(1))] = std::stoul(v.at(2), nullptr, 16);
        } else if (v[0] == "FV_PARTICLE_SCHEDULE_INPUT" &&
                v.at(6) == "3" && std::stoul(v.at(7)) == count && v.at(48) == "1") {
            // The PC3 water source is world-space with an identity frame.
            batches[v.at(2)] = {{Real(v.at(34)), Real(v.at(35)), Real(v.at(36))}, 0};
        } else if (v[0] == "FV_PARTICLE_GROUP_STATS" &&
                std::stoul(v.at(6)) == count && v.at(8) == "3") {
            const auto group = v.at(2).substr(2);
            const auto found = batches.find(group);
            if (found == batches.end()) continue;
            auto &batch = found->second;
            auto state = foreverviewer::NativeVehicleParticleRandomRewind(
                    states.at(std::stoul(v.at(1))), 5);
            const float azimuth = foreverviewer::NativeVehicleParticleSplashAzimuth(
                    batch.index++, count, foreverviewer::NativeVehicleParticleRandomUnit(state));
            (void)foreverviewer::NativeVehicleParticleRandomUnit(state);
            const float radius = mean +
                    (2.0f * foreverviewer::NativeVehicleParticleRandomUnit(state) - 1.0f) * spread;
            const std::array<float, 3> position{
                    batch.origin[0] + std::cos(azimuth) * radius,
                    batch.origin[1], batch.origin[2] + std::sin(azimuth) * radius};
            const std::array<float, 3> native{Real(v.at(12)), Real(v.at(13)), Real(v.at(14))};
            ++births;
            if (position != native) {
                ++mismatches;
                std::cout << "mismatch birth=" << v[1] << '\n';
            }
        }
    }
    std::cout << "births=" << births << " positionMismatches=" << mismatches << '\n';
    return !births || mismatches ? 1 : 0;
}
