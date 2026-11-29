#include "engine/resources/system_engine.h"

#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include <new>

namespace {
// CSystemEngine::LoadResourceTable, 0041c760. Empty slots are intentional.
constexpr std::array<const char *, 45u> ResourceNames{{
    "",
    "",
    "Media\\Texture\\HotGrid.Texture.gbx",
    "Media\\Texture\\MeshDefault.Texture.gbx",
    "Media\\Texture\\NoBitmap.Texture.gbx",
    "Media\\Font\\Arial.Font.gbx",
    "Media\\Texture\\Light.Texture.gbx",
    "Media\\Text\\vsh\\Sprites.vsh.txt",
    "Media\\Text\\vsh\\SpritesOrtho.vsh.txt",
    "Media\\Solid\\Cube.Solid.Gbx",
    "Media\\Solid\\BrowsedShader.Solid.Gbx",
    "Media\\Solid\\Location.Solid.Gbx",
    "Media\\Solid\\Camera.Solid.Gbx",
    "Media\\Solid\\LightPoint.Solid.Gbx",
    "Media\\Solid\\LightDirectional.Solid.Gbx",
    "Media\\Solid\\LightFrustum.Solid.Gbx",
    "Media\\Solid\\Sound.Solid.Gbx",
    "Media\\Solid\\Music.Solid.Gbx",
    "Media\\Solid\\LinkPortal.Solid.Gbx",
    "Media\\Solid\\LinkPath.Solid.Gbx",
    "Media\\Solid\\LinkStreet.Solid.Gbx",
    "Media\\Text\\vsh\\Blend2.vsh.txt",
    "Media\\Solid\\Field.Solid.Gbx",
    "Media\\Texture\\CubeNormalsZPos.Texture.gbx",
    "Media\\Texture\\Arial.Texture.gbx",
    "Media\\Texture\\WhiteFlare1.Texture.gbx",
    "Media\\Texture\\RenderEnv2D1.Texture.gbx",
    "Media\\Texture\\RenderEnv2D2.Texture.gbx",
    "Media\\Texture\\RenderEnvCube1.Texture.gbx",
    "Media\\Shader\\Default.ShaderSprite.gbx",
    "Media\\Text\\Vsh\\ShadowSmooth1.vsh.txt",
    "Media\\Text\\Vsh\\Projector1.vsh.txt",
    "Media\\ControlStyle\\Default.ControlStyle.Gbx",
    "Media\\Text\\VHlsl\\Common.VHlsl.txt",
    "Media\\Text\\PHlsl\\Common.PHlsl.txt",
    "Media\\Text\\PHlsl\\ShadowBufferSoft.PHlsl.Cry",
    "Media\\Texture\\Arrow.Texture.gbx",
    "Required\\Camera.SuperTree.Gbx",
    "Required\\LightSpot.SuperTree.Gbx",
    "Required\\LightOmni.SuperTree.Gbx",
    "Required\\LightDirectional.SuperTree.Gbx",
    "Required\\Sprite1.Texture.gbx",
    "Required\\preferences.gbx",
    "Required\\Locator.Texture.gbx",
    "",
}};
}

void CSystemEngine::LoadResourceTable(void) {
    if (drives[0] == nullptr) return;
    std::array<std::unique_ptr<CSystemFidFile>, ResourceNames.size()> pending;
    std::vector<CSystemFidFile *> next(ResourceNames.size(), nullptr);
    for (auto &fid : pending) {
        fid.reset(managerFile->CreateFidResourceFile());
        if (fid == nullptr) throw std::bad_alloc();
        fid->location = drives[0].get();
    }
    for (std::size_t index = 0u; index < pending.size(); ++index) {
        pending[index]->fileName = CFastStringInt(ResourceNames[index]);
        pending[index]->resourceIndex = index;
    }
    for (std::size_t index = 0u; index < pending.size(); ++index) {
        auto &fid = pending[index];
        if (fid->fileName.Empty()) { fid.reset(); continue; }
        fid->UpdatedFileName();
        fid->ConcatLocation(1);
        auto *location = fid->Location();
        next[index] = fid.get();
        location->AdoptRegisteredLeave(std::move(fid));
    }
    // Reloading replaces the index, not earlier folder entries or their nodes.
    resourceFids = std::move(next);
}

CSystemFid *CSystemEngine::FindFidResource(CSystemFidFile *fid) {
    if (fid == nullptr || !fid->resourceIndex.has_value()) return nullptr;
    const std::size_t index = *fid->resourceIndex;
    return index < resourceFids.size() ? resourceFids[index] : nullptr;
}

CSystemFidFile *CSystemEngine::GetFidFromResource(u32 resourceId) {
    const u32 index = resourceId ^ 0x40000000u;
    return index < resourceFids.size() ? resourceFids[index] : nullptr;
}

CMwNod *CSystemEngine::GetResourceFromId(u32 resourceId) {
    auto *fid = GetFidFromResource(resourceId);
    // This is the raw resource cache, not parameterized GetNod (0041c220).
    return fid != nullptr ? fid->LoadedNode() : nullptr;
}
