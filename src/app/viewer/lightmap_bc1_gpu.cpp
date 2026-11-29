#include "app/viewer/lightmap_bc1_gpu.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "app/vk/device.h"
#include "app/vk/program.h"

namespace foreverviewer {

namespace {

// Shared by the kernels. Every float is `precise` (no contraction or
// reassociation); Z* operations give the round-toward-zero result the CPU
// encoder computes under FE_TOWARDZERO, from exact error terms (TwoSum,
// Dekker's product), and NDiv a correctly rounded quotient (Vulkan's
// division may be 2.5 ULP off).
constexpr const char *Prelude = R"(#version 450
layout(local_size_x = 64) in;
layout(push_constant) uniform Params { uint width; uint height; } params;

const float Reciprocal31 = 0.032258063554763794;
const float Reciprocal63 = 0.01587301678955555;
const float Reciprocal255 = 0.003921568859368563;

// Work items run as rows of up to 32768 groups (the dispatch limit is 65535).
uint Item() { return gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u + gl_GlobalInvocationID.x; }

float Down(float r) { return r == 0.0 ? r : uintBitsToFloat(floatBitsToUint(r) - 1u); }
float Up(float r) { return r == 0.0 ? r : uintBitsToFloat(floatBitsToUint(r) + 1u); }

// The rounding error of p = a * b (a * b == p + error exactly), by
// Dekker's product: Mesa drivers may split a GLSL fma into a multiply and
// an add, so no fma is used.
float Hi(float a) {
    precise float c = 4097.0 * a;
    precise float big = c - a;
    precise float hi = c - big;
    return hi;
}

float ProductError(float a, float b, float p) {
    precise float ah = Hi(a);
    precise float al = a - ah;
    precise float bh = Hi(b);
    precise float bl = b - bh;
    precise float e = al * bl - (((p - ah * bh) - al * bh) - ah * bl);
    return e;
}

// n - q * d, exact while q is within a few ULP of n / d.
float Residual(float n, float q, float d) {
    precise float p = q * d;
    precise float e = ProductError(q, d, p);
    precise float r = (n - p) - e;
    return r;
}

float ZMul(float a, float b) {
    precise float r = a * b;
    precise float e = ProductError(a, b, r);
    return (e != 0.0 && ((e > 0.0) != (r > 0.0))) ? Down(r) : r;
}

float ZAdd(float a, float b) {
    precise float s = a + b;
    precise float bp = s - a;
    precise float ap = s - bp;
    precise float e = (a - ap) + (b - bp);
    return (e != 0.0 && ((e > 0.0) != (s > 0.0))) ? Down(s) : s;
}

float ZSub(float a, float b) { return ZAdd(a, -b); }

// The largest-magnitude q with |q * d| <= |n|.
float ZDiv(float n, float d) {
    precise float q = n / d;
    for (int i = 0; i < 6; ++i) {
        precise float e = Residual(n, q, d);
        if (e != 0.0 && ((e > 0.0) != (n > 0.0))) {
            q = Down(q);
            continue;
        }
        precise float next = Up(q);
        precise float f = Residual(n, next, d);
        if (q != 0.0 && (f == 0.0 || ((f > 0.0) == (n > 0.0)))) {
            q = next;
            continue;
        }
        break;
    }
    return q;
}

float NDiv(float n, float d) {
    precise float z = ZDiv(n, d);
    precise float e = abs(Residual(n, z, d));
    if (e == 0.0 || z == 0.0) return z;
    precise float u = Up(z);
    precise float f = abs(Residual(n, u, d));
    if (f < e) return u;
    if (e < f) return z;
    return (floatBitsToUint(z) & 1u) == 0u ? z : u;
}
)";

// One level in the renderer's row order: NativeDxtFlipVertical for DXT1.
constexpr const char *FlipSource = R"(
layout(std430, binding = 0) readonly buffer Blocks { uvec2 blocks[]; };
layout(std430, binding = 1) writeonly buffer Flipped { uvec2 flipped[]; };
void main() {
    uint columns = params.width / 4u;
    uint rows = params.height / 4u;
    uint index = Item();
    if (index >= columns * rows) return;
    uint row = index / columns;
    // DDS_InvertY swaps row pairs, leaving an odd middle row as it is.
    bool invert = rows == 1u || row != rows / 2u || rows % 2u == 0u;
    uvec2 block = blocks[(invert ? rows - 1u - row : row) * columns + index % columns];
    if (invert) {
        uint i = block.y;
        block.y = (i >> 24u) | ((i >> 8u) & 0xff00u) | ((i << 8u) & 0xff0000u) | (i << 24u);
    }
    flipped[index] = block;
}
)";

// Test: the shaders' arithmetic on (a, b) pairs.
constexpr const char *ArithmeticSource = R"(
layout(std430, binding = 0) readonly buffer Pairs { vec2 pairs[]; };
layout(std430, binding = 1) writeonly buffer Results { vec4 results[]; };
void main() {
    uint index = Item();
    if (index >= params.width) return;
    vec2 pair = pairs[index];
    results[index] = vec4(ZMul(pair.x, pair.y), ZAdd(pair.x, pair.y), ZDiv(pair.x, pair.y), NDiv(pair.x, pair.y));
}
)";

