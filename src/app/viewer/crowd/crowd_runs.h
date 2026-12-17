#pragma once

// A crowd's runs, packed: the poses of many runs of one track, every
// `stepMs` from each run's start. Every run is the base run (the first) up
// to the sample where it first differs from it, then its own samples. A
// sample is 16 bytes: the position as three 21-bit integers (origin + n *
// scale, the frame made to hold every pose of the runs packed) and the
// rotation as its three smallest components (20 bits each, the largest
// one's index in 2 bits, that one made positive), and the brake input (0 to
// 1, in sevenths: 3 bits, the last word's top). The GPU reads these words
// as they are (crowd_kernels.h's Pose): a run's position between samples on
// a Catmull-Rom curve, its rotation blended.
//
// Words: the base run's samples (4 words each), then per run its first own
// sample and that sample's word (at `tableWord`), then the runs' own samples.
// A packed file (.fvcp): "FVCP", version 1, runs, samples, step ms, table
// word, origin xyz, scale, word count (64 bits), then the words.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace foreverviewer {

struct CrowdRuns {
    std::uint32_t runs = 0u, samples = 0u, stepMs = 100u, tableWord = 0u;
    glm::vec3 origin{0.0f};
    float scale = 0.0f;
    std::vector<std::uint32_t> words;
};

// A pose of a run: the car's position, rotation and brake input (0 to 1).
struct CrowdRunPose {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    float brake = 0.0f;
};
using CrowdRunPoses = std::vector<CrowdRunPose>;

constexpr std::uint32_t CrowdPositionSteps = 2097151u;  // 21 bits
constexpr std::uint32_t CrowdRotationSteps = 1048575u;  // 20 bits

// The frame (origin, scale) that holds every position from `low` to `high`.
inline void CrowdRunsFrame(const glm::vec3 &low, const glm::vec3 &high, CrowdRuns *pack) {
    const float extent = std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1.0e-3f});
    pack->origin = low;
    // (A step more than the extent needs: the largest position stays below
    // the last step after rounding.)
    pack->scale = extent / static_cast<float>(CrowdPositionSteps - 1u);
}

inline void CrowdRunsEncode(const CrowdRuns &pack, const glm::vec3 &position, glm::quat rotation, float brake,
                            std::uint32_t *out) {
    const auto axis = [&](int k) {
        const double value = std::round((static_cast<double>(position[k]) - pack.origin[k]) / pack.scale);
        return static_cast<std::uint32_t>(std::clamp(value, 0.0, static_cast<double>(CrowdPositionSteps)));
    };
    rotation = glm::normalize(rotation);
    const float components[4] = {rotation.x, rotation.y, rotation.z, rotation.w};
    int largest = 0;
    for (int k = 1; k < 4; ++k)
        if (std::abs(components[k]) > std::abs(components[largest])) largest = k;
    const float sign = components[largest] < 0.0f ? -1.0f : 1.0f;
    std::uint32_t small[3] = {};
    for (int k = 0, j = 0; k < 4; ++k) {
        if (k == largest) continue;
        const double v = std::clamp(static_cast<double>(components[k] * sign) * std::sqrt(2.0), -1.0, 1.0);
        small[j++] = static_cast<std::uint32_t>(std::lround((v + 1.0) * 0.5 * CrowdRotationSteps));
    }
    out[0] = axis(0) | (static_cast<std::uint32_t>(largest) << 21u) | ((small[0] & 0x1ffu) << 23u);
    out[1] = axis(1) | ((small[0] >> 9u) << 21u);
    out[2] = axis(2) | ((small[1] & 0x7ffu) << 21u);
    const auto brakeSteps = static_cast<std::uint32_t>(std::lround(std::clamp(static_cast<double>(brake), 0.0, 1.0) * 7.0));
    out[3] = (small[1] >> 11u) | (small[2] << 9u) | (brakeSteps << 29u);
}

