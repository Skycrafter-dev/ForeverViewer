#include "app/viewer/native_assembly_pixel.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <locale.h>
#include <stdexcept>
#include <system_error>

namespace foreverviewer {
namespace {
constexpr std::string_view WhiteSpace = " \t\r\n";

void TrimLeft(std::string_view &text) {
    const auto first = text.find_first_not_of(WhiteSpace);
    text.remove_prefix(first == text.npos ? text.size() : first);
}

std::string_view Trim(std::string_view text) {
    TrimLeft(text);
    const auto last = text.find_last_not_of(WhiteSpace);
    return text.substr(0, last == text.npos ? 0 : last + 1);
}

bool Truncate(std::string_view &text, std::string_view prefix) {
    // TruncStringLeft trims even when its case-sensitive comparison fails.
    TrimLeft(text);
    if (text.substr(0, prefix.size()) != prefix) return false;
    text.remove_prefix(prefix.size());
    TrimLeft(text);
    return true;
}

bool EqualNoCase(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
            [&](char x, char y) { return lower(x) == lower(y); });
}

struct Tokens {
    std::string_view source;
    std::size_t position = 0;
    std::optional<std::string_view> Next(std::string_view delimiters) {
        if (position == source.size()) return {};
        const auto start = position, end = source.find_first_of(delimiters, position);
        position = end == source.npos ? source.size() : end;
        const auto token = source.substr(start, position - start);
        // GetNextToken mode 2 skips consecutive delimiters only AFTER a token.
        while (position < source.size() && delimiters.find(source[position]) != delimiters.npos)
            ++position;
        return token;
    }
};

std::string Compact(std::string_view text) {
    std::string result;
    for (const char c : text) if (WhiteSpace.find(c) == WhiteSpace.npos) result += c;
    return result;
}

std::optional<std::uint32_t> Natural(std::string_view input) {
    const auto text = Compact(input);
    std::size_t position = 0;
    while (position < text.size() && (text[position] == '\v' || text[position] == '\f')) ++position;
    const bool negative = position < text.size() && text[position] == '-';
    if (position < text.size() && (negative || text[position] == '+')) ++position;
    std::uint32_t value = 0;
    bool overflow = false;
    const auto start = position;
    while (position < text.size() && text[position] >= '0' && text[position] <= '9') {
        const auto digit = static_cast<unsigned>(text[position++] - '0');
        if (value > (std::numeric_limits<std::uint32_t>::max() - digit) / 10u) overflow = true;
        if (!overflow) value = value * 10u + digit;
    }
    if (position == start) return {};
    if (overflow) value = std::numeric_limits<std::uint32_t>::max();
    else if (negative) value = 0u - value;
    if (value || text.find_first_not_of('0') == text.npos) return value;
    return {};
}

bool Real(std::string_view input, std::uint32_t &word) {
    // GetReal calls the decimal-only CRT atof, stores to float, then validates
    // zero spellings separately. In particular, a failed parse still writes.
    const auto text = Compact(input);
    std::size_t position = 0;
    while (position < text.size() && (text[position] == '\v' || text[position] == '\f')) ++position;
    const auto start = position;
    if (position < text.size() && (text[position] == '+' || text[position] == '-')) ++position;
    bool digits = false;
    const auto scanDigits = [&] {
        while (position < text.size() && text[position] >= '0' && text[position] <= '9') {
            digits = true;
            ++position;
        }
    };
    scanDigits();
    if (position < text.size() && text[position] == '.') { ++position; scanDigits(); }
    const auto exponent = position;
    if (digits && position < text.size() && std::string_view("eEdD").find(text[position]) != text.npos) {
        ++position;
        if (position < text.size() && (text[position] == '+' || text[position] == '-')) ++position;
        const auto exponentStart = position;
        scanDigits();
        if (position == exponentStart) position = exponent;
    }
    float value = 0.0f;
    if (digits) {
        auto decimal = text.substr(start, position - start);
        for (char &c : decimal) if (c == 'd' || c == 'D') c = 'e';
#if defined(_WIN32)
        // MinGW has no newlocale or strtod_l. from_chars ignores the locale
        // and rounds correctly, as glibc's strtod does, so both platforms
        // read identical constants.
        const char *first = decimal.data();
        const char *last = first + decimal.size();
        if (first != last && *first == '+') ++first;
        double parsed = 0.0;
        if (std::from_chars(first, last, parsed).ec ==
            std::errc::result_out_of_range) {
            // Only infinity or zero, which any strtod gets right.
            parsed = std::strtod(first, nullptr);
        }
        value = static_cast<float>(parsed);
#else
        struct Locale {
            locale_t value = newlocale(LC_NUMERIC_MASK, "C", nullptr);
            ~Locale() { if (value) freelocale(value); }
        };
        static const Locale locale;
        if (!locale.value) throw std::runtime_error("Cannot create decimal shader locale");
        value = static_cast<float>(strtod_l(decimal.c_str(), nullptr, locale.value));
#endif
    }
    std::memcpy(&word, &value, sizeof(word));
    if (value != 0.0f) return true;
    if (text.empty()) return false;
    auto zeros = text;
    for (const char c : std::string_view("dDeE")) {
        const auto end = zeros.find(c);
        if (end != zeros.npos) { zeros.resize(end); break; }
    }
    if (!zeros.empty() && (zeros.front() == '+' || zeros.front() == '-')) zeros.erase(0, 1);
    zeros.erase(std::remove(zeros.begin(), zeros.end(), '0'), zeros.end());
    return zeros.empty() || zeros == ".";
}

std::uint32_t RegisterEnd(const NativeAuthoredBindings &bindings) {
    const auto &loads = bindings.loads[2];
    if (loads.empty()) return 0;
    const auto &last = loads.back();
    const auto count = last.builtin ? NativeAuthoredBuiltinRegistry()[last.definition].registers :
            bindings.parameters[last.definition].vectors * bindings.parameters[last.definition].elements;
    return last.slot + count;
}

bool Declaration(std::string_view line, NativeAssemblyPixelState &state) {
    auto &bindings = state.bindings;
    if (Truncate(line, "Decl(")) {
        Tokens tokens{line};
        auto reg = tokens.Next(",");
        if (!reg) return false;
        *reg = Trim(*reg);
        if (reg->empty() || (reg->front() != 't' && reg->front() != 'T')) return false;
        const auto slot = Natural(reg->substr(1));
        if (!slot || *slot > 7) return false;
        const auto name = tokens.Next(",)");
        if (!name) return false;
        bindings.samplers.push_back({std::string(Trim(*name)), 1, *slot});
        if (tokens.position && line[tokens.position - 1] == ',') {
            const auto opacity = tokens.Next(",)");
            if (!opacity || Trim(*opacity) != "Opacity") return false;
            state.outputAlphaTextureApplyIndex = *slot;
        }
    } else if (Truncate(line, "Load(")) {
        Tokens tokens{line};
        auto reg = tokens.Next(",");
        if (!reg) return false;
        *reg = Trim(*reg);
        if (reg->empty() || (reg->front() != 'c' && reg->front() != 'C')) return false;
        const auto slot = Natural(reg->substr(1));
        const auto name = tokens.Next(",)");
        if (!slot || !name) return false;
        const auto &registry = NativeAuthoredBuiltinRegistry();
        const auto found = std::find_if(registry.begin(), registry.end(),
                [&](const auto &entry) { return entry.name == Trim(*name); });
        if (found == registry.end() || (!bindings.loads[2].empty() && *slot != RegisterEnd(bindings)))
            return false;
        bindings.loads[2].push_back({true, static_cast<std::uint32_t>(found - registry.begin()), *slot, 0, false});
    } else if (Truncate(line, "LoadFx(")) {
        Tokens tokens{line};
        const auto name = tokens.Next(","), reg = tokens.Next(",)");
        if (!name || !reg) return false;
        auto target = Trim(*reg), parameter = Trim(*name);
        if (target.empty() || (target.front() != 'c' && target.front() != 'C')) return false;
        target.remove_prefix(1);
        const auto dot = target.find('.');
        auto mask = dot == target.npos ? std::string_view("rgba") : target.substr(dot + 1);
        const auto slot = Natural(target.substr(0, dot));
        if (!slot) return false;
        // Unlike Load, this native diagnostic does not invalidate compilation.
        if (*slot != RegisterEnd(bindings)) return true;
        if (mask.empty()) return false;
        const bool alpha = EqualNoCase(mask, "a");
        if (!alpha && (mask.size() > 4 || !EqualNoCase(mask, std::string_view("rgba").substr(0, mask.size()))))
            return false;
        std::uint32_t kind = 0;
        for (const auto &prefix : {std::pair<std::string_view, unsigned>{"Rgba", 3},
                                  {"Rgb", 3}, {"Alpha", 4}, {"In01", 1}, {"Inv", 2}}) {
            if (parameter.substr(0, prefix.first.size()) == prefix.first) {
                parameter.remove_prefix(prefix.first.size()); kind = prefix.second; break;
            }
        }
        if (bindings.parameters.size() >= 32768 || bindings.defaults.size() >= 8192)
            throw std::runtime_error("Assembly pixel metadata exceeds native packed indices");
        const auto components = alpha ? 4u : static_cast<unsigned>(mask.size());
        bindings.loads[2].push_back({false, static_cast<unsigned>(bindings.parameters.size()), *slot, 0, false});
        bindings.parameters.push_back({std::string(parameter), components, 1, kind, 1,
                static_cast<unsigned>(bindings.defaults.size())});
        bindings.defaults.push_back({0, 0, 0, 0x3f800000u});
        auto &value = bindings.defaults.back();
        for (unsigned i = 0; i < components; ++i) {
            const auto literal = tokens.Next(",)");
            if (!literal || !Real(Trim(*literal), value[i])) break;
            if (alpha) { value = {0, 0, 0, value[0]}; break; }
        }
    }
    return true;
}

bool Parse(std::string_view text, PlugGpuCompileState &source, NativeAssemblyPixelState &state) {
    std::vector<unsigned> conditions;
    bool valid = true;
    const auto defined = [&](std::string_view name) {
        const auto id = CMwId::CreateFromLocalName(std::string(name).c_str());
        return std::any_of(source.definitions.begin(), source.definitions.end(),
                [&](const auto &entry) { return entry.id == id; });
    };
    Tokens lines{text.substr(0, text.find('\0'))};
    while (const auto next = lines.Next("\r\n")) {
        auto line = *next;
        if (Truncate(line, "//")) {
            if (conditions.empty() || (conditions.back() & 1u)) valid = Declaration(line, state) && valid;
            continue;
        }
        if (Truncate(line, "ps.") || Truncate(line, "ps_")) {
            Tokens version{line};
            const auto majorText = version.Next("._"), minorText = version.Next("._");
            const auto major = majorText ? Natural(*majorText) : std::nullopt;
            const auto minor = minorText ? Natural(*minorText) : std::nullopt;
            if (!major || !minor) { valid = false; continue; }
            source.version = (*major << 8) | *minor;
            if (source.version == 0x100u) source.version = 0x101u;
        }
        Tokens directive{line};
        const auto token = directive.Next(" \t");
        if (!token) continue;
        if (EqualNoCase(*token, "#ifdef") || EqualNoCase(*token, "#ifndef")) {
            const auto name = directive.Next(" \t");
            if (!name) { valid = false; continue; }
            const bool enable = defined(*name) == EqualNoCase(*token, "#ifdef");
            conditions.push_back(enable ? 3u : 0u);
        } else if (EqualNoCase(*token, "#if") || EqualNoCase(*token, "#elif")) {
            const bool first = EqualNoCase(*token, "#if");
            if (first) conditions.push_back(0);
            else if (conditions.empty()) { valid = false; continue; }
            const auto expression = Trim(line.substr(directive.position));
            if (expression.size() < 9 || expression.substr(0, 8) != "defined(" || expression.back() != ')') {
                if (first) throw std::runtime_error("Uninitialized native assembly conditional state");
                valid = false; continue;
            }
            const bool enable = defined(expression.substr(8, expression.size() - 9));
            auto &condition = conditions.back();
            condition = ((condition & 2u) || enable ? 2u : 0u) |
                    (enable && (first || !(condition & 2u)) ? 1u : 0u);
        } else if (EqualNoCase(*token, "#else")) {
            if (conditions.empty()) valid = false;
            else conditions.back() = (conditions.back() & 2u) | ((conditions.back() & 2u) ? 0u : 1u);
        } else if (EqualNoCase(*token, "#endif")) {
            if (conditions.empty()) valid = false;
            else conditions.pop_back();
        }
    }
    return valid;
}
} // namespace

bool CompileNativeAssemblyPixel(std::string_view text, PlugGpuCompileState &source,
        NativeAssemblyPixelState &published, const NativeAssemblyPixelCompiler &compiler,
        std::string *error) {
    if (error) error->clear();
    if (text.empty()) { if (error) *error = "Empty assembly pixel source"; return false; }
    try {
        NativeAssemblyPixelState temporary;
        const bool valid = Parse(text, source, temporary);
        const bool assembled = compiler && compiler(temporary);
        if (compiler && (!assembled || !valid)) {
            if (error) *error = valid ? "Assembly pixel compiler failed" : "Invalid assembly pixel metadata";
            return false;
        }
        temporary.bindings.floatRegisterEnd = RegisterEnd(temporary.bindings);
        temporary.ready = true;
        temporary.compiled = assembled;
        published = std::move(temporary);
        return true;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return false;
    }
}
} // namespace foreverviewer
