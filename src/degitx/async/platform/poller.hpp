#pragma once

// The OS readiness mechanism behind an EventLoop. Private to degitx::async.
//
// Contract shared by every backend:
//   - level-triggered: a registration is reported on every wait() while its condition holds
//     (AFD re-polls a reported socket at the start of the next wait(), after the loop has acted);
//   - results carry the registration's token, never the descriptor;
//   - errors and hang-ups are reported for every registration (the loop removes registrations
//     whose interest is none, so a quiet socket costs nothing);
//   - wait() returns early, with whatever it has, when wake() is called from any thread; wakes
//     before a wait() make that wait() return at once. wake() is the only thread-safe member.

#include <degitx/async/detail/poll_event.hpp>
#include <degitx/async/event_loop.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/core/result.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace degitx::async::detail {

class Poller {
public:
    Poller() = default;
    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;
    Poller(Poller&&) = delete;
    Poller& operator=(Poller&&) = delete;
    virtual ~Poller();

    // Registers `socket` under `token` for `interest` (never none).
    [[nodiscard]] virtual Status add(SocketHandle socket, std::uint64_t token,
                                     Interest interest) = 0;
    // Changes the interest of a registration made with add() (never to none).
    [[nodiscard]] virtual Status modify(SocketHandle socket, std::uint64_t token,
                                        Interest interest) = 0;
    // Ends a registration. Events already taken from the OS for it may still be returned by the
    // current batch; the loop filters them by token.
    virtual void remove(SocketHandle socket, std::uint64_t token) noexcept = 0;

    // Waits until a registration is ready, wake() is called, or `timeout` passes (nullopt: no
    // limit), and fills `out`. Returns the number of events (0 after a wake-up or timeout).
    [[nodiscard]] virtual Result<std::size_t> wait(std::span<PollEvent> out,
                                                   std::chrono::nanoseconds timeout) = 0;

    // Makes the current or next wait() return. Thread-safe, async-signal-unsafe.
    virtual void wake() noexcept = 0;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
};

// The platform's native poller: epoll, kqueue or AFD.
[[nodiscard]] Result<std::unique_ptr<Poller>> create_native_poller();

// poll(2): POSIX only, Errc::unsupported elsewhere.
[[nodiscard]] Result<std::unique_ptr<Poller>> create_poll_poller();

// Milliseconds for a timeout API, rounded up so a wait never ends before a deadline (and a loop
// does not spin through the last fraction of a millisecond). kWaitForever gives -1.
[[nodiscard]] inline int timeout_ms(std::chrono::nanoseconds timeout) noexcept {
    if (timeout == kWaitForever) {
        return -1;
    }
    if (timeout <= std::chrono::nanoseconds::zero()) {
        return 0;
    }
    constexpr std::chrono::milliseconds kMax(1'000'000'000); // about eleven days
    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(timeout);
    return static_cast<int>(std::min(ms, kMax).count());
}

} // namespace degitx::async::detail
