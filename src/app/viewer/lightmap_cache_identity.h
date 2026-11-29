#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

namespace foreverviewer {

inline bool MatchesNativeLightMapCacheId(
        const std::string &cachedUid, const std::string &cachedMood,
        std::uint32_t cachedSize, const std::string &challengeUid,
        const std::string &mood, std::uint32_t atlasSize) {
    // LightMapPackdescFindOrCreate (005ed6f0) copies only the first CMwId
    // of each identifier, then the quality size. Author/title name the pack;
    // they do not participate in LightMapPackdescFind's three-word key.
    return !challengeUid.empty() && cachedUid == challengeUid &&
            cachedMood == mood && cachedSize == atlasSize;
}

// A readable filename can prioritize I/O, but cannot authorize a cache load.
inline bool LightMapCacheFilenameHint(
        std::string identity, std::string mapName, std::string mapAuthor,
        std::string mood, std::string specializationBase,
        std::uint32_t atlasSize) {
    const auto lower = [](std::string &value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
    };
    for (auto *value : {&identity, &mapName, &mapAuthor, &mood,
                       &specializationBase}) lower(*value);
    const char *quality;
    // LightMapPackdescFindOrCreate (005ed6f0) omits the default 2k label.
    // LightMapQualityGetName (00437590) supplies the other quality labels.
    switch (atlasSize) {
    case 2048u: quality = ""; break;
    case 4096u: quality = ".4k"; break;
    case 8192u: quality = ".8k"; break;
    default: return false;
    }
    const auto endsWith = [&](const std::string &suffix) {
        return identity.size() >= suffix.size() &&
               identity.compare(identity.size() - suffix.size(), suffix.size(),
                                suffix) == 0;
    };
    const auto matches = [&](const std::string &qualifier) {
        const std::string tail = qualifier + "." + mood + ".lightmap.zip";
        return identity == mapAuthor + "." + mapName + tail ||
               (mapAuthor.empty() && endsWith("." + mapName + tail)) ||
               (!specializationBase.empty() &&
                endsWith("." + specializationBase + tail));
    };
    // Old unqualified labels are hints too; the actual GBX key is authoritative.
    return matches(quality) || (*quality != '\0' && matches(""));
}

} // namespace foreverviewer
