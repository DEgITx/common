#pragma once

// TaskScope: the owner of concurrently running tasks (structured concurrency).
//
//   async::Task<Status> serve(async::EventLoop& loop, Listener& listener) {
//       async::TaskScope connections(loop, co_await async::current_stop_token());
//       while (true) {
//           Result<Connection> connection = co_await listener.accept();
//           if (!connection) { break; }
//           connections.spawn(handle(std::move(*connection)));   // runs on its own
//       }
//       connections.request_stop();                              // cancel what is left
//       co_await connections.join();                             // and wait for it
//       co_return {};
//   }
//
// Every spawned task finishes before the scope is destroyed: join() waits for them, and
// destroying a scope with tasks still running is a checked failure. A scope never outlives its
// tasks' data, so tasks may refer to the spawning task's locals.
//
// Spawned tasks return void: errors are theirs to handle (a connection's failure is not the
// server's). To collect results or fail fast, use when_all.
//
// Cancellation: request_stop() cancels every task of the scope (and the tasks they await); a
// scope created with a parent token is cancelled with its parent. Tasks spawned after the
// request start cancelled.
//
// Thread-safety: none. A scope belongs to its loop's thread; spawn, join and request_stop are
// called there (from other threads, post to the loop).

#include <degitx/async/event_loop.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>

#include <coroutine>
#include <cstddef>

namespace degitx::async {

class TaskScope {
public:
    class [[nodiscard]] JoinAwaiter {
    public:
        explicit JoinAwaiter(TaskScope& scope) noexcept : scope_(&scope) {}
        [[nodiscard]] bool await_ready() const noexcept { return scope_->live_ == 0; }
        template <class Promise>
        void await_suspend(std::coroutine_handle<Promise> awaiting) noexcept {
            DEGITX_ASSERT(&detail::promise_of(awaiting).loop() == scope_->loop_);
            scope_->set_joiner(awaiting);
        }
        // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
        void await_resume() const noexcept {}

    private:
        TaskScope* scope_;
    };

    explicit TaskScope(EventLoop& loop) noexcept : loop_(&loop) {}
    // A scope cancelled together with `parent` (typically the creating task's stop token).
    DEGITX_API TaskScope(EventLoop& loop, StopToken parent) noexcept;

    TaskScope(const TaskScope&) = delete;
    TaskScope& operator=(const TaskScope&) = delete;
    TaskScope(TaskScope&&) = delete;
    TaskScope& operator=(TaskScope&&) = delete;
    // No task may still run (DEGITX_CHECK): join() first.
    DEGITX_API ~TaskScope();

    // Starts `task` on the scope's loop: it runs later in the current loop iteration (or in the
    // first one, if the loop is not running), not inside spawn().
    DEGITX_API void spawn(Task<void> task);

    // co_await join(): waits until every spawned task has finished, including tasks spawned
    // while it waits. One task may join at a time. The scope can be reused afterwards.
    [[nodiscard]] JoinAwaiter join() noexcept { return JoinAwaiter(*this); }

    // Cancels the scope's tasks; true if this call made the request.
    bool request_stop() noexcept { return source_.request_stop(); }
    [[nodiscard]] bool stop_requested() const noexcept { return source_.stop_requested(); }
    [[nodiscard]] StopToken stop_token() noexcept { return source_.token(); }

    // Tasks spawned and not finished yet.
    [[nodiscard]] std::size_t size() const noexcept { return live_; }
    [[nodiscard]] EventLoop& loop() const noexcept { return *loop_; }

private:
    DEGITX_API static std::coroutine_handle<> on_task_done(void* context,
                                                           std::coroutine_handle<> done) noexcept;
    DEGITX_API void set_joiner(std::coroutine_handle<> joiner) noexcept;

    EventLoop* loop_;
    std::size_t live_ = 0;
    std::coroutine_handle<> joiner_;
    StopSource source_;
    // Declared after the source: unregistered first.
    detail::StopRegistration parent_link_;
};

} // namespace degitx::async