constexpr const char *ToFloatSource = R"(
layout(std430, binding = 0) readonly buffer Rgba { uint rgba[]; };
layout(std430, binding = 1) writeonly buffer Pixels { float pixels[]; };
void main() {
    uint index = Item();
    if (index >= params.width * params.height) return;
    uint value = rgba[index];
    precise float r = float(value & 255u) * Reciprocal255;
    precise float g = float((value >> 8u) & 255u) * Reciprocal255;
    precise float b = float((value >> 16u) & 255u) * Reciprocal255;
    pixels[index * 3u] = r;
    pixels[index * 3u + 1u] = g;
    pixels[index * 3u + 2u] = b;
}
)";

constexpr const char *EncodeSource = R"(
layout(std430, binding = 0) readonly buffer Pixels { float pixels[]; };
layout(std430, binding = 1) writeonly buffer Blocks { uvec2 blocks[]; };

const vec3 Weight = vec3(0.29703664779663086, 1.0, 0.10078278183937073);
const vec3 InverseWeight = vec3(3.3665881156921387, 1.0, 9.9223299026489258);
const float MinimumCoefficient[4] = float[4](1.0, 0.66666668653488159, 0.3333333432674408, 0.0);
const float MaximumCoefficient[4] = float[4](0.0, 0.3333333432674408, 0.66666668653488159, 1.0);
const uint IndexMap[4] = uint[4](0u, 2u, 3u, 1u);

uint Quantize(float value, float scale) {
    precise float clamped = clamp(value, 0.0, 1.0);
    precise float rounded = ZAdd(ZMul(clamped, scale), 0.5);
    return uint(rounded);
}

uint Quantize565(vec3 color) {
    return (Quantize(color.r, 31.0) << 11u) | (Quantize(color.g, 63.0) << 5u) | Quantize(color.b, 31.0);
}

vec3 Decode565(uint value) {
    precise vec3 decoded = vec3(float((value >> 11u) & 31u) * Reciprocal31,
                                float((value >> 5u) & 63u) * Reciprocal63,
                                float(value & 31u) * Reciprocal31);
    return decoded;
}

vec3 colors[16];
vec3 weighted[16];