inline void CrowdRunsDecode(const CrowdRuns &pack, const std::uint32_t *in, glm::vec3 *position, glm::quat *rotation,
                            float *brake = nullptr) {
    if (brake != nullptr) *brake = static_cast<float>(in[3] >> 29u) / 7.0f;
    *position = pack.origin + glm::vec3(static_cast<float>(in[0] & 0x1fffffu), static_cast<float>(in[1] & 0x1fffffu),
                                        static_cast<float>(in[2] & 0x1fffffu)) * pack.scale;
    const std::uint32_t largest = (in[0] >> 21u) & 3u;
    const std::uint32_t small[3] = {((in[0] >> 23u) & 0x1ffu) | ((in[1] >> 21u) << 9u),
                                    ((in[2] >> 21u) & 0x7ffu) | ((in[3] & 0x1ffu) << 11u), (in[3] >> 9u) & 0xfffffu};
    float components[4] = {};
    float sum = 0.0f;
    for (std::uint32_t k = 0, j = 0; k < 4u; ++k) {
        if (k == largest) continue;
        components[k] = (static_cast<float>(small[j++]) / static_cast<float>(CrowdRotationSteps) * 2.0f - 1.0f) /
                std::sqrt(2.0f);
        sum += components[k] * components[k];
    }
    components[largest] = std::sqrt(std::max(0.0f, 1.0f - sum));
    *rotation = glm::quat(components[3], components[0], components[1], components[2]);
}

// The runs as the GPU holds them (crowd_kernels.h's Decoded): the base
// run's samples (4 words each) and its rolled distances (a word each, from
// `baseRolledWord`); per run (at `runTableWord`) its first own sample and
// the word of its blocks' table; per block of a run's own samples
// (CrowdBlockSamples) its first word; the blocks. A block: two words, the
// components' widths (x, y, z, the rotation's three, 5 bits each; bit 30
// the brake varies, bit 31 raw) and the rolled distance's (5 bits); then
// its first two samples whole (4 words and the rolled distance's bits
// each); then per further sample, from bit 0 of the next word on, each
// component's second difference (its value less twice the last plus the
// one before, modulo 2^32) at its width, signed, and its brake (3 bits)
// where it varies. Raw: every sample whole. Every sample decodes to its
// words exactly.
constexpr std::uint32_t CrowdBlockSamples = 16u;

struct CrowdCompactRuns {
    std::vector<std::uint32_t> words;
    std::uint32_t baseRolledWord = 0u, runTableWord = 0u;
};

namespace crowd_pack {
inline void Components(const std::uint32_t *in, std::uint32_t rolled, std::uint32_t out[7]) {
    out[0] = in[0] & 0x1fffffu;
    out[1] = in[1] & 0x1fffffu;
    out[2] = in[2] & 0x1fffffu;
    out[3] = ((in[0] >> 23u) & 0x1ffu) | ((in[1] >> 21u) << 9u);
    out[4] = ((in[2] >> 21u) & 0x7ffu) | ((in[3] & 0x1ffu) << 11u);
    out[5] = (in[3] >> 9u) & 0xfffffu;
    out[6] = rolled;
}
inline void Assemble(const std::uint32_t k[7], std::uint32_t largest, std::uint32_t brake, std::uint32_t out[4]) {
    out[0] = k[0] | (largest << 21u) | ((k[3] & 0x1ffu) << 23u);
    out[1] = k[1] | ((k[3] >> 9u) << 21u);
    out[2] = k[2] | ((k[4] & 0x7ffu) << 21u);
    out[3] = (k[4] >> 11u) | (k[5] << 9u) | (brake << 29u);
}
// The bits a signed value takes (0 for 0).
inline std::uint32_t Width(std::int32_t v) {
    if (v == 0) return 0u;
    std::uint32_t magnitude = v < 0 ? ~static_cast<std::uint32_t>(v) : static_cast<std::uint32_t>(v);
    std::uint32_t bits = 1u;
    while (magnitude != 0u) {
        ++bits;
        magnitude >>= 1u;
    }
    return bits;
}
}  // namespace crowd_pack

