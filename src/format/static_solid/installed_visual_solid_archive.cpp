#include "format/static_solid/installed_visual_solid_archive.h"

#include <array>
#include <memory>

#include "engine/core/cmw_nod.h"
#include "engine/scene/plug_solid.h"
#include "engine/rendering/plug_tree.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_archive_assembler.h"
#include "format/static_solid/static_solid_archive_payload_decode.h"

std::optional<StaticSolidPrototype> InstalledVisualSolidArchive::LoadFromPack(
        const CPlugFilePack &pack,
        const char *plainPath,
        MaterialAssetRepository *materialAssets) {
    if (plainPath == nullptr || plainPath[0] == '\0') {
        return std::nullopt;
    }
    std::array<char, 2048> selectedPath{};
    if (!pack.SelectedPathForPlainRef(
                plainPath, selectedPath.data(), selectedPath.size())) {
        return std::nullopt;
    }
    const CPlugFileFidContainer_SFileDesc *file =
            pack.FindFileDescByPath(selectedPath.data());
    if (file == nullptr) {
        return std::nullopt;
    }

    StaticSolidArchiveLoadSession archive;
    if (!archive.InstallPackSource(pack)) {
        return std::nullopt;
    }
    if (materialAssets != nullptr) {
        archive.InstallMaterialAssets(*materialAssets);
    }
    CGameCtnReplayStaticSolidDecodedPayload decoded;
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    if (!archive.DecodePackFilePayloadWithStreamFeedback(
                pack, *file, 0u, 1u, plainPath, selectedPath.data(),
                &decoded, &stats) ||
        !decoded.IsReady() || decoded.ByteCount() != file->uncompressedSize) {
        return std::nullopt;
    }

    StaticSolidArchiveAssembler assembler;
    if (!assembler.Assemble(archive.ArchiveGraph(), archive)) {
        return std::nullopt;
    }
    CPlugTree *modelRoot = assembler.ModelRoot(
            StaticSolidArchiveId::FromIndex(0u), std::nullopt);
    if (modelRoot == nullptr) {
        return std::nullopt;
    }
    std::unique_ptr<CPlugTree> visual(
            modelRoot->InternalCreateSolidModelInstance());
    if (!visual) {
        return std::nullopt;
    }
    CMwNodRef<CPlugSolid> solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(visual), 0);
    return StaticSolidPrototype(solid.Get());
}
