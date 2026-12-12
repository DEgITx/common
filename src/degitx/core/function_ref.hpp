#pragma once

// FunctionRef<R(Args...)>: a non-owning reference to a callable, two pointers in size, for
// passing callbacks down the stack without allocation or templates:
//
//     void for_each_line(std::string_view text, FunctionRef<void(std::string_view)> fn);
//     for_each_line(text, [&](std::string_view line) { lines.push_back(line); });
//
// It refers to the callable object, so the object must outlive every call. Use it for
// parameters, not for storage: `FunctionRef<void()> f = [] {};` leaves `f` dangling once the
// statement ends (Clang diagnoses this). Plain functions and function pointers are stored by
// value and never dangle. Use InplaceFunction to own a callable.
//
// Never empty: there is no default constructor, and a null function pointer is a
// precondition violation. Copying copies the reference. Calls are const: a mutable lambda is
// invoked as a non-const lvalue, as it would be when called directly. Thread-safety is that of
// the referenced callable.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/callable.hpp>

#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>

namespace degitx {

template <class Signature>
class FunctionRef;

template <class R, class... Args>
class FunctionRef<R(Args...)> {
public:
    // Refers to a function object (lambda, functor). `fn` must outlive the FunctionRef.
    template <class F>
        requires(!std::same_as<std::remove_cvref_t<F>, FunctionRef> &&
                 !detail::FunctionOrFunctionPointer<F> &&
                 !std::is_member_pointer_v<std::remove_cvref_t<F>> &&
                 std::is_invocable_r_v<R, F&, Args...>)
    // Constrained against FunctionRef; `fn` is referred to, never forwarded (that is the point).
    // NOLINTNEXTLINE(bugprone-forwarding-reference-overload,cppcoreguidelines-missing-std-forward)
    constexpr FunctionRef(F&& fn DEGITX_LIFETIMEBOUND) noexcept
        : invoke_(&invoke_object<std::remove_reference_t<F>>) {
        using Object = std::remove_reference_t<F>;
        if constexpr (std::is_const_v<Object>) {
            storage_.const_object = std::addressof(fn);
        } else {
            storage_.object = std::addressof(fn);
        }
    }

    // Stores a plain function or function pointer by value; it must not be null.
    template <class Function>
        requires(std::is_function_v<Function> && std::is_invocable_r_v<R, Function*, Args...>)
    FunctionRef(Function* fn) noexcept : invoke_(&invoke_function<Function>) {
        DEGITX_ASSERT(fn != nullptr);
        // Round-tripping through another function pointer type is well-defined.
        storage_.function = reinterpret_cast<void (*)()>(fn);
    }

    // Assigning a callable object would almost always leave a dangling reference; functions
    // and function pointers can be assigned.
    template <class F>
        requires(!std::same_as<std::remove_cvref_t<F>, FunctionRef> &&
                 !detail::FunctionOrFunctionPointer<F>)
    FunctionRef& operator=(F&&) = delete;

    R operator()(Args... args) const { return invoke_(storage_, std::forward<Args>(args)...); }

private:
    union Storage {
        void* object;
        const void* const_object;
        void (*function)();
    };

    using Invoker = R (*)(Storage, detail::ForwardParam<Args>...);

    template <class Object>
    static R invoke_object(Storage storage, detail::ForwardParam<Args>... args) {
        Object* object = nullptr;
        if constexpr (std::is_const_v<Object>) {
            object = static_cast<Object*>(storage.const_object);
        } else {
            object = static_cast<Object*>(storage.object);
        }
        return detail::invoke_r<R>(*object, std::forward<Args>(args)...);
    }

    template <class Function>
    static R invoke_function(Storage storage, detail::ForwardParam<Args>... args) {
        auto* function = reinterpret_cast<Function*>(storage.function);
        return detail::invoke_r<R>(function, std::forward<Args>(args)...);
    }

    Invoker invoke_;
    Storage storage_{};
};

} // namespace degitx
