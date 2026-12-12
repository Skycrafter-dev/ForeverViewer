# Native Shader Compiler

`cmake/AuthoredShaders.cmake` downloads hash-pinned source archives. It builds
only the native `vkd3d-shader` shared library, not the D3D12 runtime, Windows
tools, or Wine. SPIRV-Cross converts its output to readable GLSL 330, with
`ARB_gpu_shader5` and `ARB_separate_shader_objects` required by the GPU path.

The first build needs a C/C++ toolchain, CMake, GNU Make, patch, Perl, flex and
bison. Perl JSON and SPIR-V headers are private build-only dependencies. A
running viewer does not compile dependencies or access their download URLs.

## Source Pins

- vkd3d 2.0: `https://dl.winehq.org/vkd3d/source/vkd3d-2.0.tar.xz`
- SPIRV-Cross: `aa217aeb6c9f0ace7a0ab233b28807edf45eb165`
- SPIRV-Headers: `86f980c731e62ae4eaf383d320449d71687936bf`
- Perl JSON: 4.10, ISHIGAKI's CPAN release
- MojoShader assembler: `c4b96e2ff21afbbbb844d933fe96936e6aeeea3b`
- MojoShader bytecode validation: `03a44ef9520a1a626ea600cccd93e3cbd199b7d5`

The full source archives retain their upstream copyright and license files.
vkd3d-shader is LGPL-2.1-or-later; SPIRV-Cross offers Apache-2.0 or MIT;
MojoShader and its assembler use the zlib license and are consumed unmodified.
SPIRV-Headers and Perl JSON retain their own upstream notices. Release
packaging must include the applicable licenses and the corresponding patched
vkd3d source. There are no proprietary game programs or captured bytecodes in
this directory.

Native Linux viewer builds use these targets for the qualified base PreLight
and TSelfI material passes. Installed shader source and Common includes are
compiled in process, with one pipeline cached per source pair for the uploaded scene.
First use does not launch a subprocess, require Wine, or download anything.
Unsupported material variants and other platforms retain the existing path.
These consumers are not a claim that whole-scene rendering matches the game.
GLSL generation preserves the compiled ADD/SUB/MUL/DIV instruction boundaries;
explicit MAD remains FMA. This prevents the GL driver from reassociating the
qualified operation graphs after source compilation.

## Local Corrections

`foreverviewer.patch` is a source patch against the pinned vkd3d archive:

- Accept the game's reserved Boolean uniform declarations and static branches.
- Keep their branch-merged Boolean-to-float values in ordinary temporaries,
  rather than assigning an SSA destination twice.
- Track component liveness before legacy register allocation and reflection.
- Preserve projected 1D texture coordinates using the qualified 2D backend.
- Handle legacy conditional breaks and addressable immediate constants.
- Retain the reflected register span for relative constant-bank addressing.
- Match the original compiler's packing-dependent matrix/vector dot products
  and ordered multiply-add chains, including legacy float/half casts.
- Preserve full versus partial SM2 normalization, scalar sign normalization,
  and constant-initializer validation.
- Preserve the expanded normalization graph when its squared length is shared,
  including aliases assembled by legacy half-vector constructors.
- Match SM2 pixel interpolation without crossing its constant/input-register
  limits or replacing separately consumed differences.
- Retain extended literal precision through float/half constructors, casts,
  copies and basic constant arithmetic before emitting float registers.
- Fold chained literal scales, preserve native addend cancellation boundaries,
  and choose multiply-add contraction from live rather than dead product uses.
- Put literal scales after unshared dynamic products, retaining separately
  consumed rounded intermediates. Preserve repeated-product ADD and combine
  its following literal coefficient without recomputing an addend as MAD.
- Retain scalar versus vector power lowering: proven multiplication trees for
  small scalar powers, native scalar POW where available, and vector log/exp.
- Distinguish PSIZE input declarations from point-size outputs before the
  VS3 output-normalization pass; an input alone must not require an output.
- Spell the actual missing-function diagnostic `Entrypoint`, as required by
  the game's diagnostic-driven profile fallback. The compiler still parses
  and preprocesses the source before deciding that the entrypoint is absent;
  other errors are not reclassified or replaced with Microsoft diagnostics.
- Lower qualified PS1.1-1.3 TEXM3x2PAD/TEXM3x2TEX pairs to two RGB dot
  products and a dependent 2D sample. PAD binds no texture and produces no
  texture-register value; the final stage retains its physical sampler slot.
  Bias and signed-remap modifiers retain SUB and FMA semantics respectively.
- Apply legacy result shifts (`_x2`, `_x4`, `_x8`, `_d2`, `_d4`, `_d8`): the
  instruction writes a temporary and a multiply by the shift's power of two
  writes the destination, before any saturation.

Assembly stages have their own source version and no HLSL entry point or CTAB.
The native Psh resource uses its reversed declaration parser, compact sampler
order, parameter-finalization compilation and notification/publication rules.
Its assembler receives retained definitions followed by `DGbxVersion=1` and
cannot resolve includes from either host files or the asset loader. No HLSL
substitute or profile retry is used. Native CPlugFileVsh source generation is
not implemented; raw vertex assembly is not admitted as that resource type.

Dependent-texture qualification currently excludes mismatched/nonadjacent
pairs, intervening operations other than NOP, overwritten coordinate rows,
reads of a PAD destination and non-2D/comparison sampling. These fail closed.
Some other assembly syntax, including the assembler's unsupported `texcoord`
spelling, also remains unsupported. A successful typed material probe does not
mean the live viewer routes that material through this backend.

The independent source, original-code execution and GPU evidence lives in the
development evidence batches, not in the shipping binary. The compiler and
pipeline CTest targets force internal IR validation. Captured corpus execution
remains a separate integration qualification, not a claim of complete scene
parity or support for every HLSL program.
