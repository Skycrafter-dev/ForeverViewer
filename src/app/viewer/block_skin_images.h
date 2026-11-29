#pragma once

#include <optional>

#include <foreverviewer/assets.h>

#include "forevervalidator/experimental/physics_sandbox.h"

namespace foreverviewer {

// Replacement images are stored as assets::GameFile::Text().

std::optional<forevervalidator::experimental::PhysicsSandboxMaterialBitmap::ReplacementImage>
ResolveInstalledBlockSkinImage(
        const assets::Provider &files,
        const forevervalidator::experimental::PhysicsSandboxRenderProvenance &provenance,
        const std::string &imageSourcePath);

void ApplyInstalledBlockSkinImages(
        forevervalidator::experimental::PhysicsSandboxRenderScene *scene,
        const assets::Provider &files);

}  // namespace foreverviewer
