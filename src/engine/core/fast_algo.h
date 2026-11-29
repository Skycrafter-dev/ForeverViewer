#pragma once

#include "engine/core/engine_types.h"

struct CClassicBuffer;

struct CFastAlgo {
    static unsigned long ComputeHashSize(unsigned long value);
    static unsigned long ComputeHashVal(
            const char *text,
            unsigned long *lengthOut);
    static unsigned long ComputeHashVal(
            const wchar_t *text,
            unsigned long *lengthOut);
    static bool ComputeMD5_Digest(
            CClassicBuffer &buffer, SNat128 &digest, u32 endOffset);
    static bool ComputeMD5_Digest(
            const void *bytes, u32 byteCount, SNat128 &digest);
};
