#pragma once

// EventLoop: one thread's I/O readiness, timers and task queue, driven by callbacks.
//
//   DEGITX_TRY_ASSIGN(std::unique_ptr<async::EventLoop> loop, async::EventLoop::create());
//   DEGITX_TRY_ASSIGN(async::Watch watch,
//                     loop->watch(socket, async::Interest::read, [&](async::IoEvents events) {
//                         if (events.readable()) { read until it would block }
//                     }));
//   async::Timer timeout = loop->add_timer(30s, [&] { give_up(); });
//   other_thread: loop->post([&] { handle(result); });   // thread-safe
//   DEGITX_TRY(loop->run());                               // until loop->stop()
//
// Model (ARCHITECTURE §6.5): one loop per thread, readiness-based, level-triggered on every OS.
// A watched socket is reported as long as it stays ready (unread data, free send buffer), so a
// callback may read or write only part of what is available and be called again. Watch for
// `write` only while there is something to send, or the loop never sleeps.
//
// Backends: epoll (Linux, Android), kqueue (macOS, iOS), AFD poll requests on an I/O completion
// port (Windows; sockets only, like WSAPoll), and poll(2) on POSIX for tests. Events carry the
// registration (slot and generation), not the descriptor, so a socket closed and reopened under
// the same number never receives the old registration's events.
//
// Threads: post() and stop() may be called from any thread. Everything else, including the
// Watch and Timer handles, belongs to the loop's thread: the thread running run() or
// run_once(), or any single thread while the loop is not running. Callbacks run on the loop
// thread, one at a time, and may use the loop freely: add or remove watches and timers,
// including their own, post, defer, stop.
//
// Errors: callbacks cannot fail (their errors are theirs to handle); run() fails only if the
// OS wait itself fails. Our code never throws; a callback that throws terminates.

#include <degitx/async/clock.hpp>
#include <degitx/async/detail/poll_event.hpp>
#include <degitx/async/detail/timer_heap.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/inplace_function.hpp>
#include <degitx/core/result.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace degitx::async {

// What a watch waits for.
enum class Interest : std::uint8_t {
    none = 0, // registered but quiet (e.g. reading paused); errors are not reported either
    read = 1,
    write = 2,
    read_write = 3,
};

[[nodiscard]] constexpr Interest operator|(Interest a, Interest b) noexcept {
    return static_cast<Interest>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}
[[nodiscard]] constexpr Interest operator&(Interest a, Interest b) noexcept {
    return static_cast<Interest>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}
// True if `interest` includes every bit of `wanted`.
[[nodiscard]] constexpr bool has(Interest interest, Interest wanted) noexcept {
    return (interest & wanted) == wanted;
}

// What a watched socket is ready for. Errors and hang-ups are reported whatever the interest
// (except Interest::none). Data may still be buffered when they are: read first, then the read
// reports the end or the error.
//   readable  data, a pending connection (listening socket), or the peer's end of stream;
//   writable  room in the send buffer, or a connect that completed (check its result);
//   error     the socket has a pending error (reset, refused connect);
//   hangup    the connection can no longer send: closed or reset.
class IoEvents {
public:
    static constexpr std::uint8_t kReadable = 1;
    static constexpr std::uint8_t kWritable = 2;
    static constexpr std::uint8_t kError = 4;
    static constexpr std::uint8_t kHangup = 8;

    constexpr IoEvents() noexcept = default;
    constexpr explicit IoEvents(std::uint8_t bits) noexcept : bits_(bits) {}

    [[nodiscard]] constexpr bool readable() const noexcept { return (bits_ & kReadable) != 0; }
    [[nodiscard]] constexpr bool writable() const noexcept { return (bits_ & kWritable) != 0; }
    [[nodiscard]] constexpr bool error() const noexcept { return (bits_ & kError) != 0; }
    [[nodiscard]] constexpr bool hangup() const noexcept { return (bits_ & kHangup) != 0; }
    [[nodiscard]] constexpr std::uint8_t bits() const noexcept { return bits_; }
    [[nodiscard]] constexpr bool empty() const noexcept { return bits_ == 0; }

    friend constexpr bool operator==(IoEvents, IoEvents) noexcept = default;
    // What either says.
    friend constexpr IoEvents operator|(IoEvents a, IoEvents b) noexcept {
        return IoEvents(static_cast<std::uint8_t>(a.bits_ | b.bits_));
    }
    constexpr IoEvents& operator|=(IoEvents other) noexcept { return *this = *this | other; }

private:
    std::uint8_t bits_ = 0;
};

// Waits without a time limit (run_once).
inline constexpr std::chrono::nanoseconds kWaitForever = (std::chrono::nanoseconds::max)();

struct EventLoopOptions {
    enum class Backend : std::uint8_t {
        native, // epoll, kqueue, or AFD on IOCP
        poll,   // poll(2): POSIX only (Errc::unsupported on Windows); slower, for tests
    };