// `rolled(run, i)`: the rolled distance's bits of a run's sample i.
template <class Rolled>
CrowdCompactRuns CrowdRunsCompact(const CrowdRuns &runs, const Rolled &rolled) {
    using namespace crowd_pack;
    CrowdCompactRuns out;
    std::vector<std::uint32_t> &w = out.words;
    const auto first = [&](std::uint32_t run) { return runs.words[runs.tableWord + run * 2u]; };
    const auto sample = [&](std::uint32_t run, std::uint32_t i) {
        return &runs.words[i < first(run) ? i * 4u : runs.words[runs.tableWord + run * 2u + 1u] + (i - first(run)) * 4u];
    };
    w.assign(runs.words.begin(), runs.words.begin() + static_cast<std::ptrdiff_t>(runs.samples) * 4);
    out.baseRolledWord = static_cast<std::uint32_t>(w.size());
    for (std::uint32_t i = 0u; i < runs.samples; ++i) w.push_back(rolled(0u, i));
    out.runTableWord = static_cast<std::uint32_t>(w.size());
    w.resize(w.size() + runs.runs * 2ull, 0u);
    // (Runs a share per thread, each into words of its own (its words'
    // positions from its first), then laid after one another.)
    const std::uint32_t threads = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::vector<std::uint32_t>> shares(threads);
    std::vector<std::vector<std::uint32_t>> tables(threads);
    const auto encode = [&](std::uint32_t share, std::uint32_t from, std::uint32_t to) {
    std::vector<std::uint32_t> &w = shares[share];
    std::vector<std::uint32_t> &table = tables[share];
    for (std::uint32_t run = from; run < to; ++run) {
        const std::uint32_t own = first(run);
        table.push_back(own);
        table.push_back(0u);
        if (own >= runs.samples) continue;
        const std::uint32_t count = runs.samples - own;
        const std::uint32_t blocks = (count + CrowdBlockSamples - 1u) / CrowdBlockSamples;
        const std::uint32_t tableAt = static_cast<std::uint32_t>(w.size());
        table.back() = tableAt;
        w.resize(w.size() + blocks, 0u);
        for (std::uint32_t block = 0u; block < blocks; ++block) {
            const std::uint32_t start = own + block * CrowdBlockSamples;
            const std::uint32_t n = std::min(CrowdBlockSamples, runs.samples - start);
            w[tableAt + block] = static_cast<std::uint32_t>(w.size());
            std::uint32_t k[CrowdBlockSamples][7];
            std::uint32_t brakes[CrowdBlockSamples];
            bool raw = n < 3u, brakeVaries = false;
            const std::uint32_t largest = (sample(run, start)[0] >> 21u) & 3u;
            for (std::uint32_t m = 0u; m < n; ++m) {
                const std::uint32_t *s = sample(run, start + m);
                Components(s, rolled(run, start + m), k[m]);
                brakes[m] = s[3] >> 29u;
                if (((s[0] >> 21u) & 3u) != largest) raw = true;
                if (brakes[m] != brakes[0]) brakeVaries = true;
            }
            std::uint32_t widths[7] = {};
            std::int32_t d[CrowdBlockSamples][7];
            if (!raw) {
                for (std::uint32_t m = 2u; m < n; ++m)
                    for (int j = 0; j < 7; ++j) {
                        d[m][j] = static_cast<std::int32_t>(k[m][j] - 2u * k[m - 1u][j] + k[m - 2u][j]);
                        widths[j] = std::max(widths[j], Width(d[m][j]));
                    }
                for (int j = 0; j < 7; ++j)
                    if (widths[j] > 31u) raw = true;
            }
            const auto whole = [&](std::uint32_t m) {
                const std::uint32_t *s = sample(run, start + m);
                w.insert(w.end(), s, s + 4);
                w.push_back(k[m][6]);
            };
            if (raw) {
                w.push_back(1u << 31u);
                w.push_back(0u);
                for (std::uint32_t m = 0u; m < n; ++m) whole(m);
                continue;
            }
            std::uint32_t h0 = brakeVaries ? 1u << 30u : 0u;
            for (int j = 0; j < 6; ++j) h0 |= widths[j] << (5u * j);
            w.push_back(h0);
            w.push_back(widths[6]);
            whole(0u);
            whole(1u);
            std::uint64_t bit = 0u;
            const std::size_t stream = w.size();
            const auto put = [&](std::uint32_t value, std::uint32_t width) {
                if (width == 0u) return;
                const std::uint64_t bits = value & (width == 32u ? 0xffffffffu : ((1u << width) - 1u));
                const std::size_t at = stream + static_cast<std::size_t>(bit >> 5u);
                const std::uint32_t off = static_cast<std::uint32_t>(bit & 31u);
                if (w.size() < at + 2u) w.resize(at + 2u, 0u);
                const std::uint64_t shifted = bits << off;
                w[at] |= static_cast<std::uint32_t>(shifted);
                w[at + 1u] |= static_cast<std::uint32_t>(shifted >> 32u);
                bit += width;
            };
            for (std::uint32_t m = 2u; m < n; ++m) {
                for (int j = 0; j < 7; ++j) put(static_cast<std::uint32_t>(d[m][j]), widths[j]);
                if (brakeVaries) put(brakes[m], 3u);
            }
            // (Its words: as far as its bits, and one past: a field's next word is read.)
            w.resize(stream + static_cast<std::size_t>((bit + 31u) >> 5u) + 1u, 0u);
        }
    }
    };
    {
        std::vector<std::thread> workers;
        const std::uint32_t per = (runs.runs + threads - 1u) / threads;
        for (std::uint32_t share = 0u; share < threads; ++share) {
            const std::uint32_t from = std::min(runs.runs, share * per), to = std::min(runs.runs, from + per);
            workers.emplace_back(encode, share, from, to);
        }
        for (std::thread &worker : workers) worker.join();
        std::uint32_t run = 0u;
        for (std::uint32_t share = 0u; share < threads; ++share) {
            const std::uint32_t base = static_cast<std::uint32_t>(w.size());
            const std::vector<std::uint32_t> &words = shares[share];
            const std::vector<std::uint32_t> &table = tables[share];
            for (std::size_t k = 0u; k < table.size(); k += 2u, ++run) {
                const std::uint32_t own = table[k];
                w[out.runTableWord + run * 2u] = own;
                if (own >= runs.samples) continue;
                const std::uint32_t tableAt = table[k + 1u];
                w[out.runTableWord + run * 2u + 1u] = base + tableAt;
                const std::uint32_t blocks = (runs.samples - own + CrowdBlockSamples - 1u) / CrowdBlockSamples;
                // (Its blocks' words, past the share's first.)
                for (std::uint32_t block = 0u; block < blocks; ++block)
                    const_cast<std::vector<std::uint32_t> &>(words)[tableAt + block] += base;
            }
            w.insert(w.end(), words.begin(), words.end());
            shares[share] = {};
        }
    }
    return out;
}

