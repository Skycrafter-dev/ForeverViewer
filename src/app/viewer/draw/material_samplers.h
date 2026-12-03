#pragma once

// A material's bitmap samplers by name: which carry color, normals,
// specular or self-illumination, the order a material's color samplers are
// preferred in, and how strongly an environment sampler reflects.

#include <string>

namespace foreverviewer {

inline bool IsColorSampler(const std::string &sampler) {
    return sampler == "Advert" ||
            sampler == "Glow" ||
            sampler.find("Diffuse") != std::string::npos ||
            sampler.find("Blend") != std::string::npos ||
            sampler.find("Color") != std::string::npos ||
            sampler.find("Base") != std::string::npos ||
            sampler.find("Detail") != std::string::npos ||
            sampler == "Clouds";
}

inline int SamplerPriority(const std::string &sampler) {
    if (sampler == "Advert") return 550;
    if (sampler == "Glow") return 525;
    if (sampler.find("Diffuse") != std::string::npos) return 500;
    if (sampler.find("Blend") != std::string::npos) return 450;
    if (sampler.find("Base") != std::string::npos) return 400;
    if (sampler.find("Detail") != std::string::npos) return 350;
    if (sampler.find("Color") != std::string::npos) return 300;
    if (sampler.find("Light") != std::string::npos) return 100;
    if (sampler.find("Occlusion") != std::string::npos) return 50;
    if (sampler.find("Normal") != std::string::npos ||
        sampler.find("Bump") != std::string::npos ||
        sampler.find("Spec") != std::string::npos ||
        sampler.find("Reflec") != std::string::npos ||
        sampler.find("Refrac") != std::string::npos) {
        return -1;
    }
    return 200;
}

inline bool IsNormalSampler(const std::string &sampler) {
    return sampler.find("Normal") != std::string::npos ||
            sampler.find("Bump") != std::string::npos;
}

inline bool IsSpecularSampler(const std::string &sampler) {
    return sampler.find("Specular") != std::string::npos ||
            sampler.find("Gloss") != std::string::npos;
}

inline bool IsSelfIllumSampler(const std::string &sampler) {
    return sampler.find("SelfIllum") != std::string::npos ||
            sampler.find("Glow") != std::string::npos;
}

inline float EnvironmentSamplerStrength(const std::string &sampler) {
    if (sampler.find("EnvCubic") != std::string::npos ||
        sampler.find("EnvCube") != std::string::npos ||
        sampler.find("CubeReflect") != std::string::npos) {
        return 0.55f;
    }
    if (sampler.find("Reflect") != std::string::npos) {
        return 0.12f;
    }
    if (sampler.find("Cube") != std::string::npos ||
        sampler.find("Hemi") != std::string::npos) {
        return 0.08f;
    }
    return 0.0f;
}

}  // namespace foreverviewer
