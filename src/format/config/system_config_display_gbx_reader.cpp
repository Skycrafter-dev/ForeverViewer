#include "format/config/system_config_display_gbx_reader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t SystemConfigClass = 0x0b005000u;
constexpr std::uint32_t DisplayConfigChunk = 0x0b005020u;
constexpr std::uint32_t VehicleQualityChunk = 0x0b005034u;
constexpr std::uint32_t ActiveProfileChunk = 0x0b005048u;
constexpr std::uint32_t DisplayClass = 0x0b013000u;
constexpr std::uint32_t SkippableMarker = 0x534b4950u;
constexpr std::uint32_t Facade = 0xfacade01u;
constexpr std::size_t MaximumBodyBytes = 16u * 1024u * 1024u;

struct ByteRange {
    const std::uint8_t *bytes = nullptr;
    std::size_t size = 0u;

    bool ReadU32(std::size_t offset, std::uint32_t *value) const {
        if (value == nullptr || offset > size || size - offset < 4u) {
            return false;
        }
        *value = ReadU32LE(bytes + offset);
        return true;
    }

    bool ReadF32(std::size_t offset, float *value) const {
        std::uint32_t bits = 0u;
        if (value == nullptr || !ReadU32(offset, &bits)) {
            return false;
        }
        std::memcpy(value, &bits, sizeof(*value));
        return std::isfinite(*value);
    }
};

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

bool ReadBool(const ByteRange &payload, std::size_t offset, bool *value) {
    std::uint32_t encoded = 0u;
    if (value == nullptr || !payload.ReadU32(offset, &encoded) ||
        encoded > 1u) {
        return false;
    }
    *value = encoded != 0u;
    return true;
}

bool ReadString(const ByteRange &payload,
                std::size_t offset,
                std::string *value) {
    std::uint32_t length = 0u;
    if (value == nullptr || offset > payload.size ||
        payload.size - offset < 4u ||
        !payload.ReadU32(offset, &length) ||
        length > payload.size - offset - 4u) {
        return false;
    }
    value->assign(reinterpret_cast<const char *>(payload.bytes + offset + 4u),
                  length);
    return offset + 4u + length == payload.size;
}

bool ReadSkippableChunk(
        const ByteRange &range,
        std::size_t *offset,
        std::uint32_t *chunkId,
        ByteRange *payload) {
    if (offset == nullptr || chunkId == nullptr || payload == nullptr ||
        *offset > range.size || range.size - *offset < 12u) {
        return false;
    }
    const std::uint32_t id = ReadU32LE(range.bytes + *offset);
    const std::uint32_t marker = ReadU32LE(range.bytes + *offset + 4u);
    const std::uint32_t payloadSize =
            ReadU32LE(range.bytes + *offset + 8u);
    if (marker != SkippableMarker ||
        payloadSize > range.size - *offset - 12u) {
        return false;
    }
    *chunkId = id;
    *payload = {range.bytes + *offset + 12u, payloadSize};
    *offset += 12u + payloadSize;
    return true;
}

