#include "engine/resources/plug_gpu_source.h"

#include <algorithm>
#include <array>
#include <string>

namespace {
constexpr u32 VHlsl = 0x09074000u, PHlsl = 0x09077000u;
constexpr u32 Vsh = 0x09042000u, Psh = 0x09045000u;
constexpr std::string_view Delimiters = " \t\r\n(){}[],;:!?.!=<>+-*/";
#include "engine/resources/plug_gpu_source_defines.inc"

CMwId LocalId(std::string_view text) {
    CMwId id;
    id.SetLocalName(std::string(text).c_str());
    return id;
}
void AddUnique(std::vector<CMwId> &ids, const CMwId &id) {
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
}
template<std::size_t N>
std::size_t Find(const std::array<std::string_view, N> &names, std::string_view token) {
    return static_cast<std::size_t>(std::find(names.begin(), names.end(), token) - names.begin());
}
}

bool PlugGpuSourceState::Update(u32 classId, std::string_view source,
        const std::vector<CMwId> &vertexUserDefines) {
    if (classId != VHlsl && classId != PHlsl && classId != Vsh && classId != Psh) return false;
    source = source.substr(0u, source.find('\0'));
    defineIds.clear();
    std::size_t position = 0u;
    if (classId != Vsh) {
        while ((position = source.find("DGbx", position)) != std::string_view::npos) {
            const auto end = source.find_first_of(Delimiters, position + 4u);
            if (end == std::string_view::npos) break;
            const auto token = source.substr(position, end - position);
            const auto id = LocalId(token);
            bool known = false;
            if (classId == VHlsl) {
                const auto index = Find(VertexDefines, token);
                known = index < VertexDefines.size();
                if (known && index <= 7u) extraTexCoordStart = static_cast<u32>(index);
                known = known || std::find(vertexUserDefines.begin(), vertexUserDefines.end(), id) != vertexUserDefines.end();
            } else if (classId == PHlsl) {
                const auto index = Find(PixelDefines, token);
                known = index < PixelDefines.size();
                if (known && index <= 7u) extraTexCoordStart = static_cast<u32>(index);
            } else {
                known = Find(AssemblyPixelDefines, token) < AssemblyPixelDefines.size();
            }
            if (classId != Psh) known = known || Find(CommonDefines, token) < CommonDefines.size();
            if (known) AddUnique(defineIds, id);
            ++position;
        }
    }

    if (classId == VHlsl) inputTexCoordUsages.clear();
    else skipSamplers.clear();
    constexpr std::array<std::string_view, 5u> qualityNames{{"VeryLow", "Low", "Medium", "High", "VeryHigh"}};
    const char pipeline = classId == VHlsl || classId == Vsh ? 'V' : 'P';
    position = 0u;
    while ((position = source.find("DTwk", position)) != std::string_view::npos) {
        position += 4u;
        const auto end = std::min(source.find_first_of(Delimiters, position), source.size());
        const auto token = source.substr(position, end - position);
        if (classId == VHlsl && token.substr(0u, 14u) == "VInputUsageTc_") {
            AddUnique(inputTexCoordUsages, LocalId(token.substr(14u)));
            position = end;
            continue;
        }
        if (token.empty() || token.front() != pipeline) continue;
        const auto suffix = token.substr(1u);
        if (suffix.substr(0u, 8u) == "SkipMap_") {
            const auto name = LocalId(suffix.substr(8u));
            if (std::none_of(skipSamplers.begin(), skipSamplers.end(),
                    [&](const auto &entry) { return entry.name == name; })) skipSamplers.push_back({name, false});
            position = end;
        } else if (suffix.substr(0u, 12u) == "QualityLess_") {
            const auto level = Find(qualityNames, suffix.substr(12u));
            if (level == qualityNames.size()) continue;
            if (std::none_of(qualities.begin(), qualities.end(),
                    [&](const auto &entry) { return entry.level == level; }))
                qualities.push_back({LocalId(std::string("DTwk") + std::string(token)), static_cast<u32>(level)});
            position = end;
        }
    }
    return true;
}
