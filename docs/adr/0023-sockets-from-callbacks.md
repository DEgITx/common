# 0023. Sockets from callbacks: the socket owns its watch, a connect in two steps, a thread per loop

Status: Accepted
Date: 2026-12-19

## Context
librats moves its transport reactor onto `EventLoop` (PLAN 13c and 13d). Its data plane stays
callback-driven: thousands of connections whose state machines already exist and run on one
thread each. ADR 0008 gave the sockets `try_` operations for such code, but three things were
missing:
- **Watching.** A `net` socket registers with the poller through its internal `Readiness`, and a
  socket can have one registration per loop. A second `EventLoop::watch` on `native_handle()`
  would collide with it as soon as a task had waited once, because a `Readiness` keeps its
  registration after the wait ends.
- **Connecting.** Only the task `TcpSocket::connect` could open a connection.
- **Threads.** Every user of a loop on a thread of its own writes the same start, stop and join,
  and stopping is easy to get wrong: `EventLoop::stop()` may end the loop before tasks that were
  posted earlier have run.

A fourth question was open: librats batches writes and closes connections at the end of each loop
iteration. Does the loop need a hook for that, or is `defer` enough?

## Decision
1. **The socket owns the watch.** `TcpSocket`, `TcpListener` and `UdpSocket` have `watch(interest,
   callback)`, `set_interest` and `unwatch`.
   - The socket unregisters before it closes, so the order that `Watch` leaves to its user cannot
     be wrong here. The watch moves with the socket.
   - A callback may close or destroy its own socket, or replace itself with another `watch`
     (a connect callback that becomes the read callback).
   - Tasks and callbacks take turns: `watch` releases the registration a finished task wait left
     behind, and a task wait is allowed again after `unwatch`. Both at once is a `DEGITX_CHECK`.
     Sharing one registration between them was rejected: one data event would belong to two
     owners, and nobody needs it.
   - The `Readiness` is created by the first task wait, so a socket used from callbacks only does
     not pay for one.
2. **A connect is `start_connect` and `finish_connect(events)`.** The first returns at once. The
   watch for `Interest::write` reports the end of the attempt, and the second says how it ended.
   `TcpSocket::connect` is written with the same two calls.
   - `finish_connect` takes the events because on Windows they are the answer. AFD reports a
     failed connect as an error, never as writable. Asking `SO_ERROR` after a successful one can
     block the loop for about 10 ms: the event comes a moment before Winsock has finished the
     connect on its side. `TcpSocket::connect` did ask, and one loopback connect in several
     hundred took 11 ms; the slowest now takes 0.3 ms. On POSIX `SO_ERROR` is the answer and does
     not block.
3. **`async::LoopThread`** is a loop and the thread that runs it, with `start()` and `stop()`.
   - Before `start()` and after `stop()` the loop is its owner's, who sets up and tears down
     sockets and timers directly.
   - `stop()` runs everything posted before it, then joins. It does so by posting the stop.
   - There is no group type: several loops are a `std::vector` of these. Choosing a loop for a
     connection is the application's policy.
4. **No end-of-iteration hook.** One `defer` per iteration costs about 10 ns (473 against 463 ns
   for an iteration with one callback, 1716 against 1696 ns with 64). Deferred tasks already run
   after the I/O callbacks, timers and posted tasks, and before the next wait.
5. **`TcpSocket::set_unsent_limit`** (`TCP_NOTSENT_LOWAT`), which librats sets on every
   connection, so that the backlog waits in its priority queue and not in the kernel.

## Consequences
- The same 32-byte ping-pong takes 13.4 µs per round trip from callbacks and 15.0 µs from tasks
  (MSVC x64, loopback).
- Task code is unchanged. A connection that the OS establishes at once now takes one more loop
  iteration, since `connect` always waits for the event.
- `TcpSocket::adopt` no longer registers anything, so a handle that is not a socket is reported by
  the first operation and not by `adopt`.
- A callback has no cancellation, no timeout and no back-pressure of its own. New protocol code
  should still be written with tasks.
