# degitx::async

Event loops (one per thread, readiness-based, callbacks), timers, cross-thread posting, a
thread pool for parallel loops and blocking work (stage 4a), and coroutines on top of them:
tasks, structured concurrency, cancellation and timeouts, synchronization, channels (stage 4b).
Design decisions: [ADR 0006](../adr/0006-event-loop.md) (loop),
[ADR 0007](../adr/0007-coroutines.md) (coroutines).

| Header | Contents |
|---|---|
| `event_loop.hpp` | `EventLoop`, `EventLoopOptions`, `Watch`, `Timer`, `Interest`, `IoEvents`, `kWaitForever` |
| `clock.hpp` | `Clock`, `steady_clock()`, `ManualClock` |
| `loop_thread.hpp` | `LoopThread`, `LoopThreadOptions` |
| `thread_pool.hpp` | `ThreadPool`, `ThreadPoolOptions` |
| `socket_handle.hpp` | `SocketHandle`, `kInvalidSocket` |
| `task.hpp` | `Task<T>`, `sync_wait`, `current_loop`, `current_stop_token`, `yield`, `resume_on` |
| `stop.hpp` | `StopSource`, `StopToken`, `StopCallback` |
| `task_scope.hpp` | `TaskScope` |
| `sleep.hpp`, `timeout.hpp` | `sleep_for`, `sleep_until`; `with_timeout`, `with_deadline` |
| `when.hpp` | `when_all`, `when_any`, `WhenAnyResult` |
| `sync.hpp` | `Event`, `Semaphore`, `Mutex` |
| `channel.hpp` | `Channel<T>`, `TrySend` |
| `offload.hpp` | `offload` |
| `readiness.hpp` | `Readiness` (socket waits for tasks) |
| `async.hpp` | all of the above |
| `detail/timer_heap.hpp`, `detail/wait_queue.hpp` | the timer heap, intrusive waiter queues (internal) |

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
  - `on_slow_callback` and `slow_after` (50 ms) find what blocks a loop, in development: the
    function is told how long each callback or task ran that took that long or longer.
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
  Work that one iteration's callbacks share (a batched flush) is one `defer` by the first of them:
  about 10 ns.
- **Destruction.** Every `Watch` and `Timer` must be gone first (`DEGITX_CHECK`). Tasks still
  queued are destroyed without running.
- Callbacks are `InplaceFunction` (48 bytes of captures, no allocation); larger state goes behind
  a pointer.

## LoopThread

A loop on a thread of its own:

```cpp
DEGITX_TRY_ASSIGN(std::unique_ptr<async::LoopThread> network,
                  async::LoopThread::create({.name = "network"}));
DEGITX_TRY_ASSIGN(listener_, net::TcpListener::listen(network->loop(), address));
DEGITX_TRY(network->start());
network->loop().post([this] { ... });           // from any thread
DEGITX_TRY(network->stop());                    // runs what was posted before, then joins
listener_.close();                              // the loop is the owner's again
```

- Before `start()` and after `stop()` the loop belongs to the owner, who sets up and tears down
  watches, timers and sockets directly. In between only `post()` reaches it.
- `stop()` runs every task posted before it, so a last `post` is the place for cleaning up on the
  loop thread. It returns the error if the loop ended early because waiting for events failed.
  Calling it on the loop's own thread is a `DEGITX_CHECK`.
- It can be started again. The destructor stops it.
- Several loops are a `std::vector<std::unique_ptr<LoopThread>>`.

## Watching sockets

The sockets of [net](net.md) have their own `watch()`, which takes care of the order of closing.
This is the layer below.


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

## Coroutines

```cpp
async::Task<Result<Page>> fetch(Client& client, std::string url) {
    DEGITX_CO_TRY_ASSIGN(Response response,
                         co_await async::with_timeout(client.get(url), 10s));
    co_return parse_page(response);
}

async::Task<void> crawl(Client& client, async::Channel<std::string>& urls) {
    async::TaskScope workers(co_await async::current_loop(),
                             co_await async::current_stop_token());
    async::Semaphore slots(8);                                  // 8 fetches at a time
    while (true) {
        Result<std::optional<std::string>> url = co_await urls.receive();
        if (!url || !*url) { break; }                           // cancelled, or closed
        if (!(co_await slots.acquire())) { break; }
        workers.spawn(fetch_one(client, std::move(**url), slots));   // releases its slot
    }
    co_await workers.join();
}

int main() {
    auto loop = *async::EventLoop::create();
    return async::sync_wait(*loop, run()).has_value() ? 0 : 1;
}
```

