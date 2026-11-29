#pragma once

#include <type_traits>
#include <utility>

namespace foreverviewer {

// A non-owning reference to a callable (the callable must outlive it): one
// indirect call, no allocation.
template <typename Signature>
class FunctionRef;

template <typename Result, typename... Arguments>
class FunctionRef<Result(Arguments...)> {
public:
    template <typename Callable,
              typename = std::enable_if_t<!std::is_same_v<std::decay_t<Callable>, FunctionRef>>>
    FunctionRef(Callable &&callable) noexcept
        : object_(const_cast<void *>(static_cast<const void *>(&callable))),
          call_([](void *object, Arguments... arguments) -> Result {
              return (*static_cast<std::remove_reference_t<Callable> *>(object))(
                      std::forward<Arguments>(arguments)...);
          }) {}

    Result operator()(Arguments... arguments) const {
        return call_(object_, std::forward<Arguments>(arguments)...);
    }

private:
    void *object_;
    Result (*call_)(void *, Arguments...);
};

}  // namespace foreverviewer
