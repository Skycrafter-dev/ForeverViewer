#include "format/static_solid/static_solid_archive_particle_reader.h"

#include <cstdio>

int main() {
    CMotionParticleTypeArchiveDefinition type;
    type.simulationKind = 1u;
    type.renderKind = 7u;
    type.standardRenderKind = 0u;
    type.linkToEmitter = false;
    if (!type.IsMultiState() || type.ResolvedRenderKind() != 7u) {
        std::fprintf(stderr, "grass dispatch used the live-link flag\n");
        return 1;
    }
    type.renderKind = 5u;
    if (!type.IsMultiState() || type.ResolvedRenderKind() != 5u) {
        std::fprintf(stderr, "water dispatch used the standard writer\n");
        return 1;
    }
    type.simulationKind = 0u;
    type.linkToEmitter = true;
    if (type.IsMultiState() || type.ResolvedRenderKind() != 0u) {
        std::fprintf(stderr, "live-link flag selected multistate simulation\n");
        return 1;
    }
    type.standardRenderKind = 3u;
    if (type.ResolvedRenderKind() != 3u) {
        std::fprintf(stderr, "standard writer selection changed\n");
        return 1;
    }
}
