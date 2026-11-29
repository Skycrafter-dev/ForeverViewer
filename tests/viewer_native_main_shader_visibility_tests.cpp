#include "app/viewer/native_main_shader_visibility.h"
#include "fixtures/native_main_shader_visibility_fixtures.h"

#include <cstdint>
#include <iostream>

int main() {
    using foreverviewer::NativeMainShaderCategoryRejected;
    using namespace native_main_shader_visibility_fixtures;
    std::uint64_t hash = 14695981039346656037ull;
    for (std::uint32_t id = 0; id < 65536u; ++id) {
        const auto rejected = NativeMainShaderCategoryRejected(id);
        hash = (hash ^ static_cast<std::uint8_t>(rejected)) * 1099511628211ull;
        if (NativeMainShaderCategoryRejected(id | 0xabcd0000u) != rejected) return 1;
    }
    if (hash != nativeRejectionHash) return 2;
    for (const auto &fixture : capturedCalls) {
        if (NativeMainShaderCategoryRejected(fixture.visibleId) != fixture.rejected) return 3;
    }
    // These bits depend on the camera/shadow path and are deliberately not
    // rejected by the common-category predicate.
    if (NativeMainShaderCategoryRejected(0x4021u)) return 4;
    if (!NativeMainShaderCategoryRejected(9u)) return 5;
    // GrassMarkFenceIntens is an auxiliary-category visual, not a main-color
    // MIN pass. The ordinary GrassMarkGround visual is admitted.
    if (!NativeMainShaderCategoryRejected(0x809u) ||
        NativeMainShaderCategoryRejected(1u)) return 6;
    std::cout << "All 65536 shader IDs match the original native common-category gate.\n";
    return 0;
}
