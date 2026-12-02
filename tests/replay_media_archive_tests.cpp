#include "format/replay/replay_challenge_archive.h"
#include "format/replay/replay_file.h"
#include "format/archive/archive_binary32.h"
#include "format/archive/tmnf_gbx_body_reader.h"

#include <cstring>
#include <iostream>
#include <limits>

namespace {

constexpr std::uint32_t Null = UINT32_MAX, Facade = 0xfacade01u, Skip = 0x534b4950u;

struct Archive {
    std::vector<std::uint8_t> bytes;
    std::size_t root = 0u, triangles = 0u, dimensions = 0u, trackRef = 0u, effectId = 0u;
    void Word(std::uint32_t value) {
        for (unsigned shift = 0u; shift < 32u; shift += 8u)
            bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
    void Words(std::initializer_list<std::uint32_t> values) { for (auto value : values) Word(value); }
    void Real(float value) { Word(TmnfArchiveBinary32::Encode(value)); }
    void String(const std::string &text) { Word(text.size()); bytes.insert(bytes.end(), text.begin(), text.end()); }
    void Id(const std::string &text) { Word(0x40000000u); String(text); }
    void Set(std::size_t offset, std::uint32_t word) {
        for (unsigned i = 0u; i < 4u; ++i) bytes.at(offset + i) = (word >> (i * 8u)) & 255u;
    }
};

Archive Fixture(unsigned triangleVersion, unsigned groupVersion, bool wrapped) {
    Archive a;
    a.Word(0x0304300du); a.Id("SnowCar"); a.Id("Alpine"); a.Id("Author");
    a.Words({0x03043011u, Null, Null, 0u, 0x0304301fu});
    a.Id("map-id"); a.Words({0x40000002u, 0x40000003u}); a.String("map");
    a.Id("Day"); a.Words({0x40000002u, 0x40000003u, 32u, 32u, 32u, 0u, 6u, 0u});
    // Decoy chunk and Facade words in a native-unknown editor extension.
    a.Words({0x3f001000u, Skip, 12u, 0x03029001u, Facade, Null});
    a.root = a.bytes.size();
    a.Words({0x03043021u, 1u, 0x03079000u, 0x03079004u, Null, 0x03079005u, 10u, 2u});
    a.Words({2u, 0x03078000u, 0x03078001u}); a.String("track"); a.Words({10u, 2u});
    a.Words({3u, 0x03084000u, 0x03084003u}); a.Real(0.0f); a.Real(3.0f);
    a.Id("new-camera-id"); a.Words({0u, Facade});
    a.trackRef = a.bytes.size();
    a.Words({4u, 0x0304c000u});
    a.triangles = a.bytes.size(); a.Word(0x03029000u + triangleVersion);
    const auto wrapper = a.bytes.size();
    if (wrapped) a.Words({Skip, 0u});
    const auto start = a.bytes.size();
    a.Word(2u); a.Real(0.0f); a.Real(3.0f);
    a.dimensions = a.bytes.size(); a.Words({2u, 3u});
    for (unsigned i = 0u; i < 18u; ++i) a.Real(static_cast<float>(i) - 2.0f);
    a.Word(3u);
    for (unsigned i = 0u; i < 12u; ++i) a.Real(static_cast<float>(i) / 8.0f);
    a.Words({1u, 0u, 1u, 0x10002u});
    if (triangleVersion) { a.Word(7u); for (unsigned i = 0u; i < 6u; ++i) a.Real(float(i)); }
    if (wrapped) a.Set(wrapper + 4u, a.bytes.size() - start);
    a.Words({Facade, 99u, 0x03078004u, 1u, 2u, Facade});
    a.Words({5u, 0x03078000u, 0x03078000u}); a.String("shared");
    a.Words({7u, 1u, 4u, 0x03078002u, 3u, 0x03078003u, 4u, Facade});
    a.String(std::string("clip\x01\xde\xca\xfa", 8u));
    a.Words({0x03079006u, 0x40000006u, 0x03079007u, Null, Facade});
    a.Words({6u, 0x0307a000u, 0x0307a000u + groupVersion, 10u, 2u, 1u});
    a.Words({7u, 0x03079000u, 0x03079005u, 10u, 0u}); a.String("empty"); a.Word(Facade);
    a.Word(2u);
    for (unsigned zone = 0u; zone < 2u; ++zone) {
        if (groupVersion == 3u) { a.Words({10u, 11u, 12u, 13u, 4u}); a.Real(12.5f); }
        if (groupVersion != 0u) a.Word(1u);
        a.Words({27u + zone, 13u, 10u});
        if (groupVersion == 2u) a.Words({10u, 11u, 12u, 13u});
    }
    a.Words({Facade, 6u}); // End-race group aliases the in-game group.
    return a;
}

Archive TimedFixture(std::uint32_t cls, unsigned version, unsigned keys = 3u) {
    auto a = Fixture(1u, 3u, false);
    a.bytes.resize(a.root + 4u);
    a.Words({1u, 0x03079000u, 0x03079005u, 10u, 1u,
             2u, 0x03078000u, 0x03078000u});
    a.String("timed track"); a.Words({10u, 1u, 3u, cls});
    a.triangles = a.bytes.size();
    const auto buffer = [&](unsigned stride) {
        a.Word(keys);
        for (unsigned i = 0u; i < keys; ++i) {
            a.Real(i == 0u ? 2.0f : i + 1u == keys ? 4.0f : 100.0f);
            for (unsigned offset = 4u; offset < stride; offset += 4u) a.Word(0u);
        }
    };
    if (version != Null) {
        if (cls == 0x03084000u) {
            a.Word(0x03084003u); a.Real(2.0f); a.Real(4.0f); a.Id("camera"); a.Word(0u);
        } else if (cls == 0x030e5000u) {
            a.Word(cls + version); a.Real(2.0f); a.Real(4.0f); a.Word(Null);
            if (version) a.Word(0u);
        } else if (cls == 0x030a2000u) {
            a.Word(cls + 5u); buffer(96u);
        } else if (cls == 0x030ab000u) {
            a.Word(cls); buffer(8u); a.Words({0u, 0u, 0u, 0u});
        } else if (cls == 0x030a5000u || cls == 0x030a8000u) {
            a.Word(cls == 0x030a5000u ? cls : cls + 1u);
            if (cls == 0x030a8000u) a.String("text");
            a.Words({4u, 0x07010000u, 0x07010000u + version}); buffer(48u);
            for (unsigned i = 0u; i < version - 1u; ++i) a.Word(0u);
            a.Word(Facade);
            if (cls == 0x030a5000u) { a.bytes.push_back(0u); a.String(""); }
        } else if (cls == 0x030a7000u) {
            a.Word(cls + (version >= 4u ? 4u : version));
            if (version == 0u) { a.Real(-100.0f); a.Real(200.0f); a.Word(0u); }
            else { a.bytes.push_back(0u); a.String(""); }
            if (version >= 4u) a.Word(version - 4u);
            buffer(version == 5u ? 24u : 12u);
        }
    }
    a.Words({Facade, Facade}); a.String("timed clip");
    a.Words({Facade, Null, Null});
    return a;
}

ReplayChallengeMedia Decode(const Archive &a, const std::vector<std::uint32_t> &external = {}) {
    GbxBodyReferenceTable refs;
    refs.nodeCount = 7u; refs.externalNodeIndices = external;
    CGameCtnReplayMapInput map;
    ReplayChallengeMetadata metadata;
    if (ReadReplayChallengeBody(a.bytes.data(), a.bytes.size(), refs, &map, &metadata) !=
            ReplayFileReadError::Success || map.DefaultCollectionName() != "Alpine") {
        std::cerr << "ordinary map decoding regressed\n";
        std::exit(1);
    }
    return metadata.media;
}

bool Check(bool ok, const char *message) { if (!ok) std::cerr << message << '\n'; return ok; }

} // namespace

int main() {
    bool okay = true;
    for (unsigned triangleVersion = 0u; triangleVersion < 2u; ++triangleVersion)
        for (unsigned groupVersion = 0u; groupVersion < 4u; ++groupVersion)
            for (bool wrapped : {false, true}) {
                const auto input = Fixture(triangleVersion, groupVersion, wrapped);
                const auto media = Decode(input);
                okay &= Check(media.status == ReplayMediaArchiveStatus::Decoded && media.nodes.size() == 7u,
                              "complete media graph rejected");
                if (media.status != ReplayMediaArchiveStatus::Decoded) continue;
                okay &= Check(media.introClip == 1u && media.inGameGroup == 6u && media.endRaceGroup == 6u &&
                        media.nodes.at(1u).children == std::vector<std::uint32_t>({2u, 5u}) &&
                        media.nodes.at(2u).children == std::vector<std::uint32_t>({3u, 4u}) &&
                        media.nodes.at(5u).children == std::vector<std::uint32_t>({4u}) &&
                        media.nodes.at(2u).keepPlaying == 1u && media.nodes.at(2u).trackFlag == 2u &&
                        media.nodes.at(5u).keepPlaying == 3u && media.nodes.at(5u).trackFlag == 4u,
                        "reference identity/order or raw track flags lost");
                const auto &triangle = *media.nodes.at(4u).triangles;
                okay &= Check(triangle.keyCount == 2u && triangle.vertexCount == 3u &&
                        triangle.times == std::vector<float>({0.0f, 3.0f}) && triangle.positions.size() == 6u &&
                        triangle.positions.back().z == 15.0f && triangle.colors[2u][3u] == 11.0f / 8.0f &&
                        triangle.triangles[0u][2u] == 0x10002u &&
                        triangle.field60 == (triangleVersion ? 7u : 1u) &&
                        triangle.fields64[2u] == (triangleVersion ? 2.0f : 1.0f),
                        "triangle archive payload differs");
                const auto &zones = media.nodes.at(6u).triggers;
                const auto firstField = groupVersion >= 2u ? 10u : groupVersion == 1u ? 0u : UINT32_MAX;
                okay &= Check(zones.size() == 2u && zones[1u].cells[0u].x == 28u &&
                        zones[0u].fields[0u] == firstField &&
                        zones[0u].condition == (groupVersion == 3u ? 4u : 0u) &&
                        zones[0u].conditionValue == (groupVersion == 3u ? 12.5f : 0.0f),
                        "trigger version/defaults differ");
                const auto visual = triangle.Evaluate(1.5f);
                const auto bounds = triangle.Bounds();
                okay &= Check(visual && visual->vertices.size() == 3u && visual->visible &&
                        visual->vertices.front().position.x == 2.5f &&
                        visual->vertices.front().normal.z == -1.0f &&
                        visual->indices == std::vector<std::uint16_t>({0u, 1u, 2u}) &&
                        bounds && bounds->center.x == 5.5f && bounds->halfExtents.x == 7.5f,
                        "native triangle generation/bounds differ");
                const auto cameraTime = media.BlockTimeRange(3u);
                const auto triangleTime = media.BlockTimeRange(4u);
                const auto clipTime = media.ClipTiming(1u);
                okay &= Check(cameraTime && triangleTime && clipTime &&
                        cameraTime->start == 0.0f && cameraTime->end == 3.0f &&
                        triangleTime->start == 0.0f && triangleTime->end == 3.0f &&
                        clipTime->start == 0.0f && clipTime->stop == 3.0f &&
                        clipTime->playerEnd == std::numeric_limits<float>::max(),
                        "native clip/block timing differs");
            }

    for (const auto cls : {0x03084000u, 0x030e5000u, 0x030a2000u, 0x030ab000u,
                           0x030a5000u, 0x030a8000u, 0x030a7000u}) {
        const std::vector<unsigned> versions = cls == 0x030a5000u || cls == 0x030a8000u
                ? std::vector<unsigned>{3u, 4u, 5u} : cls == 0x030a7000u
                ? std::vector<unsigned>{0u, 1u, 4u, 5u} : cls == 0x030e5000u
                ? std::vector<unsigned>{0u, 1u} : std::vector<unsigned>{0u};
        for (const auto version : versions) {
            const auto archive = TimedFixture(cls, version);
            const auto media = Decode(archive);
            const auto block = media.BlockTimeRange(3u), clip = media.BlockTimeRange(1u);
            const auto timing = media.ClipTiming(1u);
            okay &= Check(block && !clip && timing && block->start == 2.0f && block->end == 4.0f &&
                    timing->start == 0.0f && timing->stop == 4.0f && timing->playerEnd == 4.0f,
                    "block keys/effect delegation or clip constructor timing differs");
            for (std::size_t size = archive.triangles; size < archive.bytes.size(); ++size) {
                auto partial = archive; partial.bytes.resize(size);
                okay &= Check(Decode(partial).status != ReplayMediaArchiveStatus::Decoded,
                              "truncated timed payload accepted");
            }
            if (cls != 0x03084000u && cls != 0x030e5000u) {
                const auto empty = Decode(TimedFixture(cls, version, 0u));
                okay &= Check(empty.status == ReplayMediaArchiveStatus::Decoded &&
                        !empty.BlockTimeRange(3u) && !empty.ClipTiming(1u),
                        "empty keys fabricated a playback lifetime");
                const auto single = Decode(TimedFixture(cls, version, 1u)).BlockTimeRange(3u);
                okay &= Check(single && single->start == 2.0f && single->end == 2.0f,
                              "single key lifetime differs");
            }
        }
    }
    for (const auto cls : {0x03084000u, 0x030e5000u}) {
        const auto defaults = Decode(TimedFixture(cls, Null)).BlockTimeRange(3u);
        okay &= Check(defaults && defaults->start == 0.0f && defaults->end == 1.0f,
                      "direct block constructor timing defaults lost");
    }
    auto timingGraph = Decode(Fixture(1u, 3u, false));
    timingGraph.nodes.at(2u).keepPlaying = 0u;
    timingGraph.nodes.at(5u).keepPlaying = 0u;
    timingGraph.nodes.at(3u).timeRange->end = 100.0f;
    okay &= Check(timingGraph.ClipTiming(1u)->stop == 3.0f &&
            timingGraph.ClipTiming(1u)->playerEnd == 3.0f,
            "clip stop used all blocks instead of each track's last block");
    timingGraph.nodes.at(4u).triangles->times.back() = -1.0f;
    okay &= Check(timingGraph.ClipTiming(1u)->stop == 0.0f,
                  "negative last-block end replaced the native zero minimum");
    timingGraph.nodes.at(2u).children.clear(); timingGraph.nodes.at(5u).children.clear();
    timingGraph.nodes.at(2u).keepPlaying = 2u;
    okay &= Check(timingGraph.ClipTiming(1u)->stop == 0.0f &&
            timingGraph.ClipTiming(1u)->playerEnd == std::numeric_limits<float>::max(),
            "empty KeepPlaying track failed to extend the clip player");
    timingGraph.nodes.at(2u).children = {42u};
    okay &= Check(!timingGraph.ClipTiming(1u), "missing block was treated as zero duration");
    timingGraph.nodes.at(1u).children = {42u};
    okay &= Check(!timingGraph.ClipTiming(1u), "missing track was treated as zero duration");
    timingGraph.status = ReplayMediaArchiveStatus::Unsupported;
    okay &= Check(!timingGraph.BlockTimeRange(3u) && !timingGraph.ClipTiming(1u),
                  "unsupported media exposed partial timing");
    auto wrongClass = TimedFixture(0x030a2000u, 0u);
    wrongClass.Set(wrongClass.triangles, 0x03084003u);
    okay &= Check(Decode(wrongClass).status == ReplayMediaArchiveStatus::Unsupported,
                  "Custom camera accepted a CameraGame-only chunk");

    const auto input = Fixture(1u, 3u, false);
    for (std::size_t size = input.root + 4u; size < input.bytes.size(); ++size) {
        auto partial = input; partial.bytes.resize(size);
        const auto media = Decode(partial);
        okay &= Check(media.status != ReplayMediaArchiveStatus::Decoded && media.nodes.empty() &&
                              media.introClip == Null, "truncated graph leaked partial ownership");
    }
    auto invalid = input; invalid.Set(input.dimensions, UINT32_MAX);
    okay &= Check(Decode(invalid).status == ReplayMediaArchiveStatus::Malformed, "overflowing dimensions accepted");
    invalid = input; invalid.Set(input.triangles, 0x03029002u);
    const auto unknown = Decode(invalid);
    okay &= Check(unknown.status == ReplayMediaArchiveStatus::Unsupported && unknown.nodes.empty() &&
            unknown.issueOffset == input.triangles && unknown.issueChunk == 0x03029002u,
            "unknown chunk skipped or misdiagnosed");
    invalid = Fixture(1u, 3u, true); invalid.Set(invalid.triangles, 0x03029002u);
    okay &= Check(Decode(invalid).status == ReplayMediaArchiveStatus::Unsupported,
                  "unknown wrapped chunk silently skipped");
    invalid = Fixture(1u, 3u, true); invalid.Set(invalid.triangles + 8u, 4u);
    okay &= Check(Decode(invalid).status == ReplayMediaArchiveStatus::Malformed,
                  "known wrapped chunk escaped its boundary");
    invalid = input; invalid.Set(input.trackRef, 2u);
    okay &= Check(Decode(invalid).status == ReplayMediaArchiveStatus::Malformed, "cyclic reference accepted");
    invalid = input; invalid.Set(input.trackRef, 8u);
    okay &= Check(Decode(invalid).status == ReplayMediaArchiveStatus::Malformed, "out-of-table node accepted");
    okay &= Check(Decode(input, {1u}).status == ReplayMediaArchiveStatus::Unsupported,
                  "external media reference fabricated inline data");
    // Clip chunk 003 holds 005's tracks and name; the game re-adds the
    // tracks in order after reading them.
    invalid = input; invalid.Set(input.root + 20u, 0x03079003u);
    {
        const auto older = Decode(invalid);
        const auto current = Decode(input);
        okay &= Check(older.status == ReplayMediaArchiveStatus::Decoded &&
                              older.nodes.at(older.introClip).children ==
                                      current.nodes.at(current.introClip).children,
                      "clip chunk 003 not read as 005's tracks and name");
    }

    auto triangle = *Decode(input).nodes.at(4u).triangles;
    triangle.times.clear();
    okay &= Check(!triangle.Evaluate(0.0f), "missing keys accepted");
    triangle = *Decode(input).nodes.at(4u).triangles; triangle.colors.resize(2u);
    okay &= Check(!triangle.Evaluate(0.0f), "short colors accepted");
    triangle = *Decode(input).nodes.at(4u).triangles; triangle.times = {3.0f, 0.0f};
    okay &= Check(!triangle.Evaluate(0.0f), "unordered keys accepted");
    triangle = *Decode(input).nodes.at(4u).triangles; triangle.triangles.clear();
    okay &= Check(!triangle.Evaluate(0.0f)->visible, "empty indices still visible");
    okay &= Check(!triangle.Evaluate(std::numeric_limits<float>::quiet_NaN()), "nonfinite time accepted");
    return okay ? 0 : 1;
}
