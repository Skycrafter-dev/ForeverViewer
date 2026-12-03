#pragma once

// Renderer's nested types, complete: the files that implement Renderer's
// methods include this rather than each type's header.

#include "app/viewer/renderer.h"  // IWYU pragma: export

#include "app/viewer/instance_derived_values.h"  // IWYU pragma: export
#include "app/viewer/native_water_stencil.h"  // IWYU pragma: export
#include "app/viewer/native_world_resources.h"  // IWYU pragma: export
#include "app/viewer/renderer_flares.h"  // IWYU pragma: export
#include "app/viewer/renderer_mesh.h"  // IWYU pragma: export
#include "app/viewer/renderer_resident_window.h"  // IWYU pragma: export
#include "app/viewer/renderer_texture.h"  // IWYU pragma: export
#include "app/viewer/renderer_transparent.h"  // IWYU pragma: export
#include "app/viewer/renderer_vehicle_shadows.h"  // IWYU pragma: export
#include "app/viewer/renderer_water_capture.h"  // IWYU pragma: export
#include "app/viewer/shadows/shadow_caster_record.h"  // IWYU pragma: export
#include "app/viewer/vehicle/vehicle_particle_types.h"  // IWYU pragma: export
