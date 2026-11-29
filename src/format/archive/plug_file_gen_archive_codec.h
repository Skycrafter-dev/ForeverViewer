#pragma once

#include "engine/core/engine_types.h"
#include "engine/rendering/plug_image_layout.h"

#include <array>
#include <cstdint>
#include <new>
#include <utility>
#include <vector>

namespace TmnfFormat {

struct FileGenArchiveData {
    u32 archivedVersion = 0u;
    u32 kind = 0u;
    std::vector<u32> integerParameters;
    std::vector<std::array<float, 4u>> vectorParameters;
    std::vector<float> floatParameters;
    std::vector<unsigned char> pixelBytes;
};

inline bool FileGenPixelByteCount(const std::vector<u32> &parameters, u32 *out) {
    if (out == nullptr || parameters.size() < 3u) return false;
    const u32 components = parameters[2] & 7u;
    const u32 format = parameters.size() >= 4u ? parameters[3] & 15u : 0u;
    const u32 levels = parameters.size() >= 5u ? parameters[4] & 31u : 1u;
    const PlugImageLayout layout{parameters[0], parameters[1], 1u,
        1u | (components << 2u) | (format << 5u) | (levels << 15u)};
    return layout.ByteCount(true, out);
}

// Decode a fresh descriptor. ArchiveLoad (008735f0) reads only these arrays
// for every version; its ReGenerate callback is a separate runtime operation.
template <typename Reader>
bool ReadFileGenArchiveParameters(Reader &reader, FileGenArchiveData &result, bool retainArrays = true) {
    if (!reader.ReadU32(&result.archivedVersion)) return false;
    const bool versioned = (result.archivedVersion & 0x80000000u) != 0u;
    const u32 version = versioned ? result.archivedVersion & 0x7fffffffu : 0u;
    result.kind = result.archivedVersion;
    if (versioned && !reader.ReadU32(&result.kind)) return false;
    const auto count = [&](u32 stride, u32 *value) {
        return reader.ReadU32(value) && *value <= 0x100000u &&
               *value <= reader.Remaining() / stride;
    };
    try {
        u32 size = 0u;
        if (!count(4u, &size)) return false;
        result.integerParameters.resize(size);
        for (u32 &value : result.integerParameters)
            if (!reader.ReadU32(&value)) return false;
        if (!count(16u, &size)) return false;
        if (retainArrays) {
            result.vectorParameters.resize(size);
            for (auto &value : result.vectorParameters)
                for (float &component : value)
                    if (!reader.ReadF32(&component)) return false;
        } else if (!reader.Skip(size * 16u)) return false;
        if (versioned) {
            if (!count(4u, &size)) return false;
            if (retainArrays) {
                result.floatParameters.resize(size);
                for (float &value : result.floatParameters)
                    if (!reader.ReadF32(&value)) return false;
            } else if (!reader.Skip(size * 4u)) return false;
        }
        if (version == 0u && (result.kind == 5u || result.kind == 6u)) {
            const u32 component = result.kind == 5u ? 2u : 1u;
            if (result.integerParameters.size() <= component) return false;
            result.integerParameters[component] = (result.integerParameters[component] != 0u) + 3u;
        }
        if (version == 1u && result.kind == 9u && result.integerParameters.size() >= 5u)
            result.integerParameters[4] = result.integerParameters[4] == 0u;
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

template <typename Reader>
bool ReadFileGenArchive(Reader &reader, FileGenArchiveData *out = nullptr) {
    FileGenArchiveData result;
    if (!ReadFileGenArchiveParameters(reader, result, out != nullptr)) return false;
    try {
        u32 size = 0u;
        if (result.kind == 9u) {
            if (!FileGenPixelByteCount(result.integerParameters, &size) || size > reader.Remaining())
                return false;
            if (out != nullptr) {
                result.pixelBytes.resize(size);
                if (size != 0u && !reader.Read(result.pixelBytes.data(), size)) return false;
            } else if (!reader.Skip(size)) return false;
        }
    } catch (const std::bad_alloc &) {
        return false;
    }
    if (out != nullptr) *out = std::move(result);
    return true;
}

}  // namespace TmnfFormat