- **`Task<T>`** is lazy, move-only, awaited once.
  - It starts when awaited (`co_await std::move(task)`), spawned, or run by `sync_wait`.
  - `T` is usually `Status` or `Result<U>`; propagate errors with `DEGITX_CO_TRY*`.
  - An exception escaping a task terminates.
  - An awaited task runs inline until it first suspends. If it finishes without suspending,
    the awaiter continues like after a function call, so loops of such awaits keep a flat stack
    on every compiler. If it suspends, it resumes its awaiter later by symmetric transfer.
    Recursion uses stack per level.
  - Coroutine lambdas must not capture: the lambda object is gone by the time the lazy task
    runs. Pass what they need as parameters.
- **Context.** A task runs on the loop of whoever started it and uses that starter's
  cancellation: awaited tasks inherit both, spawned tasks get the scope's.
  - `co_await current_loop()` / `current_stop_token()` read them.
  - `co_await yield()` lets the loop run other ready work; the task continues next iteration.
  - `co_await resume_on(other_loop)` moves the task to another loop's thread. A task that ends
    away from home still hands its result over on the awaiter's loop. Away from home it sees no
    stop token.
- **`sync_wait(loop, task, stop = {})`** runs a task from plain code (main, tests, tools) by
  driving `run_once()` until it is done. Inside a task or a callback it is a `DEGITX_CHECK`.
- **`TaskScope`**: structured concurrency.
  - `spawn(Task<void>)` starts a task later in the iteration. Spawned tasks handle their own
    errors.
  - `co_await join()` waits for all tasks, including tasks spawned while it waits.
  - Destroying a scope with running tasks is a `DEGITX_CHECK`.
  - A frame is freed as soon as its task finishes.
- **Cancellation**: `StopSource` / `StopToken` / `StopCallback`, with the `std::stop_token`
  shape.
  - They belong to the loop thread: no atomics, no allocation, and no race between an
    operation completing and its cancellation. To cancel from another thread, post the request.
  - Cancellation propagates through scopes (`TaskScope(loop, parent_token)`), `with_timeout`,
    `when_all` and `when_any`.
  - Every wait (sleep, event, semaphore, mutex, channel, socket readiness) observes it. A wait
    cancelled before or during it completes with `Errc::cancelled`, resuming later in the same
    iteration (never inside `request_stop()`).
- **Time**:
  - `co_await sleep_for(d)` / `sleep_until(t)` return `Status`, on the loop's clock (tests use
    `ManualClock`).
  - `with_timeout(task, d)` / `with_deadline(task, t)` run a `Status` / `Result` task under a
    linked stop source. On expiry the task is cancelled, and its `Errc::cancelled` becomes
    `Errc::timed_out`. The task always finishes first, and a result that arrives despite the
    expiry is kept.
- **`when_all(tasks...)`** returns every result (a tuple, `void` as `std::monostate`; or a
  vector). The first `Status` / `Result` error cancels the others.
  **`when_any`** returns `{index, value}` of the first task to finish, after the others were
  cancelled and finished. Both start the tasks on the caller's loop and leave nothing running.
- **Synchronization** (one loop): `Event` (manual reset), `Semaphore` (FIFO hand-off), `Mutex`
  (`co_await lock()` → `Result<Mutex::Guard>`, FIFO hand-off). Waiters live in the coroutine
  frames: waiting allocates nothing. Woken tasks resume later in the iteration, in FIFO order.
- **`Channel<T>(capacity)`**: a bounded FIFO, also across loops and threads.
  - `co_await send(v)` → `Status`; `co_await receive()` → `Result<std::optional<T>>`, where
    `nullopt` means closed and drained.
  - `try_send` copies or moves only on success; `try_receive` and `close()` may be called from
    any thread.
  - A waiting receiver gets a value directly. A woken task resumes on its own loop: deferred
    on the same thread, posted from others.
