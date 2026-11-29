#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    auto assets = forevervalidator::OpenInstalledPackDirectory(argv[1]);
    if (!assets) return 3;
    auto created = forevervalidator::experimental::CreatePhysicsSandbox(std::move(assets).Value());
    if (!created) return 4;
    auto session = std::move(created).Value();
    std::ifstream replay(argv[2], std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(replay)), {});
    auto loaded = session.LoadReplay({reinterpret_cast<const std::byte *>(bytes.data()), bytes.size()}, {argv[2]});
    if (!loaded) return 5;
    bool wasActive = false;
    bool wasGrass = false;
    for (unsigned t = 0; t < 60000; t += 10) {
        auto result = session.AdvanceTicks(1);
        if (!result) return 6;
        const auto &s = result.Value();
        bool grass = false;
        for (const auto &w : s.car.wheelVisuals) grass |= w.contactMaterialId == 2u;
        if (grass != wasGrass) {
            std::cout << s.timeMs << " grass=" << grass << '\n';
            wasGrass = grass;
        }
        if (s.car.continuousWaterSplashActive != wasActive || s.car.waterSplashEventCounter > 1u) {
            std::cout << s.timeMs << " active=" << s.car.continuousWaterSplashActive
                      << " intensity=" << s.car.waterSplashVisualIntensity
                      << " event=" << s.car.waterSplashEventCounter
                      << " waterY=" << s.car.continuousWaterSplashPosition.y
                      << " position=" << s.car.position.x << ',' << s.car.position.y << ',' << s.car.position.z << '\n';
            if (s.car.continuousWaterSplashActive && wasActive) return 0;
        }
        wasActive = s.car.continuousWaterSplashActive;
        if (s.raceCompleted) break;
    }
}
