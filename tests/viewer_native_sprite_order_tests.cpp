#include "app/viewer/native_sprite_order.h"
#include "fixtures/native_sprite_order_fixtures.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

namespace S = foreverviewer::NativeSpriteOrder;
namespace F = NativeSpriteOrderFixtures;

float Real(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

void TestDepth() {
    for (const auto &row : F::Depth) {
        NativeVisualTransform::Pose view;
        std::transform(row.begin(), row.begin() + 12, view.begin(), Real);
        const auto key = S::Key(S::Initialize(view), {Real(row[12]), Real(row[13]), Real(row[14])});
        std::uint32_t bits;
        std::memcpy(&bits, &key, sizeof bits);
        if (bits != row[15]) throw std::runtime_error("native sprite depth word differs");
    }
}

void TestStatefulRadix() {
    S::RadixSort sorter;
    for (const auto &row : F::Radix) {
        const auto count = row[0];
        if (row[1]) sorter = S::RadixSort{};
        std::vector<float> keys(count);
        std::transform(row.begin() + 2, row.begin() + 2 + count, keys.begin(), Real);
        const auto &order = sorter.Sort(keys.data(), count);
        if (!std::equal(order.begin(), order.begin() + count, row.begin() + 2 + count)) {
            throw std::runtime_error("native stateful radix permutation differs");
        }
        const auto saved = order;
        if (sorter.Sort(nullptr, 32) != saved || sorter.Sort(keys.data(), 0) != saved) {
            throw std::runtime_error("empty sort must retain previous permutation");
        }
    }
}

void TestPassIntegration(const char *path) {
    std::ifstream file(path);
    const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    for (const auto *required : {
            "const auto &order = spriteOrder_.Sort(keys.data(), keys.size());",
            "sortSpriteMesh(mesh, sourceMesh, visualModelView, instance.dynamicCloud);",
            "sortSpriteMesh(mesh, sourceMesh, modelView, instance->dynamicCloud);",
            "const bool sortPoints = dynamicCloud || (sourceMesh.spriteFlags & 0x10u) != 0u;"}) {
        if (source.find(required) == std::string::npos) {
            throw std::runtime_error("prepared sprite pass lost native sort integration");
        }
    }
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("renderer source path required");
        TestDepth();
        TestStatefulRadix();
        TestPassIntegration(argv[1]);
        std::cout << "Native sprite depth and stateful radix fixtures pass.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
