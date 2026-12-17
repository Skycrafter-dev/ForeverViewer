#ifndef FOREVERVALIDATOR_PHYSICS_SANDBOX_BATCH_POSES_H
#define FOREVERVALIDATOR_PHYSICS_SANDBOX_BATCH_POSES_H

#include <forevervalidator/experimental/physics_sandbox.h>

#include <cstdint>
#include <string>
#include <vector>

namespace forevervalidator::experimental::batch_poses {

// Many runs of a loaded sandbox at once on the CUDA backend (a CUDA build's
// sandbox), for their poses: what crowds of cars are made from.
struct PhysicsSandboxBatchPoses {
    // Each input list run from the sandbox's current tick for `tickCount`
    // ticks; every `observeEvery` ticks the car's position and rotation (x
    // y z, w x y z: 7 floats) per run, in run order (a run that stopped
    // early keeps its last pose). False with a reason when it cannot.
    static bool Run(PhysicsSandbox &sandbox, const std::vector<std::vector<PhysicsSandboxInputEvent>> &inputs,
                    std::uint32_t tickCount, std::uint32_t observeEvery, std::vector<float> *poses,
                    std::string *diagnostic);
};

}  // namespace forevervalidator::experimental::batch_poses

#endif
