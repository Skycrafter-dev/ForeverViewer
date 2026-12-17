// A crowd's lens flares (see crowd.h): every car flares the lights the
// ghost car flares (the local car's flared lights, at the car's pose), as
// UpdateFlares and DrawFlares flare the ghost car's: per car and light its
// state kept from frame to frame (visible, a query made, its intensity).
//
// Where UpdateFlares queries (after the ghost car's): FlareStep reads each
// entry's last query (the frame before's: the query wheel's, waited for),
// tests the light at the car's pose (range, facing, frustum, a source above
// 0.01: a brake light's from the car's brake input) and makes its query
// point; the points are drawn as the ghost car's (CDx9FlareOcc: one depth
// tested point that writes depth, in entry order), each marking its entry
// when its pixel passes; FlareFinish (on the first flare frame reading the
// queries just made) moves each intensity and makes its paint. Where
// DrawFlares paints (before the ghost car's), every entry with a paint is a
// camera-facing quad (as DrawFlareQuad makes its corners) of the vehicle
// flare image times its colour, added.

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/crowd/crowd_kernels.h"
#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/renderer_flares.h"
#include "app/viewer/vehicle_flare_composition.h"

#include <glm/gtc/type_ptr.hpp>

#include <cstdio>

namespace foreverviewer {

using namespace crowd;
namespace K = crowd_kernels;

namespace {

// The query points: each entry's point (none: outside the clip volume), its
// pixel marking the entry when it passes the depth test.
constexpr const char *QueryVertex = R"glsl(#version 450
layout(std430) buffer Flares { uint f[]; };
uniform mat4 uProjection;
uniform vec2 uInverseViewport;
uniform uvec4 uFlare;  // -, queries' word, -, results' word
layout(location = 0) flat out uint vEntry;
void main() {
    uint e = uint(gl_VertexIndex);
    vEntry = e;
    uint o = uFlare.y + e * 5u;
    if (f[o + 4u] == 0u) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    } else {
        // (vehicle_flare_occlusion.vert's.)
        gl_Position = uProjection * vec4(uintBitsToFloat(f[o]), uintBitsToFloat(f[o + 1u]), uintBitsToFloat(f[o + 2u]), 1.0);
        gl_Position.xy += vec2(uInverseViewport.x, -uInverseViewport.y) * gl_Position.w * (63.0 / 64.0);
    }
    gl_PointSize = 1.0;
}
)glsl";
constexpr const char *QueryFragment = R"glsl(#version 450
layout(early_fragment_tests) in;
layout(std430) buffer Flares { uint f[]; };
uniform uvec4 uFlare;
layout(location = 0) flat in uint vEntry;
layout(location = 0) out vec4 fragColor;
void main() {
    atomicOr(f[uFlare.w + (vEntry >> 5u)], 1u << (vEntry & 31u));
    fragColor = vec4(0.0);
}
)glsl";

