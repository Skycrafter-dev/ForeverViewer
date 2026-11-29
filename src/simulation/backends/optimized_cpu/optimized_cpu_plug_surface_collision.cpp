// The OptimizedCpu backend's surface pair collision: sphere and ellipsoid
// against meshes through its own mesh queries.

#include "engine/physics/geometry/plug_surface.h"

#include <typeinfo>

#include "engine/physics/geometry/gmsurf_collision.h"

int CPlugSurface::ComputeCollisionOptimizedCpu(
        const SPlugSurfaceLocatedPair &pairRef,
        CGmCollisionBuffer &collisionBufferRef) {
    u32 firstNew = collisionBufferRef.GetCurrentCount();
    LocatedGmSurf surfaceB = {
        pairRef.SecondSurface().Geometry(),
        &pairRef.SecondLocation(),
        1,
    };
    LocatedGmSurf surfaceA = {
        pairRef.FirstSurface().Geometry(),
        &pairRef.FirstLocation(),
        1,
    };

    int collided = 0;
    if (surfaceA.surf == nullptr || surfaceB.surf == nullptr ||
        typeid(*surfaceB.surf) != typeid(GmSurfMesh)) {
        collided = GmSurf::ComputeCollision(
                surfaceA, surfaceB, collisionBufferRef);
    } else {
        const std::type_info &typeA = typeid(*surfaceA.surf);
        if (typeA == typeid(GmSurfSphere)) {
            collided = GmCollision_Sphere_Mesh_OptimizedCpu(
                    surfaceA, surfaceB, collisionBufferRef);
        } else if (typeA == typeid(GmSurfEllipsoid)) {
            collided = GmCollision_Ellipsoid_Mesh_OptimizedCpu(
                    surfaceA, surfaceB, collisionBufferRef);
        } else {
            collided = GmSurf::ComputeCollision(
                    surfaceA, surfaceB, collisionBufferRef);
        }
    }
    if (!collided) {
        return 0;
    }

    u32 count = collisionBufferRef.GetCurrentCount();
    for (u32 collisionIndex = firstNew; collisionIndex < count;
         collisionIndex++) {
        GmCollision &collision =
                collisionBufferRef.GetCollision(collisionIndex);
        collision.materialA =
                pairRef.FirstSurface().SurfaceMaterialIdFromLocalIndex(
                        collision.localMaterialA);
        collision.materialB =
                pairRef.SecondSurface().SurfaceMaterialIdFromLocalIndex(
                        collision.localMaterialB);
    }

    return 1;
}
