#include "format/config/ambient_occlusion_gbx_reader.h"
#include "format/compression/lzo1x.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace forevervalidator::config;
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t Ambient = 0x06026000u;
constexpr std::uint32_t Mood = 0x0303a000u;
constexpr std::uint32_t End = 0xfacade01u;
constexpr const char *Path = "Rally\\Mood\\Day.gbx";

void Word(Bytes &bytes, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(value >> shift);
}
void Real(Bytes &bytes, float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    Word(bytes, bits);
}
void Text(Bytes &bytes, const std::string &value) {
    Word(bytes, value.size());
    bytes.insert(bytes.end(), value.begin(), value.end());
}
Bytes Gbx(std::uint32_t classId, const Bytes &body, bool compressed = false,
          const std::vector<std::string> &refs = {}, std::uint32_t inlineCount = 0,
          bool useFile = true) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(bytes, classId);
    Word(bytes, 0u);
    Word(bytes, 1u + refs.size() + inlineCount);
    Word(bytes, refs.size());
    if (!refs.empty()) {
        Word(bytes, 0u);
        Word(bytes, 0u);
        for (std::size_t i = 0; i < refs.size(); ++i) {
            Word(bytes, 1u);
            Text(bytes, refs[i]);
            Word(bytes, i + 1u);
            Word(bytes, useFile ? 1u : 0u);
            Word(bytes, 0u);
        }
    }
    if (compressed) {
        bytes[7] = 'C';
        Bytes packed(body.size() * 2u + 64u);
        std::size_t size = packed.size();
        Lzo1xDictionary dictionary;
        if (lzo1x_1_compress(body.data(), body.size(), packed.data(), &size,
                            dictionary) != LZO_E_OK) return {};
        Word(bytes, body.size());
        Word(bytes, size);
        bytes.insert(bytes.end(), packed.begin(), packed.begin() + size);
    } else {
        bytes.insert(bytes.end(), body.begin(), body.end());
    }
    return bytes;
}
Bytes AmbientBody(float power = 1.5f, std::uint32_t taps = 21u) {
    Bytes bytes;
    Word(bytes, Ambient);
    Real(bytes, 0.024f);
    Real(bytes, power);
    Word(bytes, taps);
    // Native TMO Day values, preserved as serialized binary32 words.
    for (float value : {0.40784311294555664f, 0.5254902839660645f, 0.5921568870544434f}) {
        Real(bytes, value);
    }
    Word(bytes, End);
    return bytes;
}
bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}
bool DecodeMood(const Bytes &bytes, DecorationMoodAmbientSettings *out) {
    return DecodeDecorationMoodAmbientSettingsGbx(bytes.data(), bytes.size(), Path, out);
}

bool TestAmbient() {
    bool okay = true;
    for (const bool compressed : {false, true}) {
        for (const auto taps : {0u, 2u, 15u, 21u, UINT32_MAX}) {
            auto bytes = Gbx(Ambient, AmbientBody(1.5f, taps), compressed);
            AmbientOcclusionSettings settings;
            okay &= Check(DecodeAmbientOcclusionGbx(bytes.data(), bytes.size(), &settings) &&
                                  settings.radius == 0.024f && settings.power == 1.5f &&
                                  settings.blurTapCount == taps &&
                                  settings.midGray == std::array<float, 3>{0.40784311294555664f,
                                          0.5254902839660645f, 0.5921568870544434f},
                          "ambient archive changed native fields or rounded the tap count early");
            settings.power = -7.0f;
            for (std::size_t size = 0; size < bytes.size(); ++size) {
                okay &= Check(!DecodeAmbientOcclusionGbx(bytes.data(), size, &settings) &&
                                      settings.power == -7.0f,
                              "truncated ambient archive changed its output");
            }
            bytes.push_back(0u);
            okay &= Check(!DecodeAmbientOcclusionGbx(bytes.data(), bytes.size(), &settings),
                          "ambient archive ignored trailing data");
        }
    }
    Bytes empty;
    Word(empty, End);
    const auto defaults = Gbx(Ambient, empty);
    AmbientOcclusionSettings settings;
    okay &= Check(DecodeAmbientOcclusionGbx(defaults.data(), defaults.size(), &settings) &&
                          settings.radius == 0.024f && settings.power == 3.0f &&
                          settings.blurTapCount == 15u && settings.midGray == std::array<float, 3>{.5f, .5f, .5f},
                  "omitted ambient chunk did not retain native constructor defaults");
    const auto nan = Gbx(Ambient, AmbientBody(std::numeric_limits<float>::quiet_NaN()));
    return Check(!DecodeAmbientOcclusionGbx(nan.data(), nan.size(), &settings),
                 "ambient archive accepted non-finite fields") && okay;
}