// A sample's words and its rolled distance's bits from the compact runs (as
// the GPU decodes it).
inline void CrowdCompactSample(const CrowdCompactRuns &pack, std::uint32_t samples, std::uint32_t run, std::uint32_t i,
                               std::uint32_t out[4], std::uint32_t *rolledBits) {
    using namespace crowd_pack;
    const std::vector<std::uint32_t> &w = pack.words;
    const std::uint32_t index = std::min(i, samples - 1u);
    const std::uint32_t own = w[pack.runTableWord + run * 2u];
    if (index < own) {
        for (int k = 0; k < 4; ++k) out[k] = w[index * 4u + k];
        *rolledBits = w[pack.baseRolledWord + index];
        return;
    }
    const std::uint32_t j = index - own, m = j % CrowdBlockSamples;
    const std::uint32_t block = w[w[pack.runTableWord + run * 2u + 1u] + j / CrowdBlockSamples];
    const std::uint32_t h0 = w[block], h1 = w[block + 1u];
    if ((h0 >> 31u) != 0u || m < 2u) {
        const std::uint32_t at = block + 2u + m * 5u;
        for (int k = 0; k < 4; ++k) out[k] = w[at + k];
        *rolledBits = w[at + 4u];
        return;
    }
    std::uint32_t widths[7];
    for (int k = 0; k < 6; ++k) widths[k] = (h0 >> (5u * k)) & 31u;
    widths[6] = h1 & 31u;
    const bool brakeVaries = (h0 >> 30u) & 1u;
    std::uint32_t a[7], b[7];
    Components(&w[block + 2u], w[block + 6u], a);
    Components(&w[block + 7u], w[block + 11u], b);
    const std::uint32_t largest = (w[block + 2u] >> 21u) & 3u;
    std::uint32_t brake = w[block + 5u] >> 29u;
    const std::size_t stream = block + 12u;
    std::uint64_t bit = 0u;
    const auto get = [&](std::uint32_t width) -> std::uint32_t {
        if (width == 0u) return 0u;
        const std::size_t at = stream + static_cast<std::size_t>(bit >> 5u);
        const std::uint32_t off = static_cast<std::uint32_t>(bit & 31u);
        const std::uint64_t pair = static_cast<std::uint64_t>(w[at]) | static_cast<std::uint64_t>(w[at + 1u]) << 32u;
        bit += width;
        const std::uint64_t value = (pair >> off) & ((1ull << width) - 1ull);
        // (Signed: sign-extended.)
        return static_cast<std::uint32_t>(static_cast<std::int64_t>(value << (64u - width)) >> (64u - width));
    };
    for (std::uint32_t step = 2u; step <= m; ++step) {
        for (int k = 0; k < 7; ++k) {
            const std::uint32_t next = 2u * b[k] - a[k] + get(widths[k]);
            a[k] = b[k];
            b[k] = next;
        }
        if (brakeVaries) {
            const std::size_t word = stream + static_cast<std::size_t>(bit >> 5u);
            const std::uint32_t off = static_cast<std::uint32_t>(bit & 31u);
            const std::uint64_t pair = static_cast<std::uint64_t>(w[word]) | static_cast<std::uint64_t>(w[word + 1u]) << 32u;
            brake = static_cast<std::uint32_t>((pair >> off) & 7u);
            bit += 3u;
        }
    }
    Assemble(b, largest, brake, out);
    *rolledBits = b[6];
}