    Backend backend = Backend::native;
    // The time source for timers; must outlive the loop. nullptr: steady_clock().
    Clock* clock = nullptr;
    // Readiness events taken from the OS per wait.
    std::size_t max_events = 256;
    // Finds what blocks the loop, in development: called after a callback or task that ran for
    // `slow_after` or longer, with how long that was. Everything else on the loop waited. Set, it
    // costs two readings of the clock per callback. nullptr: nobody is told.
    void (*on_slow_callback)(Clock::Duration took) = nullptr;
    Clock::Duration slow_after = std::chrono::milliseconds(50);
};

class EventLoop;

namespace detail {
class Poller;
} // namespace detail

// A socket registered with a loop, until reset() or destruction. Move-only. Destroy (or reset)
// it before closing the socket. All members are loop-thread only.
class Watch {
public:
    Watch() noexcept = default;
    DEGITX_API Watch(Watch&& other) noexcept;
    DEGITX_API Watch& operator=(Watch&& other) noexcept;
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;
    ~Watch() { reset(); }

    // Changes what the socket is watched for; takes effect for the next wait. Fails only if the
    // OS refuses the registration (the old interest is kept then).
    [[nodiscard]] DEGITX_API Status set_interest(Interest interest);
    [[nodiscard]] DEGITX_API Interest interest() const noexcept;

    // Stops watching. The callback is destroyed (after it returns, if it is running).
    DEGITX_API void reset() noexcept;

    [[nodiscard]] bool active() const noexcept { return loop_ != nullptr; }
    [[nodiscard]] DEGITX_API SocketHandle socket() const noexcept;

private:
    friend class EventLoop;
    Watch(EventLoop* loop, std::uint32_t slot) noexcept : loop_(loop), slot_(slot) {}

    EventLoop* loop_ = nullptr;
    std::uint32_t slot_ = 0;
};

// A callback scheduled at a deadline, owned by this handle: destroying the handle cancels the
// timer and destroys the callback. A timer fires once; reset() schedules it again with the same
// callback (also from inside the callback, for periodic work). Move-only, loop-thread only.
class Timer {
public:
    Timer() noexcept = default;
    DEGITX_API Timer(Timer&& other) noexcept;
    DEGITX_API Timer& operator=(Timer&& other) noexcept;
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;
    ~Timer() { release(); }

    // Schedules the callback after `delay` / at `deadline`, replacing any pending schedule.
    DEGITX_API void reset(Clock::Duration delay) noexcept;
    DEGITX_API void reset_at(Clock::TimePoint deadline) noexcept;

    // Unschedules the timer; the callback is kept for reset().
    DEGITX_API void cancel() noexcept;

    // Whether the timer is scheduled and has not fired yet.
    [[nodiscard]] DEGITX_API bool pending() const noexcept;

    // Cancels the timer and destroys the callback (after it returns, if it is running).
    DEGITX_API void release() noexcept;

    [[nodiscard]] bool active() const noexcept { return loop_ != nullptr; }

private:
    friend class EventLoop;
    Timer(EventLoop* loop, std::uint32_t slot) noexcept : loop_(loop), slot_(slot) {}

    EventLoop* loop_ = nullptr;
    std::uint32_t slot_ = 0;
};

class EventLoop {
    struct PrivateTag {};

public:
    using Task = InplaceFunction<void()>;
    using IoCallback = InplaceFunction<void(IoEvents events)>;
    using TimerCallback = InplaceFunction<void()>;

    // Errc::unsupported for a backend this platform lacks; OS errors if the poller cannot be
    // created (descriptor limits).
    [[nodiscard]] DEGITX_API static Result<std::unique_ptr<EventLoop>>
    create(const EventLoopOptions& options = {});

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;
    EventLoop(EventLoop&&) = delete;
    EventLoop& operator=(EventLoop&&) = delete;
    // For create() only (the tag is private).
    DEGITX_API EventLoop(PrivateTag tag, const EventLoopOptions& options,
                         std::unique_ptr<detail::Poller> poller);

    // Every Watch and Timer must be gone (DEGITX_CHECK). Tasks still queued are destroyed
    // without running.
    DEGITX_API ~EventLoop();

    // Runs iterations until stop(). A stop() that came before run() makes it return at once;
    // each stop() ends one run(). Fails if waiting for events fails.
    [[nodiscard]] DEGITX_API Status run();

    // One iteration: waits up to `max_wait` (kWaitForever: until something happens; 0: not at
    // all) for I/O, the next timer or a posted task, then runs the I/O callbacks, due timers,
    // posted tasks and deferred tasks. Returns the number of callbacks and tasks run.
    [[nodiscard]] DEGITX_API Result<std::size_t>
    run_once(std::chrono::nanoseconds max_wait = kWaitForever);

    // Makes run() return after the current iteration. Thread-safe; the loop may be destroyed once
    // run() returns, even while another thread is still inside stop() (the destructor waits).
    DEGITX_API void stop() noexcept;

