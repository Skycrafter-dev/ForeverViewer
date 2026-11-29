#include "app/viewer/native_shadow_texture_pool.h"
#include "fixtures/native_shadow_texture_pool_fixtures.h"
#include "fixtures/native_shadow_target_fixtures.h"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

struct Backend {
    struct Resource {
        NativeFloatingShadowBitmap bitmap;
        unsigned references = 0;
    };
    std::vector<Resource> resources{Resource{}};
    unsigned validations = 0, created = 0;
    bool validateSuccess = false;
    const NativeFloatingShadowBitmap &Describe(unsigned id) const { return resources.at(id).bitmap; }
    void AddRef(unsigned id) { ++resources.at(id).references; }
    void Release(unsigned id) {
        Check(resources.at(id).references != 0, "Released an unowned shadow bitmap");
        --resources.at(id).references;
    }
    unsigned Create(const NativeFloatingShadowTextureRequest &request) {
        ++created;
        Resource resource;
        resource.bitmap.width = request.width;
        resource.bitmap.height = request.height;
        resource.bitmap.precision = request.precision;
        resource.bitmap.cascadeIndex = 0;
        resources.push_back(resource);
        return static_cast<unsigned>(resources.size() - 1u);
    }
    bool Validate(unsigned id) {
        ++validations;
        if (validateSuccess) resources.at(id).bitmap.hasKeeper = true;
        return validateSuccess;
    }
    void Stamp(unsigned id, bool cached, std::int32_t cascade) {
        auto &bitmap = resources.at(id).bitmap;
        Check(bitmap.hasKeeper, "Stamped a missing shadow keeper");
        bitmap.cachedCascade = cached;
        bitmap.cascadeIndex = cascade;
    }
};

std::array<std::uint32_t, 32> RunCase(const std::array<std::uint32_t, 38> &row) {
    Backend backend;
    backend.validateSuccess = row[9] != 0;
    NativeFloatingShadowTexturePool pool;
    for (unsigned i = 0; i < row[1] + row[2]; ++i) {
        Backend::Resource resource;
        resource.references = 1;
        resource.bitmap.cascadeIndex = 0;
        if (i < row[1]) {
            const auto *r = row.data() + 10u + i * 7u;
            resource.bitmap = {r[0], r[1], r[2], r[3] & 255u,
                static_cast<NativeShadowTexturePrecision>((r[3] >> 16u) & 3u),
                r[4] != 0u, r[5] != 0u, static_cast<std::int32_t>(r[6])};
            pool.unused.push_back(i + 1u);
        }
        backend.resources.push_back(resource);
    }
    std::uint32_t bitmap = row[2] ? row[1] + 1u : 0u, groupFlags = row[8];
    const NativeFloatingShadowTextureRequest request{row[3], row[4],
        static_cast<NativeShadowTexturePrecision>(row[5]), row[6] != 0u,
        static_cast<std::int32_t>(row[7])};
    bool success = true;
    if (row[0]) FreeNativeFloatingShadowTexture(pool, backend, bitmap);
    else success = AllocateNativeFloatingShadowTexture(pool, backend, request, bitmap, groupFlags);
    std::array<std::uint32_t, 32> result{success, bitmap, groupFlags, static_cast<unsigned>(pool.unused.size())};
    for (unsigned i = 0; i < pool.unused.size(); ++i) result[4u+i] = pool.unused[i];
    result[10] = static_cast<unsigned>(backend.resources.size() - 1u);
    result[11] = backend.validations;
    for (unsigned i = 1; i < backend.resources.size(); ++i) {
        const auto &resource = backend.resources[i];
        result[11u+i] = resource.references;
        result[19u+i] = static_cast<std::uint32_t>(resource.bitmap.cascadeIndex);
        result[28] |= static_cast<unsigned>(resource.bitmap.hasKeeper) << (i - 1u);
        result[29] |= static_cast<unsigned>(resource.bitmap.cachedCascade) << (i - 1u);
    }
    result[30] = backend.created;
    return result;
}
} // namespace

int main() {
    try {
        for (const auto &fixture : NativeShadowTexturePoolFixtures::Cases)
            Check(RunCase(fixture.input) == fixture.output, "Native floating shadow pool state differs");
        for (const auto &fixture : NativeShadowTargetFixtures::Cases) {
            struct Targets {
                struct TargetState { unsigned stencilBits = 0; } state;
                bool success = false;
                unsigned after = 0, calls = 0;
                bool Set(unsigned color, bool shareBaseDepth) {
                    Check(color == 1u && shareBaseDepth, "Floating shadow did not request borrowed base depth");
                    ++calls; state.stencilBits = after;
                    return success;
                }
                const TargetState &State() const { return state; }
            } targets{{fixture[2]}, fixture[1] != 0u, fixture[3], 0};
            unsigned clearFlags = 0xa5;
            const bool bound = BindNativeFloatingShadowTarget(targets, fixture[0], clearFlags);
            Check(bound == fixture[4] && clearFlags == fixture[5] && targets.calls == fixture[6],
                  "Native floating shadow bind/clear feedback differs");
        }
        Backend backend;
        NativeFloatingShadowTexturePool pool;
        unsigned bitmap = 0;
        FreeNativeFloatingShadowTexture(pool, backend, bitmap);
        Check(pool.unused.empty() && backend.resources.size() == 1, "Null shadow slot entered the free list");
        std::cout << NativeShadowTexturePoolFixtures::Cases.size()
                  << " native floating shadow allocation/free fixtures and 64 target transitions passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