void FitEndpoints(inout vec3 minimum, inout vec3 maximum) {
    minimum = Weight;
    maximum = vec3(0.0);
    for (int i = 0; i < 16; ++i) {
        minimum = min(minimum, colors[i]);
        maximum = max(maximum, colors[i]);
    }
    precise float rangeR = maximum.r - minimum.r;
    precise float rangeG = maximum.g - minimum.g;
    precise float rangeB = maximum.b - minimum.b;
    precise float rangeSquared = rangeB * rangeB + rangeG * rangeG + rangeR * rangeR;
    if (rangeSquared < 1.17549435e-38) return;
    precise float inverseRangeSquared = NDiv(1.0, rangeSquared);
    precise float centerR = (maximum.r + minimum.r) * 0.5;
    precise float centerG = (maximum.g + minimum.g) * 0.5;
    precise float centerB = (maximum.b + minimum.b) * 0.5;
    precise float projectionR = rangeR * inverseRangeSquared;
    precise float projectionG = rangeG * inverseRangeSquared;
    precise float projectionB = rangeB * inverseRangeSquared;
    precise float scores[4] = float[4](0.0, 0.0, 0.0, 0.0);
    for (int i = 0; i < 16; ++i) {
        precise float r = (colors[i].r - centerR) * projectionR;
        precise float g = (colors[i].g - centerG) * projectionG;
        precise float b = (colors[i].b - centerB) * projectionB;
        precise float p0 = (g + b) + r;
        precise float p1 = (g + r) - b;
        precise float p2 = (r - g) + b;
        precise float p3 = (r - g) - b;
        scores[0] = scores[0] + p0 * p0;
        scores[1] = scores[1] + p1 * p1;
        scores[2] = scores[2] + p2 * p2;
        scores[3] = scores[3] + p3 * p3;
    }
    int axis = 0;
    for (int candidate = 1; candidate < 4; ++candidate) {
        if (scores[axis] < scores[candidate]) axis = candidate;
    }
    if ((axis & 2) != 0) { precise float t = minimum.g; minimum.g = maximum.g; maximum.g = t; }
    if ((axis & 1) != 0) { precise float t = minimum.b; minimum.b = maximum.b; maximum.b = t; }

    const float RangeThreshold = 1.0 / 4096.0;
    if (rangeSquared < RangeThreshold) return;

    for (int iteration = 0; iteration < 8; ++iteration) {
        precise vec3 palette[4];
        for (int slot = 0; slot < 4; ++slot) {
            palette[slot] = vec3(
                    ZAdd(ZMul(maximum.r, MaximumCoefficient[slot]), ZMul(minimum.r, MinimumCoefficient[slot])),
                    ZAdd(ZMul(maximum.g, MaximumCoefficient[slot]), ZMul(minimum.g, MinimumCoefficient[slot])),
                    ZAdd(ZMul(maximum.b, MaximumCoefficient[slot]), ZMul(minimum.b, MinimumCoefficient[slot])));
        }
        precise float deltaR = ZSub(maximum.r, minimum.r);
        precise float deltaG = ZSub(maximum.g, minimum.g);
        precise float deltaB = ZSub(maximum.b, minimum.b);
        precise float lengthSquared = ZAdd(ZAdd(ZMul(deltaB, deltaB), ZMul(deltaG, deltaG)), ZMul(deltaR, deltaR));
        if (lengthSquared < RangeThreshold) break;
        precise float scale = ZDiv(3.0, lengthSquared);
        precise float projectionR2 = ZMul(scale, deltaR);
        precise float projectionG2 = ZMul(deltaG, scale);
        precise float projectionB2 = ZMul(scale, deltaB);

        precise float minimumDenominator = 0.0;
        precise float maximumDenominator = 0.0;
        precise vec3 minimumResidual = vec3(0.0);
        precise vec3 maximumResidual = vec3(0.0);
        for (int i = 0; i < 16; ++i) {
            precise float projection = ZAdd(ZAdd(ZMul(ZSub(colors[i].g, minimum.g), projectionG2),
                                                 ZMul(ZSub(colors[i].r, minimum.r), projectionR2)),
                                            ZMul(ZSub(colors[i].b, minimum.b), projectionB2));
            int slot = projection < 3.0 ? clamp(int(ZAdd(projection, 0.5)), 0, 3) : 3;
            precise float minimumFactor = ZMul(MinimumCoefficient[slot], 0.125);
            precise float maximumFactor = ZMul(MaximumCoefficient[slot], 0.125);
            minimumDenominator = ZAdd(minimumDenominator, ZMul(minimumFactor, MinimumCoefficient[slot]));
            maximumDenominator = ZAdd(maximumDenominator, ZMul(maximumFactor, MaximumCoefficient[slot]));
            minimumResidual.r = ZAdd(minimumResidual.r, ZMul(minimumFactor, ZSub(palette[slot].r, colors[i].r)));
            minimumResidual.g = ZAdd(minimumResidual.g, ZMul(minimumFactor, ZSub(palette[slot].g, colors[i].g)));
            minimumResidual.b = ZAdd(minimumResidual.b, ZMul(minimumFactor, ZSub(palette[slot].b, colors[i].b)));
            maximumResidual.r = ZAdd(maximumResidual.r, ZMul(maximumFactor, ZSub(palette[slot].r, colors[i].r)));
            maximumResidual.g = ZAdd(maximumResidual.g, ZMul(maximumFactor, ZSub(palette[slot].g, colors[i].g)));
            maximumResidual.b = ZAdd(maximumResidual.b, ZMul(maximumFactor, ZSub(palette[slot].b, colors[i].b)));
        }
        if (minimumDenominator > 0.0) {
            precise float factor = ZDiv(-1.0, minimumDenominator);
            minimum.r = ZAdd(minimum.r, ZMul(minimumResidual.r, factor));
            minimum.g = ZAdd(minimum.g, ZMul(minimumResidual.g, factor));
            minimum.b = ZAdd(minimum.b, ZMul(minimumResidual.b, factor));
        }
        if (maximumDenominator > 0.0) {
            precise float factor = ZDiv(-1.0, maximumDenominator);
            maximum.r = ZAdd(maximum.r, ZMul(maximumResidual.r, factor));
            maximum.g = ZAdd(maximum.g, ZMul(maximumResidual.g, factor));
            maximum.b = ZAdd(maximum.b, ZMul(maximumResidual.b, factor));
        }
        const float ConvergenceThreshold = 1.0 / 65536.0;
        if (ZMul(minimumResidual.r, minimumResidual.r) < ConvergenceThreshold &&
            ZMul(minimumResidual.g, minimumResidual.g) < ConvergenceThreshold &&
            ZMul(minimumResidual.b, minimumResidual.b) < ConvergenceThreshold &&
            ZMul(maximumResidual.r, maximumResidual.r) < ConvergenceThreshold &&
            ZMul(maximumResidual.g, maximumResidual.g) < ConvergenceThreshold &&
            ZMul(maximumResidual.b, maximumResidual.b) < ConvergenceThreshold) {
            break;
        }
    }
}

