#pragma once

// InplaceFunction<R(Args...), Capacity>: an owning, move-only callable that stores its target
// inside the object and never allocates.
//
//     InplaceFunction<void(int)> on_done = [this, id](int code) { finish(id, code); };
//     loop.post(std::move(on_done));
//
// A target larger than `Capacity` bytes (or aligned stricter than std::max_align_t) is a
// compile error naming the size, never a silent heap allocation as with std::function. The
// default capacity, six pointers (48 bytes on 64-bit targets, 24 on 32-bit ones), makes the whole
// object eight pointers (64 bytes, one cache line, on 64-bit targets) and holds `this` plus
// several handles or a small string_view set.
//
// Move-only like C++23 std::move_only_function: copying a stateful callable is rarely intended,
// and move-only targets (owning a std::unique_ptr, a promise) are allowed. Targets must be
// nothrow-move-constructible, so moving an InplaceFunction never throws.
//
// operator() is non-const and calls the target as a non-const lvalue. Calling an empty
// InplaceFunction is a checked failure (DEGITX_CHECK semantics) in every build mode, without a
// branch on the call path. A moved-from InplaceFunction is empty. Not thread-safe: one object
// must not be used concurrently, but different objects are independent.

#include <degitx/core/assert.hpp>
#include <degitx/core/detail/callable.hpp>

#include <concepts>
#include <cstddef>
#include <memory>
#include <new>
#include <source_location>
#include <type_traits>
#include <utility>

namespace degitx {

inline constexpr std::size_t kInplaceFunctionDefaultCapacity = 6 * sizeof(void*);

template <class Signature, std::size_t Capacity = kInplaceFunctionDefaultCapacity>
class InplaceFunction;

template <class R, class... Args, std::size_t Capacity>
class InplaceFunction<R(Args...), Capacity> {
    static_assert(Capacity >= sizeof(void*), "InplaceFunction capacity is too small");

public:
    static constexpr std::size_t kCapacity = Capacity;
    static constexpr std::size_t kAlignment = alignof(std::max_align_t);

    InplaceFunction() noexcept = default;
    InplaceFunction(std::nullptr_t) noexcept {}

    // Stores a decayed copy of `fn`. A null function pointer or member pointer yields an empty
    // InplaceFunction, as with std::function.
    template <class F, class Target = std::decay_t<F>>
        requires(!std::same_as<Target, InplaceFunction> && !std::same_as<Target, std::nullptr_t> &&
                 std::constructible_from<Target, F> && std::is_invocable_r_v<R, Target&, Args...>)
    // NOLINTNEXTLINE(bugprone-forwarding-reference-overload): constrained against InplaceFunction
    InplaceFunction(F&& fn) noexcept(std::is_nothrow_constructible_v<Target, F>) {
        static_assert(sizeof(Target) <= Capacity,
                      "the callable does not fit into InplaceFunction: capture less (a pointer "
                      "instead of a copy) or raise the Capacity template argument");
        static_assert(alignof(Target) <= kAlignment,
                      "the callable is over-aligned for InplaceFunction storage");
        static_assert(std::is_nothrow_move_constructible_v<Target>,
                      "InplaceFunction requires a nothrow-move-constructible callable");

        if constexpr ((std::is_pointer_v<Target> || std::is_member_pointer_v<Target>) &&
                      !std::is_function_v<std::remove_reference_t<F>>) {
            if (fn == nullptr) {
                return;
            }
        }
        std::construct_at(reinterpret_cast<Target*>(&storage_), std::forward<F>(fn));
        invoke_ = &invoke_target<Target>;
        manage_ = &manage_target<Target>;
    }

    InplaceFunction(InplaceFunction&& other) noexcept { take(other); }

    InplaceFunction& operator=(InplaceFunction&& other) noexcept {
        if (this != &other) {
            reset();
            take(other);
        }
        return *this;
    }

    InplaceFunction& operator=(std::nullptr_t) noexcept {
        reset();
        return *this;
    }

    template <class F>
        requires std::constructible_from<InplaceFunction, F> &&
                 (!std::same_as<std::remove_cvref_t<F>, InplaceFunction>) &&
                 (!std::same_as<std::remove_cvref_t<F>, std::nullptr_t>)
    InplaceFunction&
    operator=(F&& fn) noexcept(std::is_nothrow_constructible_v<InplaceFunction, F>) {
        *this = InplaceFunction(std::forward<F>(fn));
        return *this;
    }

    InplaceFunction(const InplaceFunction&) = delete;
    InplaceFunction& operator=(const InplaceFunction&) = delete;

    ~InplaceFunction() { reset(); }

    // Destroys the target; the InplaceFunction becomes empty.
    void reset() noexcept {
        if (manage_ != nullptr) {
            manage_(nullptr, &storage_);
            invoke_ = &invoke_empty;
            manage_ = nullptr;
        }
    }

    void swap(InplaceFunction& other) noexcept {
        InplaceFunction tmp(std::move(other));
        other = std::move(*this);
        *this = std::move(tmp);
    }
    friend void swap(InplaceFunction& a, InplaceFunction& b) noexcept { a.swap(b); }

    [[nodiscard]] explicit operator bool() const noexcept { return manage_ != nullptr; }
    [[nodiscard]] friend bool operator==(const InplaceFunction& fn, std::nullptr_t) noexcept {
        return fn.manage_ == nullptr;
    }

    R operator()(Args... args) { return invoke_(&storage_, std::forward<Args>(args)...); }

private:
    using Invoker = R (*)(void*, detail::ForwardParam<Args>...);
    // Moves the target from `source` into raw storage `destination` and destroys the source;
    // with a null destination only destroys the source.
    using Manager = void (*)(void* destination, void* source) noexcept;

    template <class Target>
    static R invoke_target(void* storage, detail::ForwardParam<Args>... args) {
        return detail::invoke_r<R>(*std::launder(static_cast<Target*>(storage)),
                                   std::forward<Args>(args)...);
    }

    template <class Target>
    static void manage_target(void* destination, void* source) noexcept {
        Target* target = std::launder(static_cast<Target*>(source));
        if (destination != nullptr) {
            std::construct_at(static_cast<Target*>(destination), std::move(*target));
        }
        std::destroy_at(target);
    }

    static R invoke_empty(void* /*storage*/, detail::ForwardParam<Args>... /*args*/) {
        detail::assert_failed(AssertKind::check, "InplaceFunction is not empty", {},
                              std::source_location::current());
    }

    void take(InplaceFunction& other) noexcept {
        if (other.manage_ != nullptr) {
            other.manage_(&storage_, &other.storage_);
            invoke_ = std::exchange(other.invoke_, &invoke_empty);
            manage_ = std::exchange(other.manage_, nullptr);
        }
    }

    // The storage first: where std::max_align_t is wider than two pointers (16 bytes on 32-bit
    // x86 Linux), the pointers then fill the tail instead of padding the front.
    alignas(kAlignment) std::byte storage_[Capacity];
    Invoker invoke_ = &invoke_empty;
    Manager manage_ = nullptr; // null exactly when empty
};

} // namespace degitx
