#include "format/config/player_profile_gbx_reader.h"

#include <algorithm>
#include <limits>
#include <new>

#include "format/archive/archive_binary.h"
#include "format/archive/classic_archive_reader.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;
using TmnfFormat::ClassicArchiveIdentifier;
using TmnfFormat::ClassicArchiveReader;

constexpr std::uint32_t TrackManiaPlayerProfileClass = 0x240b5000u;
constexpr std::uint32_t VehicleProfilesChunk = 0x0308c043u;
constexpr std::uint32_t PlayerProfileChunkClass = 0x0308c000u;
constexpr std::uint32_t Facade = 0xfacade01u;
constexpr std::size_t MaximumBodyBytes = 16u * 1024u * 1024u;
constexpr std::uint32_t MaximumVehicleProfiles = 32u;
constexpr std::size_t MaximumStoredIdentifiers = 256u;

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

bool DecodeVehicleProfilesAt(
        const std::uint8_t *body,
        std::size_t bodySize,
        std::size_t payloadOffset,
        std::vector<PlayerVehicleProfile> *vehicles) {
    ClassicArchiveReader reader;
    if (payloadOffset > bodySize ||
        !reader.Open(body + payloadOffset, bodySize - payloadOffset,
                     MaximumStoredIdentifiers)) {
        return false;
    }

    std::uint32_t count = 0u;
    if (!reader.ReadU32(count) || count == 0u ||
        count > MaximumVehicleProfiles) {
        return false;
    }

    std::vector<PlayerVehicleProfile> decoded;
    try {
        decoded.reserve(count);
    } catch (const std::bad_alloc &) {
        return false;
    }
    for (std::uint32_t index = 0u; index < count; ++index) {
        ClassicArchiveIdentifier identifier[3];
        PlayerVehicleProfile vehicle;
        float firstScale = 0.0f;
        float secondScale = 0.0f;
        if (!reader.ReadIdentifier(identifier[0]) ||
            !reader.ReadIdentifier(identifier[1]) ||
            !reader.ReadIdentifier(identifier[2]) ||
            !reader.ReadString(vehicle.skinPath) ||
            !reader.Skip(16u) ||
            // CGamePlayerProfile::SVehicleProfile + 48 is the camera index
            // restored by CTrackManiaRace before the first race frame.
            !reader.ReadU32(vehicle.cameraIndex) ||
            !reader.ReadF32(firstScale) ||
            !reader.ReadF32(secondScale) ||
            identifier[0].text.empty() ||
            identifier[1].text != "Vehicles" ||
            identifier[2].text.empty()) {
            return false;
        }
        vehicle.vehicleModel = std::move(identifier[0].text);
        vehicle.collection = std::move(identifier[1].text);
        vehicle.author = std::move(identifier[2].text);
        decoded.push_back(std::move(vehicle));
    }

    std::uint32_t nextChunk = 0u;
    if (!reader.PeekU32(nextChunk) ||
        (nextChunk != Facade &&
         (nextChunk & 0xfffff000u) != PlayerProfileChunkClass)) {
        return false;
    }
    *vehicles = std::move(decoded);
    return true;
}

bool DecodeProfileBody(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::vector<std::uint8_t> *decodedBody,
        std::string *error) {
    if (bytes == nullptr || decodedBody == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid player profile GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &references) ||
        classId != TrackManiaPlayerProfileClass || bytes[5] != 'B' ||
        bytes[7] != 'C' || bytes[8] != 'R' ||
        !references.externalReferences.empty() ||
        references.bodyOffset > byteCount ||
        byteCount - references.bodyOffset < 8u) {
        SetError(error, "GBX is not a supported compressed player profile");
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
        SetError(error, "player profile GBX has invalid body sizes");
        return false;
    }

    std::vector<std::uint8_t> body;
    try {
        body.resize(uncompressedSize);
    } catch (const std::bad_alloc &) {
        SetError(error, "player profile GBX body allocation failed");
        return false;
    }
    std::size_t decodedSize = body.size();
    if (lzo1x_decompress_safe(
                bytes + compressedOffset, compressedSize,
                body.data(), &decodedSize) != LZO_E_OK ||
        decodedSize != body.size()) {
        SetError(error, "player profile GBX body decompression failed");
        return false;
    }

    *decodedBody = std::move(body);
    return true;
}

} // namespace

bool DecodePlayerVehicleProfilesGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::vector<PlayerVehicleProfile> *vehicles,
        std::string *error) {
    std::vector<std::uint8_t> body;
    if (vehicles == nullptr) {
        SetError(error, "invalid player profile GBX input");
        return false;
    }
    if (!DecodeProfileBody(bytes, byteCount, &body, error)) {
        return false;
    }
    for (std::size_t offset = 0u; offset + 4u <= body.size(); ++offset) {
        if (ReadU32LE(body.data() + offset) == VehicleProfilesChunk &&
            DecodeVehicleProfilesAt(
                    body.data(), body.size(), offset + 4u, vehicles)) {
            return true;
        }
    }
    SetError(error, "player profile GBX has no supported vehicle profiles");
    return false;
}

bool DecodePlayerProfileLoginGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::string *login,
        std::string *error) {
    std::vector<std::uint8_t> body;
    if (login == nullptr || !DecodeProfileBody(bytes, byteCount, &body, error)) {
        return false;
    }
    for (std::size_t offset = 0u; offset + 4u <= body.size(); ++offset) {
        const std::uint32_t chunk = ReadU32LE(body.data() + offset);
        if (chunk != 0x0308c000u && chunk != 0x0308c00fu &&
            chunk != 0x0308c036u && chunk != 0x0308c03du &&
            chunk != 0x0308c05bu) {
            continue;
        }
        ClassicArchiveReader reader;
        std::string decodedLogin;
        std::string nickname;
        std::uint32_t identifier = 0u;
        if (reader.Open(body.data() + offset + 4u, body.size() - offset - 4u,
                        MaximumStoredIdentifiers) &&
            reader.ReadString(decodedLogin) && reader.ReadString(nickname) &&
            // This CMwId can refer to an earlier profile chunk's table.
            // The login precedes it and does not need that identifier resolved.
            reader.ReadU32(identifier) &&
            decodedLogin.find('\0') == std::string::npos) {
            *login = std::move(decodedLogin);
            return true;
        }
    }
    SetError(error, "player profile GBX has no supported login");
    return false;
}

} // namespace forevervalidator::config
