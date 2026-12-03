#include "app/viewer/render_diagnostics.h"

#include <cstdlib>

namespace foreverviewer {

namespace {

RenderDiagnostics ReadEnvironment() {
    const auto set = [](const char *name) { return std::getenv(name) != nullptr; };
    RenderDiagnostics result;
    result.diagnostics = set("FOREVERVIEWER_DIAGNOSTICS");
    result.cameraDiagnostics = set("FOREVERVIEWER_CAMERA_DIAGNOSTICS");
    result.cloudDiagnostics = set("FOREVERVIEWER_CLOUD_DIAGNOSTICS");
    result.instanceIds = set("FOREVERVIEWER_INSTANCE_IDS");
    result.instanceInclude = std::getenv("FOREVERVIEWER_INSTANCE_INCLUDE");
    result.instanceExclude = std::getenv("FOREVERVIEWER_INSTANCE_EXCLUDE");
    result.instanceInfo = std::getenv("FOREVERVIEWER_INSTANCE_INFO");
    result.materialFilter = std::getenv("FOREVERVIEWER_MATERIAL_FILTER");
    result.materialDebug = std::getenv("FOREVERVIEWER_MATERIAL_DEBUG");
    result.localLightSubset = std::getenv("FOREVERVIEWER_LOCAL_LIGHT_SUBSET");
    result.forceMipLevel = std::getenv("FOREVERVIEWER_FORCE_MIP_LEVEL");
    result.noLocalLights = set("FOREVERVIEWER_NO_LOCAL_LIGHTS");
    result.traceWorldPrelight = set("FOREVERVIEWER_TRACE_WORLD_PRELIGHT");
    result.traceNativeWorldState = set("FOREVERVIEWER_TRACE_NATIVE_WORLD_STATE");
    return result;
}

}  // namespace

const RenderDiagnostics &RenderDiagnostics::Get() {
    static const RenderDiagnostics diagnostics = ReadEnvironment();
    return diagnostics;
}

}  // namespace foreverviewer
