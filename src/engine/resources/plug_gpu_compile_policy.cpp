#include "engine/resources/plug_gpu_compile_policy.h"

#include <algorithm>
#include <limits>
#include "engine/core/fast_string.h"

namespace {
bool FormatAvailable(const PlugGpuCompileCapabilities &caps, unsigned category,
                     u32 format, u32 flags) {
    const auto &list = caps.formats[category];
    const auto found = std::find_if(list.begin(), list.end(),
                                   [&](const auto &row) { return row.format == format; });
    return found != list.end() && (found->flags & flags) == flags;
}
bool ShadowModel(const PlugGpuCompileCapabilities &caps) {
    // The viewport compares signed enum words, but SupportedDevice uses HIWORD.
    return caps.shadowQuality >= 2u && caps.shadowQuality <= 0x7fffffffu &&
           caps.shaderQuality >= 3u && caps.shaderQuality <= 0x7fffffffu &&
           (caps.forceShadowModel != 0u || (caps.supportedDevice >> 16u) >= 3u);
}
std::string Name(const CMwId &id) {
    CFastString name;
    id.GetName(name);
    return name.String();
}
bool EntryPointError(std::string text) {
    for (auto &letter : text)
        if (letter >= 'A' && letter <= 'Z')
            letter += 'a' - 'A';
    return text.find("entrypoint") != std::string::npos;
}
u32 RetryCount(std::string text) {
    // GetNatural removes TAB/CR/LF/space everywhere before decimal strtoul.
    text.erase(std::remove_if(text.begin(), text.end(), [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }), text.end());
    std::size_t i = 0;
    while (i < text.size() && (text[i] == '\v' || text[i] == '\f'))
        ++i;
    const bool negative = i < text.size() && text[i] == '-';
    if (i < text.size() && (text[i] == '+' || text[i] == '-'))
        ++i;
    u32 value = 0;
    bool overflow = false;
    for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
        const u32 digit = static_cast<u32>(text[i] - '0');
        if (value > (std::numeric_limits<u32>::max() - digit) / 10u)
            overflow = true;
        if (!overflow)
            value = value * 10u + digit;
    }
    if (overflow)
        value = std::numeric_limits<u32>::max();
    return negative ? 0u - value : value;
}
bool Reduce(PlugGpuCompileState &state, PlugGpuCompileMacros &macros, const char *name) {
    const auto id = CMwId::CreateFromLocalName(name);
    const auto found = std::find_if(state.definitions.begin(), state.definitions.end(),
                                   [&](const auto &row) { return row.id == id; });
    if (found == state.definitions.end())
        return false;
    const auto count = RetryCount(found->value);
    if (!count)
        return false;
    const u32 reduced = count - 1u;
    // SetNatural's default format is signed decimal, not %u.
    const std::int64_t signedCount = reduced <= 0x7fffffffu ? reduced :
        static_cast<std::int64_t>(reduced) - 0x100000000LL;
    found->value = std::to_string(signedCount);
    const auto macro = std::find_if(macros.begin(), macros.end(),
                                   [&](const auto &row) { return row.first == name; });
    if (macro != macros.end())
        macro->second = found->value;
    return true;
}
struct Profile { const char *name; u32 version; };
constexpr Profile VertexProfiles[]{
    {"vs_1_1", 0xfffe0101u}, {"vs_2_0", 0xfffe0200u}, {"vs_2_a", 0xfffe0201u},
    {"vs_2_sw", 0xfffe02ffu}, {"vs_3_0", 0xfffe0300u}};
constexpr Profile PixelProfiles[]{
    {"ps_1_1", 0xffff0101u}, {"ps_1_2", 0xffff0102u}, {"ps_1_3", 0xffff0103u},
    {"ps_1_4", 0xffff0104u}, {"ps_2_0", 0xffff0200u}, {"ps_2_b", 0xffff0202u},
    {"ps_2_a", 0xffff0201u}, {"ps_2_sw", 0xffff02ffu}, {"ps_3_0", 0xffff0300u}};

void VersionMacros(bool vertex, u32 version, PlugGpuCompileMacros &macros) {
    version &= 0xffffu;
    std::string value = "(0x0000)";
    constexpr char digits[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < 4u; ++i)
        value[6u - i] = digits[(version >> (i * 4u)) & 15u];
    if (vertex) {
        macros.emplace_back("DVersion_vs", value);
        if (version >= 0x200u)
            macros.emplace_back("DVersion_vs_2_0", "");
    } else if (version >= 0x200u) {
        macros.emplace_back("DVersion_ps", value);
        if (version >= 0x300u)
            macros.emplace_back("DVersion_ps_3_0", "");
    }
}
} // namespace

