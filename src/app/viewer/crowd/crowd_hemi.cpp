// The crowd's hemisphere specular (see crowd.h's Crowd::Hemi): every listed
// car's own, as the local car's (RenderVehicleHemisphere).
//
// The local car's hemisphere is its cell (half the HemiSpec target's side)
// of that target, cleared black: the sun's pass, then a pass for each of
// the scene's hemisphere lights within its specular radius of the car's
// hemisphere center (32 at most), each adding the light's packed colour
// and attenuation by the cell's normals, in a basis from the scene camera
// to the car. A crowd car's is the same in its block of the crowd's
// texture (a texel of black around the cell, as the local car's texture
// holds around its cell: its other cells, and the wrap): its basis and
// lights found on the GPU (List, with the CPU's arithmetic), then per pass
// one instanced draw over the listed cars (a car with fewer lights draws
// nothing). Its draws sample its block through GbxHemiWorldToEye (its
// basis) and GbxHemiWorldToEye_MapHemiSpec (its block's place), made per
// car by the values kernel.
//
// The texture has a block per listed car (as many as the lists held a few
// frames ago, rounded up to a power of two; 1024 to begin with), and block
// 0 the local car's. Its cells are the local car's size while it holds
// them in 256 MB (about 3,900 cars at 128 texels); for more cars, half as
// large as often as needed, down to 16 texels (about 200,000 cars). Cars
// past that take block 0 (the local car's hemisphere), and it is said.

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/crowd/crowd_glsl.h"
#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/vehicle/vehicle_frame.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace foreverviewer {

using namespace crowd;

