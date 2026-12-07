#pragma once

// Starting the WebGPU device the Vulkan-on-WebGPU layer draws with.

#include <functional>
#include <string>

namespace vkweb {

// On the GPU thread (the browser's main thread): requests the adapter and
// device with every optional feature and the adapter's limits, then calls
// `ready` there.
void Start(std::function<void(bool ok, const std::string &message)> ready);

}  // namespace vkweb
