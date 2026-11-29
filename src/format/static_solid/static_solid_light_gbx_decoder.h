#pragma once

#include <cstddef>

#include "engine/rendering/plug_light.h"

bool DecodeStaticSolidLightGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        const char *plainPath,
        const char *selectedPath,
        CPlugLightDefinition *out);
