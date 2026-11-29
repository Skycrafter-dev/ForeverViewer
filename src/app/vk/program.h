#pragma once

// Shader programs: GLSL as the renderer writes it, made Vulkan programs.
//
// Each stage is preprocessed, then rewritten:
// - default-block uniforms become members of one constant block shared by
//   the stages (set 1, binding 0, a dynamic uniform buffer the frame ring
//   backs), so shader bodies read them by their own names;
// - sampler uniforms become uint indices in that block, and each use of the
//   sampler reads the bindless table at that index;
// - named uniform and storage blocks keep their binding numbers, at set 2
//   (push descriptors);
// - stage inputs and outputs get locations matched by name;
// - gl_VertexID and gl_InstanceID keep GL's meaning.
// The arithmetic of every shader body is untouched.
//
// Renderer code resolves a uniform's Constant slot once when it builds the
// program, and writes values into a draw's constant bytes through it.

#include "app/vk/device.h"
#include "app/vk/program_cache.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace foreverviewer::vk {

enum class ConstantType : std::uint8_t {
    None, Float, Vec2, Vec3, Vec4, Int, IVec2, IVec3, IVec4, UInt, UVec2, UVec3, UVec4, Bool,
    Mat2, Mat3, Mat4, Texture,
};

// Where a uniform lives in its program's constant block. A default slot
// (Valid() false) is a uniform the program does not have: writes through it
// do nothing, as GL ignores location -1.
struct Constant {
    std::uint32_t offset = 0u;
    std::uint32_t count = 0u;          // array elements (1 for non-arrays)
    std::uint32_t arrayStride = 0u;
    std::uint32_t matrixStride = 0u;
    ConstantType type = ConstantType::None;
    // For textures: which bindless alias the shader samples through.
    std::uint8_t textureKind = 0u;
    bool Valid() const { return type != ConstantType::None; }
};

struct ProgramSources {
    std::string vertex;
    std::string fragment;
    std::string compute;
    std::string geometry;
    // Names for messages.
    std::string name;
    // Uniforms (single values or samplers) to keep in push constants
    // instead of the constant block: values that change from draw to draw,
    // so a change does not copy the whole block. Those that do not fit
    // PushConstantBytes(device) stay in the block. Graphics programs only;
    // FOREVERVIEWER_PUSH_CONSTANTS=0 ignores the list.
    std::vector<std::string> pushConstants;
    // Scalar uniforms (int, uint, bool) made specialization constants: the
    // renderer sets them as any uniform, and each value gets its own
    // pipeline, compiled without the branches the value rules out.
    // Each int or uint takes a word of PipelineDesc::specialized, the bools
    // share one (MaxSpecialized words in all).
    std::vector<std::string> specialized;
    // Bool uniforms specialized after a pipeline's first use: draws start
    // on a pipeline that reads them as uniforms (its shader parts shared
    // by every value) and switch to one compiled for their values once a
    // background thread has made it (Pipelines::Optimize). They share
    // PipelineDesc::specialized[LateWord]; GenericLate there names the
    // pipeline that reads them as uniforms.
    std::vector<std::string> lateSpecialized;
    // Uniforms that differ between draws of one mesh (a model matrix,
    // per-instance stream places...). When given, the record variant
    // reads only these from the draw's record (compact, see
    // Program::RecordCopies) and every other constant from the uniform
    // blocks bound as for any draw, which then must be the same for the
    // draws of one multi-draw (see Program::InstanceWord).
    std::vector<std::string> instanced;
    // The resident variant's instanced uniforms (see Program::Resident):
    // the per-instance values that change from frame to frame too.
    std::vector<std::string> residentInstanced;
    // Push constants read from the constant block instead (at their offsets
    // there, the block then reaching LargeOffset): draws recorded once keep
    // no per-frame push constants.
    bool pushInBlock = false;
    // The resident variant's frame uniforms: values the same for every draw
    // of a resident window in a frame (the window's start values: no draw
    // writes them), read from one buffer the window fills each frame (set 2,
    // FrameBinding, at their offsets in the constant bytes) instead of each
    // constant block. `frame`: the variant's.
    std::vector<std::string> residentFrame;
    std::vector<std::string> frame;
};

// Where a record variant's record takes a constant from: `size` bytes at
// `from` in the program's constant bytes, to `to` in the record.
struct RecordCopy {
    std::uint32_t from = 0u, to = 0u, size = 0u;
};

