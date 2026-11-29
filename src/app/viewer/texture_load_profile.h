#pragma once

// Where texture loading spends its time, by producer (CPU decode and
// conversion included), for FOREVERVIEWER_TEXTURE_PROFILE=1. Times are
// inclusive: a producer that calls another counts the inner one too.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace foreverviewer {

enum class TextureProducer : std::uint8_t {
    DdsBlock, DdsRgb, Tga, TgaFallback, HeightNormal, HeightEffects, Jpeg, Bink, Rgba, Generated, Count
};

struct TextureLoadProfile {
    struct Entry { std::atomic<std::uint64_t> count{0u}, ns{0u}, bytes{0u}; };
    std::array<Entry, static_cast<std::size_t>(TextureProducer::Count)> entries;

    static TextureLoadProfile &Get() {
        static TextureLoadProfile profile;
        return profile;
    }
    static bool Enabled() {
        static const bool enabled = std::getenv("FOREVERVIEWER_TEXTURE_PROFILE") != nullptr;
        return enabled;
    }
    void Print(const char *label) {
        static constexpr const char *Names[] = {"dds-block", "dds-rgb", "tga", "tga-fallback", "height-normal",
                                                "height-effects", "jpeg", "bink", "rgba", "generated"};
        std::fprintf(stderr, "texture producers (%s):", label);
        for (std::size_t index = 0u; index < entries.size(); ++index) {
            Entry &entry = entries[index];
            const auto count = entry.count.exchange(0u);
            const auto ns = entry.ns.exchange(0u);
            const auto bytes = entry.bytes.exchange(0u);
            if (count == 0u) continue;
            std::fprintf(stderr, " %s %llu/%.1f ms/%.1f MB", Names[index], static_cast<unsigned long long>(count),
                         static_cast<double>(ns) / 1.0e6, static_cast<double>(bytes) / (1024.0 * 1024.0));
        }
        std::fprintf(stderr, "\n");
    }
};

class TextureLoadScope {
public:
    TextureLoadScope(TextureProducer producer, std::size_t sourceBytes = 0u)
        : producer_(producer), bytes_(sourceBytes) {
        if (TextureLoadProfile::Enabled()) start_ = std::chrono::steady_clock::now();
    }
    ~TextureLoadScope() {
        if (!TextureLoadProfile::Enabled()) return;
        auto &entry = TextureLoadProfile::Get().entries[static_cast<std::size_t>(producer_)];
        entry.count.fetch_add(1u);
        entry.bytes.fetch_add(bytes_);
        entry.ns.fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - start_).count()));
    }
    void Producer(TextureProducer producer) { producer_ = producer; }
    TextureLoadScope(const TextureLoadScope &) = delete;
    TextureLoadScope &operator=(const TextureLoadScope &) = delete;

private:
    TextureProducer producer_;
    std::size_t bytes_;
    std::chrono::steady_clock::time_point start_{};
};

}  // namespace foreverviewer