// The paints: per entry a quad (DrawFlareQuad's corners and order), the
// image times its colour (D3D's texture x diffuse).
constexpr const char *PaintVertex = R"glsl(#version 450
layout(std430) readonly buffer Flares { uint f[]; };
uniform mat4 uViewProjection;
uniform vec3 uRight;
uniform vec3 uUp;
uniform vec4 uSizes[2];  // per light its flare size
uniform uvec4 uFlare;    // lights, -, paints' word, -
layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vUv;
void main() {
    uint e = uint(gl_InstanceIndex);
    uint o = uFlare.z + e * 4u;
    uint color = f[o + 3u];
    const vec4 corners[4] = vec4[4](vec4(-1.0, -1.0, 0.0, 1.0), vec4(1.0, -1.0, 1.0, 1.0), vec4(1.0, 1.0, 1.0, 0.0),
                                    vec4(-1.0, 1.0, 0.0, 0.0));
    const uint order[6] = uint[6](0u, 1u, 2u, 0u, 2u, 3u);
    vec4 corner = corners[order[gl_VertexIndex]];
    if (color == 0u) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColor = vec4(0.0);
        vUv = vec2(0.0);
        return;
    }
    uint light = e % uFlare.x;
    float size = uSizes[light >> 2u][light & 3u];
    vec3 center = vec3(uintBitsToFloat(f[o]), uintBitsToFloat(f[o + 1u]), uintBitsToFloat(f[o + 2u]));
    precise vec3 position = center + (uRight * corner.x + uUp * corner.y) * size;
    gl_Position = uViewProjection * vec4(position, 1.0);
    vColor = vec4(float((color >> 16u) & 255u), float((color >> 8u) & 255u), float(color & 255u), 255.0) / 255.0;
    vUv = corner.zw;
}
)glsl";
constexpr const char *PaintFragment = R"glsl(#version 450
uniform sampler2D uTexture;
layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUv;
layout(location = 0) out vec4 fragColor;
void main() {
    fragColor = texture(uTexture, vUv) * vColor;
}
)glsl";

}  // namespace

