#include "format/materials/dxt1_compressor.h"

#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <cstring>
#include <limits>

namespace DdsFormat {
namespace {

struct Color {
    float r;
    float g;
    float b;
};

constexpr float Weight[3]{
        0.29703664779663086f, 1.0f, 0.10078278183937073f};
constexpr float InverseWeight[3]{
        3.3665881156921387f, 1.0f, 9.9223299026489258f};
constexpr float Reciprocal31 = 0.032258063554763794f;
constexpr float Reciprocal63 = 0.01587301678955555f;
constexpr float Reciprocal255 = 0.003921568859368563f;
constexpr float MinimumCoefficient[4]{
        1.0f, 0.66666668653488159f, 0.3333333432674408f, 0.0f};
constexpr float MaximumCoefficient[4]{
        0.0f, 0.3333333432674408f, 0.66666668653488159f, 1.0f};

class ScopedRoundTowardZero {
public:
    ScopedRoundTowardZero() : previous_(std::fegetround()) {
        std::fesetround(FE_TOWARDZERO);
    }

    ~ScopedRoundTowardZero() {
        std::fesetround(previous_);
    }

    ScopedRoundTowardZero(const ScopedRoundTowardZero &) = delete;
    ScopedRoundTowardZero &operator=(const ScopedRoundTowardZero &) = delete;

private:
    int previous_;
};

std::uint16_t Quantize565(const Color &color) {
    const auto quantize = [](float value, int scale) {
        value = std::clamp(value, 0.0f, 1.0f);
        volatile float rounded =
                value * static_cast<float>(scale) + 0.5f;
        return static_cast<unsigned>(rounded);
    };
    const ScopedRoundTowardZero rounding;
    return static_cast<std::uint16_t>(
            (quantize(color.r, 31) << 11u) |
            (quantize(color.g, 63) << 5u) |
            quantize(color.b, 31));
}

Color Decode565(std::uint16_t value) {
    return {
            static_cast<float>((value >> 11u) & 31u) * Reciprocal31,
            static_cast<float>((value >> 5u) & 63u) * Reciprocal63,
            static_cast<float>(value & 31u) * Reciprocal31};
}

void FitEndpoints(
        const std::array<Color, 16u> &colors,
        Color *minimum,
        Color *maximum) {
    *minimum = {Weight[0], Weight[1], Weight[2]};
    *maximum = {0.0f, 0.0f, 0.0f};
    for (const Color &color : colors) {
        minimum->r = std::min(minimum->r, color.r);
        minimum->g = std::min(minimum->g, color.g);
        minimum->b = std::min(minimum->b, color.b);
        maximum->r = std::max(maximum->r, color.r);
        maximum->g = std::max(maximum->g, color.g);
        maximum->b = std::max(maximum->b, color.b);
    }

    const float rangeR = maximum->r - minimum->r;
    const float rangeG = maximum->g - minimum->g;
    const float rangeB = maximum->b - minimum->b;
    const float rangeSquared =
            rangeB * rangeB + rangeG * rangeG + rangeR * rangeR;
    if (rangeSquared < std::numeric_limits<float>::min()) return;

    const float inverseRangeSquared = 1.0f / rangeSquared;
    const float centerR = (maximum->r + minimum->r) * 0.5f;
    const float centerG = (maximum->g + minimum->g) * 0.5f;
    const float centerB = (maximum->b + minimum->b) * 0.5f;
    const float projectionR = rangeR * inverseRangeSquared;
    const float projectionG = rangeG * inverseRangeSquared;
    const float projectionB = rangeB * inverseRangeSquared;
    float scores[4]{};
    for (const Color &color : colors) {
        const float r = (color.r - centerR) * projectionR;
        const float g = (color.g - centerG) * projectionG;
        const float b = (color.b - centerB) * projectionB;
        const float projections[4]{
                (g + b) + r, (g + r) - b,
                (r - g) + b, (r - g) - b};
        for (std::size_t candidate = 0u; candidate != 4u; ++candidate) {
            scores[candidate] +=
                    projections[candidate] * projections[candidate];
        }
    }
    std::size_t axis = 0u;
    for (std::size_t candidate = 1u; candidate != 4u; ++candidate) {
        if (scores[axis] < scores[candidate]) {
            axis = candidate;
        }
    }
    if ((axis & 2u) != 0u) std::swap(minimum->g, maximum->g);
    if ((axis & 1u) != 0u) std::swap(minimum->b, maximum->b);

    constexpr float RangeThreshold = 1.0f / 4096.0f;
    if (rangeSquared < RangeThreshold) return;

    const ScopedRoundTowardZero rounding;
    for (std::size_t iteration = 0u; iteration != 8u; ++iteration) {
        Color palette[4];
        for (std::size_t slot = 0u; slot != 4u; ++slot) {
            palette[slot] = {
                    maximum->r * MaximumCoefficient[slot] +
                            minimum->r * MinimumCoefficient[slot],
                    maximum->g * MaximumCoefficient[slot] +
                            minimum->g * MinimumCoefficient[slot],
                    maximum->b * MaximumCoefficient[slot] +
                            minimum->b * MinimumCoefficient[slot]};
        }

        const float deltaR = maximum->r - minimum->r;
        const float deltaG = maximum->g - minimum->g;
        const float deltaB = maximum->b - minimum->b;
        const float lengthSquared =
                deltaB * deltaB + deltaG * deltaG + deltaR * deltaR;
        if (lengthSquared < RangeThreshold) break;
        const float scale = 3.0f / lengthSquared;
        const float projectionR = scale * deltaR;
        const float projectionG = deltaG * scale;
        const float projectionB = scale * deltaB;

        float minimumDenominator = 0.0f;
        float maximumDenominator = 0.0f;
        Color minimumResidual{};
        Color maximumResidual{};
        for (const Color &color : colors) {
            const float projection =
                    (color.g - minimum->g) * projectionG +
                    (color.r - minimum->r) * projectionR +
                    (color.b - minimum->b) * projectionB;
            const std::size_t slot = projection < 3.0f
                    ? static_cast<std::size_t>(projection + 0.5f)
                    : 3u;
            const float minimumFactor =
                    MinimumCoefficient[slot] * 0.125f;
            const float maximumFactor =
                    MaximumCoefficient[slot] * 0.125f;
            minimumDenominator +=
                    minimumFactor * MinimumCoefficient[slot];
            maximumDenominator +=
                    maximumFactor * MaximumCoefficient[slot];
            minimumResidual.r +=
                    minimumFactor * (palette[slot].r - color.r);
            minimumResidual.g +=
                    minimumFactor * (palette[slot].g - color.g);
            minimumResidual.b +=
                    minimumFactor * (palette[slot].b - color.b);
            maximumResidual.r +=
                    maximumFactor * (palette[slot].r - color.r);
            maximumResidual.g +=
                    maximumFactor * (palette[slot].g - color.g);
            maximumResidual.b +=
                    maximumFactor * (palette[slot].b - color.b);
        }
        if (minimumDenominator > 0.0f) {
            const float factor = -1.0f / minimumDenominator;
            minimum->r += minimumResidual.r * factor;
            minimum->g += minimumResidual.g * factor;
            minimum->b += minimumResidual.b * factor;
        }
        if (maximumDenominator > 0.0f) {
            const float factor = -1.0f / maximumDenominator;
            maximum->r += maximumResidual.r * factor;
            maximum->g += maximumResidual.g * factor;
            maximum->b += maximumResidual.b * factor;
        }

        constexpr float ConvergenceThreshold = 1.0f / 65536.0f;
        if (minimumResidual.r * minimumResidual.r < ConvergenceThreshold &&
            minimumResidual.g * minimumResidual.g < ConvergenceThreshold &&
            minimumResidual.b * minimumResidual.b < ConvergenceThreshold &&
            maximumResidual.r * maximumResidual.r < ConvergenceThreshold &&
            maximumResidual.g * maximumResidual.g < ConvergenceThreshold &&
            maximumResidual.b * maximumResidual.b < ConvergenceThreshold) {
            break;
        }
    }
}

std::array<std::uint8_t, 8u> CompressBlock(
        const Color *pixels, std::size_t stride) {
    std::array<Color, 16u> colors;
    std::array<Color, 16u> weightedInput;
    {
        const ScopedRoundTowardZero rounding;
        for (std::size_t y = 0u; y != 4u; ++y) {
            for (std::size_t x = 0u; x != 4u; ++x) {
                const std::size_t index = y * 4u + x;
                const Color &input = pixels[y * stride + x];
                const float inputR = input.r;
                const float inputG = input.g;
                const float inputB = input.b;
                volatile float roundedR = inputR * 31.0f + 0.5f;
                volatile float roundedG = inputG * 63.0f + 0.5f;
                volatile float roundedB = inputB * 31.0f + 0.5f;
                const int red = static_cast<int>(roundedR);
                const int green = static_cast<int>(roundedG);
                const int blue = static_cast<int>(roundedB);
                volatile float normalizedR = red * Reciprocal31;
                volatile float normalizedG = green * Reciprocal63;
                volatile float normalizedB = blue * Reciprocal31;
                colors[index] = {
                        normalizedR * Weight[0],
                        normalizedG * Weight[1],
                        normalizedB * Weight[2]};
                weightedInput[index] = {
                        inputR * Weight[0], inputG * Weight[1],
                        inputB * Weight[2]};
            }
        }
    }

    Color minimum;
    Color maximum;
    FitEndpoints(colors, &minimum, &maximum);
    const Color minimumUnweighted{
            minimum.r * InverseWeight[0],
            minimum.g * InverseWeight[1],
            minimum.b * InverseWeight[2]};
    const Color maximumUnweighted{
            maximum.r * InverseWeight[0],
            maximum.g * InverseWeight[1],
            maximum.b * InverseWeight[2]};
    std::uint16_t endpoint0 = Quantize565(minimumUnweighted);
    std::uint16_t endpoint1 = Quantize565(maximumUnweighted);
    std::uint32_t indices = 0u;
    if (endpoint0 != endpoint1) {
        Color decoded0 = Decode565(endpoint0);
        Color decoded1 = Decode565(endpoint1);
        decoded0 = {decoded0.r * Weight[0], decoded0.g * Weight[1],
                    decoded0.b * Weight[2]};
        decoded1 = {decoded1.r * Weight[0], decoded1.g * Weight[1],
                    decoded1.b * Weight[2]};
        if (endpoint0 <= endpoint1) {
            std::swap(endpoint0, endpoint1);
            std::swap(decoded0, decoded1);
        }
        const float deltaR = decoded1.r - decoded0.r;
        const float deltaG = decoded1.g - decoded0.g;
        const float deltaB = decoded1.b - decoded0.b;
        const float lengthSquared =
                deltaR * deltaR + deltaG * deltaG + deltaB * deltaB;
        const float scale = 3.0f / lengthSquared;
        const float projectionR = deltaR * scale;
        const float projectionG = deltaG * scale;
        const float projectionB = deltaB * scale;
        constexpr std::uint32_t IndexMap[4]{0u, 2u, 3u, 1u};
        const ScopedRoundTowardZero rounding;
        for (std::size_t index = 0u; index != 16u; ++index) {
            const float projection =
                    (weightedInput[index].b - decoded0.b) * projectionB +
                    (weightedInput[index].g - decoded0.g) * projectionG +
                    (weightedInput[index].r - decoded0.r) * projectionR;
            std::uint32_t encodedIndex = 0u;
            if (projection > 0.0f) {
                encodedIndex = projection < 3.0f
                        ? IndexMap[static_cast<std::size_t>(
                                  projection + 0.5f)]
                        : 1u;
            }
            indices = (indices >> 2u) | (encodedIndex << 30u);
        }
    }

    std::array<std::uint8_t, 8u> output;
    std::memcpy(output.data(), &endpoint0, sizeof(endpoint0));
    std::memcpy(output.data() + 2u, &endpoint1, sizeof(endpoint1));
    std::memcpy(output.data() + 4u, &indices, sizeof(indices));
    return output;
}

std::vector<Color> RgbaToFloat(
        const std::uint8_t *rgbaPixels, std::uint32_t width,
        std::uint32_t height) {
    std::vector<Color> pixels(static_cast<std::size_t>(width) * height);
    for (std::size_t index = 0u; index != pixels.size(); ++index) {
        pixels[index] = {
                rgbaPixels[index * 4u] * Reciprocal255,
                rgbaPixels[index * 4u + 1u] * Reciprocal255,
                rgbaPixels[index * 4u + 2u] * Reciprocal255};
    }
    return pixels;
}

std::vector<Color> DownsampleBox(
        const std::vector<Color> &source, std::uint32_t width,
        std::uint32_t height) {
    const std::uint32_t outputWidth = std::max(width / 2u, 1u);
    const std::uint32_t outputHeight = std::max(height / 2u, 1u);
    std::vector<Color> output(
            static_cast<std::size_t>(outputWidth) * outputHeight);
    for (std::uint32_t y = 0u; y != outputHeight; ++y) {
        for (std::uint32_t x = 0u; x != outputWidth; ++x) {
            const std::uint32_t x1 = std::min(x * 2u + 1u, width - 1u);
            const std::uint32_t y1 = std::min(y * 2u + 1u, height - 1u);
            const Color &a = source[static_cast<std::size_t>(y * 2u) * width +
                                    x * 2u];
            const Color &b = source[static_cast<std::size_t>(y * 2u) * width +
                                    x1];
            const Color &c = source[static_cast<std::size_t>(y1) * width +
                                    x * 2u];
            const Color &d = source[static_cast<std::size_t>(y1) * width + x1];
            output[static_cast<std::size_t>(y) * outputWidth + x] = {
                    (a.r + b.r + c.r + d.r) * 0.25f,
                    (a.g + b.g + c.g + d.g) * 0.25f,
                    (a.b + b.b + c.b + d.b) * 0.25f};
        }
    }
    return output;
}

std::vector<Color> DecodeDxt1(
        const std::vector<std::uint8_t> &blocks, std::uint32_t width,
        std::uint32_t height) {
    const std::uint32_t blocksX = width / 4u;
    std::vector<Color> output(static_cast<std::size_t>(width) * height);
    for (std::uint32_t blockY = 0u; blockY != height / 4u; ++blockY) {
        for (std::uint32_t blockX = 0u; blockX != blocksX; ++blockX) {
            const std::uint8_t *block = blocks.data() +
                    (static_cast<std::size_t>(blockY) * blocksX + blockX) * 8u;
            const std::uint16_t endpoint0 = static_cast<std::uint16_t>(
                    block[0] | static_cast<std::uint16_t>(block[1]) << 8u);
            const std::uint16_t endpoint1 = static_cast<std::uint16_t>(
                    block[2] | static_cast<std::uint16_t>(block[3]) << 8u);
            Color palette[4]{Decode565(endpoint0), Decode565(endpoint1)};
            if (endpoint0 > endpoint1) {
                palette[2] = {
                        (palette[1].r - palette[0].r) *
                                0.3333333432674408f + palette[0].r,
                        (palette[1].g - palette[0].g) *
                                0.3333333432674408f + palette[0].g,
                        (palette[1].b - palette[0].b) *
                                0.3333333432674408f + palette[0].b};
                palette[3] = {
                        (palette[1].r - palette[0].r) *
                                0.66666668653488159f + palette[0].r,
                        (palette[1].g - palette[0].g) *
                                0.66666668653488159f + palette[0].g,
                        (palette[1].b - palette[0].b) *
                                0.66666668653488159f + palette[0].b};
            } else {
                palette[2] = {
                        (palette[0].r + palette[1].r) * 0.5f,
                        (palette[0].g + palette[1].g) * 0.5f,
                        (palette[0].b + palette[1].b) * 0.5f};
                palette[3] = {};
            }
            const std::uint32_t indices =
                    static_cast<std::uint32_t>(block[4]) |
                    static_cast<std::uint32_t>(block[5]) << 8u |
                    static_cast<std::uint32_t>(block[6]) << 16u |
                    static_cast<std::uint32_t>(block[7]) << 24u;
            for (std::uint32_t pixel = 0u; pixel != 16u; ++pixel) {
                const std::uint32_t x = blockX * 4u + pixel % 4u;
                const std::uint32_t y = blockY * 4u + pixel / 4u;
                output[static_cast<std::size_t>(y) * width + x] =
                        palette[(indices >> (pixel * 2u)) & 3u];
            }
        }
    }
    return output;
}

std::optional<std::vector<std::uint8_t>> CompressFloatImage(
        const std::vector<Color> &pixels, std::uint32_t width,
        std::uint32_t height) {
    if ((width & 3u) != 0u || (height & 3u) != 0u) return std::nullopt;
    const std::uint32_t blocksX = width / 4u;
    const std::uint32_t blocksY = height / 4u;
    std::vector<std::uint8_t> blocks(
            static_cast<std::size_t>(blocksX) * blocksY * 8u);
    for (std::uint32_t blockY = 0u; blockY != blocksY; ++blockY) {
        for (std::uint32_t blockX = 0u; blockX != blocksX; ++blockX) {
            const Color *source = pixels.data() +
                    static_cast<std::size_t>(blockY) * 4u * width +
                    static_cast<std::size_t>(blockX) * 4u;
            const auto block = CompressBlock(source, width);
            const std::size_t destination =
                    (static_cast<std::size_t>(blockY) * blocksX + blockX) * 8u;
            std::copy(block.begin(), block.end(), blocks.begin() + destination);
        }
    }
    return blocks;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> CompressDxt1D3dx9(
        const std::uint8_t *rgbaPixels, std::size_t byteCount,
        std::uint32_t width, std::uint32_t height) {
    if (rgbaPixels == nullptr || width == 0u || height == 0u ||
        (width & 3u) != 0u || (height & 3u) != 0u ||
        static_cast<std::uint64_t>(width) * height >
                std::numeric_limits<std::size_t>::max() / 4u ||
        byteCount != static_cast<std::size_t>(width) * height * 4u) {
        return std::nullopt;
    }
    return CompressFloatImage(RgbaToFloat(rgbaPixels, width, height),
                              width, height);
}

std::optional<std::vector<std::uint8_t>> CompressDxt1D3dx9Mip(
        const std::uint8_t *rgbaPixels, std::size_t byteCount,
        std::uint32_t width, std::uint32_t height, std::uint32_t mipLevel) {
    if (rgbaPixels == nullptr || width == 0u || height == 0u ||
        static_cast<std::uint64_t>(width) * height >
                std::numeric_limits<std::size_t>::max() / 4u ||
        byteCount != static_cast<std::size_t>(width) * height * 4u) {
        return std::nullopt;
    }
    std::vector<Color> pixels = RgbaToFloat(rgbaPixels, width, height);
    for (std::uint32_t level = 0u; level != mipLevel; ++level) {
        if (width == 1u && height == 1u) return std::nullopt;
        const auto compressed = CompressFloatImage(pixels, width, height);
        if (!compressed) return std::nullopt;
        pixels = DownsampleBox(DecodeDxt1(*compressed, width, height),
                               width, height);
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    return CompressFloatImage(pixels, width, height);
}

std::optional<std::vector<std::vector<std::uint8_t>>> CompressDxt1D3dx9Chain(
        const std::uint8_t *rgbaPixels, std::size_t byteCount,
        std::uint32_t width, std::uint32_t height, std::uint32_t levelCount) {
    if (rgbaPixels == nullptr || width == 0u || height == 0u || levelCount == 0u ||
        static_cast<std::uint64_t>(width) * height >
                std::numeric_limits<std::size_t>::max() / 4u ||
        byteCount != static_cast<std::size_t>(width) * height * 4u) {
        return std::nullopt;
    }
    std::vector<std::vector<std::uint8_t>> levels;
    std::vector<Color> pixels = RgbaToFloat(rgbaPixels, width, height);
    for (std::uint32_t level = 0u; level != levelCount; ++level) {
        if (level != 0u) {
            if (width == 1u && height == 1u) return std::nullopt;
            pixels = DownsampleBox(DecodeDxt1(levels.back(), width, height), width, height);
            width = std::max(width / 2u, 1u);
            height = std::max(height / 2u, 1u);
        }
        auto compressed = CompressFloatImage(pixels, width, height);
        if (!compressed) return std::nullopt;
        levels.push_back(std::move(*compressed));
    }
    return levels;
}

}  // namespace DdsFormat
