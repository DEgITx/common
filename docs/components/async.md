# degitx::async

Event loops (one per thread, readiness-based, callbacks), timers, cross-thread posting, and a
thread pool for parallel loops and blocking work. Stage 4a; coroutines (`Task<T>`, `TaskScope`,
cancellation, channels, `offload`) follow in stage 4b on top of this callback API.
Design decisions: [ADR 0006](../adr/0006-event-loop.md).

| Header | Contents |
|---|---|
| `event_loop.hpp` | `EventLoop`, `EventLoopOptions`, `Watch`, `Timer`, `Interest`, `IoEvents`, `kWaitForever` |
| `clock.hpp` | `Clock`, `steady_clock()`, `ManualClock` |
| `thread_pool.hpp` | `ThreadPool`, `ThreadPoolOptions` |
| `socket_handle.hpp` | `SocketHandle`, `kInvalidSocket` |
| `async.hpp` | all of the above |
| `detail/timer_heap.hpp` | the indexed 4-ary timer heap (internal) |

## Usage

```cpp
DEGITX_TRY_ASSIGN(std::unique_ptr<async::EventLoop> loop, async::EventLoop::create());

DEGITX_TRY_ASSIGN(async::Watch watch,
    loop->watch(socket, async::Interest::read, [&](async::IoEvents events) {
        // level-triggered: read what you want; called again while data remains
        if (events.readable()) { read_some(); }
        if (events.error() || events.hangup()) { close_later(); }
    }));

async::Timer keepalive = loop->add_timer(30s, [&] {
    send_ping();
    keepalive.reset(30s);                       // periodic: re-arm from the callback
});

std::jthread worker([&] { loop->post([&] { on_result(); }); });   // thread-safe
DEGITX_TRY(loop->run());                        // until loop->stop(), from any thread
```

## EventLoop

- **Creating.** `EventLoop::create(options)` returns `std::unique_ptr<EventLoop>`; handles point
  at the loop, so it never moves.
  - Options: backend (`native` or `poll`), `clock`, and `max_events` per wait (256).
  - Errors: OS limits, and `Errc::unsupported` for `poll` on Windows.
- **Running.**
  - `run()` iterates until `stop()`. A `stop()` before `run()` makes it return at once; each
    `stop()` ends one `run()`.
  - `run_once(max_wait)` is one iteration. It returns the number of callbacks and tasks it ran.
  - One iteration:
    1. wait for I/O, the next timer deadline, a post, or `max_wait`;
    2. run the I/O callbacks, then due timers, then posted tasks, then deferred tasks.
  - Calling `run_once` from inside a callback is a `DEGITX_CHECK`.
- **Threads.**
  - `post()` and `stop()` are thread-safe. Everything else is loop-thread only: the loop itself
    and the `Watch` and `Timer` handles. That is debug-asserted, through an atomic owner id that
    `run` / `run_once` claim.
  - Running one loop from two threads at once is a `DEGITX_CHECK`.
  - Callbacks may do anything to the loop: add or release watches and timers (their own
    included), post, defer, stop.
- **`post(task)`**: runs `task` on the loop thread.
  - Tasks from one thread keep their order.
  - The queue is a mutex-protected vector, swapped out once per iteration.
  - The loop is woken only if no wake-up is pending: a burst of posts costs one system call
    (eventfd, `EVFILT_USER`, `PostQueuedCompletionStatus`).
- **`defer(task)`**: runs `task` after the current callbacks, before the next wait, with no system
  call. A task deferred from a deferred task runs in the next iteration, which then does not wait.
- **Destruction.** Every `Watch` and `Timer` must be gone first (`DEGITX_CHECK`). Tasks still
  queued are destroyed without running.
- Callbacks are `InplaceFunction` (48 bytes of captures, no allocation); larger state goes behind
  a pointer.

## Watching sockets

- `watch(socket, interest, callback)` registers a non-blocking socket and returns a move-only
  `Watch`. Destroy or `reset()` the watch **before closing the socket**.
- **Level-triggered on every backend.** A socket is reported while it stays ready. Read or write
  as much as you like; the rest is reported again. Watch for `write` only while there is
  something to send, or the loop never sleeps.
- `IoEvents`:
  - `readable`: data, a pending connection, or the peer's end of stream;
  - `writable`: room to send, or a finished connect (check `SO_ERROR`);
  - `error`, `hangup`: reported whatever the interest. Data may still be buffered when they
    are, so read first.

  The peer's FIN is `readable` everywhere; the read returns 0. A reset is reported as
  readable, error or hang-up, depending on the backend; the read then fails.
- `set_interest()` changes the interest for the next wait. `Interest::none` takes the socket out
  of the OS registration entirely, so a paused socket with a pending error cannot spin the loop.
- **Stale events cannot happen.**
  - Events carry the registration (slot + generation), never the descriptor.
  - A watch released by an earlier callback of the same batch, or a slot reused by a new watch,
    never receives the old event.
  - Reports of one registration within a batch (kqueue's separate read and write filters, AFD
    re-polls) are merged, so each callback runs once per iteration.
- **Backends:**
  - epoll (Linux, Android);
  - kqueue, level-triggered (macOS, iOS);
  - AFD poll requests on an I/O completion port (Windows).
    - Sockets only (as WSAPoll), including listening, connecting and UDP sockets.
    - Each report re-polls the socket after the loop has acted, so one message is one report.
  - poll(2) (POSIX): slower with many sockets, for testing the loop on a second backend.

