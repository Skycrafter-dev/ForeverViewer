#include "app/viewer/native_world_shader_constants.h"

#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_water_coordinates.h"
#include "app/viewer/native_world_fixed_state.h"
#include "engine/rendering/native_shader_transform.h"
#include "engine/rendering/native_directional_flare.h"
#include "engine/rendering/native_water_fog.h"

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace foreverviewer {
namespace {
using namespace NativeFloat;
using Pose = NativeVisualTransform::Pose;
using Rows = std::array<std::array<float, 4>, 4>;
using NativeShaderTransform::Inverse;
using NativeShaderTransform::Transform;
using NativeShaderTransform::LightProjection;
constexpr Pose Identity{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};

void WritePose(Rows &rows, const Pose &pose) {
    for (std::size_t row = 0; row < 3; ++row)
        rows[row] = {pose[row * 3], pose[row * 3 + 1], pose[row * 3 + 2], pose[9 + row]};
}

// 009ab890 has three products, not a four-term homogeneous matrix product.
std::array<float, 4> LeftMultiply(const Pose &pose, const std::array<float, 4> &vector) {
    std::array<float, 4> result;
    for (std::size_t column = 0; column < 3; ++column)
        result[column] = static_cast<float>(Add(Add(Multiply(pose[column], vector[0]),
                Multiply(pose[3 + column], vector[1])), Multiply(pose[6 + column], vector[2])));
    result[3] = static_cast<float>(Add(Add(Add(Multiply(pose[10], vector[1]),
            Multiply(pose[9], vector[0])), Multiply(pose[11], vector[2])), vector[3]));
    return result;
}

// GmIso3::SetMult (008f43f0) stores the two translation dot products before
// adding the parent translation. Keep the two native compositions separate.
std::array<float, 6> ComposeXY(const std::array<float, 6> &local, const std::array<float, 6> &parent) {
    std::array<float, 6> result;
    for (std::size_t row = 0; row < 2; ++row) for (std::size_t column = 0; column < 2; ++column)
        result[row * 2 + column] = static_cast<float>(Add(Multiply(parent[row * 2], local[column]),
                Multiply(parent[row * 2 + 1], local[2 + column])));
    result[4] = static_cast<float>(Add(Multiply(parent[1], local[5]), Multiply(local[4], parent[0])));
    result[5] = static_cast<float>(Add(Multiply(parent[2], local[4]), Multiply(parent[3], local[5])));
    result[4] = static_cast<float>(Add(result[4], parent[4]));
    result[5] = static_cast<float>(Add(parent[5], result[5]));
    return result;
}

double Unsigned(std::uint32_t value) {
    // Native fild is signed; its unsigned correction is a PC24 addition.
    return value <= 0x7fffffffu ? value : Add(static_cast<double>(value) - 4294967296.0, 4294967296.0);
}

float Saturate(float value) {
    // GmFunc::Saturate returns positive zero for -0 and unordered inputs.
    return value > 0.0f ? (value >= 1.0f ? 1.0f : value) : 0.0f;
}

} // namespace

NativeWorldShaderConstants::NativeWorldShaderConstants(const NativeWorldShaderInputs &inputs)
    : inputs_(inputs), inverse_(Inverse(inputs.world)),
      visualProjection_(NativeVisualTransform::Project(inputs.modelView, inputs.projection)),
      eyeInVisual_(Transform(inverse_, inputs.eye, true)) {}

bool NativeWorldShaderConstants::PlaneProjection(bool reflection, Pose &result) const {
    result = Identity;
    for (const auto &sampler : inputs_.samplers) {
        if (((sampler.bitmapFlags >> 8u) & 0xffu) != 4u) continue;
        if (!sampler.plane) return false;
        const auto &plane = *sampler.plane;
        if (plane.kind != 8u && (plane.kind != 2u || reflection != bool(plane.flags & 2u))) continue;
        result = {};
        if (reflection && !plane.isWater) {
            std::copy(plane.environmentProjection.begin(), plane.environmentProjection.end(), result.begin());
        } else if (plane.flags & 8u) {
            std::copy(plane.directionProjection.begin(), plane.directionProjection.end(), result.begin());
        } else {
            NativeWaterCamera camera;
            camera.world = plane.camera;
            const auto rows = NativeWaterDirectionProjection(camera, plane.frustum, 0);
            for (std::size_t row = 0; row < 3; ++row)
                std::copy_n(rows.begin() + row * 4, 3, result.begin() + row * 3);
        }
        return true;
    }
    return true;
}

bool NativeWorldShaderConstants::TextureProjection(std::uint32_t usage, Pose &result) const {
    const auto *selected = Sampler(usage);
    if (!selected) return false;
    const auto &sampler = *selected;
    const auto mode = sampler.uvState & 0xffu;
    result = Identity;
    static const bool traceTexgen = std::getenv("FOREVERVIEWER_TRACE_TEXGEN") != nullptr;
    if (traceTexgen)
        std::fprintf(stderr, "texgen usage=%u mode=%u bitmapFlags=%08x plane=%d kind=%u image=%ux%u\n", usage, mode,
                sampler.bitmapFlags, sampler.plane ? 1 : 0, sampler.plane ? sampler.plane->kind : 0u,
                sampler.image ? sampler.image->width : 0u, sampler.image ? sampler.image->height : 0u);
    switch (mode) {
    case 3:
        result = NativeVisualTransform::Compose(inputs_.world, {1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
        break;
    case 4:
        result = NativeVisualTransform::Compose(inputs_.world, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0});
        break;
    case 7:
    case 9:
        result = inputs_.world;
        result[9] = result[10] = result[11] = 0;
        if (!(sampler.bitmapFlags & 0x80000u) || (sampler.image && sampler.image->kind != 5u))
            result = NativeVisualTransform::Compose(result, {0.5f, 0, 0, 0, 0.5f, 0, 0, 0, 1, 0.5f, 0.5f, 0});
        break;
    case 12:
        result = NativeVisualTransform::Compose(inputs_.world, inputs_.worldToClouds);
        break;
    case 16: {
        if (!sampler.image || !sampler.image->width || !sampler.image->height) return false;
        const auto projection = inputs_.screenProjection
                ? NativeVisualTransform::Project(inputs_.modelView, *inputs_.screenProjection) : visualProjection_;
        const auto rows = NativeScreenTextureProjection(projection, sampler.image->width,
                sampler.image->height, inputs_.viewportFlags, sampler.bitmapFlags54);
        for (std::size_t row = 0; row < 3; ++row) {
            std::copy_n(rows[row].begin(), 3, result.begin() + row * 3);
            result[9 + row] = rows[row][3];
        }
        break;
    }
    case 17:
        if (!inputs_.lights.empty()) result = LightProjection(inputs_.world, inputs_.lights[0].world, true);
        break;
    case 21:
    case 22:
        if (((sampler.bitmapFlags >> 8u) & 0xffu) == 4u && !sampler.plane) return false;
        if (((sampler.bitmapFlags >> 8u) & 0xffu) == 4u && sampler.plane && sampler.plane->kind == 2u) {
            const auto projection = NativeVisualTransform::Project(inputs_.world, sampler.plane->projection);
            for (std::size_t row = 0; row < 3; ++row) for (std::size_t column = 0; column < 4; ++column) {
                const float w = projection[12 + column];
                const float difference = row < 2 ? static_cast<float>(Add(w, -projection[row * 4 + column])) : w;
                const float value = row < 2 ? static_cast<float>(Multiply(difference, 0.5)) : w;
                result[column < 3 ? row * 3 + column : 9 + row] = value;
            }
        }
        break;
    case 23: {
        float height = inputs_.eye[1];
        if (inputs_.activeWaterHeight) height = static_cast<float>(Add(height, -*inputs_.activeWaterHeight));
        else if (inputs_.bounds)
            height = static_cast<float>(Add(height, -Transform(inputs_.world, inputs_.bounds->center, true)[1]));
        const float scale = static_cast<float>(Divide(1.0, std::max(0.001f, height)));
        const Pose projection{scale, 0, 0, 0, 0, scale, 0, 0, 0,
                static_cast<float>(Multiply(inputs_.eye[0], -scale)),
                static_cast<float>(Multiply(-scale, inputs_.eye[2])), 0};
        result = NativeVisualTransform::Compose(inputs_.world, projection);
        break;
    }
    default: break;
    }
    if (sampler.xy) {
        const auto &xy = *sampler.xy;
        result = NativeVisualTransform::Compose(result, {xy[0], xy[1], 0, xy[2], xy[3], 0, 0, 0, 1, xy[4], xy[5], 0});
    }
    if (mode == 4 && inputs_.rebaseTerrain && !(sampler.flags & 0x78u)) {
        const float u = static_cast<float>(Add(Add(Multiply(result[0], eyeInVisual_[0]),
                Multiply(result[1], eyeInVisual_[1])), Multiply(result[2], eyeInVisual_[2])));
        // 009bc9f7 adds X+Y, then 009bc9ff adds Z before the floor.
        const float v = static_cast<float>(Add(Add(Multiply(result[3], eyeInVisual_[0]),
                Multiply(result[4], eyeInVisual_[1])), Multiply(result[5], eyeInVisual_[2])));
        const float shiftedU = static_cast<float>(Add(result[9], u));
        const float shiftedV = static_cast<float>(Add(result[10], v));
        result[9] = static_cast<float>(Add(result[9], -std::floor(shiftedU)));
        result[10] = static_cast<float>(Add(result[10], -std::floor(shiftedV)));
    }
    return true;
}

const NativeWorldShaderSampler *NativeWorldShaderConstants::Sampler(std::uint32_t usage) const {
    if (usage >= inputs_.samplers.size() ||
            inputs_.precedingSamplers >= inputs_.samplers.size() - usage) return nullptr;
    return &inputs_.samplers[inputs_.precedingSamplers + usage];
}

bool NativeWorldShaderConstants::Evaluate(std::uint32_t definition, std::uint32_t usage, Rows &result) const {
    const auto &in = inputs_;
    auto &value = result[0];
    value = {0, 0, 0, 1};
    const auto vector = [&](const std::array<float, 3> &v) { value = {v[0], v[1], v[2], 1}; };
    const auto *light = usage < in.lights.size() ? &in.lights[usage] : nullptr;
    switch (definition) {
    case 0:
        for (std::size_t row = 0; row < 4; ++row)
            std::copy_n(visualProjection_.begin() + row * 4, 4, result[row].begin());
        break;
    case 4: WritePose(result, in.modelView); break;
    case 5: WritePose(result, in.world); break;
    case 7: value = {in.modelView[6], in.modelView[7], in.modelView[8], in.modelView[11]}; break;
    case 9: value = LeftMultiply(in.modelView, in.cameraZ01Custom); break;
    case 25:
    case 28: {
        Pose projection;
        if (!PlaneProjection(definition == 25, projection)) return false;
        WritePose(result, projection);
        break;
    }
    case 32:
        WritePose(result, in.rasterization.texCoordToRaster && in.rasterization.texCoordCount >= 2u &&
                in.rasterization.declarationType == 32u ? *in.rasterization.texCoordToRaster : Identity);
        break;
    case 35: vector(eyeInVisual_); break;
    case 36: vector(in.eye); break;
    case 39:
        result[1] = value;
        if (in.bounds) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float minimum = static_cast<float>(Add(in.bounds->center[axis], -in.bounds->halfExtent[axis]));
                const float maximum = static_cast<float>(Add(in.bounds->center[axis], in.bounds->halfExtent[axis]));
                value[axis] = static_cast<float>(Divide(1.0, Add(maximum, -minimum)));
                result[1][axis] = static_cast<float>(Multiply(minimum, -value[axis]));
            }
            result[1][3] = 0;
        }
        break;
    case 40:
    case 41:
    case 42: {
        const bool depth = in.waterDepth && in.waterDepth->bitmapKind == 4u && in.waterDepth->renderKind == 2u;
        const auto water = in.activeWaterPlane.value_or(NativeWorldShaderInputs::WaterPlane{});
        const auto constants = NativeWaterFog::Load(in.activeWaterPlane.has_value(),
                water.position, water.normal, water.fraction,
                depth ? std::optional<std::array<float, 2>>{{in.waterDepth->maximum, in.waterDepth->offset}}
                      : std::nullopt);
        value = definition == 40u ? constants.plane
                : definition == 41u ? constants.fractionPlane : constants.depth;
        break;
    }
    case 43: value = in.ambient; break;
    case 46: if (light) vector(light->rgb); break;
    case 47:
        if (light) {
            if (!light->flare) return false;
            vector(NativeDirectionalFlare::Color(light->flare->baseRgb, light->flare->parameter));
        }
        break;
    case 48: if (light) vector(light->doubleSidedRgb); break;
    case 51:
    case 53:
        value[0] = 1;
        if (light) {
            std::array<float, 3> direction{light->world[2], light->world[5], light->world[8]};
            if (definition == 51) {
                direction = NativeShaderTransform::Normalize(Transform(inverse_, direction, false));
            }
            vector(direction);
        }
        break;
    case 55: WritePose(result, light ? LightProjection(in.world, light->world, false) : Identity); break;
    case 111: {
        const auto height = in.fixedState ? in.fixedState->FogHeight() :
                std::optional<std::array<float, 2>>{{in.fog.heightScale, in.fog.heightTranslation}};
        if (!height) return false;
        value = {in.world[3], in.world[4], in.world[5], in.world[10]};
        for (auto &component : value) component = static_cast<float>(Multiply(component, (*height)[0]));
        value[3] = static_cast<float>(Add((*height)[1], value[3]));
        break;
    }
    case 112: vector(in.time); break;
    case 115:
        value = {static_cast<float>(Divide(Unsigned(in.alphaReference), 255.0)),
                static_cast<float>(Divide(Unsigned(in.alphaReference + 2u), 255.0)),
                static_cast<float>(Divide(Unsigned(in.alphaReference - 2u), 255.0)), 1};
        break;
    case 118:
    case 119: {
        if (usage >= in.shadows.size()) return false;
        const auto &shadow = in.shadows[usage];
        if (!shadow) {
            for (std::size_t row = 0; row < 4; ++row) {
                result[row] = {};
                result[row][row] = 1;
            }
        } else if ((shadow->flags & 0x8000u) && (in.keeperFlags & 0x400000u)) {
            if (!in.renderTargetSize || !(*in.renderTargetSize)[0] || !(*in.renderTargetSize)[1]) return false;
            const auto projection = in.screenProjection
                    ? NativeVisualTransform::Project(in.modelView, *in.screenProjection) : visualProjection_;
            for (std::size_t row = 0; row < 2; ++row) {
                const float scale = static_cast<float>(Add(Divide(1.0, Unsigned((*in.renderTargetSize)[row])), 1.0));
                for (std::size_t column = 0; column < 4; ++column) {
                    const float w = static_cast<float>(Multiply(scale, projection[12 + column]));
                    const float shifted = static_cast<float>(Add(w, row ? -projection[4 + column] : projection[column]));
                    result[row][column] = static_cast<float>(Multiply(shifted, 0.5));
                }
            }
            result[2] = {};
            std::copy_n(projection.begin() + 12, 4, result[3].begin());
        } else {
            const auto projection = NativeVisualTransform::Project(in.modelView, shadow->cameraProjection);
            for (std::size_t row = 0; row < 4; ++row)
                std::copy_n(projection.begin() + row * 4, 4, result[row].begin());
        }
        break;
    }
    case 125:
        value = in.shadowBias ? std::array<float, 4>{(*in.shadowBias)[0],
                static_cast<float>(Multiply((*in.shadowBias)[1], 1.5)), 0, 1}
                : std::array<float, 4>{0.00001f, 1, 0, 1};
        break;
    case 126: vector(in.ambientOcclusionMidGray.value_or(std::array<float, 3>{0.5f, 0.5f, 0.5f})); break;
    case 136:
        value = {1, 0, 0, 1};
        if (in.subVisualWeight) {
            const float weight = static_cast<float>(Divide(*in.subVisualWeight, 255.0));
            value = {static_cast<float>(Add(1.0, -weight)), weight, 0, 1};
        }
        break;
    case 137:
        if (in.fog.enabled) {
            if (in.fog.mode == 1u || in.fog.mode == 2u) {
                const float logTwo = static_cast<float>(std::log(2.0));
                const float inverseLogTwo = static_cast<float>(Divide(1.0, logTwo));
                const float scale = static_cast<float>(Multiply(-in.fog.density, inverseLogTwo));
                for (std::size_t axis = 0; axis < 3; ++axis)
                    value[axis] = static_cast<float>(Multiply(scale, in.modelView[6 + axis]));
                value[3] = static_cast<float>(Multiply(scale, in.modelView[11]));
            } else if (in.fog.mode == 3u) {
                for (std::size_t axis = 0; axis < 3; ++axis)
                    value[axis] = static_cast<float>(Multiply(-in.fog.inverseSpan, in.modelView[6 + axis]));
                value[3] = static_cast<float>(Multiply(in.fog.inverseSpan, Add(in.fog.end, -in.modelView[11])));
            } else return false;
        }
        break;
    case 140: {
        const float nearZ = in.orthographic ? static_cast<float>(Add(in.frustum[2], -in.frustum[5])) : in.frustum[2];
        const float farZ = in.orthographic ? static_cast<float>(Add(in.frustum[2], in.frustum[5])) : in.frustum[5];
        const float scale = static_cast<float>(Divide(1.0, Add(farZ, -nearZ)));
        value = {scale, static_cast<float>(Multiply(scale, -nearZ)), 0, 1};
        break;
    }
    case 149:
    case 150:
    case 154:
    case 155: {
        const auto *sampler = Sampler(usage);
        if (!sampler) return false;
        std::optional<std::array<float, 6>> xy = sampler->xy;
        // 009bcba3 compares the low byte, not the full packed state word.
        if ((sampler->uvState & 0xffu) == 13u && sampler->image) {
            const auto &image = *sampler->image;
            if (!image.width || !image.height) return false;
            const float sign = (sampler->bitmapFlags54 & 0x400u) ? -1.0f : 1.0f;
            const float translation = (sampler->bitmapFlags54 & 0x400u) ? 1.0f : 0.0f;
            if (xy) {
                const float width = static_cast<float>(Unsigned(image.width)), height = static_cast<float>(Unsigned(image.height));
                xy = ComposeXY(ComposeXY({width, 0, 0, height, 0, 0}, *xy),
                        {static_cast<float>(Divide(1.0, width)), 0, 0,
                         static_cast<float>(Divide(sign, height)), 0, translation});
            } else {
                xy = std::array<float, 6>{1, 0, 0, sign,
                        static_cast<float>(Divide(0.5, Unsigned(image.width))),
                        static_cast<float>(Add(Divide(0.5, Unsigned(image.height)), translation))};
            }
        }
        result[0] = {1, 0, 0, 0};
        result[1] = {0, 1, 0, 0};
        result[2] = {0, 0, 1, 0};
        if (sampler->matrix) for (std::size_t row = 0; row < 3; ++row)
            std::copy_n(sampler->matrix->begin() + row * 4, 4, result[row].begin());
        if (xy) {
            result[0] = {(*xy)[0], (*xy)[1], 0, (*xy)[4]};
            result[1] = {(*xy)[2], (*xy)[3], 0, (*xy)[5]};
        }
        break;
    }
    case 152:
    case 153:
    case 156:
    case 157: {
        Pose projection;
        if (!TextureProjection(usage, projection)) return false;
        WritePose(result, projection);
        break;
    }
    case 158:
    case 159:
    case 160:
    case 161:
    case 162: {
        const auto *sampler = Sampler(usage);
        if (!sampler || !sampler->deviceImageSize) return false;
        const auto &size = *sampler->deviceImageSize;
        if (!size[0] || !size[1]) return false;
        const double width = Unsigned(size[0]), height = Unsigned(size[1]);
        if (definition == 158) value = {static_cast<float>(Divide(0.5, width)), static_cast<float>(Divide(0.5, height)), 0, 1};
        if (definition == 159) value[0] = static_cast<float>(Divide(1.0, width));
        if (definition == 160) value[1] = static_cast<float>(Divide(1.0, height));
        if (definition == 161) {
            const float x = static_cast<float>(Divide(0.5, width)), y = static_cast<float>(Divide(0.5, height));
            value = {-x, -y, -y, x};
            result[1] = {-x, y, y, x};
        }
        if (definition == 162) value = {static_cast<float>(width), static_cast<float>(height), 0.5f, 1};
        break;
    }
    case 164: value = in.dayTime; break;
    case 165: value = in.localDayTime; break;
    case 170: value = {in.prelightScaleTranslation[0], in.prelightScaleTranslation[1], 0, 1}; break;
    case 171:
        value = {1, 1, 1, 1};
        if (in.mip) {
            if (in.mip->farDepths.empty()) return false;
            const float alpha = std::clamp(static_cast<float>(Add(1.0, -Divide(in.mip->depth, in.mip->farDepths[0]))), 0.0f, 1.0f);
            value = {alpha, alpha, alpha, 1};
        }
        break;
    case 172:
        value = {0, std::numeric_limits<float>::max(), 1, 1};
        if (in.mip) {
            if (in.mip->level >= in.mip->farDepths.size()) return false;
            const float halfHeight = static_cast<float>(Multiply(Add(in.frustum[4], -in.frustum[1]), 0.5));
            const float scale = static_cast<float>(Divide(1.0, halfHeight));
            value[0] = static_cast<float>(Multiply(scale, in.mip->level ? in.mip->farDepths[in.mip->level - 1] : 0));
            value[1] = static_cast<float>(Multiply(scale, in.mip->farDepths[in.mip->level]));
        }
        break;
    case 173:
    case 174:
        value = definition == 173 ? std::array<float, 4>{0, 1, 1, 0} : std::array<float, 4>{1, 1, 1, 0};
        if (in.underwaterBlend) {
            const float blend = *in.underwaterBlend;
            const float doubled = static_cast<float>(Add(blend, blend));
            const float shifted = static_cast<float>(Add(doubled, -1.0));
            const float fade = Saturate(std::abs(shifted));
            value = definition == 173
                    ? std::array<float, 4>{Saturate(blend), fade,
                        Saturate(static_cast<float>(Add(1.0, -doubled))), Saturate(shifted)}
                    : std::array<float, 4>{fade, fade, fade, Saturate(blend)};
        }
        break;
    case 175: value = in.cloudsMin; break;
    case 176: value = in.cloudsMax; break;
    case 177: {
        const float farZ = in.orthographic ? static_cast<float>(Add(in.frustum[2], in.frustum[5])) : in.frustum[5];
        const float start = static_cast<float>(Multiply(in.cloudsOpacityStart, farZ));
        const float scale = static_cast<float>(Divide(1.0, Add(farZ, -start)));
        for (std::size_t axis = 0; axis < 3; ++axis)
            value[axis] = static_cast<float>(Multiply(-scale, in.modelView[6 + axis]));
        value[3] = static_cast<float>(Multiply(Add(farZ, -in.modelView[11]), scale));
        break;
    }
    case 179: {
        const auto *sampler = Sampler(usage);
        if (!sampler || ((sampler->bitmapFlags >> 8u) & 0xffu) != 4u ||
                !sampler->lightOcclusion || sampler->lightOcclusion->renderKind != 11u) return false;
        const auto rows = NativeCloudLightOcc::ProjectionRows(in.world, sampler->lightOcclusion->projection);
        std::copy(rows.begin(), rows.end(), result.begin());
        break;
    }
    case 181:
        if (!in.material) return false;
        if ((in.material->flags & 3u) == 1u) vector(in.material->ambient);
        break;
    case 182:
        if (!in.material) return false;
        if ((in.material->flags & 12u) == 4u) value = in.material->diffuse;
        break;
    case 184:
        if (!in.material) return false;
        if ((in.material->flags & 0x60u) == 0x20u) vector(in.material->emissive);
        break;
    case 187:
        result[0] = {1, 0, 0, 0};
        result[1] = {0, 1, 0, 0};
        if (in.lightGen) for (std::size_t row = 0; row < 2; ++row)
            std::copy_n(in.lightGen->begin() + row * 4, 4, result[row].begin());
        break;
    // 0xbc: the mood's (scale A, translation A, scale D, 1).
    case 188: value = {in.prelightScale[0], in.prelightScale[3], in.prelightScale[1], 1}; break;
    case 189: value = in.prelightScale; break;
    case 194: value = LeftMultiply(in.modelView, in.lightFromMapCameraToWhite); break;
    case 196: value = in.lightFromMapScaleADTranslationDA; break;
    case 200: value = in.turboRoulette; break;
    case 205:
        if (!in.rasterSize || !(*in.rasterSize)[0] || !(*in.rasterSize)[1]) return false;
        value = {static_cast<float>(Unsigned((*in.rasterSize)[0])), static_cast<float>(Unsigned((*in.rasterSize)[1])), 0, 0};
        value[2] = static_cast<float>(Divide(1.0, value[0]));
        value[3] = static_cast<float>(Divide(1.0, value[1]));
        break;
    default: return false;
    }
    return true;
}

