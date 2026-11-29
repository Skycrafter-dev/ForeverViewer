#include "app/viewer/vehicle_particle_schedule.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
float Real(const std::string &word) {
    const auto value = static_cast<std::uint32_t>(std::stoul(word, nullptr, 16));
    float result;
    std::memcpy(&result, &value, sizeof result);
    return result;
}
struct Input {
    std::string group, type;
    unsigned index, emitter, mode, capacity, active, skip, pending, clock, previousClock;
    std::array<float, 3> previous, position;
    struct Birth { unsigned clock; std::array<float, 3> position; };
    std::vector<Birth> births;
};
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream file(argv[1]);
    if (!file) return 3;
    std::vector<Input> inputs;
    std::unordered_map<std::string, float> distances;
    for (std::string line; std::getline(file, line);) {
        std::istringstream stream(line);
        std::vector<std::string> words;
        for (std::string word; stream >> word;) words.push_back(word);
        if (words.empty()) continue;
        if (words[0] == "FV_PARTICLE_SCHEDULE_INPUT") {
            if (words.size() != 53 && words.size() != 54) return 4;
            Input input{};
            input.index = std::stoul(words[1]);
            input.group = words[2];
            input.type = words[3];
            input.emitter = std::stoul(words[4]);
            input.clock = std::stoul(words[5]);
            input.mode = std::stoul(words[6]);
            input.capacity = std::stoul(words[7]);
            input.pending = std::stoul(words[24], nullptr, 16);
            input.previousClock = std::stoul(words[22], nullptr, 16);
            input.skip = std::stoul(words[47]);
            input.active = std::stoul(words[48]);
            for (unsigned i = 0; i < 3; ++i) {
                input.previous[i] = Real(words[19+i]);
                input.position[i] = Real(words[34+i]);
            }
            inputs.push_back(input);
        } else if (words[0] == "FV_PARTICLE_GROUP_STATS" && !inputs.empty()) {
            if (words.size() != 16) return 5;
            inputs.back().births.push_back({static_cast<unsigned>(std::stoul(words[5])),
                    {Real(words[12]), Real(words[13]), Real(words[14])}});
            distances[inputs.back().type] = Real(words[11]);
        }
    }
    unsigned native = 0, replayed = 0, mismatches = 0, updates = 0, originMismatches = 0;
    unsigned clockMismatches = 0, positionMismatches = 0;
    std::unordered_map<std::string, std::array<float, 3>> origins;
    for (const auto &input : inputs) {
        if (input.mode != 1 && (input.capacity != 5000 || input.mode != 4)) continue;
        ++updates;
        const std::string key = input.group + ":" + std::to_string(input.emitter);
        auto previous = origins.emplace(key, input.previous).first;
        if (previous->second != input.previous) ++originMismatches;
        const float travel = foreverviewer::NativeVehicleParticleDistanceTravel(
                previous->second, input.position);
        const unsigned count = input.active && !input.skip && distances.count(input.type)
            ? input.mode == 1
                ? foreverviewer::NativeVehicleParticleMarkDistanceReached(
                        previous->second, input.position, distances.at(input.type))
                : foreverviewer::NativeVehicleParticleDistanceBirthCount(
                        input.pending != 0, travel, distances.at(input.type))
            : 0;
        native += input.births.size();
        replayed += count;
        if (count && input.mode == 1) {
            previous->second = input.position;
            if (input.births.size() == 1u) {
                if (input.clock != input.births[0].clock) ++clockMismatches;
                if (input.position != input.births[0].position) ++positionMismatches;
            }
        } else if (count) {
            auto clock = static_cast<std::uint64_t>(input.previousClock);
            std::array<float, 3> step{};
            if (input.pending) previous->second = input.position;
            else {
                step = foreverviewer::NativeVehicleParticleDistanceStep(
                        previous->second, input.position, travel, distances.at(input.type));
                previous->second = foreverviewer::NativeVehicleParticleDistanceAdvance(previous->second, step);
            }
            for (unsigned i = 0; i < count; ++i) {
                if (!input.pending)
                    previous->second = foreverviewer::NativeVehicleParticleDistanceAdvance(previous->second, step);
                clock = input.pending ? input.clock :
                        foreverviewer::NativeVehicleParticleDistanceEmissionTime(clock, input.clock, i, count);
                if (i < input.births.size()) {
                    if (clock != input.births[i].clock) ++clockMismatches;
                    if (previous->second != input.births[i].position) ++positionMismatches;
                }
            }
        }
        if (count != input.births.size()) {
            ++mismatches;
            std::cout << "mismatch " << input.index << " native=" << input.births.size()
                      << " fv=" << count << " travel=" << travel << '\n';
        }
    }
    std::cout << "updates=" << updates << " native=" << native << " fv=" << replayed
              << " mismatches=" << mismatches << " originMismatches=" << originMismatches
              << " clockMismatches=" << clockMismatches
              << " positionMismatches=" << positionMismatches << '\n';
    return mismatches || originMismatches || clockMismatches || positionMismatches || !updates ? 1 : 0;
}
