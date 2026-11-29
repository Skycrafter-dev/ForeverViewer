#include "app/viewer/native_deferred_prepass_scene.h"
#include "fixtures/native_deferred_scene_fixtures.h"

#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
template<typename T> void Load(T &value, const std::uint32_t *words) {
    std::memcpy(&value, words, sizeof value);
}
template<typename T> void Hash(std::uint64_t &hash, const T &value) {
    const auto *bytes = reinterpret_cast<const unsigned char *>(&value);
    for (std::size_t i = 0; i < sizeof value; ++i) hash = (hash ^ bytes[i]) * 0x100000001b3ull;
}
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
} // namespace

int main() {
    try {
        unsigned cases = 0;
        for (const auto &fixture : NativeDeferredSceneFixtures::Cases) {
            const auto *raw = NativeDeferredSceneFixtures::Inputs + fixture.offset;
            NativeDeferredPrepassScenePass pass;
            Load(pass.view, raw + 24); Load(pass.activeProjection, raw + 36);
            Load(pass.frustum, raw + 6); pass.orthographic = raw[3] != 0;
            NativeWorldObjectVisual visual;
            if (raw[4]) { visual.world.emplace(); Load(*visual.world, raw + 12); }
            visual.localTransforms.resize(raw[5]);
            for (std::size_t i = 0; i < raw[5]; ++i) Load(visual.localTransforms[i], raw + 52 + i * 12);
            const auto location = BuildNativeWorldVisualLocation(visual, pass.view);
            const auto constants = BuildNativeDeferredPrepassSceneConstants(visual, pass, raw[0], raw[1], raw[2]);
            Check(location && constants, "Qualified retained prepass location rejected");
            std::uint64_t hash = 0xcbf29ce484222325ull;
            Hash(hash, location->world); Hash(hash, location->modelView);
            Hash(hash, constants->vertex); Hash(hash, constants->pixel.registers);
            const std::uint32_t count = constants->pixel.count; Hash(hash, count);
            if (hash != fixture.expected) {
                std::cerr << "Native prepass fixture " << cases << " differs\n";
                throw std::runtime_error("Retained prepass constants differ from original executable");
            }
            ++cases;
        }
        NativeWorldObjectVisual unlocated;
        unlocated.localTransforms.emplace_back();
        Check(!BuildNativeDeferredPrepassSceneConstants(unlocated, {}, false, false, 0),
              "Unlocated tree path was accepted");
        std::cout << cases << " original-executable retained scene, depth and face-normal constant fixtures.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
