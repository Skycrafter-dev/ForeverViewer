#pragma once

// The renderer's diagnostic switches: environment variables a developer sets
// before the first frame to inspect or isolate what a frame draws. They are
// read once per process. Unset, every switch leaves frames as they are.

namespace foreverviewer {

struct RenderDiagnostics {
    // The switches as the environment sets them.
    static const RenderDiagnostics &Get();

    // FOREVERVIEWER_DIAGNOSTICS: prints scene, material, lighting and frame
    // facts while loading and drawing.
    bool diagnostics = false;
    // FOREVERVIEWER_CAMERA_DIAGNOSTICS: prints the camera of each frame.
    bool cameraDiagnostics = false;
    // FOREVERVIEWER_CLOUD_DIAGNOSTICS: prints the clouds' poses and lists.
    bool cloudDiagnostics = false;
    // FOREVERVIEWER_INSTANCE_IDS: draws each scene instance in a flat color
    // encoding its index plus one (vehicles white) instead of its material;
    // "triangles": index plus one in red and green, the triangle in blue and
    // alpha.
    bool instanceIds = false;
    // FOREVERVIEWER_INSTANCE_INCLUDE / _EXCLUDE: index ranges ("3,10-20")
    // of the scene instances drawn / left out; null: none.
    const char *instanceInclude = nullptr;
    const char *instanceExclude = nullptr;
    // FOREVERVIEWER_INSTANCE_INFO: an instance index whose mesh, material,
    // programs, bitmaps and lights are printed when it draws.
    const char *instanceInfo = nullptr;
    // FOREVERVIEWER_MATERIAL_FILTER: a material index; only its instances draw.
    const char *materialFilter = nullptr;
    // FOREVERVIEWER_MATERIAL_DEBUG: a material program's debug view number
    // (one term of its shading instead of the color).
    const char *materialDebug = nullptr;
    // FOREVERVIEWER_LOCAL_LIGHT_SUBSET: "big" or "small", the only stadium
    // spot lights that light the scene.
    const char *localLightSubset = nullptr;
    // FOREVERVIEWER_FORCE_MIP_LEVEL: every mip selector at this level (each
    // clamped to its last), the world MIP runtime and cell shortcuts off.
    const char *forceMipLevel = nullptr;
    // FOREVERVIEWER_NO_LOCAL_LIGHTS: no point or spot light lights a draw.
    bool noLocalLights = false;
    // FOREVERVIEWER_TRACE_WORLD_PRELIGHT: prints the vertex prelight of
    // world draws.
    bool traceWorldPrelight = false;
    // FOREVERVIEWER_TRACE_NATIVE_WORLD_STATE: prints the native render state
    // each world draw binds.
    bool traceNativeWorldState = false;
};

}  // namespace foreverviewer
