#include "format/archive/mw_id_archive_codec.h"
#include <limits>
#include <string>
#include <utility>
#include <cerrno>
#include <cstdlib>
#include <algorithm>
#include "engine/core/fast_string.h"
#include "format/archive/classic_archive.h"

namespace TmnfFormat {
namespace {

constexpr std::uint32_t NameKindMask = 0xc0000000u;
constexpr std::uint32_t LocalNameKind = 0x40000000u;
constexpr std::uint32_t TranslatedNameKind = 0x80000000u;
constexpr std::uint32_t InternalNameKind = 0xc0000000u;
constexpr std::uint32_t NameOrdinalMask = 0x3fffffffu;
constexpr std::uint32_t ArchiveNameReferenceMask = 0x0fffffffu;
constexpr std::uint32_t InvalidIdentifier =
        std::numeric_limits<std::uint32_t>::max();

}  // namespace

bool CMwIdArchiveCodec::Write(CClassicArchive &archive,
        ArchiveIdentifierState &state, const CMwId &id) {
    if (!archive.IsWriting() || !archive.Good()) return false;
    const auto write = [&archive](u32 value, int mask) {
        const unsigned long word = value;
        archive.WriteNatural(&word, 1u, mask);
    };
    if (!state.initialized) {
        state.mode = 3u;
        state.initialized = true;
        write(3u, 0);
    }
    if (state.mode != 3u) return false;
    const bool local = id.Kind() == CMwId::IdentityKind::LocalName;
    if (local || id.Kind() == CMwId::IdentityKind::TranslatedName) {
        const u32 tag = local ? LocalNameKind : TranslatedNameKind;
        const auto found = std::find(state.names.begin(), state.names.end(), id);
        if (found != state.names.end()) {
            const auto reference = static_cast<u32>(found - state.names.begin()) + 1u;
            if (reference > ArchiveNameReferenceMask) return false;
            write(tag | reference, 1);
        } else {
            write(tag, 1);
            auto name = id.GetName();
            archive.DoString(&name, 1u);
            state.names.push_back(id);
        }
    } else {
        u32 word = 0u;
        if (!EncodeStandalone(id, word)) return false;
        write(word, 1);
    }
    return archive.Good();
}

bool CMwIdArchiveCodec::Read(CClassicArchive &archive,
        ArchiveIdentifierState &state, CMwId &idOut) {
    if (archive.IsWriting() || !archive.Good()) return false;
    const auto read = [&archive](int mask = 0) {
        unsigned long word = 0u;
        archive.ReadNatural(&word, 1u, mask);
        return static_cast<u32>(word);
    };
    if (!state.initialized) {
        state.mode = read();
        state.initialized = true;
    } else if (state.mode < 3u) {
        read();
    }
    if (state.mode < 1u || state.mode > 3u) { archive.Fail(); return false; }
    u32 raw = read(state.mode == 3u ? 1 : 0);
    if (!archive.Good()) return false;
    const auto readName = [&archive]() {
        CFastString value;
        archive.DoString(&value, 1u);
        return std::string(value.Data());
    };
    if (state.mode == 1u) {
        if (raw == 0u) { idOut.SetInvalid(); return true; }
        const std::string name = readName();
        if (!archive.Good()) return false;
        if (raw == 2u) {
            idOut.identity_ = CMwId::TranslatedNameIdentity{name};
            return true;
        }
        if (raw != 3u) { idOut.SetLocalName(name.c_str()); return true; }
        errno = 0;
        const long long value = std::strtoll(name.c_str(), nullptr, 10);
        if (errno == ERANGE || value < INT32_MIN || value > INT32_MAX) {
            archive.Fail(); return false;
        }
        raw = static_cast<u32>(value);
    }
    const auto word = ParseWord(raw);
    if (word.IsNamed()) {
        if (state.mode == 1u) { archive.Fail(); return false; }
        if (state.mode == 3u && word.payload != 0u) {
            if (word.payload > state.names.size()) { archive.Fail(); return false; }
            // The table contains full identities, not strings with a new tag.
            idOut = state.names[word.payload - 1u];
        } else {
            const std::string name = readName();
            if (!archive.Good()) return false;
            if (word.kind == ArchiveIdentifierKind::LocalName) idOut.SetLocalName(name.c_str());
            else idOut.identity_ = CMwId::TranslatedNameIdentity{name};
            if (state.mode == 3u) state.names.push_back(idOut);
        }
    } else if (!Materialize(word, {}, idOut)) {
        archive.Fail(); return false;
    }
    return archive.Good();
}

bool ArchiveIdentifierWord::IsNamed(void) const {
    return kind == ArchiveIdentifierKind::LocalName ||
           kind == ArchiveIdentifierKind::TranslatedName;
}

bool ArchiveIdentifierValue::IsNamed(void) const {
    return kind == ArchiveIdentifierKind::LocalName ||
           kind == ArchiveIdentifierKind::TranslatedName;
}

ArchiveIdentifierWord CMwIdArchiveCodec::ParseWord(
        std::uint32_t archiveWord) {
    if (archiveWord == InvalidIdentifier) {
        return {ArchiveIdentifierKind::Invalid, 0u};
    }
    switch (archiveWord & NameKindMask) {
    case LocalNameKind:
        return {ArchiveIdentifierKind::LocalName,
                archiveWord & ArchiveNameReferenceMask};
    case TranslatedNameKind:
        return {ArchiveIdentifierKind::TranslatedName,
                archiveWord & ArchiveNameReferenceMask};
    case InternalNameKind:
        return {ArchiveIdentifierKind::InternalName,
                archiveWord & NameOrdinalMask};
    default:
        return {ArchiveIdentifierKind::Number, archiveWord};
    }
}

bool CMwIdArchiveCodec::Materialize(
        const ArchiveIdentifierWord &word,
        std::string_view resolvedName,
        CMwId &idOut) {
    ArchiveIdentifierValue value;
    return Resolve(word, resolvedName, value) && Materialize(value, idOut);
}

bool CMwIdArchiveCodec::Resolve(
        const ArchiveIdentifierWord &word,
        std::string_view resolvedName,
        ArchiveIdentifierValue &valueOut) {
    ArchiveIdentifierValue value;
    value.kind = word.kind;
    if (word.IsNamed()) {
        if (resolvedName.empty()) {
            return false;
        }
        value.name.assign(resolvedName.data(), resolvedName.size());
    } else {
        value.number = word.payload;
    }
    valueOut = std::move(value);
    return true;
}

bool CMwIdArchiveCodec::Materialize(
        const ArchiveIdentifierValue &value,
        CMwId &idOut) {
    CMwId decoded;
    switch (value.kind) {
    case ArchiveIdentifierKind::Invalid:
        decoded.SetInvalid();
        break;
    case ArchiveIdentifierKind::Number:
        decoded.SetNumber(value.number);
        break;
    case ArchiveIdentifierKind::LocalName:
        if (value.name.empty()) {
            return false;
        }
        decoded.SetLocalName(value.name.c_str());
        if (decoded.IsInvalid()) {
            return false;
        }
        break;
    case ArchiveIdentifierKind::TranslatedName:
        if (value.name.empty()) {
            return false;
        }
        decoded.SetTranslatedName(value.name);
        if (decoded.IsInvalid()) {
            return false;
        }
        break;
    case ArchiveIdentifierKind::InternalName:
        decoded.SetInternalName(value.number);
        break;
    }
    idOut = std::move(decoded);
    return true;
}

bool CMwIdArchiveCodec::EncodeStandalone(
        const CMwId &id,
        std::uint32_t &archiveWordOut) {
    switch (id.Kind()) {
    case CMwId::IdentityKind::Invalid:
        archiveWordOut = InvalidIdentifier;
        return true;
    case CMwId::IdentityKind::Number: {
        const auto &number = std::get<CMwId::NumberIdentity>(id.identity_);
        if (number.number > NameOrdinalMask) {
            return false;
        }
        archiveWordOut = number.number;
        return true;
    }
    case CMwId::IdentityKind::InternalName: {
        const auto &internal =
                std::get<CMwId::InternalNameIdentity>(id.identity_);
        if (internal.ordinal >= NameOrdinalMask) {
            return false;
        }
        archiveWordOut = InternalNameKind | internal.ordinal;
        return true;
    }
    case CMwId::IdentityKind::LocalName:
    case CMwId::IdentityKind::TranslatedName:
        return false;
    }
    return false;
}

bool CMwIdArchiveCodec::EncodeNameReference(
        ArchiveIdentifierKind nameKind,
        std::uint32_t oneBasedReference,
        std::uint32_t &archiveWordOut) {
    if (oneBasedReference > ArchiveNameReferenceMask) {
        return false;
    }
    if (nameKind == ArchiveIdentifierKind::LocalName) {
        archiveWordOut = LocalNameKind | oneBasedReference;
        return true;
    }
    if (nameKind == ArchiveIdentifierKind::TranslatedName) {
        archiveWordOut = TranslatedNameKind | oneBasedReference;
        return true;
    }
    return false;
}

}  // namespace TmnfFormat