void Renderer::CrowdFlares(vk::DrawState &ds, const FlareFrame &frame, float delta, bool first) {
    const FrameContext &context = frame.context;
    if (!crowd_ || !crowd_->culled || crowd_->failed || crowd_->work == 0u) return;
    Crowd &c = *crowd_;
    c.flarePainted = false;
    if (!crowdOptions_.flares) return;
    // The car's flared lights (as UpdateFlares picks the ghost car's: the
    // local car's light records, which the cars only take their places
    // and kinds from). Each car keeps its own flare states, so its lights
    // flare whether or not the local car is shown: TMUF's replay viewer,
    // which has no local car, flares its ghosts.
    c.flareLights.clear();
    for (std::size_t index = 0u; index < scene_->lights.size(); ++index) {
        const auto &light = scene_->lights[index];
        if (!light.visible || !light.lensFlareEnabled || (light.nightOnly && !mood_.isNight) || !light.dynamicVehicle ||
            light.dynamicVehicleIndex != 0u || light.lodLevel != context.activeVehicleLod ||
            !context.mips.BindingsActive(light.mipBindings) || (light.flags & 0x10u) == 0u || !(light.flareSize > 0.0f))
            continue;
        c.flareLights.push_back(static_cast<std::uint32_t>(index));
    }
    if (c.flareLights.empty()) return;
    if (c.flareLights.size() > 8u) {
        if (!c.flareSaid) std::fprintf(stderr, "crowd: the cars' flares are not drawn: the car flares %zu lights (8 at most)\n",
                                       c.flareLights.size());
        c.flareSaid = true;
        return;
    }
    const std::uint32_t lights = static_cast<std::uint32_t>(c.flareLights.size());
    const std::uint32_t entries = c.carCount * lights;
    // (The buffer: made again, every state put out, for other lights.)
    if (c.flareWords == 0u || c.flareEntries != entries) {
        if (c.flareWords != 0u) gpu_->DestroyBuffer(c.flareWords);
        c.flareEntries = entries;
        c.flareQueryWord = entries * 2u;
        c.flarePaintWord = c.flareQueryWord + entries * 5u;
        c.flareResultWord = c.flarePaintWord + entries * 4u;
        const std::vector<std::uint32_t> zeros(static_cast<std::size_t>(c.flareResultWord) + (entries + 31u) / 32u, 0u);
        c.flareWords = gpu_->CreateBuffer(zeros.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          vk::MemoryUse::Device, zeros.data());
        c.flareFrames = 0u;
    }
    if (!c.flareQuery) {
        std::string error;
        c.flareQuery = BuildGlslProgram(*gpu_, QueryVertex, QueryFragment, "crowd flare queries", &error);
        if (c.flareQuery) c.flarePaint = BuildGlslProgram(*gpu_, PaintVertex, PaintFragment, "crowd flare paints", &error);
        if (!c.flareQuery || !c.flarePaint) {
            if (!c.flareSaid) std::fprintf(stderr, "crowd: the cars' flares are not drawn: %s\n", error.c_str());
            c.flareSaid = true;
            c.flareQuery.reset();
            return;
        }
    }
    // The cameras (as UpdateFlares and DrawFlares take a vehicle light's).
    const bool presented = vehicle_.flarePresentation.Value().has_value();
    const bool vehicleCamera = context.raceVehicleCamera != nullptr;
    const glm::mat4 clip = presented ? frame.values.flareViewProjection
                                     : vehicleCamera ? context.vehicleCamera.viewProjection : context.camera.viewProjection;
    const glm::vec3 eye = presented ? frame.values.flareCameraPosition
                                    : vehicleCamera ? context.vehicleCamera.position : context.camera.position;
    const bool sceneFlare = presented || !vehicleCamera;
    const glm::mat4 &queryView = sceneFlare ? context.camera.view : context.vehicleCamera.view;
    const glm::mat4 &queryProjection = sceneFlare ? context.camera.projection : context.vehicleCamera.projection;
    const float queryFar = sceneFlare ? context.camera.farDistance : context.vehicleCamera.farDistance;
    std::array<float, 32u> positions{}, directions{}, limits{}, colors{};
    for (std::uint32_t k = 0u; k < lights; ++k) {
        const auto &light = scene_->lights[c.flareLights[k]];
        const bool spot = light.type == forevervalidator::experimental::PhysicsSandboxRenderLightType::Spot;
        positions[k * 4u] = light.position.x;
        positions[k * 4u + 1u] = light.position.y;
        positions[k * 4u + 2u] = light.position.z;
        positions[k * 4u + 3u] = static_cast<float>((spot ? 1u : 0u) | (light.vehicleBrakeInput ? 2u : 0u));
        directions[k * 4u] = light.direction.x;
        directions[k * 4u + 1u] = light.direction.y;
        directions[k * 4u + 2u] = light.direction.z;
        directions[k * 4u + 3u] = light.flareFacingCosine;
        limits[k * 4u] = light.flareMaximumDistance;
        limits[k * 4u + 1u] = light.flareZBias;
        limits[k * 4u + 2u] = light.intensity * light.flareIntensity;
        limits[k * 4u + 3u] = light.flareSize;
        colors[k * 4u] = light.baseColor.x;
        colors[k * 4u + 1u] = light.baseColor.y;
        colors[k * 4u + 2u] = light.baseColor.z;
    }
    const auto setFlare = [&](vk::Program &program) {
        vk::DrawState &values = *c.kernels->values;
        CrowdValues(program, 0u);
        values.SetFloats(program.Uniform("uFlarePosition"), positions.data(), 4u, 8u);
        values.SetFloats(program.Uniform("uFlareDirection"), directions.data(), 4u, 8u);
        values.SetFloats(program.Uniform("uFlareLimit"), limits.data(), 4u, 8u);
        values.SetFloats(program.Uniform("uFlareColor"), colors.data(), 4u, 8u);
        values.SetMatrix4(program.Uniform("uFlareClip"), glm::value_ptr(clip));
        values.SetMatrix4(program.Uniform("uFlareView"), glm::value_ptr(queryView));
        values.Set(program.Uniform("uFlareEye"), eye.x, eye.y, eye.z, mood_.vehicleRearRunningLightEnabled ? 1.0f : 0.0f);
        values.Set(program.Uniform("uFlare"), static_cast<int>(lights), static_cast<int>(c.flareQueryWord),
                   static_cast<int>(c.flarePaintWord), static_cast<int>(c.flareResultWord));
        values.StorageBuffer(5u, c.flareWords);
    };
    // The step, the results put out, the points, the finish.
    {
        VkCommandBuffer commands = gpu_->Outside();
        Barrier(commands, DrawStages, DrawAccess, ComputeStages, ComputeAccess);
        setFlare(*c.kernels->flareStep);
        CrowdDispatch(*c.kernels->flareStep, entries, 0u, true);
        commands = gpu_->Outside();
        Barrier(commands, ComputeStages, ComputeAccess, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(commands, gpu_->Handle(c.flareWords), c.flareResultWord * 4ull, ((entries + 31u) / 32u) * 4ull, 0u);
        Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, DrawStages, DrawAccess);
    }
    {
        const auto saved = ds.Save();
        const vk::Program &program = *c.flareQuery;
        ds.UseProgram(&program);
        ds.SetMatrix4(program.Uniform("uProjection"), glm::value_ptr(queryProjection), 1, false);
        ds.Set(program.Uniform("uInverseViewport"), 1.0f / static_cast<float>(context.width),
               1.0f / static_cast<float>(context.height));
        ds.Set(program.Uniform("uFlare"), 0, static_cast<int>(c.flareQueryWord), 0, static_cast<int>(c.flareResultWord));
        ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("Flares")), c.flareWords);
        ds.Vertices().Clear();
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_POINT_LIST);
        ds.Draw(entries);
        ds.Restore(saved);
    }
    {
        Barrier(gpu_->Outside(), DrawStages, DrawAccess, ComputeStages, ComputeAccess);
        vk::Program &program = *c.kernels->flareFinish;
        setFlare(program);
        vk::DrawState &values = *c.kernels->values;
        values.Set(program.Uniform("uFlareTime"), delta, first ? 1.0f : 0.0f, queryFar, 0.0f);
        values.SetMatrix4(program.Uniform("uFlareDepthView"), glm::value_ptr(queryView));
        // (The paint's camera: DrawFlares' for a vehicle light, the same.)
        values.Set(program.Uniform("uFlarePaintEye"), eye.x, eye.y, eye.z, 0.0f);
        CrowdDispatch(program, entries, 0u, true);
        Barrier(gpu_->Outside(), ComputeStages, ComputeAccess, DrawStages, DrawAccess);
    }
    ++c.flareFrames;
    c.flarePainted = true;
    c.flarePaintClip = clip;
    c.flarePaintRight = presented ? frame.values.flareCameraRight
                                  : vehicleCamera ? context.vehicleCamera.right : context.camera.right;
    c.flarePaintUp = presented ? frame.values.flareCameraUp : vehicleCamera ? context.vehicleCamera.up : context.camera.up;
}