void main() {
    uint blocksX = params.width / 4u;
    uint blocksY = params.height / 4u;
    uint block = Item();
    if (block >= blocksX * blocksY) return;
    uint baseX = (block % blocksX) * 4u;
    uint baseY = (block / blocksX) * 4u;
    for (uint y = 0u; y < 4u; ++y) {
        for (uint x = 0u; x < 4u; ++x) {
            uint texel = (baseY + y) * params.width + baseX + x;
            precise vec3 source = vec3(pixels[texel * 3u], pixels[texel * 3u + 1u], pixels[texel * 3u + 2u]);
            int red = int(ZAdd(ZMul(source.r, 31.0), 0.5));
            int green = int(ZAdd(ZMul(source.g, 63.0), 0.5));
            int blue = int(ZAdd(ZMul(source.b, 31.0), 0.5));
            precise float normalizedR = ZMul(float(red), Reciprocal31);
            precise float normalizedG = ZMul(float(green), Reciprocal63);
            precise float normalizedB = ZMul(float(blue), Reciprocal31);
            uint index = y * 4u + x;
            colors[index] = vec3(ZMul(normalizedR, Weight.r), ZMul(normalizedG, Weight.g),
                                 ZMul(normalizedB, Weight.b));
            weighted[index] = vec3(ZMul(source.r, Weight.r), ZMul(source.g, Weight.g), ZMul(source.b, Weight.b));
        }
    }
    precise vec3 minimum;
    precise vec3 maximum;
    FitEndpoints(minimum, maximum);
    precise vec3 minimumUnweighted = minimum * InverseWeight;
    precise vec3 maximumUnweighted = maximum * InverseWeight;
    uint endpoint0 = Quantize565(minimumUnweighted);
    uint endpoint1 = Quantize565(maximumUnweighted);
    uint indices = 0u;
    if (endpoint0 != endpoint1) {
        precise vec3 decoded0 = Decode565(endpoint0) * Weight;
        precise vec3 decoded1 = Decode565(endpoint1) * Weight;
        if (endpoint0 <= endpoint1) {
            uint t = endpoint0; endpoint0 = endpoint1; endpoint1 = t;
            precise vec3 s = decoded0; decoded0 = decoded1; decoded1 = s;
        }
        precise float deltaR = decoded1.r - decoded0.r;
        precise float deltaG = decoded1.g - decoded0.g;
        precise float deltaB = decoded1.b - decoded0.b;
        precise float lengthSquared = deltaR * deltaR + deltaG * deltaG + deltaB * deltaB;
        precise float scale = NDiv(3.0, lengthSquared);
        precise float projectionR = deltaR * scale;
        precise float projectionG = deltaG * scale;
        precise float projectionB = deltaB * scale;
        for (int i = 0; i < 16; ++i) {
            precise float projection = ZAdd(ZAdd(ZMul(ZSub(weighted[i].b, decoded0.b), projectionB),
                                                 ZMul(ZSub(weighted[i].g, decoded0.g), projectionG)),
                                            ZMul(ZSub(weighted[i].r, decoded0.r), projectionR));
            uint encoded = 0u;
            if (projection > 0.0) {
                encoded = projection < 3.0 ? IndexMap[clamp(int(ZAdd(projection, 0.5)), 0, 3)] : 1u;
            }
            indices = (indices >> 2u) | (encoded << 30u);
        }
    }
    blocks[block] = uvec2(endpoint0 | (endpoint1 << 16u), indices);
}
)";

// One texel of the next level: the box average of the decoded level.
constexpr const char *DownsampleSource = R"(
layout(std430, binding = 0) readonly buffer Blocks { uvec2 blocks[]; };
layout(std430, binding = 1) writeonly buffer Pixels { float pixels[]; };

vec3 Texel(uint x, uint y) {
    uvec2 block = blocks[(y / 4u) * (params.width / 4u) + x / 4u];
    uint endpoint0 = block.x & 0xffffu;
    uint endpoint1 = block.x >> 16u;
    uint index = (block.y >> (((y % 4u) * 4u + x % 4u) * 2u)) & 3u;
    precise vec3 p0 = vec3(float((endpoint0 >> 11u) & 31u) * Reciprocal31,
                           float((endpoint0 >> 5u) & 63u) * Reciprocal63,
                           float(endpoint0 & 31u) * Reciprocal31);
    precise vec3 p1 = vec3(float((endpoint1 >> 11u) & 31u) * Reciprocal31,
                           float((endpoint1 >> 5u) & 63u) * Reciprocal63,
                           float(endpoint1 & 31u) * Reciprocal31);
    if (index == 0u) return p0;
    if (index == 1u) return p1;
    if (endpoint0 > endpoint1) {
        precise vec3 c = (p1 - p0) * (index == 2u ? 0.3333333432674408 : 0.66666668653488159) + p0;
        return c;
    }
    if (index == 2u) {
        precise vec3 c = (p0 + p1) * 0.5;
        return c;
    }
    return vec3(0.0);
}

void main() {
    uint outputWidth = max(params.width / 2u, 1u);
    uint outputHeight = max(params.height / 2u, 1u);
    uint index = Item();
    if (index >= outputWidth * outputHeight) return;
    uint x = index % outputWidth;
    uint y = index / outputWidth;
    uint x1 = min(x * 2u + 1u, params.width - 1u);
    uint y1 = min(y * 2u + 1u, params.height - 1u);
    precise vec3 a = Texel(x * 2u, y * 2u);
    precise vec3 b = Texel(x1, y * 2u);
    precise vec3 c = Texel(x * 2u, y1);
    precise vec3 d = Texel(x1, y1);
    precise vec3 average = (a + b + c + d) * 0.25;
    pixels[index * 3u] = average.r;
    pixels[index * 3u + 1u] = average.g;
    pixels[index * 3u + 2u] = average.b;
}
)";

struct DeviceBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0u;
    void *mapped = nullptr;
};

}  // namespace

struct GpuBc1Encoder::Impl {
    vk::Device &device;
    vk::QueueKind queue = vk::QueueKind::Compute;
    std::uint32_t family = 0u;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    std::array<VkPipeline, 5u> pipelines{};  // to float, encode, downsample, arithmetic, flip
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE;
    float timestampPeriod = 1.0f;

