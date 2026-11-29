#include "format/pack/block_info_catalog/decoration_mood_lighting.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"
#include "format/pack/block_info_catalog/blockinfo_archive_stream.h"
#include "engine/rendering/native_weather_time.h"
#include "engine/rendering/native_directional_flare.h"

namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t MoodRootChunk = 0x0303a000u;
constexpr std::uint32_t MoodTimeChunk = 0x0303a001u;
constexpr std::uint32_t WeatherFogChunk = 0x0503400eu;
constexpr std::uint32_t MaximumMoodBodyBytes = 16u * 1024u * 1024u;
constexpr float Pi = 3.14159265358979323846f;

struct View {
    const unsigned char *bytes = nullptr;
    std::size_t size = 0u;

    bool Contains(std::size_t offset, std::size_t count) const {
        return bytes != nullptr && offset <= size && count <= size - offset;
    }

    std::uint32_t U32(std::size_t offset) const {
        return ReadU32LE(bytes + offset);
    }

    float F32(std::size_t offset) const {
        const std::uint32_t bits = U32(offset);
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
};

std::optional<std::size_t> FindWord(
        const View &view,
        std::size_t begin,
        std::uint32_t value) {
    for (std::size_t offset = begin; offset + 4u <= view.size; ++offset) {
        if (view.U32(offset) == value) return offset;
    }
    return std::nullopt;
}

bool OpenBody(const unsigned char *bytes,
              std::size_t byteCount,
              std::vector<unsigned char> *storage,
              View *viewOut) {
    if (bytes == nullptr || storage == nullptr || viewOut == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    std::uint32_t rootClass = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &rootClass, &references) ||
        rootClass != TMNF_CLASS_CGameCtnDecorationMood ||
        references.bodyOffset > byteCount || byteCount < 9u) {
        return false;
    }
    if (bytes[7] == 'U') {
        *viewOut = {bytes + references.bodyOffset,
                    byteCount - references.bodyOffset};
        return true;
    }
    if (bytes[7] != 'C' || byteCount - references.bodyOffset < 8u) {
        return false;
    }
    const std::uint32_t bodySize =
            ReadU32LE(bytes + references.bodyOffset);
    const std::uint32_t compressedSize =
            ReadU32LE(bytes + references.bodyOffset + 4u);
    const std::size_t compressedOffset = references.bodyOffset + 8u;
    if (bodySize == 0u || bodySize > MaximumMoodBodyBytes ||
        compressedSize == 0u || compressedOffset > byteCount ||
        compressedSize > byteCount - compressedOffset) {
        return false;
    }
    try {
        storage->resize(bodySize);
    } catch (const std::bad_alloc &) {
        return false;
    }
    std::size_t produced = storage->size();
    if (lzo1x_decompress_safe(
                bytes + compressedOffset, compressedSize,
                storage->data(), &produced) != LZO_E_OK ||
        produced != storage->size()) {
        storage->clear();
        return false;
    }
    *viewOut = {storage->data(), storage->size()};
    return true;
}

float WrapUnit(float value) {
    value -= std::floor(value);
    return value;
}

bool ReadWeatherFog(const View &view,
                    std::size_t offset,
                    DecorationWeatherFog *out) {
    if (out == nullptr || !view.Contains(offset, 28u)) return false;
    DecorationWeatherFog decoded;
    for (std::size_t channel = 0u; channel < 3u; ++channel) {
        decoded.color[channel] = view.F32(offset + channel * 4u);
    }
    decoded.start = view.F32(offset + 12u);
    decoded.end = view.F32(offset + 16u);
    decoded.density = view.F32(offset + 20u);
    decoded.flags = view.U32(offset + 24u) & 0x0fu;
    if (!std::isfinite(decoded.color[0]) ||
        !std::isfinite(decoded.color[1]) ||
        !std::isfinite(decoded.color[2]) ||
        !std::isfinite(decoded.start) || !std::isfinite(decoded.end) ||
        !std::isfinite(decoded.density) || decoded.end < decoded.start ||
        decoded.density < 0.0f) {
        return false;
    }
    *out = decoded;
    return true;
}

}  // namespace