## Timers

- `add_timer(delay, cb)` / `add_timer_at(deadline, cb)` return a move-only `Timer`.
  - `cancel()` unschedules it and keeps the callback.
  - `reset(delay)` / `reset_at()` reschedules it, also from inside the callback (periodic
    timers).
  - `release()` or destruction cancels it and destroys the callback at once, not at the deadline.
  - `pending()` says whether it is scheduled.
- **Ordering:**
  - deadline, then scheduling order;
  - a timer scheduled while timers fire waits for the next iteration, even if already due (a
    zero-delay re-arm cannot spin);
  - waits round up to the OS unit (1 ms for epoll and IOCP), so the loop sleeps through the
    deadline instead of spinning.
- **Precision** is the OS timer's: on Windows about 1 ms with a high-resolution system timer,
  up to 15.6 ms by default.
- **`Clock`** is injectable. `ManualClock` stands still until `advance()` or `set()`:
  - due timers fire on the next `run_once`;
  - the loop never sleeps on a manual deadline, so drive such tests with `run_once(0s)`.
- The heap is indexed and 4-ary: schedule, cancel and reschedule are O(log n), with no tombstones.

## ThreadPool

- `ThreadPool::create({.workers, .spin, .name})` starts the workers. The default is logical CPUs
  minus one, at least one, named `degitx-pool-N`. It fails cleanly if a thread cannot start.
- **`parallel_for(n, grain, fn)`** is ii's fork-join design:
  - about four chunks per thread, handed out dynamically, which balances hybrid CPUs;
  - the caller works too;
  - concurrent callers are serialized;
  - a call nested in a body of the same pool runs inline;
  - `current_thread_index()` is 0 for the caller and 1..workers inside a body.
- **`submit(task)`**: FIFO tasks on the same workers, for blocking work (files, DNS, SQLite) that
  must not run on a loop. A long task occupies its worker; parallel loops still finish with the
  others and the caller. Results go back with `loop.post()`.
- **Idle workers** spin for `spin` (50 µs), then sleep on a condition variable: an idle pool uses
  no CPU. The submit/sleep handshake uses a seq_cst sleeper count, so wake-ups are never lost.
  It avoids `std::atomic::wait`, which loses wake-ups on MinGW's libstdc++.
- **Shutdown**: the destructor runs every submitted task, then joins. No `submit` may race with
  it.
- Tasks and bodies must not throw (an exception terminates).

## Verification

- **Tests:** `tests/async/`. Loop tests run on every backend of the platform (native, plus poll
  on POSIX); Android runs them on the device.
  - Timer heap:
    - ordering with ties;
    - erase and move;
    - 20 000 random operations against an ordered set.
  - Loop:
    - idle wait honours its timeout;
    - posts from other threads wake it and keep per-thread order;
    - `stop()` from another thread, from a callback, and before `run()`;
    - defer chains;
    - `in_loop_thread`;
    - death on destruction with live handles.
  - Timers (ManualClock):
    - order and ties;
    - cancel, reset, release;
    - callbacks destroyed with the handle (not at the deadline: the librats defect);
    - periodic re-arm;
    - zero-delay re-arm does not spin;
    - a callback releasing itself and another due timer;
    - a real-clock timer fires within a few iterations, without spinning.
  - I/O over loopback sockets:
    - level-triggered reads (partial reads are reported again, drained sockets are quiet);
    - **one report per message** (the AFD regression);
    - writable and interest changes, including `none`;
    - peer close (data then end of stream);
    - reset;
    - listener and connect readiness;
    - refused connect;
    - UDP datagrams;
    - 100 sockets with exactly the ready ones reported;
    - callbacks releasing watches of the same batch while a new watch reuses a slot (no stale
      events);
    - moved watches;
    - invalid socket and non-socket handles.
  - ThreadPool:
    - every index exactly once for many sizes and grains;
    - thread indexes;
    - nested loops inline;
    - concurrent callers;
    - FIFO with one worker;
    - submits from many threads and from tasks;
    - shutdown runs queued tasks;
    - a parallel loop while a worker is blocked;
    - a parallel loop inside a task.
- **Benchmarks:** `bench/async/async_bench.cpp` (below).
- **Not verified locally:** epoll on Linux desktops and kqueue (CI, macOS); TSan (CI).

## Performance

MSVC release, Windows x64 (20 logical CPUs, AFD backend), medians of 3 runs.

| Benchmark | Result |
|---|---|
| `post` round trip to a sleeping loop (wake-up + dispatch) | 2.0 µs |
| `post` throughput, one producer, running loop | 20 M tasks/s |
| timer add + release, with 0 / 1 000 / 100 000 others pending | 23 / 27 / 24 ns |
| firing due timers (batch of 1 000) | 16 ns per timer |
| one byte through one ready socket, 1 / 100 / 400 registered | 4.9 / 5.0 / 5.0 µs |
| readiness reports per message | **1.00** |
| `parallel_for` fork-join, 20 threads, near-empty body | 7.1 µs |
| `submit` throughput, 4 workers | 9.9 M tasks/s |

- The I/O cost does not grow with the number of registered sockets, and each message costs
  exactly one report: the AFD backend keeps the property librats fixed (2.00 before).
- Timer operations stay flat up to 100 000 pending timers (O(log n), no tombstones).
- A cross-thread post to a sleeping loop is dominated by the OS wake-up; a busy loop takes
  20 M posts per second because wake-ups are coalesced.
