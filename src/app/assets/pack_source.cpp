#include "app/assets/game_files.h"

#include <cstring>

#include "format/pack/installed/installed_pack_session.h"

namespace foreverviewer::assets {

forevervalidator::AssetProvider PackReader(
        std::shared_ptr<const Provider> files) {
    namespace fv = forevervalidator;
    return [files = std::move(files)](const fv::AssetRequest &request)
                   -> fv::Result<fv::AssetBytes> {
        const std::string &name = request.logicalIdentifier;
        // Packs are shared with the renderer's readers rather than copied.
        if (request.shared != nullptr && name.size() > 4u &&
            name.compare(name.size() - 4u, 4u, ".pak") == 0) {
            if (auto shared = SharedInstalledPackFile(*files, name)) {
                const auto *data = reinterpret_cast<const std::byte *>(shared->data());
                const std::size_t size = shared->size();
                *request.shared = {std::move(shared), data, size};
                return fv::Result<fv::AssetBytes>::Success(fv::AssetBytes{});
            }
        }
        std::vector<std::uint8_t> bytes;
        if (!files->Read(Area::Packs, request.logicalIdentifier, &bytes)) {
            fv::ValidationError error;
            error.category = fv::ValidationErrorCategory::Asset;
            error.code = fv::ValidationErrorCode::AssetLoadingFailed;
            error.stage = fv::ValidationStage::AssetLoading;
            const std::string &id = request.logicalIdentifier;
            error.reason = id == "Stadium.pak"
                    ? fv::ValidationFailureReason::StadiumPackMissing
                    : id == "packlist.dat"
                    ? fv::ValidationFailureReason::PacklistMissing
                    : fv::ValidationFailureReason::InstalledPackMissing;
            error.relatedAsset = id;
            error.diagnostic = "pack file is not available";
            return fv::Result<fv::AssetBytes>::Failure(std::move(error));
        }
        fv::AssetBytes result(bytes.size());
        if (!bytes.empty()) std::memcpy(result.data(), bytes.data(), bytes.size());
        return fv::Result<fv::AssetBytes>::Success(std::move(result));
    };
}

forevervalidator::Result<forevervalidator::AssetSource> PackAssetSource(
        std::shared_ptr<const Provider> files) {
    return forevervalidator::CreateAssetSource(PackReader(std::move(files)));
}

}  // namespace foreverviewer::assets
