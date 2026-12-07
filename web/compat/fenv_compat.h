// Forced into every web translation unit (-include). WebAssembly has no
// floating-point exception flags, so Emscripten's <fenv.h> defines none of
// them; raising or testing one is a no-op there. Rounding is always IEEE
// round-to-nearest without flush-to-zero, the same as the engine's
// deterministic mode (MXCSR 0x1f80).
#pragma once
#include <fenv.h>
#ifndef FE_INEXACT
#define FE_INEXACT 0
#endif
#ifndef FE_UNDERFLOW
#define FE_UNDERFLOW 0
#endif
#ifndef FE_OVERFLOW
#define FE_OVERFLOW 0
#endif
#ifndef FE_DIVBYZERO
#define FE_DIVBYZERO 0
#endif
#ifndef FE_INVALID
#define FE_INVALID 0
#endif

// Engine files that use std::getenv and friends through other headers'
// includes on the native toolchains.
#ifdef __cplusplus
#include <cstdlib>
#endif
