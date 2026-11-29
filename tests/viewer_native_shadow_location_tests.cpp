#include "app/viewer/native_shadow_location.h"
#ifndef NATIVE_SHADOW_LOCATION_BULK
#include "fixtures/native_shadow_location_fixtures.h"
#endif

#include <cstring>
#include <iostream>

namespace {
using namespace foreverviewer;
float Float(unsigned value) { float result; std::memcpy(&result, &value, 4); return result; }
unsigned Bits(float value) { unsigned result; std::memcpy(&result, &value, 4); return result; }
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::array<unsigned, 32> RunCase(const std::array<unsigned, 80> &row) {
    using namespace NativeShadowLocation;
    struct Queries {
        const std::array<unsigned, 80> &row;
        unsigned events = 0;
        void Observe(unsigned event) { events = (events << 4) | event; }
        bool LightPosition(Vector &position) {
            Observe(1); if (!row[0]) return false;
            for (unsigned i = 0; i < 3; ++i) position[i] = Float(row[7+i]);
            return true;
        }
        bool LightDirection(Vector &direction) {
            Observe(2); for (unsigned i = 0; i < 3; ++i) direction[i] = Float(row[10+i]);
            return true;
        }
        unsigned LightType() { Observe(3); return row[0] >= 2 ? 5 : 3; }
        Pose LightWorldPose() {
            Observe(4); Pose pose; for (unsigned i = 0; i < 12; ++i) pose[i] = Float(row[24+i]);
            return pose;
        }
    } queries{row};
    Light light; State state; Vector center;
    for (unsigned i = 0; i < 3; ++i) {
        center[i] = Float(row[4+i]); light.color[i] = Float(row[13+i]); state.color[i] = Float(row[61+i]);
    }
    light.intensity = Float(row[16]); light.shadowIntensity = Float(row[17]); light.radius = Float(row[18]);
    light.innerCosine = Float(row[19]); light.outerCosine = Float(row[20]);
    light.shadowHue = Float(row[21]); light.shadowSaturation = Float(row[22]);
    for (unsigned i = 0; i < 12; ++i) { state.world[i] = Float(row[36+i]); state.view[i] = Float(row[48+i]); }
    state.lightness = Float(row[60]);
    const bool success = ComputeWorld(center, row[1], row[2], light, state, queries);
    std::array<unsigned, 32> result{{success, queries.events}};
    for (unsigned i = 0; i < 12; ++i) { result[2+i] = Bits(state.world[i]); result[14+i] = Bits(state.view[i]); }
    result[26] = Bits(state.lightness);
    for (unsigned i = 0; i < 3; ++i) result[27+i] = Bits(state.color[i]);
    result[30] = row[1]; result[31] = row[2];
    return result;
}
} // namespace

#ifndef NATIVE_SHADOW_LOCATION_BULK
int main() {
    try {
        unsigned index = 0;
        for (const auto &fixture : NativeShadowLocationFixtures::Cases) {
            const auto actual = RunCase(fixture.input);
            for (unsigned i = 0; i < actual.size(); ++i) if (actual[i] != fixture.output[i]) {
                std::cerr << "Shadow location case " << index << ", word " << i << ": " << actual[i]
                          << " != " << fixture.output[i] << '\n'; return 1;
            }
            ++index;
        }
        std::cout << index << " original world-shadow location/attenuation/color fixtures passed\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
