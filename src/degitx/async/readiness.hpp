#pragma once

// Readiness: tasks waiting for a socket to become readable or writable.
//
//   DEGITX_CO_TRY_ASSIGN(async::Readiness io, async::Readiness::create(loop, socket));
//   while (true) {
//       const long n = recv(socket, ...);                      // non-blocking
//       if (n < 0 && would_block()) {
//           DEGITX_CO_TRY(co_await io.readable());              // Result<IoEvents>
//           continue;
//       }
//       ...
//   }
//
// The building block of coroutine sockets (stage 5 wraps it in net::TcpSocket and friends).
// One task may wait for reading and another for writing at the same time; two waits in the same
// direction are a checked failure. Errors and hang-ups end both waits: read or write then to
// learn what happened.
//
// Cost: a direction's registration with the OS is kept after its wait ends, so a task that reads
// until the socket would block and then waits again changes no registration (no system call
// besides the wait). It is dropped the first time the socket is reported ready with nobody
// waiting, so a paused reader costs one wake-up, not a busy loop.
//
// Waits are cancellable (Errc::cancelled). Loop-thread only; destroy the Readiness (with no
// task waiting, DEGITX_CHECK) before closing the socket.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <coroutine>
#include <memory>

namespace degitx::async {

class Readiness {
    struct State;

public:
    class [[nodiscard]] WaitAwaiter {
    public:
        WaitAwaiter(State* state, Interest direction) noexcept
            : state_(state), direction_(direction) {}
        WaitAwaiter(const WaitAwaiter&) = delete;
        WaitAwaiter& operator=(const WaitAwaiter&) = delete;
        WaitAwaiter(WaitAwaiter&&) = delete;
        WaitAwaiter& operator=(WaitAwaiter&&) = delete;
        ~WaitAwaiter() = default;

        // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
        [[nodiscard]] bool await_ready() const noexcept { return false; }
        template <class Promise>
        bool await_suspend(std::coroutine_handle<Promise> awaiting) {
            return begin_wait(detail::promise_of(awaiting), awaiting);
        }
        // The events that ended the wait, Errc::cancelled, or the OS error of the registration.
        [[nodiscard]] DEGITX_API Result<IoEvents> await_resume() noexcept;

    private:
        friend class Readiness;
        friend struct State;

        [[nodiscard]] DEGITX_API bool begin_wait(const detail::PromiseBase& promise,
                                                 std::coroutine_handle<> awaiting);

        State* state_;
        Interest direction_;
        Status status_;
        IoEvents events_;
        std::coroutine_handle<> handle_;
        EventLoop* loop_ = nullptr;
        detail::StopRegistration stop_;
    };

    DEGITX_API Readiness() noexcept;
    DEGITX_API Readiness(Readiness&& other) noexcept;
    DEGITX_API Readiness& operator=(Readiness&& other) noexcept;
    Readiness(const Readiness&) = delete;
    Readiness& operator=(const Readiness&) = delete;
    DEGITX_API ~Readiness();

    // Prepares waits for `socket` (non-blocking) on `loop`: loop.watch() errors. One Readiness
    // (or Watch) per socket and loop.
    [[nodiscard]] DEGITX_API static Result<Readiness> create(EventLoop& loop, SocketHandle socket);

    // co_await: Result<IoEvents>. `direction` is Interest::read or Interest::write.
    [[nodiscard]] DEGITX_API WaitAwaiter wait(Interest direction) noexcept;
    [[nodiscard]] WaitAwaiter readable() noexcept { return wait(Interest::read); }
    [[nodiscard]] WaitAwaiter writable() noexcept { return wait(Interest::write); }

    // Unregisters the socket; no task may wait.
    DEGITX_API void reset() noexcept;

    [[nodiscard]] bool active() const noexcept { return state_ != nullptr; }
    [[nodiscard]] DEGITX_API SocketHandle socket() const noexcept;

private:
    DEGITX_API explicit Readiness(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> state_;
};

} // namespace degitx::async
