#include "app/viewer/lightmap_cache_identity.h"

#include <iostream>

int main() {
    const auto key = [](const char *uid, const char *mood, std::uint32_t size) {
        return foreverviewer::MatchesNativeLightMapCacheId(
                uid, mood, size, "CaseSensitiveUid", "Day", 8192u);
    };
    if (!key("CaseSensitiveUid", "Day", 8192u) ||
        key("OtherUid", "Day", 8192u) || key("casesensitiveuid", "Day", 8192u) ||
        key("CaseSensitiveUid", "Night", 8192u) || key("CaseSensitiveUid", "Day", 2048u) ||
        foreverviewer::MatchesNativeLightMapCacheId("", "Day", 8192u, "", "Day", 8192u)) {
        std::cerr << "native challenge UID/mood/size key changed\n";
        return 1;
    }
    const auto matches = [](const char *identity, std::uint32_t size,
                            const char *author = "Author",
                            const char *base = "") {
        return foreverviewer::LightMapCacheFilenameHint(
                identity, "Map", author, "Day", base, size);
    };
    if (!matches("Author.Map.Day.LightMap.zip", 2048u) ||
        !matches("AUTHOR.MAP.4K.DAY.LIGHTMAP.ZIP", 4096u) ||
        !matches("Author.Map.8k.Day.LightMap.zip", 8192u) ||
        !matches("Author.Map.Day.LightMap.zip", 8192u) ||
        !matches("Other.Map.8k.Day.LightMap.zip", 8192u, "") ||
        !matches("Nadeo.Base.8k.Day.LightMap.zip", 8192u, "Author", "Base")) {
        std::cerr << "readable cache filename hints were rejected\n";
        return 1;
    }
    for (const auto *identity : {"Author.Map.4k.Day.LightMap.zip",
                                 "Other.Map.8k.Day.LightMap.zip",
                                 "Author.Map.8k.Night.LightMap.zip",
                                 "Author.Other.8k.Day.LightMap.zip",
                                 "Author.Map.8k.Day.LightMap.zip.extra",
                                 "Author.Map.8kDay.LightMap.zip"}) {
        if (matches(identity, 8192u)) {
            std::cerr << "unrelated cache filename was preferred: "
                      << identity << '\n';
            return 1;
        }
    }
    if (matches("Author.Map.8k.Day.LightMap.zip", 2048u) ||
        matches("Author.Map.8k.Day.LightMap.zip", 4096u) ||
        matches("Author.Map.Day.LightMap.zip", 0u)) {
        std::cerr << "cache quality validation changed\n";
        return 1;
    }
    return 0;
}
