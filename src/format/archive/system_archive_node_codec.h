#pragma once

#include <memory>

#include "engine/core/cmw_nod.h"
struct CSystemArchiveNod;

namespace TmnfFormat {

// The portable counterpart of CreateByMwClassId + the node Archive virtual.
// Only classes with implemented typed codecs are admitted, never placeholders.
struct SystemArchiveNodeCodec {
    static std::unique_ptr<CMwNod> Create(u32 classId);
    static bool ReadBody(CSystemArchiveNod &archive, CMwNod &node, u32 classId);
};

}  // namespace TmnfFormat
