// The authored-shader world resources are not built for the web (they need
// the native authored-shader compiler); material uploads only enter them when
// a scene has them, which a web build's scenes never do.
#include "app/viewer/native_world_resources.h"

#include <stdexcept>

namespace foreverviewer {

struct NativeWorldResources::Scope::Impl {};

NativeWorldResources::Scope::~Scope() = default;
NativeWorldResources::Scope::Scope(Scope &&) noexcept = default;

NativeWorldResources::Scope NativeWorldResources::Enter() const {
    throw std::logic_error("Authored-shader world resources are not part of the web build");
}

}  // namespace foreverviewer