bool DecodeDisplayPayload(
        const ByteRange &payload,
        SystemConfigDisplay *display,
        std::string *error) {
    std::uint32_t inlineVersion = 0u;
    if (payload.size < 8u || !payload.ReadU32(0u, &inlineVersion) ||
        inlineVersion != 0u) {
        SetError(error, "system display config has an invalid inline header");
        return false;
    }

    SystemConfigDisplay decoded;
    bool sawScreen = false;
    bool sawPostEffects = false;
    bool sawQuality = false;
    bool sawGeometryScale = false;
    bool sawLightMap = false;
    bool sawLightMapCompute = false;
    bool sawLightFromMap = false;
    std::size_t offset = 4u;
    while (offset < payload.size) {
        std::uint32_t id = 0u;
        if (!payload.ReadU32(offset, &id)) {
            SetError(error, "system display config has a truncated chunk id");
            return false;
        }
        if (id == Facade) {
            offset += 4u;
            break;
        }

        ByteRange chunk;
        if (!ReadSkippableChunk(payload, &offset, &id, &chunk) ||
            (id & 0xfffff000u) != DisplayClass) {
            SetError(error, "system display config has an invalid chunk");
            return false;
        }
        switch (id) {
        case 0x0b013001u:
            if (chunk.size != 32u ||
                !chunk.ReadU32(0u, &decoded.screenWidth) ||
                !chunk.ReadU32(4u, &decoded.screenHeight) ||
                !chunk.ReadU32(16u, &decoded.antiAliasQuality) ||
                decoded.antiAliasQuality > 5u ||
                decoded.screenWidth == 0u || decoded.screenHeight == 0u) {
                SetError(error, "system display config has invalid screen settings");
                return false;
            }
            sawScreen = true;
            break;
        case 0x0b013009u:
            if (chunk.size != 16u ||
                !chunk.ReadU32(0u, &decoded.postProcessQuality) ||
                !ReadBool(chunk, 8u, &decoded.postProcessEffects)) {
                SetError(error, "system display config has invalid post-effects settings");
                return false;
            }
            sawPostEffects = true;
            decoded.waterGeometry = decoded.postProcessQuality != 0u;
            break;
        case 0x0b013008u:
            if (chunk.size != 12u ||
                !chunk.ReadU32(0u, &decoded.zClipMode) ||
                !chunk.ReadU32(4u, &decoded.zClipAutoMode) ||
                !chunk.ReadU32(8u, &decoded.zClipBlockCount) ||
                decoded.zClipMode > 2u ||
                decoded.zClipAutoMode > 2u ||
                decoded.zClipBlockCount == 0u) {
                SetError(error, "system display config has invalid Z-clip settings");
                return false;
            }
            break;
        case 0x0b01300au:
            if (chunk.size != 8u ||
                !ReadBool(chunk, 0u, &decoded.colorEffects) ||
                !ReadBool(chunk, 4u, &decoded.motionBlur)) {
                SetError(error, "system display config has invalid camera-effect settings");
                return false;
            }
            break;
        case 0x0b01300bu:
            if (chunk.size != 8u ||
                !ReadBool(chunk, 0u, &decoded.fullScreenGammaEnabled) ||
                !chunk.ReadF32(4u, &decoded.fullScreenGamma)) {
                SetError(error, "system display config has invalid gamma settings");
                return false;
            }
            break;
        case 0x0b013011u:
            if (chunk.size != 4u ||
                !ReadBool(chunk, 0u, &decoded.bloom)) {
                SetError(error, "system display config has invalid bloom settings");
                return false;
            }
            break;
        case 0x0b013010u:
            if (chunk.size != 4u ||
                !chunk.ReadF32(0u, &decoded.geometryDetailScale) ||
                decoded.geometryDetailScale <= 0.0f) {
                SetError(error, "system display config has invalid geometry detail");
                return false;
            }
            sawGeometryScale = true;
            break;
        case 0x0b01301du:
            if (chunk.size != 4u ||
                !chunk.ReadU32(0u, &decoded.lightMapQuality)) {
                SetError(error, "system display config has invalid light-map quality");
                return false;
            }
            sawLightMap = true;
            break;
        case 0x0b013019u:
            if (chunk.size != 4u ||
                !chunk.ReadU32(0u, &decoded.lightMapCompute) ||
                decoded.lightMapCompute > 2u) {
                SetError(error, "system display config has invalid light-map compute policy");
                return false;
            }
            sawLightMapCompute = true;
            break;
        case 0x0b01301bu:
            if (chunk.size != 4u ||
                !chunk.ReadU32(0u, &decoded.lightFromMap) ||
                decoded.lightFromMap > 2u) {
                SetError(error, "system display config has invalid light-from-map policy");
                return false;
            }
            sawLightFromMap = true;
            break;
        case 0x0b01301eu:
            // TreeAlwaysHq (CSystemConfigDisplay +0x5c): PackShaderRecur keeps
            // sprite trees on their high-quality mip level when it is set.
            if (chunk.size != 4u ||
                !ReadBool(chunk, 0u, &decoded.treeAlwaysHighQuality)) {
                SetError(error, "system display config has an invalid tree quality setting");
                return false;
            }
            break;
        case 0x0b013021u:
            if (chunk.size != 4u ||
                !ReadBool(chunk, 0u, &decoded.stadiumWaterGeometry)) {
                SetError(error, "system display config has invalid stadium water settings");
                return false;
            }
            break;
        case 0x0b013022u:
            if (chunk.size != 28u ||
                !chunk.ReadU32(12u, &decoded.textureQuality) ||
                !chunk.ReadU32(16u, &decoded.shaderQuality) ||
                !chunk.ReadU32(20u, &decoded.shadowQuality) ||
                !chunk.ReadU32(24u, &decoded.anisotropicFilterQuality) ||
                decoded.textureQuality > 3u || decoded.shaderQuality > 4u ||
                decoded.shadowQuality > 5u ||
                decoded.anisotropicFilterQuality > 6u) {
                SetError(error, "system display config has invalid quality settings");
                return false;
            }
            sawQuality = true;
            break;
        default:
            break;
        }
    }

    if (offset != payload.size || !sawScreen || !sawPostEffects ||
        !sawQuality || !sawGeometryScale || !sawLightMap ||
        !sawLightMapCompute || !sawLightFromMap) {
        SetError(error, "system display config is incomplete");
        return false;
    }
    *display = decoded;
    return true;
}

} // namespace