bool PlugGpuCanRenderShadowFloat(const PlugGpuCompileCapabilities &caps) {
    return ShadowModel(caps) && FormatAvailable(caps, 5u, 114u, 0u);
}
bool PlugGpuCanRenderShadowDepth(const PlugGpuCompileCapabilities &caps) {
    return ShadowModel(caps) && !caps.formats[3].empty() && !caps.disableDepthShadow;
}
bool BeginPlugGpuCompile(bool vertex, const PlugGpuCompileCapabilities &caps,
                         PlugGpuCompileMacros &macros) {
    if (vertex) {
        if (caps.declarationTypes & 1u)
            macros.emplace_back("DDeclType_UBYTE4", "");
        if (caps.deviceCaps2 & 1u)
            macros.emplace_back("DDevice_StreamOffset", "");
        if (!(caps.textureCaps & 0x400u))
            macros.emplace_back("DTextureCanNotPixelProject", "");
    } else {
        if (caps.deviceType != 2u && (caps.pixelShaderVersion & 0xffffu) < 0x101u)
            return false;
        if (FormatAvailable(caps, 0u, 34u, 3u))
            macros.emplace_back("DFormat_G16R16", "");
        if (FormatAvailable(caps, 2u, 63u, 3u))
            macros.emplace_back("DFormat_Q8W8V8U8_Volume", "");
        if (caps.deviceClass == 6u && caps.deviceType != 2u &&
            (caps.pixelShaderVersion & 0xffffu) < 0x300u)
            macros.emplace_back("DNormalize_UseCubeMap", "");
        if (PlugGpuCanRenderShadowFloat(caps) && !PlugGpuCanRenderShadowDepth(caps))
            macros.emplace_back("DShadow_NeedCmp", "");
    }
    return true;
}
bool CanTargetPlugGpuCompile(const PlugGpuCompileCapabilities &caps, u32 version) {
    const u32 target = version & 0xffffu;
    if ((version & 0xffff0000u) == 0xfffe0000u) {
        const u32 available = caps.vertexShaderVersion & 0xffffu;
        if (available < 0x101u)
            return true;
        if ((target & 255u) == 255u && caps.deviceType == 1u)
            return false;
        return available >= target;
    }
    if (caps.deviceType == 2u)
        return true;
    if ((target & 255u) == 255u)
        return false;
    if ((target & 0xff00u) == 0x200u && (caps.pixelShaderVersion & 0xff00u) == 0x200u)
        return !(target & 255u) || (target & 255u) == (caps.pixelShaderVersion & 255u);
    return (caps.pixelShaderVersion & 0xffffu) >= target;
}

bool CompilePlugGpu(bool vertex, std::string_view source, PlugGpuCompileState &state,
                    const PlugGpuCompileCallbacks &callbacks) {
    if (!callbacks.compile)
        return false;
    PlugGpuCompileMacros macros;
    u32 flags = 0;
    if (callbacks.begin && !callbacks.begin(macros, flags))
        return false;
    for (const auto &definition : state.definitions)
        macros.emplace_back(Name(definition.id), definition.value);
    macros.emplace_back("DGbxVersion", "2");
    const auto *profiles = vertex ? VertexProfiles : PixelProfiles;
    for (int index = vertex ? 4 : 8; index >= 0;) {
        const auto &profile = profiles[index];
        if ((callbacks.target && !callbacks.target(profile.version)) ||
            source.find(profile.name) == std::string_view::npos) {
            --index;
            continue;
        }
        PlugGpuCompileAttempt attempt{profile.name, vertex ? "vsMain" : "psMain",
                                      profile.version, flags, macros};
        VersionMacros(vertex, profile.version, attempt.macros);
        const auto response = callbacks.compile(attempt);
        const bool complete = response.hasCode && response.hasConstants;
        const bool success = response.status >= 0 && complete;
        if (!success && response.diagnostic && !response.diagnostic->empty() && index != 0) {
            if (EntryPointError(*response.diagnostic)) {
                --index;
                continue;
            }
            if (Reduce(state, macros, "DGbxShadowSoftPC3_DichotomyCount") ||
                Reduce(state, macros, "DGbxPDefinedPC3_Shadow_Bilinear"))
                continue;
        }
        if (complete && !response.diagnostic)
            state.version = profile.version;
        return success;
    }
    return false;
}