    // Runs `task` on the loop thread at the next iteration, waking the loop if it waits. Thread-
    // safe; tasks from one thread run in the order posted. Wake-ups are coalesced: a burst of
    // posts costs one system call. The task cannot start before post() is done with the loop,
    // so the task may destroy it (say, by resuming a coroutine that owns it).
    DEGITX_API void post(Task task);

    // Runs `task` on the loop thread after the current callback and before the next wait, without
    // a system call. Loop-thread only.
    DEGITX_API void defer(Task task);

    // Watches `socket` (non-blocking) for `interest`; `callback` runs with the events while it
    // stays ready. A socket can have one watch per loop. Errors from the OS registration
    // (Windows: not a socket).
    [[nodiscard]] DEGITX_API Result<Watch> watch(SocketHandle socket, Interest interest,
                                                 IoCallback callback);

    // A timer firing after `delay` / at `deadline` (by clock()).
    [[nodiscard]] DEGITX_API Timer add_timer(Clock::Duration delay, TimerCallback callback);
    [[nodiscard]] DEGITX_API Timer add_timer_at(Clock::TimePoint deadline, TimerCallback callback);

    [[nodiscard]] Clock& clock() const noexcept { return *clock_; }

    // True on the thread inside run() / run_once(), and on any thread while none is.
    [[nodiscard]] DEGITX_API bool in_loop_thread() const noexcept;

    // The loop whose run() / run_once() is executing on the calling thread, or nullptr.
    [[nodiscard]] DEGITX_API static EventLoop* current() noexcept;

    // "epoll", "kqueue", "afd", "poll".
    [[nodiscard]] DEGITX_API std::string_view backend_name() const noexcept;

private:
    friend class Watch;
    friend class Timer;

    struct WatchSlot {
        IoCallback callback;
        SocketHandle socket = kInvalidSocket;
        std::uint32_t generation = 0;
        Interest interest = Interest::none; // none: not registered with the poller
        bool in_use = false;
        bool running = false; // its callback is on the stack
        bool release_pending = false;
        std::uint64_t batch = 0; // the dispatch batch that last saw an event for it
        std::uint32_t batch_index = 0;
    };

    struct TimerSlot {
        TimerCallback callback;
        bool in_use = false;
        bool running = false;
        bool release_pending = false;
    };

    [[nodiscard]] DEGITX_API std::uint64_t token(std::uint32_t slot) const noexcept;
    [[nodiscard]] DEGITX_API Status update_registration(WatchSlot& slot, std::uint32_t index,
                                                        Interest interest);
    DEGITX_API void release_watch(std::uint32_t index) noexcept;
    DEGITX_API void free_watch(std::uint32_t index) noexcept;
    DEGITX_API void schedule_timer(std::uint32_t index, Clock::TimePoint deadline) noexcept;
    DEGITX_API void release_timer(std::uint32_t index) noexcept;
    DEGITX_API void free_timer(std::uint32_t index) noexcept;
    [[nodiscard]] DEGITX_API std::uint32_t allocate_timer(TimerCallback callback);

    [[nodiscard]] DEGITX_API std::size_t dispatch_io(std::size_t count);
    [[nodiscard]] DEGITX_API std::size_t run_timers();
    [[nodiscard]] DEGITX_API std::size_t run_posted();
    [[nodiscard]] DEGITX_API std::size_t run_deferred();
    [[nodiscard]] DEGITX_API std::chrono::nanoseconds
    wait_time(std::chrono::nanoseconds max_wait) const;
    DEGITX_API void assert_loop_thread() const noexcept;
    // Runs a callback or task, and reports it if it was slow.
    template <class Callback, class... Args>
    void call(Callback& callback, Args... args);
    // Makes the calling thread the loop thread; false if it already was.
    [[nodiscard]] DEGITX_API bool claim_thread() noexcept;

    Clock* clock_;
    void (*on_slow_callback_)(Clock::Duration took);
    Clock::Duration slow_after_;
    std::unique_ptr<detail::Poller> poller_;

    // Loop-thread state. Slots live in deques: callbacks may add slots while another slot's
    // callback is running, and references to existing slots must stay valid.
    std::deque<WatchSlot> watches_;
    std::vector<std::uint32_t> free_watches_;
    std::size_t live_watches_ = 0;
    std::deque<TimerSlot> timers_;
    std::vector<std::uint32_t> free_timers_;
    std::size_t live_timers_ = 0;
    detail::TimerHeap timer_heap_;
    std::uint64_t timer_sequence_ = 0;
    std::vector<Task> deferred_;
    std::vector<Task> running_tasks_;
    std::uint64_t batch_ = 0;
    bool iterating_ = false;
    std::vector<detail::PollEvent> events_;

    // Cross-thread state.
    std::mutex post_mutex_;
    std::vector<Task> posted_;
    std::atomic<bool> wake_pending_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<std::thread::id> loop_thread_;
};

} // namespace degitx::async