std::uint32_t SystemConfigDisplay::AnisotropicSampleCount() const {
    if (anisotropicFilterQuality < 2u) {
        return 0u;
    }
    const std::uint32_t quality =
            anisotropicFilterQuality < 6u ? anisotropicFilterQuality : 5u;
    return 2u << (quality - 2u);
}

std::uint32_t SystemConfigDisplay::AntiAliasSampleCount() const {
    constexpr std::uint32_t samples[]{0u, 2u, 4u, 6u, 8u, 16u};
    return antiAliasQuality < sizeof(samples) / sizeof(samples[0])
            ? samples[antiAliasQuality] : 0u;
}

std::uint32_t SystemConfigDisplay::CloudLightOccTargetSize() const {
    constexpr std::uint32_t nominalSize = 256u;
    const std::uint32_t quality = std::min(textureQuality, 3u);
    const std::uint32_t mipSkip = std::min(3u - quality, 2u);
    return nominalSize >> mipSkip;
}

std::uint32_t SystemConfigDisplay::HemiSpecTargetSize() const {
    // The 256-square generated bitmap follows all three texture-quality
    // mip skips: native binds 32 at quality zero and 256 at quality three.
    constexpr std::uint32_t nominalSize = 256u;
    return nominalSize >> (3u - std::min(textureQuality, 3u));
}

bool SystemConfigDisplay::LightFromMapAppliesToLocalVehicle() const {
    return lightFromMap == static_cast<std::uint32_t>(
                                   LightFromMapMode::AllVehicles) ||
           lightFromMap == static_cast<std::uint32_t>(
                                   LightFromMapMode::MyVehicle);
}

bool DecodeSystemConfigDisplayGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        SystemConfigDisplay *display,
        std::string *error) {
    if (bytes == nullptr || display == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid system config GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &references) ||
        classId != SystemConfigClass || bytes[5] != 'B' ||
        bytes[7] != 'C' || bytes[8] != 'R' ||
        !references.externalReferences.empty() ||
        references.bodyOffset > byteCount ||
        byteCount - references.bodyOffset < 8u) {
        SetError(error, "GBX is not a supported compressed CSystemConfig");
        return false;
    }

    const std::uint32_t uncompressedSize =
            ReadU32LE(bytes + references.bodyOffset);
    const std::uint32_t compressedSize =
            ReadU32LE(bytes + references.bodyOffset + 4u);
    const std::size_t compressedOffset = references.bodyOffset + 8u;
    if (uncompressedSize == 0u || uncompressedSize > MaximumBodyBytes ||
        compressedSize == 0u || compressedOffset > byteCount ||
        compressedSize != byteCount - compressedOffset) {
        SetError(error, "system config GBX has invalid compressed body sizes");
        return false;
    }

    std::vector<std::uint8_t> body;
    try {
        body.resize(uncompressedSize);
    } catch (...) {
        SetError(error, "system config GBX body allocation failed");
        return false;
    }
    std::size_t decodedSize = body.size();
    if (lzo1x_decompress_safe(
                bytes + compressedOffset, compressedSize,
                body.data(), &decodedSize) != LZO_E_OK ||
        decodedSize != body.size()) {
        SetError(error, "system config GBX body decompression failed");
        return false;
    }

    const ByteRange root{body.data(), body.size()};
    std::size_t offset = 0u;
    bool foundDisplay = false;
    bool foundVehicleQuality = false;
    bool foundAdvertising = false;
    std::uint32_t advertisingMode = 1u;
    bool advertisingDisabled = false;
    SystemConfigDisplay decoded;
    while (offset < root.size) {
        std::uint32_t id = 0u;
        if (!root.ReadU32(offset, &id)) {
            SetError(error, "system config GBX has a truncated root chunk");
            return false;
        }
        if (id == Facade) {
            offset += 4u;
            break;
        }
        ByteRange payload;
        if (!ReadSkippableChunk(root, &offset, &id, &payload)) {
            SetError(error, "system config GBX has an invalid root chunk");
            return false;
        }
        if (id == DisplayConfigChunk) {
            if (foundDisplay ||
                !DecodeDisplayPayload(payload, &decoded, error)) {
                if (foundDisplay) {
                    SetError(error, "system config GBX has duplicate display settings");
                }
                return false;
            }
            foundDisplay = true;
        } else if (id == VehicleQualityChunk) {
            if (foundVehicleQuality || payload.size != 28u ||
                !payload.ReadU32(0u, &decoded.vehicleQuality) ||
                !payload.ReadU32(4u, &decoded.vehicleParticleQuality) ||
                !payload.ReadU32(8u, &decoded.carProjector) ||
                !payload.ReadU32(24u, &decoded.backgroundQuality)) {
                SetError(error, "system config GBX has invalid vehicle quality settings");
                return false;
            }
            foundVehicleQuality = true;
        } else if (id == 0x0b00502bu) {
            // CSystemConfig::Chunk: +388 mode, +392 disabled, +396 real.
            if (foundAdvertising || payload.size != 12u ||
                !payload.ReadU32(0u, &advertisingMode) ||
                !ReadBool(payload, 4u, &advertisingDisabled)) {
                SetError(error, "system config GBX has invalid advertising settings");
                return false;
            }
            foundAdvertising = true;
        } else if (id == ActiveProfileChunk) {
            bool hasActiveProfile = false;
            // CSystemConfig::Chunk 0x0b005048 archives the enable word at
            // +148 followed by the current profile string at +152.
            if (payload.size < 8u ||
                !ReadBool(payload, 0u, &hasActiveProfile) ||
                !ReadString(payload, 4u, &decoded.activeProfileName)) {
                SetError(error,
                         "system config GBX has invalid active-profile settings");
                return false;
            }
            if (!hasActiveProfile) {
                decoded.activeProfileName.clear();
            }
        }
    }
    if (offset != root.size || !foundDisplay || !foundVehicleQuality) {
        SetError(error, "system config GBX is missing its display settings");
        return false;
    }

    decoded.advertisingMode = advertisingMode;
    decoded.advertisingDisabled = advertisingDisabled;
    *display = decoded;
    return true;
}

} // namespace forevervalidator::config
