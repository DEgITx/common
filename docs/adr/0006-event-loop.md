# 0006. Event loop: readiness on every OS, registration tokens, AFD on Windows

Status: Accepted
Date: 2026-12-13

## Context
Every networked component (stage 5 onwards) and librats' reactors run on an event loop.
ARCHITECTURE §6.5 fixes the model: one loop per thread, readiness-based, callbacks first and
coroutines on top (stage 4b). librats already runs such loops in production, and its review
(PLAN appendix A) lists the defects to avoid:
- **poller:**
  - epoll level-triggered but kqueue edge-triggered (`EV_CLEAR`): different semantics per OS;
  - results carry the descriptor, so a socket closed and reopened under the same number gets
    the old registration's events;
  - kqueue merges read and write reports in O(n²);
  - variable-length arrays on the stack; `bool`-only errors;
- **reactor:** non-atomic loop thread id; a `std::function` copied per dispatch;
- **timers:** cancellation leaves a tombstone forever when the timer already fired; cancelled
  callbacks (and their captures) live until the deadline; the clock cannot be replaced in tests;
- **wake-up:** a loopback TCP pair (a connect race at start-up, one system call per signal) or
  a pipe that accepts any local sender.

## Decision
1. **Readiness, level-triggered, on every OS.**
   - Backends: epoll (Linux, Android), kqueue without `EV_CLEAR` (Apple), AFD poll requests on
     an I/O completion port (Windows), and poll(2) on POSIX for tests of the loop itself.
   - **Windows uses `IOCTL_AFD_POLL`**, the mechanism under WSAPoll (wepoll, libuv, mio, and
     librats' backend):
     - it scales like IOCP and keeps epoll's semantics and buffer ownership;
     - a reported socket is polled again only at the start of the next wait, after the loop has
       acted, so a message costs one report (librats measured 2.00 before this fix).
   - A completion-based API is not offered: it would force kernel-owned buffers through every
     API and complicate TLS layering.
2. **Registration tokens.**
   - Each watch has a slot and a generation; the poller reports the token `generation << 32 |
     slot`, never the descriptor.
   - Releasing a watch bumps the generation, so stale events (same batch, reused descriptor,
     reused slot) never reach a new registration.
   - The loop merges reports of one registration per batch in O(n): each slot remembers where its
     report sits.
   - `Interest::none` removes the OS registration, so a paused socket with a pending error or
     hang-up does not spin a level-triggered loop.
3. **Callbacks are owned, not copied.** `InplaceFunction` (no allocation, move-only) in
   slots kept in `std::deque` (stable while callbacks add watches). A callback may release its own
   watch or timer; the slot is freed when it returns.
4. **Timers: an indexed 4-ary heap.**
   - Cancellation removes the entry in O(log n). The callback lives exactly as long as its
     `Timer` handle, so `reset()` can re-arm it (periodic timers).
   - Ties fire in scheduling order. A timer re-armed during its iteration waits for the next one,
     so a zero-delay re-arm cannot spin.
   - Waits round up to the OS unit, so a loop sleeps through a deadline instead of spinning.
   - The `Clock` is injectable; `ManualClock` makes timer tests deterministic.
5. **Cross-thread wake-ups without sockets, one per batch.**
   - eventfd, `EVFILT_USER`, `PostQueuedCompletionStatus`; a self-pipe only for the poll backend.
   - `post()` pushes under a mutex and wakes the loop only if no wake-up is pending. The loop
     clears the flag before it takes the queue, so no post is missed.
6. **Handles are RAII and loop-thread-only.**
   - `Watch` and `Timer` are move-only handles. Only `post()` and `stop()` are thread-safe.
   - The loop thread is an atomic id claimed by `run()` / `run_once()`. Misuse is a debug
     assertion, and running from two threads is a `DEGITX_CHECK`.
   - Destroying a loop with live handles is a `DEGITX_CHECK`.
7. **ThreadPool = ii's fork-join `parallel_for` plus a FIFO task queue on the same workers.**
   - It does not use a second set of threads.
   - Idle workers spin briefly, then sleep on a condition variable. The submit/sleep handshake is a
     seq_cst `sleepers` counter, as in ii's job hand-off, so no wake-up is lost.
   - `std::atomic::wait` is not used: ii found it losing wake-ups on MinGW's libstdc++.

## Consequences
- Windows watches sockets only (as WSAPoll); pipes and files go through the thread pool.
- Timers on Windows are as precise as the system timer (about 1 ms with high resolution, up to
  15.6 ms by default); nothing here raises the system timer resolution.
- `InplaceFunction` caps callback captures at 48 bytes: larger state goes behind a pointer.
- Coroutines (`Task<T>`, `TaskScope`, cancellation, timeouts, channels, `offload`) are stage 4b
  and build on this callback API, which stays public for librats.
