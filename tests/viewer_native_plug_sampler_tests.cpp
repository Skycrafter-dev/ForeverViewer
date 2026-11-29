#include "app/viewer/native_plug_sampler.h"
#include "fixtures/native_plug_sampler_fixtures.h"

#include <cstring>
#include <iostream>

namespace {
float Float(std::uint32_t word) { float value; std::memcpy(&value, &word, 4); return value; }
std::uint32_t Bits(float value) { std::uint32_t word; std::memcpy(&word, &value, 4); return word; }
}

int main() {
    using namespace foreverviewer;
    for (const auto &fixture : NativePlugSamplerFixtures::Cases) {
        const auto &in = fixture.input;
        NativePlugSamplerBinding binding;
        binding.flags = in[0]; binding.hasMips = (in[1] & 8u) != 0;
        binding.bias = Float(in[2]); binding.capabilities.minimumLodBias = Float(in[3]);
        binding.capabilities.lodBias = (in[4] & 0x2000u) != 0;
        binding.width = in[5]; binding.height = in[6];
        if (in[7]) binding.parentMip = NativePlugSamplerTreeMip{Float(in[8]), Float(in[9])};
        std::copy_n(in.begin() + 10, 4, binding.capabilities.magnification.begin());
        std::copy_n(in.begin() + 14, 4, binding.capabilities.minification.begin());
        std::copy_n(in.begin() + 18, 4, binding.capabilities.mip.begin());
        binding.inherited = {{in[23], in[24], in[25]}, in[26], in[27], in[28], in[29], Float(in[30]),
            in[31], in[32], in[33], in[34], in[35]};
        const auto state = BuildNativePlugSamplerState(binding);
        const std::array<std::uint32_t, 15> actual{in[22], state.address[0], state.address[1], state.address[2],
            state.borderColor, state.magnification, state.minification, state.mip, Bits(state.lodBias),
            state.minimumMipLevel, state.maximumAnisotropy, state.srgbTexture, state.elementIndex,
            state.displacementMapOffset, 0xe6u | (binding.capabilities.lodBias ? 0x100u : 0u)};
        if (actual != fixture.expected) {
            std::cerr << "Original plug sampler or inherited state differs\n";
            return 1;
        }
    }
    std::cout << NativePlugSamplerFixtures::Cases.size() << " original sampler states and tree-LOD biases match exactly.\n";
}
