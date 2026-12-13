#pragma once

// Blocking work from a task: co_await offload(pool, fn).
//
//   DEGITX_CO_TRY_ASSIGN(std::string text,
//                        co_await async::offload(*pool, [&] { return sys::read_file(path); }));
//
// Runs fn() on a ThreadPool worker (submit() order) while the loop goes on with other work, then
// resumes the task on its loop with fn's result. For calls that block (files, getaddrinfo,
// SQLite) and must not stall the loop; fn may refer to the task's locals, which live until it
// returns. Not cancellable: fn runs to completion once submitted (check a token or flag inside
// fn to stop early). Never throws; fn must not throw either.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/core/compiler.hpp>

#include <concepts>
#include <coroutine>
#include <optional>
#include <type_traits>
#include <utility>

namespace degitx::async {

namespace detail {

template <class Fn>
class OffloadAwaiter {
    using R = std::invoke_result_t<Fn&>;

public:
    OffloadAwaiter(ThreadPool& pool, Fn fn) noexcept(std::is_nothrow_move_constructible_v<Fn>)
        : pool_(&pool), fn_(std::move(fn)) {}
    OffloadAwaiter(const OffloadAwaiter&) = delete;
    OffloadAwaiter& operator=(const OffloadAwaiter&) = delete;
    OffloadAwaiter(OffloadAwaiter&&) = delete;
    OffloadAwaiter& operator=(OffloadAwaiter&&) = delete;
    ~OffloadAwaiter() = default;

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }

    template <class Promise>
    void await_suspend(std::coroutine_handle<Promise> awaiting) {
        handle_ = awaiting;
        loop_ = &promise_of(awaiting).loop();
        pool_->submit([this] { run(); });
    }

    R await_resume() noexcept(std::is_void_v<R> || std::is_nothrow_move_constructible_v<R>) {
        if constexpr (!std::is_void_v<R>) {
            // Set by run() before it posted the resume.
            return std::move(*result_); // NOLINT(bugprone-unchecked-optional-access)
        }
    }

private:
    // On the worker.
    void run() {
        if constexpr (std::is_void_v<R>) {
            fn_();
        } else {
            result_.emplace(fn_());
        }
        // Copies first: once posted, the task may resume and destroy this awaiter at once.
        EventLoop* const loop = loop_;
        const std::coroutine_handle<> handle = handle_;
        loop->post([handle] { handle.resume(); });
    }

    struct Empty {};
    using Storage = std::conditional_t<std::is_void_v<R>, Empty, std::optional<R>>;

    ThreadPool* pool_;
    Fn fn_;
    std::coroutine_handle<> handle_;
    EventLoop* loop_ = nullptr;
    DEGITX_NO_UNIQUE_ADDRESS Storage result_;
};

} // namespace detail

// co_await offload(pool, fn): fn's result (see the file comment).
template <class Fn>
    requires std::invocable<Fn&> && std::is_nothrow_move_constructible_v<Fn>
[[nodiscard]] detail::OffloadAwaiter<Fn> offload(ThreadPool& pool, Fn fn) noexcept {
    return {pool, std::move(fn)};
}

} // namespace degitx::async
