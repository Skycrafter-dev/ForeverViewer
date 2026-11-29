#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct CSystemEngine;
struct CSystemFid;
struct CPlugFileText;

namespace foreverviewer {

// Native GPU +0x30/+0x38: borrowed FID identities and ordered missing names.
// The resource owner must outlive the GPU and its compilation attempts.
struct NativeShaderIncludeState {
    std::vector<CSystemFid *> dependencies;
    std::vector<std::string> missing;
    void BeginAttempt() { dependencies.clear(); missing.clear(); }
};

struct NativeShaderCommonText {
    const CPlugFileText *vertex = nullptr;
    const CPlugFileText *pixel = nullptr;
};

// 008ded20. Include types are D3DX local=0/system=1; parent source is unused.
// Invalid input or incomplete reads fail closed rather than returning garbage.
std::optional<std::string> OpenNativeShaderInclude(NativeShaderIncludeState &state,
    CSystemEngine &engine, CSystemFid *origin, unsigned type, std::string_view name,
    NativeShaderCommonText common = {});

} // namespace foreverviewer
