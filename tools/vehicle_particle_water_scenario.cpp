#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

#include "app/embed/embed_internal.h"

using namespace foreverviewer::embed;
namespace sandbox = forevervalidator::experimental;

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    auto assets = forevervalidator::OpenInstalledPackDirectory(argv[1]);
    if (!assets) return 3;
    sandbox::PhysicsSandboxOptions options;
    options.timelineMode = sandbox::PhysicsSandboxTimelineMode::Canonical;
    options.simulationHorizonMs = 20000u;
    auto created = sandbox::CreatePhysicsSandbox(std::move(assets).Value(), options);
    if (!created) return 4;
    auto session = std::move(created).Value();
    std::ifstream stream(argv[2], std::ios::binary);
    const std::vector<std::uint8_t> challenge((std::istreambuf_iterator<char>(stream)), {});
    auto loaded = session.LoadScenario({reinterpret_cast<const std::byte *>(challenge.data()),
                                       challenge.size()}, {argv[2]});
    if (!loaded) { std::cerr << loaded.Error().diagnostic << '\n'; return 5; }
    auto initial = session.CaptureState();
    auto base = session.ReadInputs();
    if (!initial || !base) return 6;
    for (int brakeAt = 1000; brakeAt <= 9000; brakeAt += 250) {
        if (!session.RestoreState(initial.Value())) return 7;
        auto inputs = base.Value();
        std::vector<ControlEvent> controls{{0, Control::Accelerate, 1},
                {brakeAt, Control::Accelerate, 0}, {brakeAt, Control::Brake, 1}};
        for (const auto &control : controls) {
            sandbox::PhysicsSandboxInputEvent event;
            event.timeMs = control.timeMs;
            event.action = control.control == Control::Accelerate
                    ? sandbox::PhysicsSandboxInputAction::Accelerate
                    : sandbox::PhysicsSandboxInputAction::Brake;
            event.value.kind = sandbox::PhysicsSandboxInputValueKind::Switch;
            event.value.switchState = control.value
                    ? sandbox::PhysicsSandboxSwitchState::Pressed
                    : sandbox::PhysicsSandboxSwitchState::Released;
            inputs.push_back(event);
        }
        std::stable_sort(inputs.begin(), inputs.end(), [](const auto &a, const auto &b) {
            return a.timeMs < b.timeMs;
        });
        if (!session.ReplaceInputs(inputs)) return 8;
        detail::GhostRecord ghost;
        detail::AppendGhostSample(loaded.Value(), true, false, &ghost.samples);
        bool impact = false;
        unsigned captureAt = 0;
        for (unsigned tick = 0; tick < 1800; ++tick) {
            auto next = session.AdvanceTicks(1);
            if (!next) return 9;
            const auto &state = next.Value();
            if ((state.timeMs + 10) % 100 == 0)
                detail::AppendGhostSample(state, false, false, &ghost.samples);
            if (state.car.waterSplashEventCounter > 1u && !impact) {
                impact = true;
                captureAt = state.timeMs + 100;
                std::cout << "brakeAt=" << brakeAt << " impactAt=" << state.timeMs
                          << " captureAt=" << captureAt << " position="
                          << state.car.position.x << ',' << state.car.position.y << ','
                          << state.car.position.z << '\n';
            }
            if ((impact && state.timeMs >= captureAt + 500) || state.raceCompleted) {
                ghost.endMs = state.timeMs;
                break;
            }
        }
        if (impact) {
            std::vector<std::uint8_t> replay;
            std::string error;
            if (!detail::WriteReplayFile(challenge, ghost, controls,
                    {"Particle audit", "particle-audit"}, &replay, &error)) {
                std::cerr << error << '\n'; return 10;
            }
            std::ofstream output(argv[3], std::ios::binary);
            output.write(reinterpret_cast<const char *>(replay.data()), replay.size());
            return output ? 0 : 11;
        }
    }
    return 12;
}