// A specialized uniform: its constant_id, where its value sits in the
// program's constant bytes, and where PipelineDesc::specialized holds it:
// a whole word (int, uint) or one bit of a word all bools share.
struct Specialization {
    std::uint32_t id = 0u;
    std::uint32_t offset = 0u;
    std::uint8_t word = 0u;
    std::uint8_t bit = WholeWord;
    static constexpr std::uint8_t WholeWord = 0xffu;
};
// Words of PipelineDesc::specialized, and specialized uniforms at most.
// The last word holds the late-specialized bools (ProgramSources::
// lateSpecialized), at most 31 of them.
constexpr std::uint32_t MaxSpecialized = 4u;
constexpr std::uint32_t LateWord = MaxSpecialized - 1u;
constexpr std::uint32_t GenericLate = 0xffffffffu;
constexpr std::uint32_t MaxSpecializedUniforms = 33u;
// constant_id 0 is the pipeline's clip plane mask; specialized uniforms
// follow it.
constexpr std::uint32_t FirstSpecializationId = 1u;

// Most bytes of push constants a program may use; a device gives
// PushConstantBytes(device) of them (at least Vulkan's guaranteed 128).
constexpr std::uint32_t PushConstantLimit = 256u;
std::uint32_t PushConstantBytes(const Device &device);

struct VertexInput {
    std::string name;
    std::uint32_t location = 0u;
    std::uint32_t components = 4u;
    bool integer = false;
};

// Compiles a self-contained Vulkan GLSL compute shader to SPIR-V as
// written (no rewrite, no optimizer), for kernels outside Program.
bool CompileComputeSpirv(const std::string &glsl, std::vector<std::uint32_t> *spirv, std::string *error);

class Program {
public:
    // Builds a program; on failure returns null with the compiler's log.
    static std::unique_ptr<Program> Build(Device &device, const ProgramSources &sources, std::string *error);
    ~Program();
    Program(const Program &) = delete;
    Program &operator=(const Program &) = delete;