- **`co_await offload(pool, fn)`** runs `fn` on the `ThreadPool` and resumes on the loop with its
  result. Use it for blocking calls. It is not cancellable: `fn` may use the task's locals.
- **`Readiness`**: socket waits for tasks.
  - `co_await io.readable()` / `writable()` → `Result<IoEvents>`.
  - One reader and one writer may wait at a time.
  - A direction stays registered after its wait and is dropped the first time it is reported
    with nobody waiting. A read-until-would-block loop changes no registration, and a paused
    reader costs one wake-up.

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
  - Cancellation: callbacks once, after-the-fact registration, callbacks destroying each
    other, linked sources, death on a source outliving its callbacks.
  - Tasks:
    - laziness and frame destruction (unstarted and finished);
    - move-only results, `DEGITX_CO_TRY` propagation;
    - a million synchronously completing awaits (flat stack, also in GCC and MSVC debug);
    - recursion, asynchronous completion;
    - inherited loop and stop token, `yield` interleaving;
    - `resume_on` across two threads (awaiter resumes at home, no stop token away);
    - death on `sync_wait` inside a task.
  - TaskScope:
    - deferred start, join (including tasks spawned while joining);
    - `request_stop`, parent tokens, spawning after a stop;
    - frames freed on completion, reuse;
    - death on destruction with running tasks and on two joiners.
  - Time (ManualClock): sleeps, zero delay, cancellation (no timer left behind), already
    cancelled; timeouts in time, expired, result despite expiry, caller cancellation, synchronous
    tasks, `Status` tasks, deadlines, past deadlines, nested timeouts.
  - when_all / when_any:
    - mixed types, vectors, empty sets;
    - concurrency (two 5 s sleeps take 5 s);
    - fail-fast cancellation;
    - caller cancellation;
    - the winner and cancelled losers.
  - Event, Semaphore, Mutex:
    - FIFO wake-ups after the call;
    - concurrency limits;
    - `try_*` respecting waiters;
    - cancelled waiters taking nothing;
    - exclusion across suspensions;
    - death on destruction with waiters.
  - Channel:
    - ordering, direct hand-off, senders waiting while full;
    - close (waiting senders fail, receivers drain then end);
    - cancellation of both sides;
    - copy and move-only values;
    - producers on three threads with their own loops, a plain thread feeding a task.
  - offload: worker thread and resume thread, void and move-only results, 1 000 concurrent.
  - Readiness (every backend):
    - readable, writable, both at once;
    - cancellation, peer close;
    - 1 000-message ping-pong;
    - an unwatched ready direction is dropped after one report;
    - moved while waiting;
    - death on two readers.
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

Coroutines, same machine (per item):

| Benchmark | Result |
|---|---|
| create a task and await it (it returns at once; frame allocation included) | 33 ns |
| spawn a task into a scope and join | 39 ns |
| `co_await yield()` (a deferred resume and one loop iteration with a zero-timeout poll) | 204 ns |
| `with_timeout` around a task that returns at once | 89 ns |
| `when_all` of two tasks that return at once | 99 ns |
| uncontended `Mutex` lock + unlock | 4 ns |
| `Channel` value, producer and consumer tasks on one loop (capacity 64) | 36 ns |
| `Channel` value, producer and consumer on two threads with their own loops | 92 ns |
| `offload` round trip (loop → pool → loop) | 2.6 µs |
| one byte each way between two tasks over TCP, waiting with `Readiness` | 9.3 µs (4.6 µs per message) |

- The I/O cost does not grow with the number of registered sockets, and each message costs
  exactly one report: the AFD backend keeps the property librats fixed (2.00 before).
- A coroutine waiting with `Readiness` costs what a callback costs (4.6 vs 4.8 µs per message):
  the registration is kept across waits, so the steady state makes no extra system call.
- Timer operations stay flat up to 100 000 pending timers (O(log n), no tombstones).
- A cross-thread post to a sleeping loop is dominated by the OS wake-up; a busy loop takes
  20 M posts per second because wake-ups are coalesced.
