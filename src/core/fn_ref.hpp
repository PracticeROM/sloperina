#pragma once

#include <concepts>
#include <memory>
#include <type_traits>

namespace gz {

// Non-owning reference to a callable (C++26 std::function_ref, trimmed): two pointers, no
// allocation, for passing a lambda to a non-template function that calls it before returning.
// The referenced callable must outlive the call.
template <typename Sig>
class FnRef;

template <typename R, typename... Args>
class FnRef<R(Args...)> {
 public:
  template <typename F>
    requires(!std::same_as<std::remove_cvref_t<F>, FnRef> &&
             std::is_invocable_r_v<R, std::remove_reference_t<F>&, Args...>)
  constexpr FnRef(F&& fn) noexcept  // NOLINT(google-explicit-constructor): implicit by design
      : obj_(const_cast<void*>(static_cast<const void*>(std::addressof(fn)))),
        call_([](void* obj, Args... args) noexcept -> R {
          return static_cast<R>(
              (*static_cast<std::remove_reference_t<F>*>(obj))(static_cast<Args&&>(args)...));
        }) {}

  R operator()(Args... args) const noexcept { return call_(obj_, static_cast<Args&&>(args)...); }

 private:
  void* obj_;
  R (*call_)(void*, Args...) noexcept;
};

}  // namespace gz