bool DecorationMoodDirectionalLightCastsShadows(
        const std::array<float, 3> &sun,
        const std::array<float, 3> &moon) {
    const auto lengthSquared = [](const std::array<float, 3> &color) {
        using namespace NativeFloat;
        // 00573219..0057326d adds Y*Y + X*X before Z*Z for both lights.
        return static_cast<float>(Add(Add(Multiply(color[1], color[1]),
                Multiply(color[0], color[0])), Multiply(color[2], color[2])));
    };
    // CMotionManagerWeathers::UpdateAsync clears IsShadowGenerator when
    // moonlight wins, including ties; the light still illuminates the scene.
    return lengthSquared(sun) > lengthSquared(moon);
}

bool DecodeDecorationMoodLightingGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        DecorationMoodLighting *out) {
    if (out == nullptr) return false;
    std::vector<unsigned char> storage;
    View view;
    if (!OpenBody(bytes, byteCount, &storage, &view)) return false;

    const auto root = FindWord(view, 0u, MoodRootChunk);
    const auto time = root ? FindWord(view, *root + 4u, MoodTimeChunk)
                           : std::nullopt;
    if (!root || !time || !view.Contains(*root + 4u, 4u) ||
        !view.Contains(*time + 4u, 4u)) {
        return false;
    }
    DecorationMoodLighting decoded;
    decoded.solarInclinationDegrees = view.F32(*root + 4u);
    decoded.remappedTime = view.F32(*time + 4u);
    if (!std::isfinite(decoded.solarInclinationDegrees) ||
        decoded.solarInclinationDegrees < -360.0f ||
        decoded.solarInclinationDegrees > 360.0f ||
        !std::isfinite(decoded.remappedTime)) {
        return false;
    }
    *out = decoded;
    return true;
}

bool DecodeDecorationMoodSkinRemapGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        DecorationMoodSkinRemap *out) {
    if (out == nullptr) return false;
    std::vector<unsigned char> storage;
    View view;
    if (!OpenBody(bytes, byteCount, &storage, &view)) return false;

    const auto root = FindWord(view, 0u, MoodRootChunk);
    const auto time = root ? FindWord(view, *root + 4u, MoodTimeChunk)
                           : std::nullopt;
    if (!root || !time || !view.Contains(*time + 4u, 8u)) {
        return false;
    }
    // CGameCtnDecorationMood::Chunk 0x0303a001 archives time, GameSkin ref,
    // then the exact replacement Fids folder consumed by Init at 0x715b00.
    BlockInfoSizeParseStream stream{};
    stream.bytes = view.bytes;
    stream.byteCount = static_cast<u32>(view.size);
    stream.offset = static_cast<u32>(*time + 8u);
    ArchiveNodeReference skin = ArchiveNodeReference::Invalid();
    std::string replacementFolder;
    if (!stream.ReadArchiveNodeRef(&skin) ||
        !stream.ReadStringOwned(&replacementFolder)) {
        return false;
    }
    DecorationMoodSkinRemap decoded;
    decoded.skinReference = skin;
    decoded.replacementFolder = std::move(replacementFolder);
    *out = std::move(decoded);
    return true;
}

bool ComputeDecorationMoodDirectionalState(
        const DecorationMoodLighting &lighting,
        DecorationMoodDirectionalState *out) {
    if (out == nullptr ||
        !std::isfinite(lighting.solarInclinationDegrees) ||
        !std::isfinite(lighting.remappedTime)) {
        return false;
    }

    NativeWeatherTime::State time;
    if (!NativeWeatherTime::FromRemapped(lighting.remappedTime, &time)) return false;
    const float solarAngle = Pi * time.daylight;
    const float inclination =
            lighting.solarInclinationDegrees * Pi / 180.0f;
    const float sine = std::sin(solarAngle);
    DecorationMoodDirectionalState decoded;
    // Native installs the negated directional-light DOV. TM's Z-up vector
    // maps directly to the viewer's Y-up world at this boundary.
    decoded.direction[0] = -std::cos(solarAngle);
    decoded.direction[1] = sine * std::cos(inclination);
    decoded.direction[2] = -sine * std::sin(inclination);
    decoded.imageSampleU = time.sample;
    // LoadScene3d's JumpToTimeRemapped performs the new manager's first
    // UpdateAsync. Its invalid weather index triggers ChangeWeatherAt once.
    // This is the initial retained parameter, not a per-frame phase update.
    decoded.initialFlareParameter = NativeDirectionalFlare::WeatherParameter(time.phase);
    decoded.phase = time.phase;
    *out = decoded;
    return true;
}

bool DecodeDecorationWeatherFogGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        DecorationWeatherFogCycle *out) {
    if (out == nullptr) return false;
    std::vector<unsigned char> storage;
    View view;
    if (!OpenBody(bytes, byteCount, &storage, &view)) {
        // Weather managers have a different root class from decoration moods,
        // but their GBX envelope and compression are otherwise identical.
        std::uint32_t rootClass = 0u;
        GbxBodyReferenceTable references;
        if (bytes == nullptr ||
            byteCount > std::numeric_limits<std::uint32_t>::max() ||
            !GbxBodyOffsetReader::TryParseWithReferences(
                    bytes, static_cast<std::uint32_t>(byteCount),
                    &rootClass, &references) ||
            rootClass != 0x08053000u || references.bodyOffset > byteCount) {
            return false;
        }
        if (bytes[7] == 'U') {
            view = {bytes + references.bodyOffset,
                    byteCount - references.bodyOffset};
        } else if (bytes[7] == 'C' &&
                   byteCount - references.bodyOffset >= 8u) {
            const std::uint32_t bodySize =
                    ReadU32LE(bytes + references.bodyOffset);
            const std::uint32_t compressedSize =
                    ReadU32LE(bytes + references.bodyOffset + 4u);
            const std::size_t compressedOffset = references.bodyOffset + 8u;
            if (bodySize == 0u || bodySize > MaximumMoodBodyBytes ||
                compressedSize == 0u || compressedOffset > byteCount ||
                compressedSize > byteCount - compressedOffset) {
                return false;
            }
            try {
                storage.resize(bodySize);
            } catch (const std::bad_alloc &) {
                return false;
            }
            std::size_t produced = storage.size();
            if (lzo1x_decompress_safe(
                        bytes + compressedOffset, compressedSize,
                        storage.data(), &produced) != LZO_E_OK ||
                produced != storage.size()) {
                return false;
            }
            view = {storage.data(), storage.size()};
        } else {
            return false;
        }
    }

    const auto chunk = FindWord(view, 0u, WeatherFogChunk);
    if (!chunk) return false;
    DecorationWeatherFogCycle decoded;
    const std::size_t payload = *chunk + 4u;
    if (!ReadWeatherFog(view, payload, &decoded.night) ||
        !ReadWeatherFog(view, payload + 28u, &decoded.day)) {
        return false;
    }
    *out = decoded;
    return true;
}

bool ComputeDecorationWeatherFog(
        const DecorationWeatherFogCycle &cycle,
        float imageSampleU,
        DecorationWeatherFog *out) {
    if (out == nullptr || !std::isfinite(imageSampleU)) return false;
    const float sample = WrapUnit(imageSampleU);
    float nightWeight = 0.0f;
    if (sample < 0.25f) {
        nightWeight = 1.0f;
    } else if (sample < 0.5f) {
        nightWeight = 2.0f - 4.0f * sample;
    } else if (sample < 0.75f) {
        nightWeight = 0.0f;
    } else {
        nightWeight = 4.0f * sample - 3.0f;
    }
    nightWeight = std::clamp(nightWeight, 0.0f, 1.0f);
    const float dayWeight = 1.0f - nightWeight;
    DecorationWeatherFog decoded;
    for (std::size_t channel = 0u; channel < 3u; ++channel) {
        decoded.color[channel] = cycle.night.color[channel] * nightWeight +
                cycle.day.color[channel] * dayWeight;
    }
    decoded.start = cycle.night.start * nightWeight +
            cycle.day.start * dayWeight;
    decoded.end = cycle.night.end * nightWeight +
            cycle.day.end * dayWeight;
    decoded.density = cycle.night.density * nightWeight +
            cycle.day.density * dayWeight;
    decoded.flags = cycle.day.flags;
    *out = decoded;
    return true;
}