void Renderer::CrowdPaintFlares(vk::DrawState &ds) {
    if (!crowd_ || !crowd_->flarePainted || !crowd_->flarePaint) return;
    Crowd &c = *crowd_;
    const vk::Program &program = *c.flarePaint;
    const auto saved = ds.Save();
    ds.UseProgram(&program);
    ds.SetMatrix4(program.Uniform("uViewProjection"), glm::value_ptr(c.flarePaintClip), 1, false);
    ds.SetFloats(program.Uniform("uRight"), glm::value_ptr(c.flarePaintRight), 3u, 1);
    ds.SetFloats(program.Uniform("uUp"), glm::value_ptr(c.flarePaintUp), 3u, 1);
    std::array<float, 8u> sizes{};
    for (std::size_t k = 0u; k < c.flareLights.size(); ++k) sizes[k] = scene_->lights[c.flareLights[k]].flareSize;
    ds.SetFloats(program.Uniform("uSizes"), sizes.data(), 4u, 2u);
    ds.Set(program.Uniform("uFlare"), static_cast<int>(c.flareLights.size()), 0, static_cast<int>(c.flarePaintWord), 0);
    ds.SetTexture(program.Uniform("uTexture"), vehicleFlare_.texture);
    ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("Flares")), c.flareWords);
    ds.Vertices().Clear();
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.Draw(6u, 0u, c.flareEntries, 0u);
    ds.Restore(saved);
}

}  // namespace foreverviewer