    const Constant &Uniform(const std::string &name) const;
    // Every uniform by name (arrays also as "name[0]").
    const std::unordered_map<std::string, Constant> &Uniforms() const { return uniforms_; }
    // Whether constant word `word` belongs to a uniform no stage's source
    // names but in its declaration (never read).
    bool Unread(std::uint32_t word) const {
        return word / 64u < unreadWords_.size() && (unreadWords_[word / 64u] >> (word % 64u) & 1u) != 0u;
    }
    // Arrays the shaders read only below a count each draw sets with the
    // entries it reads: their other words count as never read. Set once,
    // after Build.
    void SetCountBounded(const std::vector<std::string> &names);
    // Shorthand for samplers.
    const Constant &Sampler(const std::string &name) const { return Uniform(name); }
    std::uint32_t ConstantBytes() const { return constantBytes_; }
    // Where the large arrays' block (set 1, binding 1) starts in the bytes:
    // ConstantBytes() when there is none. A multiple of 256.
    std::uint32_t LargeOffset() const { return largeOffset_; }
    // Push constant values: PushBytes() bytes at PushOffset() in the CPU's
    // bytes, closing the constants (before LargeOffset, so a record holds
    // them too); 0 bytes when the program has none.
    std::uint32_t PushOffset() const { return pushOffset_; }
    std::uint32_t PushBytes() const { return pushBytes_; }
    // The constant block's bytes (set 1, binding 0): those before the push
    // constants, or before the large arrays.
    std::uint32_t SmallBytes() const { return pushBytes_ != 0u ? pushOffset_ : largeOffset_; }
    // Default values, as the GL would start the uniforms (zero, or a GLSL
    // initializer).
    const std::vector<std::byte> &Defaults() const { return defaults_; }
    // Sets a starting value (GL code that set a uniform once after linking).
    void SetDefault(const Constant &slot, std::int32_t value);
    void SetDefault(const Constant &slot, float value);
    const std::vector<VertexInput> &VertexInputs() const { return vertexInputs_; }
    // The location of a vertex input, or -1.
    int Attribute(const std::string &name) const;
    std::uint32_t FragmentOutputs() const { return fragmentOutputs_; }
    bool WritesClipDistance() const { return clipDistances_ != 0u; }
    const std::vector<Specialization> &Specializations() const { return specializations_; }
    // The specialized uniforms' values in `bytes` (the program's constant
    // bytes), as PipelineDesc::specialized holds them; zero past the last.
    void Specialize(const std::byte *bytes, std::array<std::uint32_t, MaxSpecialized> *words) const;
    std::uint32_t ClipDistances() const { return clipDistances_; }
    // Named uniform/storage blocks at set 2, by name.
    int BlockBinding(const std::string &name) const;
    // Storage image uniforms: their slot among set 2's image bindings, or -1.
    int StorageImage(const std::string &name) const;
    // The record variant: the same program reading the constants before
    // the large arrays from a record per draw, a std140 struct of
    // RecordBytes() bytes laid out as those constants are in the block,
    // at index gl_InstanceIndex (the draw's firstInstance, plus the instance: a command of
    // N instances draws records F..F+N-1) of the storage
    // buffer at set 2, RecordBinding. Draws of different records then go
    // as one multi-draw. Built on first use; null when the program has
    // none (stages other than vertex and fragment, no constants, the
    // binding taken).
    // The large arrays (see LargeOffset) are records of their own at
    // set 2, LargeRecordBinding: the draw's record names its large record
    // in a uint at RecordBytes() of the program (the variant's records
    // are 16 bytes longer then).
    // With ProgramSources::instanced, the variant's records hold only
    // those uniforms (RecordCopies non-empty), the large arrays stay in
    // their uniform block and there is no large record.
    const Program *Records() const;
    // The resident variant: an instance-record variant whose records hold
    // ProgramSources::residentInstanced, with no push constants (they are
    // read from the constant block, which then reaches LargeOffset), for
    // draws recorded once and drawn in many frames. Null when the program
    // has no residentInstanced or the variant cannot be built.
    const Program *Resident() const;
    std::uint32_t RecordBytes() const { return recordBytes_; }
    const std::vector<RecordCopy> &RecordCopies() const { return recordCopies_; }
    // A resident variant's frame uniforms (ProgramSources::residentFrame):
    // their byte ranges in the constant bytes (from, size), and whether the
    // constant word `word` is one of them.
    const std::vector<RecordCopy> &FrameRanges() const { return frameRanges_; }
    bool FrameWord(std::uint32_t word) const {
        return word / 64u < frameWords_.size() && (frameWords_[word / 64u] >> (word % 64u) & 1u) != 0u;
    }
    // Where the last frame uniform ends (0: none).
    std::uint32_t FrameBytes() const { return frameBytes_; }
    // Whether the constant word at byte `offset` is an instanced uniform's
    // (always false without ProgramSources::instanced).
    bool InstanceWord(std::uint32_t offset) const {
        const std::uint32_t word = offset / 4u;
        return word / 64u < instanceWords_.size() && (instanceWords_[word / 64u] >> (word % 64u) & 1u) != 0u;
    }
    // Whether every word of [offset, offset + size) is.
    bool InstanceWords(std::uint32_t offset, std::uint32_t size) const {
        const std::uint32_t first = offset / 4u, end = (offset + size + 3u) / 4u;
        for (std::uint32_t word = first; word < end;) {
            const std::uint32_t bit = word % 64u, bits = std::min(64u - bit, end - word);
            const std::uint64_t mask = (bits == 64u ? ~0ull : (1ull << bits) - 1u) << bit;
            if ((InstanceMask(word / 64u) & mask) != mask) return false;
            word += bits;
        }
        return true;
    }
    // The instanced words among words 64 * block to 64 * block + 63, a bit each.
    std::uint64_t InstanceMask(std::uint32_t block) const {
        return block < instanceWords_.size() ? instanceWords_[block] : 0u;
    }
    bool Instanced() const { return !instanceWords_.empty(); }
    // Push constants are read from the constant block (the resident
    // variant): a draw's block reaches LargeOffset.
    bool PushInBlock() const { return pushInBlock_; }
    std::uint32_t LargeRecordBytes() const { return constantBytes_ - largeOffset_; }
    // The program this is the record variant of, or null.
    const Program *RecordsOf() const { return recordsOf_; }
    std::uint32_t Id() const { return id_; }
    // Whether a program with this Id exists, and how many programs were
    // destroyed so far: caches keyed by Id drop entries of dead programs.
    static bool Alive(std::uint32_t id);
    static std::uint64_t Destroyed();
    const std::string &Name() const { return name_; }
    // A hash of the sources: equal keys, equal programs (from one build of
    // the rewriter).
    const ProgramKey &Key() const { return key_; }
    // Calls `use` with each program alive now that was built from sources
    // with this key; each stays alive (its destructor waits) until `use`
    // returns.
    static void WithAlive(const ProgramKey &key, const std::function<void(const Program &)> &use);