namespace {

// Words per light in the table, per car in the words; the words' passes'
// commands and cars' first words.
constexpr std::uint32_t LightWords = 16u, MaximumLights = 32u;
constexpr std::uint32_t CommandWord = 4u, CarWord = crowd_glsl::HemiFirstCarWord;
static_assert(CarWord == CommandWord + (MaximumLights + 1u) * 4u && crowd_glsl::HemiCarWords == 12u + MaximumLights * 8u);
constexpr std::uint64_t TextureBytes = 256ull << 20u;

// Per listed car: its hemisphere center, basis and lights.
const std::string &ListSource() {
    static const std::string source = std::string(crowd_glsl::Math) + R"glsl(
layout(std430, binding = 5) buffer Hemi { uint h[]; };
layout(std430, binding = 7) readonly buffer Lights { uint g[]; };
uniform uvec4 uHemi;    // lights, cars' room, the blocks' first word, the listed cars' blocks' word
uniform vec4 uCenter;   // the hemisphere's center in the car's frame
uniform vec4 uLocal;    // the local car's hemisphere center (block 0's)
uniform vec4 uCamera;   // the scene camera's position
uniform vec4 uUp;       // its up
float G(uint at) { return uintBitsToFloat(g[at]); }
vec3 G3(uint at) { return vec3(G(at), G(at + 1u), G(at + 2u)); }
// glm's normalize (v * (1 / sqrt(dot))) and cross.
vec3 Normalize(vec3 v) {
    precise float d = (v.x * v.x + v.y * v.y) + v.z * v.z;
    float scale = fvDivRn(1.0, fvSqrtRn(d));
    precise vec3 r = v * scale;
    return r;
}
vec3 Cross(vec3 a, vec3 b) {
    precise vec3 r = vec3(a.y * b.z - b.y * a.z, a.z * b.x - b.z * a.x, a.x * b.y - b.x * a.y);
    return r;
}
void main() {
    // (Block 0: the local car's; the others: the listed cars the camera's
    // rays met, in the order they come, each its block's number at the
    // listed cars' blocks' word (0: none, the local car's).)
    uint listed = Id();
    if (listed > w[0]) return;
    uint slot = 0u;
    vec4 center = vec4(uLocal.xyz, 1.0);
    if (listed != 0u) {
        uint s = listed - 1u;
        // (Every listed car: one whose glass alone shows, all its clusters
        // inside other cars, reflects with its own too.)
        uint block = atomicAdd(h[1], 1u) + 1u;
        if (block > uHemi.y) block = 0u;
        h[uHemi.w + s] = block;
        if (block == 0u) return;
        slot = block;
        uint car, level; vec3 p; vec4 q;
        Listed(s, car, level, p, q);
        // (VehicleFrame's: the pose's matrix times the center, glm's.)
        mat4 pose = fvCarModel(p, q, mat4(1.0));
        precise vec4 posed = (pose[0] * uCenter.x + pose[1] * uCenter.y) + (pose[2] * uCenter.z + pose[3]);
        center = posed;
    }
    // NativeVehicleHemiWorldToEye.
    precise vec3 toCar = center.xyz - uCamera.xyz;
    vec3 forward = Normalize(toCar);
    vec3 right = Cross(uUp.xyz, forward);
    precise float rightSquared = (right.x * right.x + right.y * right.y) + right.z * right.z;
    right = rightSquared < 1.0e-8 ? vec3(1.0, 0.0, 0.0) : Normalize(right);
    vec3 up = Normalize(Cross(forward, right));
    uint o = uHemi.z + slot * 268u;
    vec3 basis[3] = vec3[3](right, up, forward);
    for (uint r = 0u; r < 3u; ++r)
        for (uint k = 0u; k < 3u; ++k) h[o + 1u + r * 3u + k] = floatBitsToUint(basis[r][k]);
    // RenderVehicleHemisphere's lights.
    uint count = 0u;
    for (uint i = 0u; i < uHemi.x && count < 32u; ++i) {
        uint t = i * 16u;
        precise vec3 delta = G3(t) - center.xyz;
        precise float distanceSquared = (delta.x * delta.x + delta.y * delta.y) + delta.z * delta.z;
        float radiusSquared = G(t + 3u);
        if (!(distanceSquared >= 0.001) || distanceSquared > radiusSquared) continue;
        float length_ = fvSqrtRn(distanceSquared);
        vec3 direction = vec3(fvDivRn(delta.x, length_), fvDivRn(delta.y, length_), fvDivRn(delta.z, length_));
        precise float attenuation = 1.0 - fvDivRn(distanceSquared, radiusSquared);
        if (g[t + 7u] != 0u) {
            vec3 lightDirection = G3(t + 4u);
            precise float coneDot = (direction.x * -lightDirection.x + direction.y * -lightDirection.y) +
                    direction.z * -lightDirection.z;
            float outer = G(t + 8u), inner = G(t + 9u);
            if (coneDot < outer) continue;
            if (coneDot < inner) {
                precise float above = coneDot - outer;
                float cone = fvDivRn(above, G(t + 11u));
                precise float faded = attenuation * pow(cone, G(t + 10u));
                attenuation = faded;
            }
        }
        if (attenuation < 0.001) continue;
        precise vec3 colour = clamp(G3(t + 12u) * attenuation, vec3(0.0), vec3(1.0));
        // (TexRender_HemiAddQuad's GxBGRAColor: truncated to bytes.)
        precise vec4 scaled = floor(clamp(vec4(colour, attenuation), vec4(0.0), vec4(1.0)) * 255.0);
        uint e = o + 12u + count * 8u;
        for (uint k = 0u; k < 4u; ++k) h[e + k] = floatBitsToUint(fvDivRn(scaled[k], 255.0));
        for (uint k = 0u; k < 3u; ++k) h[e + 4u + k] = floatBitsToUint(direction[k]);
        ++count;
    }
    h[o] = count;
    atomicMax(h[0], count);
}
)glsl";
    return source;
}

// Per pass its draw command: every block (the local car's and the listed
// cars' the room holds) where some car has that many lights (the sun's
// pass: always).
constexpr const char *Commands = R"glsl(
layout(std430, binding = 5) buffer Hemi { uint h[]; };
uniform uvec4 uHemi;  // -, cars' room, -, the commands' word
void main() {
    uint pass = Id();
    if (pass > 32u) return;
    uint o = uHemi.w + pass * 4u;
    h[o] = 6u;
    h[o + 1u] = pass == 0u || pass <= h[0] ? min(h[1], uHemi.y) + 1u : 0u;
    h[o + 2u] = 0u;
    h[o + 3u] = 0u;
}
)glsl";