// Whether the runs are well formed: the base run's samples before the
// table, every run's own samples within the words. `error` says why not.
// (Runs: CrowdRuns, or any type of its fields: embed.h's.)
template <class Runs>
bool CrowdRunsValid(const Runs &pack, std::string *error = nullptr) {
    const auto fail = [&](const std::string &why) {
        if (error != nullptr) *error = why;
        return false;
    };
    if (pack.runs == 0u || pack.samples == 0u) return fail("no runs");
    if (pack.stepMs == 0u || pack.stepMs % 10u != 0u) return fail("the step is not a multiple of 10 ms");
    if (!(pack.scale > 0.0f) || !std::isfinite(pack.scale) || !std::isfinite(pack.origin.x) ||
        !std::isfinite(pack.origin.y) || !std::isfinite(pack.origin.z))
        return fail("no position frame");
    const std::uint64_t base = static_cast<std::uint64_t>(pack.samples) * 4u;
    if (pack.tableWord < base || static_cast<std::uint64_t>(pack.tableWord) + pack.runs * 2ull > pack.words.size())
        return fail("the run table is outside the words");
    for (std::uint32_t run = 0u; run < pack.runs; ++run) {
        const std::uint32_t first = pack.words[pack.tableWord + run * 2u];
        const std::uint64_t word = pack.words[pack.tableWord + run * 2u + 1u];
        if (first > pack.samples) return fail("run " + std::to_string(run) + " starts past its samples");
        if (first < pack.samples && word + (pack.samples - first) * 4ull > pack.words.size())
            return fail("run " + std::to_string(run) + "'s samples are outside the words");
    }
    if (pack.words.size() > 0xffffffffull) return fail("more words than the GPU can index");
    return true;
}

template <class Runs>
bool CrowdRunsWrite(const std::string &path, const Runs &pack, std::string *error = nullptr) {
    FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        if (error != nullptr) *error = path + " could not be made";
        return false;
    }
    const std::uint32_t header[6] = {0x50435646u /* FVCP */, 1u, pack.runs, pack.samples, pack.stepMs, pack.tableWord};
    const float frame[4] = {pack.origin.x, pack.origin.y, pack.origin.z, pack.scale};
    const std::uint64_t count = pack.words.size();
    bool ok = std::fwrite(header, sizeof header, 1u, file) == 1u && std::fwrite(frame, sizeof frame, 1u, file) == 1u &&
            std::fwrite(&count, sizeof count, 1u, file) == 1u &&
            std::fwrite(pack.words.data(), 4u, pack.words.size(), file) == pack.words.size();
    ok = std::fclose(file) == 0 && ok;
    if (!ok && error != nullptr) *error = path + " could not be written";
    return ok;
}

