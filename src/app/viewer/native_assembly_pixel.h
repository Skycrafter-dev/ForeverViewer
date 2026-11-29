#pragma once

#include "app/viewer/native_authored_bindings.h"

namespace foreverviewer {

struct NativeAssemblyPixelState {
    NativeAuthoredBindings bindings;
    std::uint32_t outputAlphaTextureApplyIndex = 0;
    bool ready = false, compiled = false;
};

// CPlugFilePsh::Compile (0089be30), excluding the external assembler, bytecode
// ownership and change notifications. The callback receives the temporary
// descriptors before LoadDescsOnUpdate, even after an invalid declaration.
// Failure retains published metadata, but not the source version. An absent
// callback publishes metadata without claiming an assembled program.
// Native uninitialized-condition reads and packed-index overflow fail closed.
using NativeAssemblyPixelCompiler = std::function<bool(const NativeAssemblyPixelState &)>;
bool CompileNativeAssemblyPixel(std::string_view text, PlugGpuCompileState &source,
        NativeAssemblyPixelState &published, const NativeAssemblyPixelCompiler &compiler,
        std::string *error);

} // namespace foreverviewer