// A pass of a listed car (the instance) into its cell, as hemi.vert and
// hemi.frag draw the local car's: a quad over the cell, its coordinates
// into the normals as the local car's full-cell triangle's.
constexpr const char *DrawVertex = R"glsl(#version 450
layout(std430) readonly buffer Hemi { uint h[]; };
uniform uvec4 uPass;        // the pass (0: the sun), the cars' first word, blocks a row
uniform vec4 uAtlas;        // the cell's side, the texture's width and height, 1 / the local target's side
uniform vec4 uSunColor;     // the sun's packed colour and attenuation
uniform vec4 uSunDirection;
layout(location = 0) out vec2 vUv;
layout(location = 1) flat out vec4 vColor;
layout(location = 2) flat out vec3 vDirection;
layout(location = 3) flat out vec3 vRight;
layout(location = 4) flat out vec3 vUp;
layout(location = 5) flat out vec3 vForward;
float H(uint at) { return uintBitsToFloat(h[at]); }
vec3 H3(uint at) { return vec3(H(at), H(at + 1u), H(at + 2u)); }
void main() {
    uint slot = uint(gl_InstanceIndex), o = uPass.y + slot * 268u;
    uint pass = uPass.x;
    vRight = H3(o + 1u);
    vUp = H3(o + 4u);
    vForward = H3(o + 7u);
    if (pass == 0u) {
        vColor = uSunColor;
        vDirection = uSunDirection.xyz;
    } else {
        uint e = o + 12u + (pass - 1u) * 8u;
        vColor = vec4(H(e), H(e + 1u), H(e + 2u), H(e + 3u));
        vDirection = H3(e + 4u);
    }
    const vec2 corners[6] = vec2[6](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
                                    vec2(0.0, 1.0));
    vec2 corner = corners[gl_VertexIndex];
    vec2 position = corner * 2.0 - 1.0;
    vUv = position * 0.5 + 0.5 + vec2(-63.0, 63.0) * (uAtlas.w / 64.0);
    if (pass != 0u && pass > h[o]) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    float block = uAtlas.x + 2.0;
    vec2 pixel = vec2(float(slot % uPass.z), float(slot / uPass.z)) * block + 1.0 + corner * uAtlas.x;
    gl_Position = vec4(pixel / uAtlas.yz * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";
constexpr const char *DrawFragment = R"glsl(#version 450
uniform sampler2D uNormalTexture;
uniform float uDiffuseExponent;
uniform float uAlphaExponent;
layout(location = 0) in vec2 vUv;
layout(location = 1) flat in vec4 vColor;
layout(location = 2) flat in vec3 vDirection;
layout(location = 3) flat in vec3 vRight;
layout(location = 4) flat in vec3 vUp;
layout(location = 5) flat in vec3 vForward;
layout(location = 0) out vec4 fragColor;
void main() {
    vec3 decoded = texture(uNormalTexture, vUv).rgb * 2.0 - 1.0;
    float encodedLengthSquared = dot(decoded, decoded);
    if (encodedLengthSquared < 0.01) {
        discard;
    }
    decoded *= inversesqrt(encodedLengthSquared);
    // (The local car's uWorldToHemi: the basis's transpose.)
    mat3 worldToHemi = mat3(vec3(vRight.x, vUp.x, vForward.x), vec3(vRight.y, vUp.y, vForward.y),
                            vec3(vRight.z, vUp.z, vForward.z));
    vec3 direction = worldToHemi * vDirection;
    direction.x = -direction.x;
    float cosine = max(dot(decoded, direction), 0.0);
    fragColor = vec4(
            vColor.rgb * pow(cosine, uDiffuseExponent),
            vColor.a * pow(cosine, uAlphaExponent));
}
)glsl";

}  // namespace

void Renderer::CrowdHemiRelease() {
    if (!crowd_ || !crowd_->hemi) return;
    Crowd::Hemi &hemi = *crowd_->hemi;
    if (gpu_ != nullptr) {
        for (const vk::BufferId buffer : {hemi.table, hemi.words, hemi.seenBack})
            if (buffer != 0u) gpu_->DestroyBuffer(buffer);
        if (hemi.atlas != 0u) gpu_->DestroyTexture(hemi.atlas);
    }
    crowd_->hemi.reset();
}

// The texture index the cars' draws sample their blocks by (their HemiSpec
// samplers'): bilinear, clamped (each block's black edge stands for what
// the local car's wrap reads), one level.
std::uint32_t Renderer::CrowdHemiIndex(vk::DrawState &ds) const {
    const Crowd::Hemi &hemi = *crowd_->hemi;
    vk::SamplerDesc sampler;
    sampler.minFilter = sampler.magFilter = VK_FILTER_LINEAR;
    sampler.mipmaps = false;
    sampler.addressU = sampler.addressV = sampler.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return ds.BindlessIndex(hemi.atlas, &sampler, 0u);
}