bool TestMoodReferences() {
    Bytes body;
    Word(body, Mood);
    body.resize(body.size() + 20u, 0u);
    Word(body, Mood + 1u);
    Real(body, 0.5f);
    Word(body, 1u);
    // Chunk-like bytes in a string must not be scanned as real fields.
    Bytes fake;
    Word(fake, Mood + 5u);
    Word(fake, 99u);
    Text(body, std::string(fake.begin(), fake.end()));
    Word(body, Mood + 2u);
    body.resize(body.size() + 20u, 0u);
    for (auto word : {Mood + 3u, 1u, Mood + 4u, 2u, Mood + 5u, 3u, End}) Word(body, word);
    bool okay = true;
    for (bool compressed : {false, true}) {
        for (bool useFile : {false, true}) {
            const auto bytes = Gbx(Mood, body, compressed,
                    {"Skin.gbx", "World.PackLightMap.gbx", "Day.AmbientOcc.gbx"}, 0u, useFile);
            DecorationMoodAmbientSettings settings;
            okay &= Check(DecodeMood(bytes, &settings) &&
                                  settings.ambientPath == "Rally\\Mood\\Day.AmbientOcc.gbx" &&
                                  settings.lightMapPackPath == "Rally\\Mood\\World.PackLightMap.gbx",
                          "mood lost typed references or scanned a chunk inside a string");
            settings.ambientPath = "unchanged";
            for (std::size_t size = 0; size < bytes.size(); ++size) {
                okay &= Check(!DecodeDecorationMoodAmbientSettingsGbx(bytes.data(), size, Path, &settings) &&
                                      settings.ambientPath == "unchanged",
                              "truncated mood archive changed its output");
            }
        }
    }
    return okay;
}

bool TestInlineAndNull() {
    Bytes body;
    for (auto word : {Mood + 5u, 1u, Ambient}) Word(body, word);
    auto ambient = AmbientBody();
    body.insert(body.end(), ambient.begin(), ambient.end());
    // Reusing a serialized node index does not repeat its class and body.
    for (auto word : {Mood + 5u, 1u, End}) Word(body, word);
    DecorationMoodAmbientSettings settings;
    bool okay = Check(DecodeMood(Gbx(Mood, body, false, {}, 1u), &settings) &&
                              settings.ambientPath.empty() && settings.parameters.power == 1.5f &&
                              settings.parameters.blurTapCount == 21u,
                      "inline ambient settings or node reuse were lost");
    body.resize(body.size() - 4u);
    for (auto word : {Mood + 4u, UINT32_MAX, Mood + 5u, UINT32_MAX, End}) Word(body, word);
    okay &= Check(DecodeMood(Gbx(Mood, body, true, {}, 1u), &settings) &&
                          settings.lightMapPackPath.empty() && settings.ambientPath.empty() &&
                          settings.parameters.power == 3.0f && settings.parameters.blurTapCount == 15u,
                  "null ambient reference did not select the constructor fallback");
    for (auto chunk : {Mood + 4u, Mood + 5u, Mood + 6u}) {
        Bytes invalid;
        for (auto word : {chunk, 99u, End}) Word(invalid, word);
        okay &= Check(!DecodeMood(Gbx(Mood, invalid), &settings),
                      "mood accepted an unresolved reference or unknown chunk");
    }
    return okay;
}

bool TestOverflowLighting() {
    bool okay = true;
    for (const bool compressed : {false, true}) {
        for (const auto flag : {0u, 1u, 2u, UINT32_MAX}) {
            Bytes body;
            // Night moods archive a 0.404 shadow strength.
            for (auto word : {Mood + 2u, 1u, 2u, 0x3eced917u, flag ^ 1u, flag, End})
                Word(body, word);
            const auto bytes = Gbx(Mood, body, compressed);
            DecorationMoodAmbientSettings settings;
            okay &= Check(DecodeMood(bytes, &settings) &&
                                  settings.lightOutsideVpacker == (flag != 0u),
                          "overflow lighting did not use the mood's second archived Boolean");
            okay &= Check(settings.vehicleShadowStrength == 0.404f && settings.vehicleShadowCount == 1u,
                          "mood car shadow count and strength were not read from their archived words");
            for (std::size_t size = 0; size < bytes.size(); ++size) {
                settings.lightOutsideVpacker = flag == 0u;
                okay &= Check(!DecodeDecorationMoodAmbientSettingsGbx(
                                      bytes.data(), size, Path, &settings) &&
                                      settings.lightOutsideVpacker == (flag == 0u),
                              "truncated overflow lighting archive changed its output");
            }
        }
    }
    Bytes body;
    Word(body, End);
    DecorationMoodAmbientSettings settings;
    settings.lightOutsideVpacker = true;
    okay &= Check(DecodeMood(Gbx(Mood, body), &settings) && !settings.lightOutsideVpacker &&
                          settings.vehicleShadowStrength == 1.0f,
                  "missing mood lighting chunk did not retain the native defaults");
    return okay;
}
} // namespace

int main() {
    return TestAmbient() && TestMoodReferences() && TestInlineAndNull() &&
                   TestOverflowLighting() ? 0 : 1;
}
