#include "engine/rendering/plug_material.h"
#include <optional>

#include "engine/resources/system_fid_parameters.h"
#include "format/archive/system_archive_nod.h"
CPlugShader *CPlugMaterialCustom::ShaderLoadFromFidParam(
        CSystemFid *shaderFid,
        CPlugMaterialCustom *customMaterial) {
    CSystemFidParameters customParameters;
    CMwNod *loadedShader = nullptr;
    {
        std::optional<CSystemFidParameters::Scope> parameterScope;
        if (customMaterial != nullptr) {
            const CSystemFidParameters *materialParameters =
                    customMaterial->AssociatedMaterialParameters();
            // 00871200 merges prepared collections for base CPlugShader,
            // independently of the requested FID's concrete shader class.
            if (materialParameters != nullptr) {
                customParameters.MergeForAudience(
                        *materialParameters,
                        ShaderParameterAudience());
            }
            customParameters.MergeForAudience(
                    customMaterial->FidParameters(),
                    ShaderParameterAudience());
            parameterScope.emplace(customParameters, 1);
        }

        CSystemArchiveNod::LoadFromFid(
                loadedShader, shaderFid, CSystemArchiveNod::Archive_Default);
    }
    return dynamic_cast<CPlugShader *>(loadedShader);
}