// Once the cars are listed, before the off-scene passes start (as
// CrowdLight): every listed car's hemisphere drawn into its block (the draw
// state and target left as they were).
// Before the off-scene passes: the hemispheres noted for after the crowd's
// visibility (CrowdVisibility), where only the cars the camera's rays met
// take a block (the raster's visibility: every listed car's, made there too).
void Renderer::CrowdHemiLater(const OffSceneFrame &frame, const glm::vec3 &cameraPosition, const glm::vec3 &cameraUp,
                              const glm::vec3 &sunDirection) {
    if (!crowd_) return;
    if (crowd_->hemi) crowd_->hemi->ready = false;
    crowd_->hemiFrame = &frame;
    crowd_->hemiCamera = cameraPosition;
    crowd_->hemiUp = cameraUp;
    crowd_->hemiSun = sunDirection;
}

void Renderer::CrowdHemi(vk::DrawState &ds, const OffSceneFrame &frame, const glm::vec3 &cameraPosition,
                         const glm::vec3 &cameraUp, const glm::vec3 &sunDirection) {
    Crowd &c = *crowd_;
    if (c.hemi) c.hemi->ready = false;
    if (!crowdOptions_.ownReflections) {
        CrowdHemiRelease();
        return;
    }
    if (!c.culled || c.failed || hemi_.normalTexture == 0u || hemi_.specTargetSize < 2) return;
    if (!c.hemi) c.hemi = std::make_shared<Crowd::Hemi>();
    Crowd::Hemi &hemi = *c.hemi;
    if (hemi.said) return;
    const auto refuse = [&](const std::string &why) {
        std::fprintf(stderr, "crowd: not drawn: the cars' hemisphere specular: %s\n", why.c_str());
        hemi.said = true;
        c.failed = true;
    };
    // The scene's hemisphere lights (again when the scene or night changes).
    const std::vector<std::uint32_t> &lights = HemisphereLights();
    if (hemi.scene != scene_.get() || hemi.sceneLights != scene_->lights.size() || hemi.night != mood_.isNight ||
        hemi.table == 0u) {
        if (hemi.table != 0u) gpu_->DestroyBuffer(hemi.table);
        hemi.scene = scene_.get();
        hemi.sceneLights = scene_->lights.size();
        hemi.night = mood_.isNight;
        hemi.lights = lights;
        std::vector<std::uint32_t> table(std::max<std::size_t>(lights.size(), 1u) * LightWords, 0u);
        for (std::size_t k = 0u; k < lights.size(); ++k) {
            const auto &light = scene_->lights[lights[k]];
            float *record = reinterpret_cast<float *>(&table[k * LightWords]);
            record[0] = light.position.x;
            record[1] = light.position.y;
            record[2] = light.position.z;
            record[3] = light.specularRadius * light.specularRadius;
            record[4] = light.direction.x;
            record[5] = light.direction.y;
            record[6] = light.direction.z;
            table[k * LightWords + 7u] =
                    light.type != forevervalidator::experimental::PhysicsSandboxRenderLightType::Ball ? 1u : 0u;
            record[8] = light.outerCosine;
            record[9] = light.innerCosine;
            record[10] = light.falloff;
            record[11] = std::max(light.innerCosine - light.outerCosine, 1e-5f);
            record[12] = light.specularColor.x;
            record[13] = light.specularColor.y;
            record[14] = light.specularColor.z;
        }
        hemi.table = gpu_->CreateBuffer(table.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::MemoryUse::Device,
                                        table.data());
    }
    // The programs, once.
    if (!hemi.list) {
        std::string error;
        hemi.list = BuildKernel(*gpu_, "crowd hemisphere list", ListSource().c_str());
        hemi.commands = BuildKernel(*gpu_, "crowd hemisphere commands", Commands);
        hemi.draw = BuildGlslProgram(*gpu_, DrawVertex, DrawFragment, "crowd hemisphere", &error);
        if (!hemi.list || !hemi.commands || !hemi.draw) return refuse("its programs: " + error);
    }
    // The room: a block per listed car (as many as the lists held a few
    // frames ago, a power of two; 1024 to begin with) and the local car's
    // (block 0), cells the local car's size while they fit the texture's
    // bytes, else halved down to 16 texels; past that the cars the room
    // holds no block for take the local car's.
    const std::uint32_t maximumSide = gpu_->GetDevice().Capabilities().maxImageDimension2D;
    const std::uint32_t localCell = static_cast<std::uint32_t>(hemi_.specTargetSize) / 2u;
    const auto layout = [&](std::uint32_t cars, std::uint32_t side, std::uint32_t *columns, std::uint32_t *rows) {
        const std::uint64_t blocks = static_cast<std::uint64_t>(cars) + 1u, block = side + 2u;
        std::uint32_t across = 1u;
        while (static_cast<std::uint64_t>(across) * across < blocks) ++across;
        *columns = across;
        *rows = static_cast<std::uint32_t>((blocks + across - 1u) / across);
        return block * block * 4u * blocks <= TextureBytes && across * block <= maximumSide && *rows * block <= maximumSide;
    };
    // (The cars the camera's rays met lately: the room, a quarter more.)
    std::uint32_t seenLately = 0u;
    if (hemi.seenBack != 0u) {
        const auto *given = reinterpret_cast<const std::uint32_t *>(gpu_->Buf(hemi.seenBack).buffer.Mapped());
        for (int k = 0; k < 4; ++k) seenLately = std::max(seenLately, given[k]);
    }
    const std::uint32_t seenWanted = seenLately + seenLately / 4u;
    const std::uint32_t wanted = std::min(std::max({seenWanted, std::min(c.carCount, 1024u), 1u}), std::max(c.carCount, 1u));
    // (Made again too when the lists outgrow the listed cars' blocks' map.)
    if (!hemi.made || (wanted > hemi.room && hemi.room < hemi.roomCap) || c.listLimit > hemi.mapRoom) {
        std::uint32_t room = 1u;
        while (room < wanted) room *= 2u;
        room = std::min(room, std::max(c.carCount, 1u));
        std::uint32_t cell = localCell, columns = 1u, rows = 1u;
        while (cell > 16u && !layout(room, cell, &columns, &rows)) cell /= 2u;
        // (At 16 texels: as many cars as the bytes hold.)
        hemi.roomCap = std::max(c.carCount, 1u);
        while (!layout(room, cell, &columns, &rows)) {
            room = room * 7u / 8u;
            hemi.roomCap = room;
        }
        if (room == 0u) return refuse("its texture holds no car");
        const std::uint64_t words = CarWord + (static_cast<std::uint64_t>(room) + 1u) * crowd_glsl::HemiCarWords + c.listLimit;
        if (words * 4u > gpu_->GetDevice().Capabilities().maxStorageBufferRange)
            return refuse("its lists are more than the device's storage buffers hold");
        if (hemi.words != 0u) gpu_->DestroyBuffer(hemi.words);
        if (hemi.atlas != 0u) gpu_->DestroyTexture(hemi.atlas);
        hemi.cell = cell;
        hemi.room = room;
        hemi.mapWord = static_cast<std::uint32_t>(CarWord + (static_cast<std::uint64_t>(room) + 1u) * crowd_glsl::HemiCarWords);
        hemi.mapRoom = c.listLimit;
        hemi.columns = columns;
        hemi.width = columns * (cell + 2u);
        hemi.height = rows * (cell + 2u);
        hemi.words = gpu_->CreateBuffer(words * 4u,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        vk::MemoryUse::Device, nullptr);
        hemi.atlas = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, hemi.width, hemi.height, VK_FILTER_LINEAR,
                                         VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "crowd hemisphere");
        hemi.made = true;
    }
    if (seenLately > hemi.room && hemi.room >= hemi.roomCap && !hemi.fullSaid) {
        std::fprintf(stderr, "crowd: the cars' hemispheres hold %u cars (%u-texel cells): the others take the local car's\n",
                     hemi.room, hemi.cell);
        hemi.fullSaid = true;
    }
    struct Kept {
        vk::DrawState &ds;
        const vk::DrawState::Saved saved;
        const vk::VertexInputState input;
        ~Kept() {
            ds.Vertices() = input;
            ds.Restore(saved);
        }
    } kept{ds, ds.Save(), ds.Vertices()};
    if (!hemi.values) hemi.values = std::make_unique<vk::DrawState>(*gpu_);
    vk::DrawState &values = *hemi.values;
    VkCommandBuffer commands = gpu_->Outside();
    // (Last frame's draws read the words.)
    Barrier(commands, DrawStages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, DrawAccess, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(commands, gpu_->Handle(hemi.words), 0u, 16u, 0u);
    Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
    // The cars' bases and lights, then the passes' commands.
    {
        vk::Program &program = *hemi.list;
        CrowdValues(program, 0u, &values);
        values.StorageBuffer(5u, hemi.words);
        values.StorageBuffer(7u, hemi.table);
        values.Set(program.Uniform("uHemi"), static_cast<int>(hemi.lights.size()), static_cast<int>(hemi.room),
                   static_cast<int>(CarWord), static_cast<int>(hemi.mapWord));
        const glm::vec3 &center = frame.vehicle.hemiLocalCenter;
        values.Set(program.Uniform("uCenter"), center.x, center.y, center.z, 1.0f);
        const glm::vec3 &local = frame.vehicle.hemiPosition;
        values.Set(program.Uniform("uLocal"), local.x, local.y, local.z, 1.0f);
        values.Set(program.Uniform("uCamera"), cameraPosition.x, cameraPosition.y, cameraPosition.z, 1.0f);
        values.Set(program.Uniform("uUp"), cameraUp.x, cameraUp.y, cameraUp.z, 0.0f);
        CrowdDispatch(program, c.listLimit + 1u, 0u, true, &values);
        // (The blocks given read back a few frames later: the room's size.)
        VkCommandBuffer copying = gpu_->Outside();
        Barrier(copying, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
        if (hemi.seenBack == 0u) {
            hemi.seenBack = gpu_->CreateBuffer(16u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
            std::memset(gpu_->Buf(hemi.seenBack).buffer.Mapped(), 0, 16u);
        }
        const VkBufferCopy given{4u, (hemi.seenNext % 4u) * 4u, 4u};
        vkCmdCopyBuffer(copying, gpu_->Handle(hemi.words), gpu_->Handle(hemi.seenBack), 1u, &given);
        ++hemi.seenNext;
    }
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
    {
        vk::Program &program = *hemi.commands;
        CrowdValues(program, 0u, &values);
        values.StorageBuffer(5u, hemi.words);
        values.Set(program.Uniform("uHemi"), 0, static_cast<int>(hemi.room), 0, static_cast<int>(CommandWord));
        CrowdDispatch(program, MaximumLights + 1u, 0u, true, &values);
    }
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
    CrowdSubmit();
    // The passes, each into every listed car's cell.
    const vk::PassTarget scene = gpu_->CurrentTarget();
    const auto viewport = ds.CurrentViewport();
    gpu_->SetTarget(TextureTarget(*gpu_, hemi.atlas));
    ds.Viewport(0.0f, 0.0f, static_cast<float>(hemi.width), static_cast<float>(hemi.height));
    ds.Scissor(false);
    ds.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    const vk::Program &program = *hemi.draw;
    ds.UseProgram(&program);
    ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("Hemi")), hemi.words);
    ds.SetTexture(program.Uniform("uNormalTexture"), hemi_.normalTexture);
    ds.Set(program.Uniform("uDiffuseExponent"), HemisphereParameters()[0]);
    ds.Set(program.Uniform("uAlphaExponent"), HemisphereParameters()[1]);
    // (The sun's pass: RenderVehicleHemisphere's colour, packed there.)
    const float DirectionalSpecularMultiplier = 0.8f;
    const glm::vec4 sun = glm::floor(glm::clamp(glm::vec4(mood_.sunColor[0] * DirectionalSpecularMultiplier,
                                                          mood_.sunColor[1] * DirectionalSpecularMultiplier,
                                                          mood_.sunColor[2] * DirectionalSpecularMultiplier, 1.0f),
                                                glm::vec4(0.0f), glm::vec4(1.0f)) *
                                     255.0f) /
            255.0f;
    ds.SetFloats(program.Uniform("uSunColor"), glm::value_ptr(sun), 4u, 1);
    ds.Set(program.Uniform("uSunDirection"), sunDirection.x, sunDirection.y, sunDirection.z, 0.0f);
    ds.Set(program.Uniform("uAtlas"), static_cast<float>(hemi.cell), static_cast<float>(hemi.width),
           static_cast<float>(hemi.height), 1.0f / static_cast<float>(2u * hemi.cell));
    ds.DepthTest(false);
    ds.DepthWrite(false);
    ds.CullEnable(false);
    ds.BlendEnable(true);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
    ds.Vertices().Clear();
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    for (std::uint32_t pass = 0u; pass <= MaximumLights; ++pass) {
        ds.Set(program.Uniform("uPass"), static_cast<int>(pass), static_cast<int>(CarWord),
               static_cast<int>(hemi.columns), 0);
        ds.DrawIndirect(gpu_->Handle(hemi.words), static_cast<VkDeviceSize>(CommandWord + pass * 4u) * 4u, 1u, 16u);
    }
    commands = gpu_->Outside();
    gpu_->ImageOf(hemi.atlas).Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CrowdSubmit();
    gpu_->SetTarget(scene);
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    hemi.ready = true;
}

}  // namespace foreverviewer