    explicit Impl(vk::Device &d) : device(d) {}

    ~Impl() {
        const VkDevice handle = device.Handle();
        for (VkPipeline pipeline : pipelines) vkDestroyPipeline(handle, pipeline, nullptr);
        vkDestroyPipelineLayout(handle, pipelineLayout, nullptr);
        vkDestroyDescriptorSetLayout(handle, setLayout, nullptr);
        vkDestroyDescriptorPool(handle, descriptorPool, nullptr);
        vkDestroyCommandPool(handle, commandPool, nullptr);
        vkDestroyFence(handle, fence, nullptr);
        vkDestroyQueryPool(handle, queries, nullptr);
    }

    // `shared`: usable by the graphics queue too (concurrent sharing when
    // the encoder's family is another).
    bool Allocate(VkDeviceSize size, VkBufferUsageFlags usage, bool host, DeviceBuffer *out,
                  std::string *error, bool shared = false) {
        const VkDevice handle = device.Handle();
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = std::max<VkDeviceSize>(size, 16u);
        info.usage = usage;
        const std::uint32_t families[2] = {family, device.FamilyFor(vk::QueueKind::Graphics)};
        if (shared && families[0] != families[1]) {
            info.sharingMode = VK_SHARING_MODE_CONCURRENT;
            info.queueFamilyIndexCount = 2u;
            info.pQueueFamilyIndices = families;
        }
        if (vkCreateBuffer(handle, &info, nullptr, &out->buffer) != VK_SUCCESS) {
            *error = "BC1 encoder buffer could not be created";
            return false;
        }
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(handle, out->buffer, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        try {
            allocate.memoryTypeIndex = host
                    ? device.MemoryType(requirements.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
                    : device.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        } catch (const std::exception &) {
            *error = "BC1 encoder found no memory type";
            return false;
        }
        if (vkAllocateMemory(handle, &allocate, nullptr, &out->memory) != VK_SUCCESS ||
            vkBindBufferMemory(handle, out->buffer, out->memory, 0u) != VK_SUCCESS ||
            (host && vkMapMemory(handle, out->memory, 0u, VK_WHOLE_SIZE, 0u, &out->mapped) != VK_SUCCESS)) {
            *error = "BC1 encoder memory could not be allocated";
            return false;
        }
        out->size = size;
        return true;
    }

    void Free(DeviceBuffer &buffer) {
        const VkDevice handle = device.Handle();
        if (buffer.buffer == VK_NULL_HANDLE) return;
        vkDestroyBuffer(handle, buffer.buffer, nullptr);
        vkFreeMemory(handle, buffer.memory, nullptr);
        buffer = {};
    }
};

GpuBc1Encoder::GpuBc1Encoder(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

GpuBc1Encoder::~GpuBc1Encoder() = default;

std::unique_ptr<GpuBc1Encoder> GpuBc1Encoder::Create(vk::Device &device, std::string *error,
                                                     vk::QueueKind queue) {
    std::string local;
    if (error == nullptr) error = &local;
    auto impl = std::make_unique<Impl>(device);
    impl->queue = queue;
    impl->family = device.FamilyFor(queue);
    impl->timestampPeriod = device.Properties().limits.timestampPeriod;
    const VkDevice handle = device.Handle();

    std::array<VkDescriptorSetLayoutBinding, 2u> bindings{};
    for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
        bindings[binding] = {binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT,
                             nullptr};
    }
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = static_cast<std::uint32_t>(bindings.size());
    setInfo.pBindings = bindings.data();
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0u, 8u};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (vkCreateDescriptorSetLayout(handle, &setInfo, nullptr, &impl->setLayout) != VK_SUCCESS) {
        *error = "BC1 encoder layout could not be created";
        return nullptr;
    }
    layoutInfo.setLayoutCount = 1u;
    layoutInfo.pSetLayouts = &impl->setLayout;
    layoutInfo.pushConstantRangeCount = 1u;
    layoutInfo.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(handle, &layoutInfo, nullptr, &impl->pipelineLayout) != VK_SUCCESS) {
        *error = "BC1 encoder pipeline layout could not be created";
        return nullptr;
    }
    const char *bodies[5] = {ToFloatSource, EncodeSource, DownsampleSource, ArithmeticSource, FlipSource};
    for (std::size_t kernel = 0u; kernel < 5u; ++kernel) {
        std::vector<std::uint32_t> spirv;
        if (!vk::CompileComputeSpirv(std::string(Prelude) + bodies[kernel], &spirv, error)) {
            *error = "BC1 encoder shader: " + *error;
            return nullptr;
        }
        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = spirv.size() * sizeof(std::uint32_t);
        moduleInfo.pCode = spirv.data();
        VkShaderModule module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(handle, &moduleInfo, nullptr, &module) != VK_SUCCESS) {
            *error = "BC1 encoder shader module could not be created";
            return nullptr;
        }
        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = module;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = impl->pipelineLayout;
        const VkResult created = vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1u, &pipelineInfo, nullptr,
                                                          &impl->pipelines[kernel]);
        vkDestroyShaderModule(handle, module, nullptr);
        if (created != VK_SUCCESS) {
            *error = "BC1 encoder pipeline could not be created";
            return nullptr;
        }
    }
    // Per level: one set to encode, one to downsample, one to flip; one to
    // convert.
    constexpr std::uint32_t MaximumSets = 3u * 16u + 1u;
    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2u * MaximumSets};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = MaximumSets;
    poolInfo.poolSizeCount = 1u;
    poolInfo.pPoolSizes = &poolSize;
    VkCommandPoolCreateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    commandInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    commandInfo.queueFamilyIndex = impl->family;
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
    queryInfo.queryCount = 2u;
    if (vkCreateDescriptorPool(handle, &poolInfo, nullptr, &impl->descriptorPool) != VK_SUCCESS ||
        vkCreateCommandPool(handle, &commandInfo, nullptr, &impl->commandPool) != VK_SUCCESS ||
        vkCreateFence(handle, &fenceInfo, nullptr, &impl->fence) != VK_SUCCESS ||
        vkCreateQueryPool(handle, &queryInfo, nullptr, &impl->queries) != VK_SUCCESS) {
        *error = "BC1 encoder objects could not be created";
        return nullptr;
    }
    return std::unique_ptr<GpuBc1Encoder>(new GpuBc1Encoder(std::move(impl)));
}