    VkShaderModule Vertex() const { return vertex_; }
    VkShaderModule Fragment() const { return fragment_; }
    VkShaderModule Compute() const { return compute_; }
    VkShaderModule Geometry() const { return geometry_; }

private:
    Program() = default;
    static std::unique_ptr<Program> BuildWith(Device &device, const ProgramSources &sources, bool records,
                                              std::string *error);
    Device *device_ = nullptr;
    ProgramSources sources_;
    std::uint32_t recordBytes_ = 0u;
    std::vector<RecordCopy> recordCopies_;
    std::vector<std::uint64_t> instanceWords_;
    const Program *recordsOf_ = nullptr;
    mutable std::once_flag recordsBuilt_;
    mutable std::unique_ptr<Program> records_;
    bool pushInBlock_ = false;
    mutable std::once_flag residentBuilt_;
    mutable std::unique_ptr<Program> resident_;
    std::string name_;
    std::uint32_t id_ = 0u;
    ProgramKey key_{};
    mutable int users_ = 0;  // WithAlive calls in progress (guarded by the registry)
    std::vector<RecordCopy> frameRanges_;
    std::vector<std::uint64_t> frameWords_;
    std::uint32_t frameBytes_ = 0u;
    VkShaderModule vertex_ = VK_NULL_HANDLE;
    VkShaderModule fragment_ = VK_NULL_HANDLE;
    VkShaderModule compute_ = VK_NULL_HANDLE;
    VkShaderModule geometry_ = VK_NULL_HANDLE;
    std::unordered_map<std::string, Constant> uniforms_;
    std::vector<std::uint64_t> unreadWords_;
    std::unordered_map<std::string, int> blocks_;
    std::unordered_map<std::string, int> images_;
    std::vector<VertexInput> vertexInputs_;
    std::vector<std::byte> defaults_;
    std::uint32_t constantBytes_ = 0u;
    std::uint32_t largeOffset_ = 0u;
    std::uint32_t pushOffset_ = 0u;
    std::uint32_t pushBytes_ = 0u;
    std::uint32_t fragmentOutputs_ = 0u;
    std::uint32_t clipDistances_ = 0u;
    std::vector<Specialization> specializations_;
};

// Built programs are kept by a key of their sources for the process's
// lifetime, so building the same sources again skips the rewrite and the
// compile. With a directory they persist across launches too (one file per
// build of the rewriter); SaveProgramCache writes what is new. Empty keeps
// them in memory only.
void SetProgramCacheDirectory(const std::string &directory);
void SaveProgramCache();
// The build of the rewriter cached programs (and the pipelines made of
// them) belong to.
std::uint64_t ProgramBuild();

// The rewrite alone (exposed for tests and diagnostics): GLSL in, the
// Vulkan GLSL of each stage out.
struct RewrittenStages {
    std::string vertex, fragment, compute, geometry;
    bool ok = false;
    std::string error;
};
RewrittenStages RewriteProgram(const ProgramSources &sources);

// Plain Vulkan GLSL (no rewrite) to SPIR-V, unoptimized so `precise`
// arithmetic stays as written. For self-contained pipelines (the bake).
bool CompileGlsl(VkShaderStageFlagBits stage, const std::string &source, std::vector<std::uint32_t> *spirv,
                 std::string *error);
// Compiles a self-contained GLSL compute shader (no rewriting) to SPIR-V.
bool CompileComputeGlsl(const std::string &text, std::vector<std::uint32_t> *spirv, std::string *error);

// Bindless aliases (set 0, binding 0) a sampler uniform can read through.
enum TextureKind : std::uint8_t {
    Tex2D = 0, TexCube = 1, Tex3D = 2, Tex2DArray = 3, Tex2DShadow = 4, TexCubeShadow = 5, Tex2DMS = 6,
    TexKindCount = 7,
};

}  // namespace foreverviewer::vk
