#pragma once

// ScopeExit: runs a callable when the scope is left, unless release() was called. Used for
// one-off cleanup and rollback where a dedicated RAII type would be overkill.
//
//     auto close_on_exit = ScopeExit{[&] { close(handle); }};
//     ...
//     close_on_exit.release(); // ownership handed over, skip the cleanup
//
// The callable must not throw: the destructor is noexcept, so an exception terminates. Not
// copyable or movable: guaranteed copy elision makes `auto x = ScopeExit{...}` work without a
// move constructor, and a guard cannot be accidentally moved out of its scope.

#include <concepts>
#include <type_traits>
#include <utility>

namespace degitx {

template <class F>
    requires std::is_invocable_v<F&> && std::is_nothrow_destructible_v<F>
class [[nodiscard]] ScopeExit {
public:
    template <class G>
        requires std::constructible_from<F, G>
    explicit ScopeExit(G&& fn) noexcept(std::is_nothrow_constructible_v<F, G>)
        : fn_(std::forward<G>(fn)) {}

    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit(ScopeExit&&) = delete;
    ScopeExit& operator=(ScopeExit&&) = delete;

    ~ScopeExit() {
        if (active_) {
            fn_();
        }
    }

    // Disarms the guard: the callable will not run.
    void release() noexcept { active_ = false; }

private:
    F fn_;
    bool active_ = true;
};

template <class F>
ScopeExit(F) -> ScopeExit<F>;

} // namespace degitx
