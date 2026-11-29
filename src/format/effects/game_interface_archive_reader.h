#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "format/effects/scene_fx_graph_archive_reader.h"

struct CPlugFilePack;

namespace forevervalidator::effects {

struct GameInterfaceSceneFxSelection {
    std::string applicationPlainPath;
    std::string applicationSelectedPath;
    std::string interfacePlainPath;
    std::string interfaceSelectedPath;
    std::string graphPlainPath;
    std::string graphSelectedPath;
    std::uint32_t interfaceReferenceNodeIndex = 0u;
    std::uint32_t graphReferenceNodeIndex = 0u;
};

struct GameInterfaceSceneFxArchive {
    GameInterfaceSceneFxSelection selection;
    SceneFxGraphArchive archive;
};

// The application path is selected by the caller. The interface and graph
// paths are taken only from their typed archive fields.
bool DecodeGameInterfaceSceneFxSelection(
        const CPlugFilePack &pack,
        std::string_view applicationPlainPath,
        GameInterfaceSceneFxSelection *selection,
        std::string *error = nullptr);

bool DecodeInstalledSceneFxGraphFromGameInterface(
        const CPlugFilePack &pack,
        std::string_view applicationPlainPath,
        GameInterfaceSceneFxArchive *archive,
        std::string *error = nullptr);

} // namespace forevervalidator::effects
