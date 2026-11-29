#include "app/vk/spirv_lint.h"

#include <unordered_map>

namespace foreverviewer::vk {

namespace {

// SPIR-V opcodes, decorations and storage classes read here.
enum : std::uint32_t {
    OpName = 5,
    OpMemberName = 6,
    OpTypeVector = 23,
    OpTypeMatrix = 24,
    OpTypeArray = 28,
    OpTypeRuntimeArray = 29,
    OpTypeStruct = 30,
    OpTypePointer = 32,
    OpConstant = 43,
    OpSpecConstant = 50,
    OpVariable = 59,
    OpAccessChain = 65,
    OpInBoundsAccessChain = 66,
    OpMemberDecorate = 72,
    DecorationBuiltIn = 11,
    StorageOutput = 3,
};

std::string Literal(const std::vector<std::uint32_t> &words, std::size_t first, std::size_t end) {
    std::string text;
    for (std::size_t word = first; word < end; ++word) {
        for (std::uint32_t byte = 0u; byte < 4u; ++byte) {
            const char c = static_cast<char>((words[word] >> (8u * byte)) & 0xffu);
            if (c == '\0') return text;
            text += c;
        }
    }
    return text;
}

const char *BuiltInName(std::uint32_t builtIn) {
    switch (builtIn) {
    case 0: return "gl_Position";
    case 1: return "gl_PointSize";
    case 3: return "gl_ClipDistance";
    case 4: return "gl_CullDistance";
    case 22: return "gl_FragDepth";
    default: return "a built-in";
    }
}

}  // namespace

std::vector<std::string> LintSpirv(const std::vector<std::uint32_t> &spirv) {
    std::vector<std::string> issues;
    if (spirv.size() < 5u || spirv[0] != 0x07230203u) return issues;
    struct Type {
        std::uint32_t opcode = 0u;
        std::vector<std::uint32_t> operands;  // the words after the result id
    };
    std::unordered_map<std::uint32_t, Type> types;
    std::unordered_map<std::uint32_t, std::uint32_t> constants;  // id -> first value word
    std::unordered_map<std::uint32_t, std::string> names;
    std::unordered_map<std::uint64_t, std::string> memberNames;  // struct << 32 | member
    std::unordered_map<std::uint64_t, std::uint32_t> memberBuiltIns;
    // An output pointer: the variable it comes from and the type it points to.
    struct Pointer {
        std::uint32_t variable = 0u;
        std::uint32_t type = 0u;
        std::string path;
    };
    std::unordered_map<std::uint32_t, Pointer> outputs;

    for (std::size_t at = 5u; at < spirv.size();) {
        const std::uint32_t opcode = spirv[at] & 0xffffu;
        const std::uint32_t count = spirv[at] >> 16u;
        if (count == 0u || at + count > spirv.size()) break;
        const std::uint32_t *w = &spirv[at];
        switch (opcode) {
        case OpName:
            if (count >= 3u) names[w[1]] = Literal(spirv, at + 2u, at + count);
            break;
        case OpMemberName:
            if (count >= 4u) {
                memberNames[(std::uint64_t(w[1]) << 32u) | w[2]] = Literal(spirv, at + 3u, at + count);
            }
            break;
        case OpMemberDecorate:
            if (count >= 5u && w[3] == DecorationBuiltIn) memberBuiltIns[(std::uint64_t(w[1]) << 32u) | w[2]] = w[4];
            break;
        case OpTypeVector: case OpTypeMatrix: case OpTypeArray: case OpTypeRuntimeArray: case OpTypeStruct:
        case OpTypePointer:
            if (count >= 2u) types[w[1]] = {opcode, std::vector<std::uint32_t>(w + 2, w + count)};
            break;
        case OpConstant: case OpSpecConstant:
            if (count >= 4u) constants[w[2]] = w[3];
            break;
        case OpVariable:
            if (count >= 4u && w[3] == StorageOutput) {
                const auto pointer = types.find(w[1]);
                if (pointer != types.end() && pointer->second.operands.size() >= 2u) {
                    const auto name = names.find(w[2]);
                    outputs[w[2]] = {w[2], pointer->second.operands[1],
                                     name != names.end() && !name->second.empty() ? name->second : "an output"};
                }
            }
            break;
        case OpAccessChain: case OpInBoundsAccessChain: {
            if (count < 4u) break;
            const auto base = outputs.find(w[3]);
            if (base == outputs.end()) break;
            Pointer pointer = base->second;
            bool known = true;
            for (std::uint32_t index = 4u; index < count && known; ++index) {
                const auto type = types.find(pointer.type);
                if (type == types.end() || type->second.operands.empty()) {
                    known = false;
                    break;
                }
                const auto constant = constants.find(w[index]);
                switch (type->second.opcode) {
                case OpTypeStruct: {
                    // Struct members are always picked by constants.
                    const std::uint32_t member = constant != constants.end() ? constant->second : ~0u;
                    if (member >= type->second.operands.size()) {
                        known = false;
                        break;
                    }
                    const std::uint64_t key = (std::uint64_t(pointer.type) << 32u) | member;
                    const auto builtIn = memberBuiltIns.find(key);
                    const auto memberName = memberNames.find(key);
                    pointer.path = builtIn != memberBuiltIns.end() ? BuiltInName(builtIn->second)
                            : memberName != memberNames.end() && !memberName->second.empty() ? memberName->second
                            : pointer.path + "." + std::to_string(member);
                    pointer.type = type->second.operands[member];
                    break;
                }
                case OpTypeVector:
                    if (constant == constants.end()) {
                        issues.push_back("dynamic component index into the output " + pointer.path +
                                         " (NVIDIA drops writes through it; assign a whole vector)");
                    }
                    pointer.type = type->second.operands[0];
                    break;
                default:  // arrays and matrices: their element
                    pointer.type = type->second.operands[0];
                    break;
                }
            }
            if (known) outputs[w[2]] = pointer;
            break;
        }
        default:
            break;
        }
        at += count;
    }
    return issues;
}

}  // namespace foreverviewer::vk
