#include "format/static_solid/static_solid_light_gbx_decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/classic_archive_reader.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t CPlugLightClass = 0x0901d000u;
constexpr std::uint32_t CPlugLightFlagsChunk = 0x0901d002u;
constexpr std::uint32_t GxLightBallClass = 0x04002000u;
constexpr std::uint32_t GxLightBallStateChunk = 0x04002006u;
constexpr std::uint32_t GxLightSpotClass = 0x0400b000u;
constexpr std::uint32_t GxLightFrustumClass = 0x0400a000u;
constexpr std::uint32_t GxLightFrustumStateChunk = 0x0400a006u;
constexpr std::uint32_t GxLightFullStateChunk = 0x04001009u;
constexpr std::uint32_t GxLightPointStateChunk = 0x04003004u;
constexpr std::uint32_t GxLightSpotStateChunk = 0x0400b002u;
constexpr std::size_t GxLightFullStateSize = 52u;
constexpr std::size_t GxLightPointStateSize = 8u;
constexpr std::size_t GxLightBallStateSize = 44u;
constexpr std::size_t GxLightSpotStateSize = 28u;
constexpr std::size_t GxLightFrustumStateSize = 32u;
constexpr std::uint32_t MaximumLightBodyBytes = 16u * 1024u * 1024u;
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
    if (begin > view.size) {
        return std::nullopt;
    }
    for (std::size_t offset = begin; offset + 4u <= view.size; ++offset) {
        if (view.U32(offset) == value) {
            return offset;
        }
    }
    return std::nullopt;
}

bool FinitePositive(float value) {
    return std::isfinite(value) && value > 0.0f;
}

bool ReadPlugLightFlags(
        const View &view,
        const GbxBodyReferenceTable &references,
        std::array<std::uint32_t, 4u> *nodes,
        std::uint32_t *flags) {
    TmnfFormat::ClassicArchiveReader reader;
    if (!reader.Open(view.bytes, view.size, 0u)) return false;
    std::vector<std::uint32_t> inlineNodes{0u};
    // CPlugLight::Chunk (0x89acb0) reads four node references before the
    // flags, including the complete inline GxLight body on its first use.
    const auto readReference = [&](std::uint32_t *reference) {
        std::uint32_t node = 0u;
        if (!reader.ReadU32(node)) return false;
        *reference = node;
        if (node == 0xffffffffu || references.IsExternalNode(node) ||
            std::find(inlineNodes.begin(), inlineNodes.end(), node) !=
                    inlineNodes.end()) return true;
        if (node > references.nodeCount) return false;
        std::uint32_t classId = 0u;
        if (!reader.ReadU32(classId) ||
            (classId != GxLightBallClass && classId != GxLightSpotClass &&
             classId != GxLightFrustumClass)) return false;
        inlineNodes.push_back(node);
        std::uint32_t chunk = 0u;
        while (reader.ReadU32(chunk)) {
            if (chunk == 0xfacade01u) return true;
            std::size_t size = 0u;
            switch (chunk) {
            case GxLightFullStateChunk: size = GxLightFullStateSize; break;
            case GxLightPointStateChunk: size = GxLightPointStateSize; break;
            case GxLightBallStateChunk: size = GxLightBallStateSize; break;
            case 0x0400b001u:
                if (classId != GxLightSpotClass) return false;
                size = 16u;
                break;
            case GxLightSpotStateChunk:
                if (classId != GxLightSpotClass) return false;
                size = GxLightSpotStateSize;
                break;
            case GxLightFrustumStateChunk:
                if (classId != GxLightFrustumClass) return false;
                size = GxLightFrustumStateSize;
                break;
            default: return false;
            }
            if (!reader.Skip(size)) return false;
        }
        return false;
    };
    // The constructor initializes NightOnly, including legacy root chunks
    // which do not archive any flags.
    *flags = 1u;
    bool readLight = false;
    std::uint32_t chunk = 0u;
    while (reader.ReadU32(chunk)) {
        if (chunk == 0xfacade01u)
            return readLight && reader.Remaining() == 0u;
        if (chunk < CPlugLightClass || chunk > CPlugLightFlagsChunk)
            return false;
        for (unsigned index = 0u; index < 4u; ++index) {
            if (!readReference(&(*nodes)[index])) return false;
        }
        if (chunk != CPlugLightClass) {
            if (!reader.ReadU32(*flags)) return false;
            if (chunk == CPlugLightClass + 1u) *flags &= ~2u;
        }
        readLight = true;
    }
    return false;
}

} // namespace

bool DecodeStaticSolidLightGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        const char *plainPath,
        const char *selectedPath,
        CPlugLightDefinition *out) {
    if (bytes == nullptr || out == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    std::uint32_t rootClass = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &rootClass, &references) || rootClass != CPlugLightClass) {
        return false;
    }
    if (references.bodyOffset > byteCount || byteCount < 9u) {
        return false;
    }

    std::vector<unsigned char> decompressedBody;
    View view;
    if (bytes[7] == 'C') {
        if (byteCount - references.bodyOffset < 8u) {
            return false;
        }
        const std::uint32_t bodyByteCount =
                ReadU32LE(bytes + references.bodyOffset);
        const std::uint32_t compressedByteCount =
                ReadU32LE(bytes + references.bodyOffset + 4u);
        const std::size_t compressedOffset = references.bodyOffset + 8u;
        if (bodyByteCount == 0u ||
            bodyByteCount > MaximumLightBodyBytes ||
            compressedByteCount == 0u || compressedOffset > byteCount ||
            compressedByteCount > byteCount - compressedOffset) {
            return false;
        }
        try {
            decompressedBody.resize(bodyByteCount);
        } catch (const std::bad_alloc &) {
            return false;
        }
        std::size_t produced = decompressedBody.size();
        if (lzo1x_decompress_safe(
                    bytes + compressedOffset, compressedByteCount,
                    decompressedBody.data(), &produced) != LZO_E_OK ||
            produced != decompressedBody.size()) {
            return false;
        }
        view = {decompressedBody.data(), decompressedBody.size()};
    } else if (bytes[7] == 'U') {
        view = {bytes + references.bodyOffset,
                byteCount - references.bodyOffset};
    } else {
        return false;
    }

    const auto fullState = FindWord(view, 0u, GxLightFullStateChunk);
    const auto pointState = FindWord(view, 0u, GxLightPointStateChunk);
    const auto ballState = FindWord(view, 0u, GxLightBallStateChunk);
    if (!fullState || !pointState || !ballState ||
        !view.Contains(*fullState + 4u, GxLightFullStateSize) ||
        !view.Contains(*pointState + 4u, GxLightPointStateSize) ||
        !view.Contains(*ballState + 4u, GxLightBallStateSize)) {
        return false;
    }

    const std::size_t full = *fullState + 4u;
    const std::size_t ball = *ballState + 4u;
    CPlugLightDefinition decoded;
    std::array<std::uint32_t, 4u> nodes{};
    if (!ReadPlugLightFlags(view, references, &nodes, &decoded.plugFlags)) return false;
    decoded.flags = view.U32(full + 12u);
    const float intensity = view.F32(full + 16u);
    const float multiplier = view.F32(full + 20u);
    const float specularMultiplier = view.F32(full + 24u);
    const float colorScale =
            std::isfinite(intensity) && std::isfinite(multiplier)
            ? intensity * multiplier : 1.0f;
    const float specularScale =
            std::isfinite(intensity) && std::isfinite(specularMultiplier)
            ? intensity * specularMultiplier : 1.0f;
    decoded.baseColor = {
            view.F32(full), view.F32(full + 4u), view.F32(full + 8u)};
    decoded.intensity = intensity;
    decoded.diffuseMultiplier = multiplier;
    decoded.shadowIntensity = view.F32(full + 32u);
    // GxLight::Chunk(04001009) archives FlareIntensity after
    // ShadowIntensity. LensFlareAdd multiplies this by Intensity; it is
    // independent of DiffuseIntensity.
    decoded.flareIntensity = view.F32(full + 36u);
    decoded.color = {
            decoded.baseColor.x * colorScale,
            decoded.baseColor.y * colorScale,
            decoded.baseColor.z * colorScale};
    decoded.specularColor = {
            view.F32(full) * specularScale,
            view.F32(full + 4u) * specularScale,
            view.F32(full + 8u) * specularScale};
    decoded.shadowColor = {
            view.F32(full + 40u), view.F32(full + 44u),
            view.F32(full + 48u)};
    decoded.radius = view.F32(ball + 4u);
    const float lightingRadius = decoded.radius;
    decoded.specularRadius = view.F32(ball + 8u);
    decoded.shadowRadius = view.F32(ball + 12u);
    // Chunk 04002006 does not serialize the runtime fields in address order.
    // ImageRadius (GxLightBall+0x80) follows FlareMaxDist, before the two
    // attenuation terms at +0x78/+0x7c.
    decoded.imageRadius = view.F32(ball + 20u);
    decoded.attenuationFlags = view.U32(ball);
    decoded.attenuationLinear = view.F32(ball + 24u);
    decoded.attenuationQuadratic = view.F32(ball + 28u);
    decoded.ambientColor = {
            view.F32(ball + 32u), view.F32(ball + 36u),
            view.F32(ball + 40u)};
    const std::size_t point = *pointState + 4u;
    decoded.flareSize = view.F32(point);
    decoded.flareZBias = view.F32(point + 4u);
    decoded.flareMaximumDistance = view.F32(ball + 16u);
    // Chunk (0089acb0) stores these references at +24/+28. ParseTreeLightInternal
    // copies +24 to CHmsLight +104, consumed by LensFlareAdd, not legacy +20.
    if (plainPath != nullptr) {
        for (const GbxBodyExternalReference &reference :
             references.externalReferences) {
            std::string resolved;
            if (!references.ResolvePlainPathForReference(
                        plainPath, reference, &resolved)) {
                continue;
            }
            if (reference.nodeIndex == nodes[2])
                decoded.flareBitmapPath = resolved;
            if (reference.nodeIndex == nodes[3])
                decoded.projectorBitmapPath = resolved;
        }
    }
    if ((decoded.flags & 1u) != 0u && FinitePositive(lightingRadius)) {
        decoded.interactionBoundsRadius = lightingRadius;
    }
    if ((decoded.flags & 8u) != 0u &&
        FinitePositive(decoded.specularRadius) &&
        decoded.specularRadius > decoded.interactionBoundsRadius) {
        decoded.interactionBoundsRadius = decoded.specularRadius;
    }
    if ((decoded.flags & 4u) != 0u &&
        FinitePositive(decoded.shadowRadius) &&
        decoded.shadowRadius > decoded.interactionBoundsRadius) {
        decoded.interactionBoundsRadius = decoded.shadowRadius;
    }
    // Flare-only lights such as CarRearLight have a valid visual radius but
    // none of the diffuse/specular/shadow interaction flags. Native keeps
    // these nodes so CSceneVehicle can drive their intensity even though
    // they do not enter the object-light interaction lists.
    if (!FinitePositive(decoded.radius) ||
        (decoded.interactionBoundsRadius != 0.0f &&
         !FinitePositive(decoded.interactionBoundsRadius)) ||
        !std::isfinite(decoded.color.x) ||
        !std::isfinite(decoded.color.y) ||
        !std::isfinite(decoded.color.z) ||
        !std::isfinite(decoded.specularColor.x) ||
        !std::isfinite(decoded.specularColor.y) ||
        !std::isfinite(decoded.specularColor.z) ||
        !std::isfinite(decoded.flareIntensity)) {
        return false;
    }

    const auto frustumClass = FindWord(view, 0u, GxLightFrustumClass);
    const auto frustumState =
            FindWord(view, 0u, GxLightFrustumStateChunk);
    const auto spotClass = FindWord(view, 0u, GxLightSpotClass);
    const auto spotState = FindWord(view, 0u, GxLightSpotStateChunk);
    if (spotClass && spotState &&
        !view.Contains(*spotState + 4u, GxLightSpotStateSize)) {
        return false;
    }
    if (frustumClass) {
        if (!frustumState ||
            !view.Contains(*frustumState + 4u, GxLightFrustumStateSize)) {
            return false;
        }
        const std::size_t frustum = *frustumState + 4u;
        decoded.type = CPlugLightType::Frustum;
        decoded.gxClassId = GxLightFrustumClass;
        decoded.frustumOrthographic = view.U32(frustum) != 0u;
        decoded.frustumCenter = {
                view.F32(frustum + 4u), view.F32(frustum + 8u),
                view.F32(frustum + 12u)};
        decoded.frustumHalfExtents = {
                view.F32(frustum + 16u), view.F32(frustum + 20u),
                view.F32(frustum + 24u)};
        decoded.frustumFlags = view.U32(frustum + 28u);
        if (decoded.frustumOrthographic &&
            (!FinitePositive(decoded.frustumHalfExtents.x) ||
             !FinitePositive(decoded.frustumHalfExtents.y) ||
             !FinitePositive(decoded.frustumHalfExtents.z) ||
             !std::isfinite(decoded.frustumCenter.x) ||
             !std::isfinite(decoded.frustumCenter.y) ||
             !std::isfinite(decoded.frustumCenter.z))) {
            return false;
        }
    } else if (spotClass && spotState) {
        const std::size_t spot = *spotState + 4u;
        decoded.type = CPlugLightType::Spot;
        decoded.gxClassId = GxLightSpotClass;
        decoded.innerAngleDegrees = view.F32(spot + 4u);
        decoded.outerAngleDegrees = view.F32(spot + 8u);
        decoded.falloff = view.F32(spot + 24u);
        decoded.flareAngleDegrees = view.F32(spot + 12u);
        decoded.shadowInnerAngleDegrees = view.F32(spot + 16u);
        decoded.shadowOuterAngleDegrees = view.F32(spot + 20u);
        decoded.flareFacingCosine = std::cos(
                decoded.flareAngleDegrees * Pi / 360.0f);
        if (!FinitePositive(decoded.innerAngleDegrees) ||
            !FinitePositive(decoded.outerAngleDegrees) ||
            decoded.innerAngleDegrees > decoded.outerAngleDegrees ||
            decoded.outerAngleDegrees > 360.0f ||
            !FinitePositive(decoded.falloff)) {
            return false;
        }
    } else if (FindWord(view, 0u, GxLightBallClass)) {
        decoded.type = CPlugLightType::Ball;
        decoded.gxClassId = GxLightBallClass;
    } else {
        return false;
    }
    if (plainPath != nullptr) {
        decoded.plainPath = plainPath;
    }
    if (selectedPath != nullptr) {
        decoded.selectedPath = selectedPath;
    }
    *out = std::move(decoded);
    return true;
}
