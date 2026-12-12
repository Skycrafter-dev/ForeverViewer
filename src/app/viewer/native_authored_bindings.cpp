#include "app/viewer/native_authored_bindings.h"
#include "engine/rendering/plug_shader.h"

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <unordered_set>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace foreverviewer {
namespace {
constexpr auto Float = AuthoredConstantBank::Float;
constexpr auto Integer = AuthoredConstantBank::Integer;
constexpr auto Boolean = AuthoredConstantBank::Boolean;
constexpr auto Unbound = std::numeric_limits<std::uint32_t>::max();
constexpr std::array<NativeAuthoredBuiltin, 218> Registry{{
#include "app/viewer/native_authored_registry.inc"
}};

bool StartsWith(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

std::string_view Strip(std::string_view name, std::string_view prefix) {
    return StartsWith(name, prefix) ? name.substr(prefix.size()) : name;
}

std::optional<std::uint32_t> Natural(std::string_view source) {
    // CFastString::GetNatural (00900a40): remove all four whitespace
    // characters, parse a decimal prefix, and reject zero except bare zeros.
    std::string text;
    for (const char c : source)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') text += c;
    std::size_t cursor = 0;
    const bool negative = !text.empty() && text.front() == '-';
    if (!text.empty() && (negative || text.front() == '+')) ++cursor;
    const auto start = cursor;
    std::uint32_t value = 0;
    bool overflow = false;
    while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
        const auto digit = static_cast<unsigned>(text[cursor++] - '0');
        if (value > (Unbound - digit) / 10u) overflow = true;
        if (!overflow) value = value * 10u + digit;
    }
    if (cursor == start) return {};
    if (overflow) value = Unbound;
    else if (negative) value = 0u - value;
    if (value || text.find_first_not_of('0') == std::string::npos) return value;
    return {};
}

bool LateSampler(std::size_t definition) {
    return definition == 149 || definition == 150 || definition == 152 ||
            definition == 153 || definition == 156 || definition == 157;
}

template<class Record>
void SortBindings(std::vector<Record> &records, std::ptrdiff_t low, std::ptrdiff_t high) {
    // Native qsort (009c1270): median-of-three partition, then shortsort
    // (009c11e0) for <=8 records. Equal slots deliberately are not stable.
    const auto compare = [&](auto a, auto b) {
        return static_cast<int>(records[a].slot) - static_cast<int>(records[b].slot);
    };
    while (high - low >= 8) {
        auto middle = low + (high - low + 1) / 2;
        if (compare(low, middle) > 0) std::swap(records[low], records[middle]);
        if (compare(low, high) > 0) std::swap(records[low], records[high]);
        if (compare(middle, high) > 0) std::swap(records[middle], records[high]);
        auto left = low, right = high;
        for (;;) {
            if (left < middle)
                do { ++left; } while (left < middle && compare(left, middle) <= 0);
            if (left >= middle)
                do { ++left; } while (left <= high && compare(left, middle) <= 0);
            do { --right; } while (right > middle && compare(right, middle) > 0);
            if (left > right) break;
            std::swap(records[left], records[right]);
            if (middle == right) middle = left;
        }
        ++right;
        if (middle < right)
            do { --right; } while (right > middle && compare(right, middle) == 0);
        if (middle >= right)
            do { --right; } while (right > low && compare(right, middle) == 0);
        // The partitions are disjoint. Recurse only into the smaller one;
        // iterate the larger to bound stack usage as native's explicit stack does.
        if (right - low < high - left) {
            if (low < right) SortBindings(records, low, right);
            low = left;
        } else {
            if (left < high) SortBindings(records, left, high);
            high = right;
        }
    }
    if (high > low) {
        while (high > low) {
            auto maximum = low;
            for (auto index = low + 1; index <= high; ++index)
                if (compare(index, maximum) > 0) maximum = index;
            std::swap(records[maximum], records[high--]);
        }
    }
}

template<class Record>
void SortBindings(std::vector<Record> &records) {
    if (records.size() > 1) SortBindings(records, 0, static_cast<std::ptrdiff_t>(records.size()) - 1);
}

bool AddBuiltin(NativeAuthoredBindings &out, const AuthoredShaderConstant &constant,
        std::string_view name) {
    if (!StartsWith(name, "Gbx")) return false;
    name.remove_prefix(3);
    for (std::uint32_t index = 0; index < std::size(Registry); ++index) {
        const auto &definition = Registry[index];
        if (!StartsWith(name, definition.name)) continue;
        const auto suffix = name.substr(definition.name.size());
        if (!suffix.empty() && suffix.front() != '_' &&
                (suffix.front() < '0' || suffix.front() > '9')) continue;
        if (constant.bank != definition.bank) return false;
        if (definition.fixedRegister != Unbound) {
            if (constant.firstRegister != definition.fixedRegister) return false;
            // Fixed keeper constants bypass the variable load/count path.
            out.fixed.push_back({true, index, constant.firstRegister, 0, false});
            return true;
        }
        std::uint32_t usage = 0;
        bool late = false;
        std::optional<std::string_view> samplerName;
        if (!suffix.empty()) {
            if (suffix.front() == '_' && StartsWith(name, "Sampler")) samplerName = suffix.substr(1);
            else if (StartsWith(suffix, "_Map")) samplerName = suffix.substr(4);
            if (samplerName) {
                const auto sampler = std::find_if(out.samplers.begin(), out.samplers.end(),
                        [&](const auto &item) { return item.name == *samplerName; });
                if (sampler != out.samplers.end()) usage = sampler->slot;
                else if (LateSampler(index)) late = true;
                else return false;
            } else {
                const auto value = Natural(suffix);
                if (!value) continue;
                usage = *value;
            }
            if (!late && usage >= definition.usages) return false;
        }
        if (constant.registerCount != definition.registers) return false;
        if (late) {
            const auto found = std::find(out.lateSamplers.begin(), out.lateSamplers.end(), *samplerName);
            usage = static_cast<std::uint32_t>(found - out.lateSamplers.begin());
            if (found == out.lateSamplers.end()) out.lateSamplers.emplace_back(*samplerName);
        }
        out.loads[static_cast<unsigned>(constant.bank)].push_back(
                {true, index, constant.firstRegister, usage, late});
        return true;
    }
    return false;
}

void AddCustom(NativeAuthoredBindings &out, const AuthoredShaderConstant &constant,
        std::string_view name) {
    std::uint32_t kind = 0;
    for (const auto &[prefix, value] : std::array<std::pair<std::string_view, unsigned>, 5>{
            {{"Rgba", 3}, {"Rgb", 3}, {"Alpha", 4}, {"In01", 1}, {"Inv", 2}}}) {
        if (StartsWith(name, prefix)) {
            name.remove_prefix(prefix.size());
            kind = value;
            break;
        }
    }
    std::uint32_t limit = 4, components = 0, vectors = 0;
    if (name.size() >= 5 && StartsWith(name, "Comp") && name[4] >= '1' && name[4] <= '3') {
        limit = static_cast<unsigned>(name[4] - '0');
        name.remove_prefix(5);
    }
    switch (constant.parameterClass) {
    case 0: components = vectors = 1; break;
    case 1: components = std::min(constant.rows * constant.columns, limit); vectors = 1; break;
    case 3: components = constant.rows & 7u; vectors = constant.columns & 7u; break;
    case 5:
        components = std::min(constant.rows * constant.columns, limit) & 7u;
        vectors = constant.registerCount & 7u;
        break;
    default:
        // Native leaves the low shape bits uninitialized for these classes.
        throw std::runtime_error("Native custom parameter has an undefined shape: " + constant.name);
    }
    out.loads[static_cast<unsigned>(Float)].push_back(
            {false, static_cast<std::uint32_t>(out.parameters.size()), constant.firstRegister, 0, false});
    out.parameters.push_back({std::string(name), components, vectors, kind, constant.elements & 1023u,
            static_cast<std::uint32_t>(out.defaults.size())});
    if (!constant.defaultWords.empty() && constant.defaultWords.size() != 4u * constant.registerCount)
        throw std::runtime_error("Native custom parameter requires an unsupported default overread: " + constant.name);
    for (std::uint32_t index = 0; index < constant.registerCount; ++index) {
        NativeAuthoredWords value{0, 0, 0, 0x3f800000u};
        if (!constant.defaultWords.empty())
            std::copy_n(constant.defaultWords.begin() + 4u * index, 4, value.begin());
        out.defaults.push_back(value);
    }
}

PlugGpuLoadFx FxLoad(const NativeAuthoredParameter &parameter) {
    if (parameter.components > 7u || parameter.vectors > 7u || parameter.valueKind > 7u ||
        parameter.elements > 1023u || parameter.valueStart > 8191u ||
        parameter.name.find('\0') != std::string::npos)
        throw std::runtime_error("Unrepresentable native custom descriptor");
    return {CMwId::CreateFromLocalName(parameter.name.c_str()),
        parameter.components | (parameter.vectors << 3u) | (parameter.valueKind << 6u) |
        (parameter.elements << 9u) | (parameter.valueStart << 19u)};
}
} // namespace

const std::array<NativeAuthoredBuiltin, 218> &NativeAuthoredBuiltinRegistry() { return Registry; }

std::optional<NativeAuthoredBindings> BuildNativeAuthoredBindings(
        const std::vector<AuthoredShaderConstant> &constants, AuthoredShaderStage stage, std::string *error) {
    if (error) error->clear();
    try {
        NativeAuthoredBindings out;
        for (const auto &constant : constants) {
            if (constant.registerCount > 256 || constant.firstRegister > 65535 || constant.structureMembers ||
                    static_cast<unsigned>(constant.bank) > 3)
                throw std::runtime_error("Unsupported native constant descriptor: " + constant.name);
            if (constant.bank != AuthoredConstantBank::Sampler) continue;
            // The installed legacy D3DXGetShaderSamplers enumerates CTAB's
            // sampler bank only for pixel shaders, irrespective of type/class.
            if (stage != AuthoredShaderStage::Pixel) continue;
            auto name = Strip(Strip(constant.name, "$"), "Map");
            if (constant.registerCount > 1 && !name.empty() && name.back() == 's') name.remove_suffix(1);
            const auto dimension = constant.parameterType >= 11 && constant.parameterType <= 14
                    ? constant.parameterType - 11 : 1;
            for (std::uint32_t index = 0; index < constant.registerCount; ++index)
                out.samplers.push_back({std::string(name) + (constant.registerCount > 1 ? std::to_string(index) : ""),
                        dimension, constant.firstRegister + index});
        }
        if (out.samplers.size() > 16)
            throw std::runtime_error("Native sampler table exceeds the legacy stage limit");
        SortBindings(out.samplers);
        for (const auto &constant : constants) {
            if (constant.bank == AuthoredConstantBank::Sampler) continue;
            const auto name = Strip(constant.name, "$");
            if (!AddBuiltin(out, constant, name)) AddCustom(out, constant, name);
        }
        // GetHlslSamplers sorts once; UpdatePlugFromByteCode sorts it again
        // after constants have resolved sampler usages.
        SortBindings(out.samplers);
        for (auto &loads : out.loads) SortBindings(loads);
        const auto &floats = out.loads[static_cast<unsigned>(Float)];
        if (!floats.empty()) {
            // Native LoadDescsOnUpdate uses the last sorted load, not max(end).
            const auto &last = floats.back();
            const auto count = last.builtin ? Registry[last.definition].registers
                    : out.parameters[last.definition].vectors * out.parameters[last.definition].elements;
            out.floatRegisterEnd = last.slot + count;
        }
        return out;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

std::optional<PlugGpuFxState> BuildNativeAuthoredFxState(
        const NativeAuthoredBindings &bindings, std::string *error) {
    if (error) error->clear();
    try {
        PlugGpuFxState state;
        for (const auto &parameter : bindings.parameters) {
            state.loads.push_back(FxLoad(parameter));
            const auto count = parameter.vectors * parameter.elements;
            if (parameter.valueStart > bindings.defaults.size() || count > bindings.defaults.size() - parameter.valueStart)
                throw std::runtime_error("Native custom defaults are incomplete");
        }
        state.values.resize(bindings.defaults.size());
        for (std::size_t i = 0; i < state.values.size(); ++i)
            std::memcpy(state.values[i].data(), bindings.defaults[i].data(), sizeof(state.values[i]));
        return state;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

template<class Bindings>
static std::optional<NativeAuthoredRegisters> ResolveRegisters(
        Bindings &bindings, const NativeAuthoredValueProvider &provider,
        std::string *error, const PlugGpuFxState *pass, CPlugShader *shader = nullptr) {
    if (error) error->clear();
    static const bool traceFixed = std::getenv("FOREVERVIEWER_TRACE_FIXED_CONSTANTS") != nullptr;
    try {
        // (A stage and pass found in step once are not checked again: their
        // layouts change only with a new GPU or pass.)
        thread_local std::unordered_set<std::uint64_t> synchronized;
        const std::uint64_t pair = pass ? (reinterpret_cast<std::uintptr_t>(&bindings) * 0x9e3779b97f4a7c15ull) ^
                reinterpret_cast<std::uintptr_t>(pass) : 0u;
        if (pass && synchronized.count(pair) == 0u) {
            if (pass->loads.size() != bindings.parameters.size() || pass->values.size() != bindings.defaults.size())
                throw std::runtime_error("ShaderPass custom values are not synchronized with the GPU stage");
            for (std::size_t i = 0; i < pass->loads.size(); ++i) {
                const auto expected = FxLoad(bindings.parameters[i]);
                if (pass->loads[i].name != expected.name || ((pass->loads[i].fields ^ expected.fields) & ~0x1c0u))
                    throw std::runtime_error("ShaderPass custom values are not synchronized with the GPU stage");
            }
            synchronized.insert(pair);
        }
        NativeAuthoredRegisters out;
        const auto loadValue = [&](auto &load, AuthoredConstantBank bank) {
            NativeAuthoredValueRequest request;
            request.bank = bank;
            request.usage = load.usage;
            std::uint32_t count;
            if (load.builtin) {
                if (load.definition >= std::size(Registry) || Registry[load.definition].bank != bank)
                    throw std::runtime_error("Invalid native built-in definition");
                const auto &definition = Registry[load.definition];
                request.definition = load.definition;
                request.name = definition.name;
                count = definition.registers;
                if (load.lateSampler) {
                    if (load.usage >= bindings.lateSamplers.size())
                        throw std::runtime_error("Invalid native late sampler");
                    if constexpr (std::is_const_v<Bindings>) {
                        request.sampler = bindings.lateSamplers[load.usage];
                    } else {
                        if (bank != Float || (!LateSampler(load.definition) &&
                                load.definition != 154u && load.definition != 155u))
                            throw std::runtime_error("Native constant cannot resolve a late sampler");
                        if (!shader) throw std::runtime_error("Late sampler requires the owning shader");
                        const auto id = CMwId::CreateFromLocalName(bindings.lateSamplers[load.usage].c_str());
                        const auto layer = shader->FindLayerIndexByName(id);
                        // Original descriptor packs the resolved usage in bits 17..31.
                        load.usage = layer == UINT32_MAX ? 0u : layer & 0x7fffu;
                        load.lateSampler = false;
                        request.usage = load.usage;
                    }
                }
            } else {
                if (bank != Float || load.definition >= bindings.parameters.size())
                    throw std::runtime_error("Invalid native custom definition");
                request.parameter = &bindings.parameters[load.definition];
                request.name = request.parameter->name;
                count = request.parameter->vectors * request.parameter->elements;
                const auto start = request.parameter->valueStart;
                if (start > bindings.defaults.size() || count > bindings.defaults.size() - start)
                    throw std::runtime_error("Native custom defaults are incomplete");
            }
            NativeAuthoredWords *registers = nullptr;
            std::size_t registerCount = 0;
            switch (bank) {
            case Float: registers = out.floating.data(); registerCount = out.floating.size(); break;
            case Integer: registers = out.integer.data(); registerCount = out.integer.size(); break;
            case Boolean: registers = out.boolean.data(); registerCount = out.boolean.size(); break;
            default: throw std::runtime_error("Invalid native register bank");
            }
            if (load.slot > registerCount || count > registerCount - load.slot)
                throw std::runtime_error("Native constant exceeds its register bank: " + std::string(request.name));
            auto *destination = registers + load.slot;
            if (pass && !load.builtin) {
                if (count) std::memcpy(destination, pass->values.data() + request.parameter->valueStart,
                                       count * sizeof(*destination));
                // A draw may change a material parameter the game sets at
                // run time; it reads the pass's value in place (by name: no
                // registry definition).
                if (provider && count) {
                    NativeAuthoredValueRequest parameterRequest = request;
                    parameterRequest.definition = UINT32_MAX;
                    parameterRequest.programDefault = bindings.defaults.data() + request.parameter->valueStart;
                    provider(parameterRequest, destination, count);
                }
                if (count && traceFixed) {
                    float value[4];
                    std::memcpy(value, destination, sizeof value);
                    std::fprintf(stderr, "parameter-constant name=%.*s pass %g %g %g %g\n", static_cast<int>(request.name.size()),
                            request.name.data(), value[0], value[1], value[2], value[3]);
                }
                return;
            }
            if (provider && provider(request, destination, count)) return;
            if (load.builtin)
                throw std::runtime_error("Unresolved native constant: " + std::string(request.name));
            std::copy_n(bindings.defaults.begin() + request.parameter->valueStart, count, destination);
            if (count && traceFixed) {
                float value[4];
                std::memcpy(value, destination, sizeof value);
                std::fprintf(stderr, "parameter-constant name=%.*s default %g %g %g %g\n", static_cast<int>(request.name.size()),
                        request.name.data(), value[0], value[1], value[2], value[3]);
            }
        };
        for (unsigned bank = 0; bank < bindings.loads.size(); ++bank)
            for (auto &load : bindings.loads[bank]) loadValue(load, static_cast<AuthoredConstantBank>(bank));
        for (auto &load : bindings.fixed) {
            if (load.definition >= std::size(Registry)) throw std::runtime_error("Invalid native fixed definition");
            loadValue(load, Registry[load.definition].bank);
        }
        return out;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

std::optional<NativeAuthoredRegisters> ResolveNativeAuthoredRegisters(
        const NativeAuthoredBindings &bindings, const NativeAuthoredValueProvider &provider, std::string *error) {
    return ResolveRegisters(bindings, provider, error, nullptr);
}

std::optional<NativeAuthoredRegisters> ResolveNativeAuthoredRegisters(
        const NativeAuthoredBindings &bindings, const PlugGpuFxState &pass,
        const NativeAuthoredValueProvider &provider, std::string *error) {
    return ResolveRegisters(bindings, provider, error, &pass);
}

std::optional<NativeAuthoredRegisters> ResolveNativeAuthoredPassRegisters(
        NativeAuthoredBindings &state, CPlugShader *shader, const PlugGpuFxState &pass,
        const NativeAuthoredValueProvider &provider, std::string *error) {
    return ResolveRegisters(state, provider, error, &pass, shader);
}

} // namespace foreverviewer