// The corpus light set's constants: the integer loader (009b87c4) writes
// (min(count, N), 0, 1, 0) for LightNBallCount (83-85) and LightNSpotCount
// (95-97); GPU_LoadCstFloats 0x56-0x5e and 0x62-0x6d write the N slots of
// the balls (fade, rgb + 1/r^2, position, r^2) and spots (the same, then
// direction, cos outer), positions and directions into the visual's space.
// Only slot N - 1 is scaled by its fade (0055ef00).
bool NativeWorldShaderConstants::LocalLights(std::uint32_t definition, NativeAuthoredWords *destination,
        std::size_t count) const {
    const auto words = [&](std::size_t index, const std::array<float, 4> &value) {
        std::memcpy(&destination[index], value.data(), sizeof(NativeAuthoredWords));
    };
    const auto counts = [&](std::size_t lights, std::uint32_t slots) {
        const NativeAuthoredWords value{static_cast<std::uint32_t>(std::min<std::size_t>(lights, slots)), 0u, 1u, 0u};
        destination[0] = value;
    };
    if (definition <= 85u) {
        if (count != 1u) return false;
        counts(inputs_.balls.size(), 2u << (definition - 83u));
        return true;
    }
    if (definition >= 95u && definition <= 97u) {
        if (count != 1u) return false;
        counts(inputs_.spots.size(), 2u << (definition - 95u));
        return true;
    }
    const bool spot = definition >= 98u;
    const std::uint32_t first = spot ? 98u : 86u;
    const std::uint32_t group = (definition - first) / 3u;  // whole, rgb, position[, direction]
    const std::uint32_t slots = 2u << ((definition - first) % 3u);
    const std::uint32_t perLight = group == 0u ? (spot ? 3u : 2u) : 1u;
    if (count != slots * perLight) return false;
    const auto &lights = spot ? inputs_.spots : inputs_.balls;
    std::size_t out = 0;
    for (std::uint32_t slot = 0; slot < slots; ++slot) {
        const NativeWorldShaderLocalLight light = slot < lights.size() ? lights[slot] : NativeWorldShaderLocalLight{};
        auto rgb = light.rgbInverseRadius2;
        if (slot + 1u == slots)
            for (auto &component : rgb) component = light.fade * component;
        const auto position = Transform(inverse_, light.position, true);
        const auto direction = Transform(inverse_, light.direction, false);
        if (group == 0u || group == 1u) words(out++, rgb);
        if (group == 0u || group == 2u) words(out++, {position[0], position[1], position[2], light.positionW});
        if (spot && (group == 0u || group == 3u)) words(out++, {direction[0], direction[1], direction[2], light.cosOuter});
    }
    return true;
}