GpuBc1Levels::~GpuBc1Levels() {
    const VkDevice handle = device_.Handle();
    vkDestroyBuffer(handle, buffer_, nullptr);
    vkFreeMemory(handle, memory_, nullptr);
    vkDestroySemaphore(handle, done_, nullptr);
}

void GpuBc1Levels::RecordCopy(VkCommandBuffer commands, VkImage image) const {
    std::vector<VkBufferImageCopy> copies(offsets_.size());
    for (std::uint32_t level = 0u; level < offsets_.size(); ++level) {
        const std::uint32_t side = std::max(size_ >> level, 1u);
        copies[level].bufferOffset = offsets_[level];
        copies[level].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0u, 1u};
        copies[level].imageExtent = {side, side, 1u};
    }
    vkCmdCopyBufferToImage(commands, buffer_, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<std::uint32_t>(copies.size()), copies.data());
}

bool GpuBc1Encoder::EncodeChain(const std::uint8_t *rgba, std::uint32_t size, std::uint32_t levelCount,
                                std::vector<std::vector<std::uint8_t>> *levels, std::string *error,
                                std::shared_ptr<GpuBc1Levels> *textureLevels) {
    return Encode(rgba, VK_NULL_HANDLE, size, levelCount, levels, error, textureLevels);
}

bool GpuBc1Encoder::EncodeChain(VkBuffer rgba, std::uint32_t size, std::uint32_t levelCount,
                                std::vector<std::vector<std::uint8_t>> *levels, std::string *error,
                                std::shared_ptr<GpuBc1Levels> *textureLevels) {
    return Encode(nullptr, rgba, size, levelCount, levels, error, textureLevels);
}