// False when the file is not a well formed packed crowd (or unreadable).
inline bool CrowdRunsRead(const std::string &path, CrowdRuns *pack, std::string *error = nullptr) {
    const auto fail = [&](const std::string &why) {
        if (error != nullptr) *error = why;
        return false;
    };
    FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return fail(path + " could not be opened");
    std::uint32_t header[6] = {};
    float frame[4] = {};
    std::uint64_t count = 0u;
    bool ok = std::fread(header, sizeof header, 1u, file) == 1u && header[0] == 0x50435646u && header[1] == 1u &&
            std::fread(frame, sizeof frame, 1u, file) == 1u && std::fread(&count, sizeof count, 1u, file) == 1u &&
            count <= 0xffffffffull;
    if (ok) {
        // (The words' count must match the file's size before they are read.)
        const long here = std::ftell(file);
        ok = here >= 0 && std::fseek(file, 0, SEEK_END) == 0;
        const long end = ok ? std::ftell(file) : -1;
        ok = ok && end >= here && static_cast<std::uint64_t>(end - here) == count * 4u && std::fseek(file, here, SEEK_SET) == 0;
    }
    if (ok) {
        pack->runs = header[2];
        pack->samples = header[3];
        pack->stepMs = header[4];
        pack->tableWord = header[5];
        pack->origin = glm::vec3(frame[0], frame[1], frame[2]);
        pack->scale = frame[3];
        pack->words.resize(static_cast<std::size_t>(count));
        ok = std::fread(pack->words.data(), 4u, pack->words.size(), file) == pack->words.size();
    }
    std::fclose(file);
    if (!ok) return fail(path + " is not a packed crowd");
    return CrowdRunsValid(*pack, error);
}

// Packs runs (poses every `stepMs` from their start; past its end, a run
// keeps its last pose): the first is the base. The frame holds every pose.
inline CrowdRuns CrowdRunsPack(const std::vector<CrowdRunPoses> &runs, std::uint32_t stepMs) {
    CrowdRuns pack;
    pack.stepMs = stepMs;
    glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
    for (const auto &run : runs) {
        if (run.empty()) continue;
        ++pack.runs;
        pack.samples = std::max(pack.samples, static_cast<std::uint32_t>(run.size()));
        for (const auto &pose : run) {
            low = glm::min(low, pose.position);
            high = glm::max(high, pose.position);
        }
    }
    if (pack.runs == 0u) return {};
    CrowdRunsFrame(low, high, &pack);
    std::vector<const CrowdRunPoses *> kept;
    for (const auto &run : runs)
        if (!run.empty()) kept.push_back(&run);
    const auto encode = [&](const CrowdRunPoses &run, std::uint32_t i, std::uint32_t *out) {
        const auto &pose = run[std::min<std::size_t>(i, run.size() - 1u)];
        CrowdRunsEncode(pack, pose.position, pose.rotation, pose.brake, out);
    };
    pack.words.resize(static_cast<std::size_t>(pack.samples) * 4u);
    for (std::uint32_t i = 0u; i < pack.samples; ++i) encode(*kept[0], i, &pack.words[i * 4u]);
    pack.tableWord = static_cast<std::uint32_t>(pack.words.size());
    pack.words.resize(pack.words.size() + kept.size() * 2u);
    std::uint32_t sample[4];
    for (std::size_t r = 0u; r < kept.size(); ++r) {
        // (Its first own sample: the first whose words differ from the base's.)
        std::uint32_t first = 0u;
        for (; first < pack.samples; ++first) {
            encode(*kept[r], first, sample);
            if (!std::equal(sample, sample + 4, &pack.words[first * 4u])) break;
        }
        pack.words[pack.tableWord + r * 2u] = first;
        pack.words[pack.tableWord + r * 2u + 1u] = static_cast<std::uint32_t>(pack.words.size());
        for (std::uint32_t i = first; i < pack.samples; ++i) {
            encode(*kept[r], i, sample);
            pack.words.insert(pack.words.end(), sample, sample + 4);
        }
    }
    return pack;
}

}  // namespace foreverviewer