bool NativeWorldShaderConstants::operator()(const NativeAuthoredValueRequest &request,
        NativeAuthoredWords *destination, std::size_t count) const {
    if (request.parameter || !request.sampler.empty() || !destination)
        return false;
    const auto &registry = NativeAuthoredBuiltinRegistry();
    auto definition = request.definition;
    if (definition == UINT32_MAX) {
        const auto found = std::find_if(registry.begin(), registry.end(),
                [&](const auto &entry) { return entry.name == request.name; });
        definition = static_cast<std::uint32_t>(found - registry.begin());
    }
    if (definition >= registry.size() || registry[definition].name != request.name ||
            count != registry[definition].registers || request.bank != registry[definition].bank) return false;
    if (count > 4 && !(definition >= 83u && definition <= 109u)) return false;
    if (registry[definition].fixedRegister != UINT32_MAX)
        return inputs_.fixedState && (*inputs_.fixedState)(request, destination, count);
    if (definition >= 83u && definition <= 109u) return LocalLights(definition, destination, count);
    if (request.bank != AuthoredConstantBank::Float) return false;
    Rows result{};
    if (!Evaluate(definition, request.usage, result)) return false;
    std::memcpy(destination, result.data(), count * sizeof(NativeAuthoredWords));
    return true;
}

} // namespace foreverviewer
