// Renderer::noDiscardFlag_ sets uNoDiscard (a specialised constant gating
// every discard of world.frag) where no discard can fire, and the occluder
// pre-pass draws those draws without their fragment stage
// (DrawState::DepthOnly). Both are exact only while world.frag, under the
// flag's constants, can do nothing but write colour: no discard, no depth,
// stencil-reference or sample-mask export, no storage or image writes.
// This test pins the shader's discards (and the absence of the rest): when
// one changes, re-derive the flag.
// Derivation used: the rewritten fragment stage specialised per
// uMaterialMode with uAlphaCompare = 6 and uDebugInstance, uWaterFogPass,
// uSprite false, then spirv-opt -O; only modes 22 and 23 keep a discard.

#include "world_frag.h"

#include <cstdio>
#include <string>
#include <vector>

int main() {
    const std::string source = WorldFragmentShaderSource;
    std::vector<std::string> discards;
    std::size_t start = 0u;
    while (start < source.size()) {
        std::size_t end = source.find('\n', start);
        if (end == std::string::npos) end = source.size();
        std::string line = source.substr(start, end - start);
        start = end + 1u;
        const std::size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        line = line.substr(first);
        if (line.rfind("//", 0) == 0) continue;
        if (line.find("discard") != std::string::npos) discards.push_back(line);
    }
    // Each with the condition the rule relies on, and gated by uNoDiscard.
    const std::vector<std::string> expected = {
            "if (uNoDiscard == 0) discard;",                                                         // uDebugInstance
            "if ((result.a <= 0.0) && uNoDiscard == 0) discard;",                                    // mode 22
            "if ((skirt.a <= 0.0) && uNoDiscard == 0) discard;",                                     // mode 23
            "if (uMaterialMode == 15 && !alphaComparePasses(diffuse.a) && uNoDiscard == 0) discard;", // alpha test
            "if ((!alphaComparePasses(diffuse.a)) && uNoDiscard == 0) discard;",                     // alpha test
            "if ((!alphaComparePasses(diffuse.a)) && uNoDiscard == 0) discard;",                     // alpha test
            "if ((!alphaComparePasses(outputAlpha)) && uNoDiscard == 0) discard;",                   // alpha test
            "if ((uMaterialMode == 36 && !worldAlphaPasses) && uNoDiscard == 0) discard;",           // alpha test
            "if ((uMaterialMode == 5 && !worldAlphaPasses) && uNoDiscard == 0) discard;",            // alpha test
            "if ((!alphaComparePasses(diffuse.a)) && uNoDiscard == 0) discard;",                     // alpha test
            "if (uNoDiscard == 0) discard;",                                                         // alpha test or uSprite
            "texture(uTexture, vWaterFogAlphaUv).a < 0.5) && uNoDiscard == 0) discard;",             // uWaterFogPass
    };
    int failures = 0;
    if (discards != expected) {
        std::fprintf(stderr, "world.frag's discards changed; re-derive Renderer::noDiscardFlag_. Now:\n");
        for (const std::string &line : discards) std::fprintf(stderr, "  %s\n", line.c_str());
        ++failures;
    }
    for (const char *word : {"gl_FragDepth", "gl_SampleMask", "gl_FragStencilRef", "imageStore", "atomic"}) {
        if (source.find(word) != std::string::npos) {
            std::fprintf(stderr, "world.frag uses %s; re-derive Renderer::noDiscardFlag_\n", word);
            ++failures;
        }
    }
    // alphaComparePasses must pass everything for ALWAYS (6), NaN included.
    if (source.find("if (isnan(quantizedAlpha)) return uAlphaCompare == 4 || uAlphaCompare == 6;") == std::string::npos ||
        source.find("    return true;\n}") == std::string::npos) {
        std::fprintf(stderr, "alphaComparePasses changed; re-derive Renderer::noDiscardFlag_\n");
        ++failures;
    }
    std::printf("%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
