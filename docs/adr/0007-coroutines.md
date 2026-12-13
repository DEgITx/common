# 0007. Coroutines: lazy tasks, structured concurrency, loop-affine cancellation

Status: Accepted
Date: 2026-12-13

## Context
Stage 4b puts coroutines on top of the callback loop of ADR 0006. ARCHITECTURE §6.5 sets the
following:
- `Task<T>` is lazy, move-only and single-awaiter, and uses symmetric transfer;
- tasks live in a `TaskScope` that must be joined;
- every long operation takes cancellation and a timeout;
- `offload` moves blocking work to the pool;
- exceptions are not used.

It also named `std::stop_token` for cancellation. Writing the runtime raised four questions:
- **Who delivers cancellation, on which thread, and at what cost?** `std::stop_source`
  allocates shared state and reference-counts every token copy. Its callbacks run on the
  requesting thread, so an operation finishing on the loop races with its cancellation from
  elsewhere, and every awaiter would need to solve that race.
- **How does an awaiter find its loop and its stop token** without thread-local lookups on every
  suspension?
- **Who frees a spawned task's frame?** MSVC writes the handle that a final `await_suspend`
  returns into the coroutine frame after the call. A frame destroyed inside that call (the usual
  "detached task" idiom) is used after free; ASan caught it.
- **What happens to a task that moves to another loop** (`resume_on`)?
- **How deep does the stack get?** Symmetric transfer keeps a loop of synchronously
  completing awaits flat only if the compiler turns the resume into a tail call. Clang and MSVC
  do, but GCC at -O0 does not: a million such awaits overflowed the stack in the MinGW debug
  build, and Linux GCC debug CI would fail the same way.

## Decision
1. **Cancellation is our own `StopSource` / `StopToken` / `StopCallback`.** They have the
   `std::` shape, but a source belongs to the loop thread of the tasks it cancels and is not
   thread-safe.
   - A token is one pointer, with no allocation and no reference count. It stays valid while
     its source lives, and structured concurrency guarantees that.
   - The request, the callbacks and the operations they cancel all run on the loop thread, so
     an operation that completes in the same iteration as its cancellation has one outcome,
     never both.
   - Awaiters register an intrusive callback. On a stop request it unhooks the operation (timer,
     wait queue, readiness slot) and *defers* the resume, because `request_stop()` is still
     iterating its callbacks.
   - Another thread cancels by posting to the loop. The process-wide case (Ctrl+C cancelling the
     root scope, stage 11) does exactly that.
2. **Context travels in the promise.** Each promise holds its current loop, its home loop and a
   stop token.
   - An awaited task inherits them from its awaiter at `await_suspend`, which costs two pointer
     copies.
   - A spawned task gets the scope's loop and token.
   - Awaiters read the context through their `await_suspend(handle<Promise>)`. Awaiting them
     outside a `Task` is a compile error.
   - `EventLoop::current()` (thread-local) is used only by the cross-thread channel, to choose
     between `defer` and `post` when it wakes a waiter.
3. **Structured concurrency, values for errors.**
   - `TaskScope::spawn` takes `Task<void>`: a spawned task handles its own errors.
   - `join()` waits for every task. Destroying a scope with running tasks is a `DEGITX_CHECK`.
   - `when_all` returns all results and cancels the siblings on the first `Status` /
     `Result` error. `when_any` cancels the losers and waits for them. Nothing outlives its
     caller.
   - `with_timeout` maps "cancelled because the timer fired" to `Errc::timed_out`, and keeps a
     result that arrives anyway.
4. **Detached frames free themselves.** A spawned task's final awaiter reports `await_ready()
   == true`, so the coroutine runs off its end and the frame is destroyed by the coroutine
   machinery, portably.
   - The scope's bookkeeping runs just before that.
   - The joiner resumes from `defer`, later in the same iteration.
   - An awaited task is started inside its awaiter's `await_suspend`. If it finishes before it
     first suspends, the awaiter continues without suspending (`await_suspend` returns
     `false`), exactly like a function call. If it suspends, it resumes its awaiter later by
     symmetric transfer from the final awaiter.
   - So a loop of synchronously completing awaits keeps a flat stack on every compiler and at
     every optimization level, without relying on tail calls. Recursion uses stack per level,
     like ordinary recursion.
5. **Moving between loops is allowed, and results come home.**
   - `co_await resume_on(loop)` moves a task.
   - A task that finishes away from its home loop posts its completion there, so an awaiter
     always resumes on its own loop.
   - Away from home the task sees no stop token, because the source is not its thread's.
6. **Primitives.**
   - `Event`, `Semaphore` and `Mutex` are loop-local: no atomics, FIFO hand-off, waiters
     intrusive in the coroutine frames, so waiting allocates nothing.
   - `Channel<T>` is the one cross-thread primitive: a mutex, a `RingBuffer` and intrusive
     waiter queues. A waiter's fate (woken, closed or cancelled) is decided under the lock, so a
     cancellation that loses the race sees a resume already on its way.
   - `Readiness` gives tasks socket waits. A direction stays registered after its wait, and is
     dropped the first time it is reported with nobody waiting. A read-until-would-block loop
     changes no registration, and a paused reader costs one wake-up instead of a busy loop.
   - `offload(pool, fn)` runs `fn` on the pool and posts the resume. It is not cancellable:
     `fn` may use the task's locals, so the task waits for it.

## Consequences
- Cancelling from another thread takes a post, and the caller keeps the source alive until the
  posted task has run. In exchange, every awaiter is race-free by construction, and TSan only
  has to watch `Channel`, `offload`, `resume_on` and the loop's `post`.
- `std::stop_token` interop is not provided. If a consumer needs it, an adapter can link one to a
  `StopSource` through a posted request.
- A task that moved to another loop is not cancellable until it comes back.
- Every task is one heap allocation (its frame). Benchmarks put create-and-await at a few tens of
  nanoseconds. A frame allocator can be added later if profiles ask for one.
- `DEGITX_CHECK` / `DEGITX_ASSERT` no longer force-inline their helper: MSVC cannot inline
  forced-inline functions into coroutines under `/fsanitize=address` (C4714).