bool GpuBc1Encoder::Encode(const std::uint8_t *hostRgba, VkBuffer deviceRgba, std::uint32_t size,
                           std::uint32_t levelCount, std::vector<std::vector<std::uint8_t>> *levels,
                           std::string *error, std::shared_ptr<GpuBc1Levels> *textureLevels) {
    std::string local;
    if (error == nullptr) error = &local;
    Impl &impl = *impl_;
    if ((hostRgba == nullptr) == (deviceRgba == VK_NULL_HANDLE) || (levels == nullptr && textureLevels == nullptr) ||
        size < 4u || (size & 3u) != 0u || levelCount == 0u ||
        levelCount > 16u || (size >> (levelCount - 1u)) < 4u ||
        ((size >> (levelCount - 1u)) & 3u) != 0u) {
        *error = "BC1 encoder request is invalid";
        return false;
    }
    const VkDevice handle = impl.device.Handle();
    const VkDeviceSize texels = static_cast<VkDeviceSize>(size) * size;
    std::vector<VkDeviceSize> blockOffsets(levelCount);
    VkDeviceSize blockBytes = 0u;
    for (std::uint32_t level = 0u; level < levelCount; ++level) {
        const VkDeviceSize side = size >> level;
        blockOffsets[level] = blockBytes;
        blockBytes += (side / 4u) * (side / 4u) * 8u;
    }
    DeviceBuffer upload, input, pixelsA, pixelsB, blocks, readback;
    const auto freeAll = [&]() {
        for (DeviceBuffer *buffer : {&upload, &input, &pixelsA, &pixelsB, &blocks, &readback}) impl.Free(*buffer);
    };
    constexpr VkBufferUsageFlags Storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if ((hostRgba != nullptr &&
         (!impl.Allocate(texels * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, &upload, error) ||
          !impl.Allocate(texels * 4u, Storage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, &input, error))) ||
        !impl.Allocate(texels * 12u, Storage, false, &pixelsA, error) ||
        !impl.Allocate(texels * 3u, Storage, false, &pixelsB, error) ||
        !impl.Allocate(blockBytes, Storage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, &blocks, error) ||
        (levels != nullptr &&
         !impl.Allocate(blockBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, &readback, error))) {
        freeAll();
        return false;
    }
    // The texture's copy: its own buffer and semaphore, owned by the result.
    std::shared_ptr<GpuBc1Levels> texture;
    DeviceBuffer textureBuffer;
    if (textureLevels != nullptr) {
        texture.reset(new GpuBc1Levels(impl.device));
        texture->size_ = size;
        texture->offsets_ = blockOffsets;
        texture->done_ = impl.device.CreateTimeline(0u);
        if (texture->done_ == VK_NULL_HANDLE ||
            !impl.Allocate(blockBytes, Storage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, &textureBuffer, error,
                           true)) {
            impl.Free(textureBuffer);
            freeAll();
            if (error->empty()) *error = "BC1 encoder semaphore could not be created";
            return false;
        }
        texture->buffer_ = textureBuffer.buffer;
        texture->memory_ = textureBuffer.memory;
    }
    if (hostRgba != nullptr) std::memcpy(upload.mapped, hostRgba, static_cast<std::size_t>(texels * 4u));
    const VkBuffer rgbaBuffer = hostRgba != nullptr ? input.buffer : deviceRgba;

    vkResetDescriptorPool(handle, impl.descriptorPool, 0u);
    const auto makeSet = [&](VkBuffer source, VkDeviceSize sourceOffset, VkDeviceSize sourceRange,
                             VkBuffer target, VkDeviceSize targetOffset, VkDeviceSize targetRange) {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = impl.descriptorPool;
        allocate.descriptorSetCount = 1u;
        allocate.pSetLayouts = &impl.setLayout;
        vkAllocateDescriptorSets(handle, &allocate, &set);
        const VkDescriptorBufferInfo infos[2] = {{source, sourceOffset, sourceRange},
                                                 {target, targetOffset, targetRange}};
        VkWriteDescriptorSet writes[2]{};
        for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
            writes[binding] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[binding].dstSet = set;
            writes[binding].dstBinding = binding;
            writes[binding].descriptorCount = 1u;
            writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[binding].pBufferInfo = &infos[binding];
        }
        vkUpdateDescriptorSets(handle, 2u, writes, 0u, nullptr);
        return set;
    };

    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = impl.commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1u;
    vkAllocateCommandBuffers(handle, &commandInfo, &commands);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commands, &begin);
    vkCmdResetQueryPool(commands, impl.queries, 0u, 2u);
    const auto barrier = [&](VkAccessFlags from, VkAccessFlags to, VkPipelineStageFlags fromStage,
                             VkPipelineStageFlags toStage) {
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memory.srcAccessMask = from;
        memory.dstAccessMask = to;
        vkCmdPipelineBarrier(commands, fromStage, toStage, 0u, 1u, &memory, 0u, nullptr, 0u, nullptr);
    };
    const auto dispatch = [&](std::uint32_t kernel, VkDescriptorSet set, std::uint32_t width,
                              std::uint32_t height, std::uint32_t items) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, impl.pipelines[kernel]);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, impl.pipelineLayout, 0u, 1u, &set, 0u,
                                nullptr);
        const std::uint32_t params[2] = {width, height};
        vkCmdPushConstants(commands, impl.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0u, sizeof params,
                           params);
        const std::uint32_t groups = (items + 63u) / 64u;
        const std::uint32_t columns = std::min(groups, 32768u);
        vkCmdDispatch(commands, columns, (groups + columns - 1u) / columns, 1u);
        barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    };
    if (hostRgba != nullptr) {
        const VkBufferCopy uploadCopy{0u, 0u, texels * 4u};
        vkCmdCopyBuffer(commands, upload.buffer, input.buffer, 1u, &uploadCopy);
        barrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    }
    vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, impl.queries, 0u);
    dispatch(0u, makeSet(rgbaBuffer, 0u, texels * 4u, pixelsA.buffer, 0u, texels * 12u), size, size,
             static_cast<std::uint32_t>(texels));
    // Level k reads one float buffer and the next level is written to the
    // other.
    const DeviceBuffer *source = &pixelsA;
    const DeviceBuffer *target = &pixelsB;
    for (std::uint32_t level = 0u; level < levelCount; ++level) {
        const std::uint32_t side = size >> level;
        const VkDeviceSize levelBytes = static_cast<VkDeviceSize>(side / 4u) * (side / 4u) * 8u;
        const VkDeviceSize levelTexels = static_cast<VkDeviceSize>(side) * side;
        dispatch(1u, makeSet(source->buffer, 0u, levelTexels * 12u, blocks.buffer, blockOffsets[level], levelBytes),
                 side, side, static_cast<std::uint32_t>(levelBytes / 8u));
        if (level + 1u < levelCount) {
            const VkDeviceSize nextTexels = levelTexels / 4u;
            dispatch(2u, makeSet(blocks.buffer, blockOffsets[level], levelBytes, target->buffer, 0u, nextTexels * 12u),
                     side, side, static_cast<std::uint32_t>(nextTexels));
            std::swap(source, target);
        }
    }
    if (texture) {
        for (std::uint32_t level = 0u; level < levelCount; ++level) {
            const std::uint32_t side = size >> level;
            const VkDeviceSize levelBytes = static_cast<VkDeviceSize>(side / 4u) * (side / 4u) * 8u;
            dispatch(4u, makeSet(blocks.buffer, blockOffsets[level], levelBytes, textureBuffer.buffer,
                                 blockOffsets[level], levelBytes),
                     side, side, static_cast<std::uint32_t>(levelBytes / 8u));
        }
    }
    vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, impl.queries, 1u);
    // Shader writes made available to the texture copy on the graphics
    // queue (after the semaphore) and to the readback copy.
    barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT);
    if (levels != nullptr) {
        const VkBufferCopy readCopy{0u, 0u, blockBytes};
        vkCmdCopyBuffer(commands, blocks.buffer, readback.buffer, 1u, &readCopy);
        barrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_HOST_BIT);
    }
    vkEndCommandBuffer(commands);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    const std::uint64_t signalValue = 1u;
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    if (texture) {
        timeline.signalSemaphoreValueCount = 1u;
        timeline.pSignalSemaphoreValues = &signalValue;
        submit.pNext = &timeline;
        submit.signalSemaphoreCount = 1u;
        submit.pSignalSemaphores = &texture->done_;
    }
    vkResetFences(handle, 1u, &impl.fence);
    const VkResult submitted = impl.device.Submit(impl.queue, submit, impl.fence);
    const bool done = submitted == VK_SUCCESS &&
            vkWaitForFences(handle, 1u, &impl.fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkFreeCommandBuffers(handle, impl.commandPool, 1u, &commands);
    if (!done) {
        *error = "BC1 encoder submission failed";
        freeAll();
        return false;  // `texture` frees its buffer and semaphore
    }
    std::uint64_t stamps[2]{};
    if (vkGetQueryPoolResults(handle, impl.queries, 0u, 2u, sizeof stamps, stamps, sizeof(std::uint64_t),
                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        lastGpuMs_ = static_cast<double>(stamps[1] - stamps[0]) * impl.timestampPeriod * 1e-6;
    }
    if (levels != nullptr) {
        levels->assign(levelCount, {});
        for (std::uint32_t level = 0u; level < levelCount; ++level) {
            const std::uint32_t side = size >> level;
            const std::size_t bytes = static_cast<std::size_t>(side / 4u) * (side / 4u) * 8u;
            const auto *data = static_cast<const std::uint8_t *>(readback.mapped) + blockOffsets[level];
            (*levels)[level].assign(data, data + bytes);
        }
    }
    if (textureLevels != nullptr) *textureLevels = std::move(texture);
    freeAll();
    return true;
}

bool GpuBc1Encoder::Arithmetic(const std::vector<std::array<float, 2u>> &pairs,
                               std::vector<std::array<float, 4u>> *results, std::string *error) {
    Impl &impl = *impl_;
    const VkDevice handle = impl.device.Handle();
    DeviceBuffer input, output;
    constexpr VkBufferUsageFlags Storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (!impl.Allocate(pairs.size() * 8u, Storage, true, &input, error) ||
        !impl.Allocate(pairs.size() * 16u, Storage, true, &output, error)) {
        impl.Free(input);
        impl.Free(output);
        return false;
    }
    std::memcpy(input.mapped, pairs.data(), pairs.size() * 8u);
    vkResetDescriptorPool(handle, impl.descriptorPool, 0u);
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = impl.descriptorPool;
    allocate.descriptorSetCount = 1u;
    allocate.pSetLayouts = &impl.setLayout;
    vkAllocateDescriptorSets(handle, &allocate, &set);
    const VkDescriptorBufferInfo infos[2] = {{input.buffer, 0u, VK_WHOLE_SIZE}, {output.buffer, 0u, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[2]{};
    for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
        writes[binding] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[binding].dstSet = set;
        writes[binding].dstBinding = binding;
        writes[binding].descriptorCount = 1u;
        writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[binding].pBufferInfo = &infos[binding];
    }
    vkUpdateDescriptorSets(handle, 2u, writes, 0u, nullptr);
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = impl.commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1u;
    vkAllocateCommandBuffers(handle, &commandInfo, &commands);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commands, &begin);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, impl.pipelines[3]);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, impl.pipelineLayout, 0u, 1u, &set, 0u,
                            nullptr);
    const std::uint32_t params[2] = {static_cast<std::uint32_t>(pairs.size()), 1u};
    vkCmdPushConstants(commands, impl.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0u, sizeof params, params);
    vkCmdDispatch(commands, static_cast<std::uint32_t>((pairs.size() + 63u) / 64u), 1u, 1u);
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 1u,
                         &memory, 0u, nullptr, 0u, nullptr);
    vkEndCommandBuffer(commands);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    vkResetFences(handle, 1u, &impl.fence);
    const bool done = impl.device.Submit(impl.queue, submit, impl.fence) == VK_SUCCESS &&
            vkWaitForFences(handle, 1u, &impl.fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkFreeCommandBuffers(handle, impl.commandPool, 1u, &commands);
    if (done) {
        results->resize(pairs.size());
        std::memcpy(results->data(), output.mapped, pairs.size() * 16u);
    } else if (error != nullptr) {
        *error = "arithmetic check submission failed";
    }
    impl.Free(input);
    impl.Free(output);
    return done;
}

}  // namespace foreverviewer
