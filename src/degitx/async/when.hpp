#pragma once

// Running tasks concurrently and waiting for them: when_all, when_any.
//
//   auto [user, feed] = co_await async::when_all(load_user(id), load_feed(id));
//   // user: Result<User>, feed: Result<Feed>
//
//   async::WhenAnyResult<Result<Reply>> first =
//       co_await async::when_any(std::move(requests));          // the first of a vector to finish
//
// The tasks start one after another on the caller's loop and run concurrently (interleaved at
// their suspensions). They share a stop source linked to the caller's cancellation, and both
// functions return only after every task has finished: nothing is left running.
//
// when_all returns every result, in argument order (void results as std::monostate). When a task
// whose result is a Status / Result<U> fails, the others are cancelled (they finish early with
// their own results, typically Errc::cancelled), so the first failure is not followed by useless
// work; look for it in the results.
//
// when_any returns the index and result of the first task to finish, cancels the others and
// waits for them; their results are dropped. It needs at least one task.

#include <degitx/async/stop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/result.hpp>

#include <array>
#include <coroutine>
#include <cstddef>
#include <limits>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace degitx::async {

// The winner of when_any.
template <class T>
struct WhenAnyResult {
    std::size_t index = 0;
    T value;
};

template <>
struct WhenAnyResult<void> {
    std::size_t index = 0;
};

namespace detail {

template <class T>
using NonVoid = std::conditional_t<std::is_void_v<T>, std::monostate, T>;

// The state shared by the children of one when_all / when_any.
class TaskGroup {
public:
    static constexpr std::size_t kNone = (std::numeric_limits<std::size_t>::max)();

    // Per child: the group and the child's index, the context of its completion hook.
    struct Member {
        TaskGroup* group = nullptr;
        std::size_t index = 0;
    };

    explicit TaskGroup(bool first_wins) noexcept : first_wins_(first_wins) {}
    TaskGroup(const TaskGroup&) = delete;
    TaskGroup& operator=(const TaskGroup&) = delete;
    TaskGroup(TaskGroup&&) = delete;
    TaskGroup& operator=(TaskGroup&&) = delete;
    ~TaskGroup() = default;

    // Starts `count` children with start_all(loop, token), then reports whether the awaiting
    // task must suspend (false: every child finished synchronously).
    template <class StartAll>
    bool start(std::coroutine_handle<> awaiting, const PromiseBase& parent, std::size_t count,
               StartAll&& start_all) {
        awaiting_ = awaiting;
        // One extra count while starting: a child finishing synchronously must not resume the
        // awaiting task from inside this function.
        remaining_ = count + 1;
        link_.attach(
            parent.stop_token(),
            [](void* context) noexcept {
                static_cast<TaskGroup*>(context)->source_.request_stop();
            },
            this);
        std::forward<StartAll>(start_all)(parent.loop(), source_.token());
        if (--remaining_ == 0) {
            link_.detach();
            return false;
        }
        return true;
    }

    // A child finished; `failed`: its result is an error. Returns what to resume next.
    [[nodiscard]] std::coroutine_handle<> child_done(std::size_t index, bool failed) noexcept {
        if (winner_ == kNone && (first_wins_ || failed)) {
            winner_ = index;
            source_.request_stop();
        }
        if (--remaining_ == 0) {
            link_.detach();
            return awaiting_;
        }
        return std::noop_coroutine();
    }

    // when_any: the first child to finish; when_all: the first to fail (kNone if none did).
    [[nodiscard]] std::size_t winner() const noexcept { return winner_; }

private:
    std::coroutine_handle<> awaiting_;
    std::size_t remaining_ = 0;
    std::size_t winner_ = kNone;
    bool first_wins_;
    StopSource source_;
    // Declared after the source: unregistered first.
    StopRegistration link_;
};

template <class T>
[[nodiscard]] bool result_failed(std::coroutine_handle<> done) noexcept {
    if constexpr (degitx::detail::kIsResult<T>) {
        const auto handle = std::coroutine_handle<TaskPromise<T>>::from_address(done.address());
        return !handle.promise().peek().has_value();
    } else {
        return false;
    }
}

template <class T>
std::coroutine_handle<> on_member_done(void* context, std::coroutine_handle<> done) noexcept {
    const auto& member = *static_cast<const TaskGroup::Member*>(context);
    return member.group->child_done(member.index, result_failed<T>(done));
}

// Starts one child: it runs until its first suspension (or to the end) before this returns.
template <class T>
void start_member(const Task<T>& task, TaskGroup::Member& member, EventLoop& loop,
                  StopToken token) {
    const auto handle = TaskAccess::handle(task);
    handle.promise().bind(loop, token);
    handle.promise().set_completion(&on_member_done<T>, &member);
    handle.resume();
}

template <class... Ts>
class WhenAllAwaiter {
public:
    explicit WhenAllAwaiter(Task<Ts>... tasks) noexcept : tasks_(std::move(tasks)...) {}
    WhenAllAwaiter(const WhenAllAwaiter&) = delete;
    WhenAllAwaiter& operator=(const WhenAllAwaiter&) = delete;
    WhenAllAwaiter(WhenAllAwaiter&&) = delete;
    WhenAllAwaiter& operator=(WhenAllAwaiter&&) = delete;
    ~WhenAllAwaiter() = default;

    [[nodiscard]] bool await_ready() const noexcept { return sizeof...(Ts) == 0; }

    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> awaiting) {
        return group_.start(awaiting, promise_of(awaiting), sizeof...(Ts),
                            [this](EventLoop& loop, StopToken token) {
                                start_all(loop, token, std::index_sequence_for<Ts...>{});
                            });
    }

    std::tuple<NonVoid<Ts>...> await_resume() { return take_all(std::index_sequence_for<Ts...>{}); }

private:
    template <std::size_t... Is>
    // (Unused parameters when there are no tasks.)
    void start_all([[maybe_unused]] EventLoop& loop, [[maybe_unused]] StopToken token,
                   std::index_sequence<Is...> /*indices*/) {
        ((members_[Is] = TaskGroup::Member{.group = &group_, .index = Is},
          start_member(std::get<Is>(tasks_), members_[Is], loop, token)),
         ...);
    }

    template <std::size_t... Is>
    std::tuple<NonVoid<Ts>...> take_all(std::index_sequence<Is...> /*indices*/) {
        return std::tuple<NonVoid<Ts>...>(take<Is>()...);
    }

    template <std::size_t I>
    NonVoid<std::tuple_element_t<I, std::tuple<Ts...>>> take() {
        using T = std::tuple_element_t<I, std::tuple<Ts...>>;
        if constexpr (std::is_void_v<T>) {
            return std::monostate{};
        } else {
            return TaskAccess::handle(std::get<I>(tasks_)).promise().take();
        }
    }

    std::tuple<Task<Ts>...> tasks_;
    std::array<TaskGroup::Member, sizeof...(Ts)> members_{};
    TaskGroup group_{false};
};

// when_all and when_any over a vector of tasks of one type.
template <class T, bool FirstWins>
class WhenVectorAwaiter {
public:
    explicit WhenVectorAwaiter(std::vector<Task<T>> tasks) noexcept : tasks_(std::move(tasks)) {}
    WhenVectorAwaiter(const WhenVectorAwaiter&) = delete;
    WhenVectorAwaiter& operator=(const WhenVectorAwaiter&) = delete;
    WhenVectorAwaiter(WhenVectorAwaiter&&) = delete;
    WhenVectorAwaiter& operator=(WhenVectorAwaiter&&) = delete;
    ~WhenVectorAwaiter() = default;

    [[nodiscard]] bool await_ready() const noexcept { return tasks_.empty(); }

    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> awaiting) {
        members_.resize(tasks_.size());
        return group_.start(awaiting, promise_of(awaiting), tasks_.size(),
                            [this](EventLoop& loop, StopToken token) {
                                for (std::size_t i = 0; i < tasks_.size(); ++i) {
                                    members_[i] = TaskGroup::Member{.group = &group_, .index = i};
                                    start_member(tasks_[i], members_[i], loop, token);
                                }
                            });
    }

    auto await_resume() {
        if constexpr (FirstWins) {
            const std::size_t index = group_.winner();
            if constexpr (std::is_void_v<T>) {
                return WhenAnyResult<void>{index};
            } else {
                return WhenAnyResult<T>{index, TaskAccess::handle(tasks_[index]).promise().take()};
            }
        } else if constexpr (std::is_void_v<T>) {
            return;
        } else {
            std::vector<T> results;
            results.reserve(tasks_.size());
            for (const Task<T>& task : tasks_) {
                results.push_back(TaskAccess::handle(task).promise().take());
            }
            return results;
        }
    }

private:
    std::vector<Task<T>> tasks_;
    std::vector<TaskGroup::Member> members_;
    TaskGroup group_{FirstWins};
};

} // namespace detail

// Runs the tasks concurrently and returns all their results (see the file comment).
template <class... Ts>
Task<std::tuple<detail::NonVoid<Ts>...>> when_all(Task<Ts>... tasks) {
    co_return co_await detail::WhenAllAwaiter<Ts...>(std::move(tasks)...);
}

// Runs the tasks concurrently and returns their results in order.
template <class T>
    requires(!std::is_void_v<T>)
Task<std::vector<T>> when_all(std::vector<Task<T>> tasks) {
    co_return co_await detail::WhenVectorAwaiter<T, false>(std::move(tasks));
}

// Runs the tasks concurrently until all have finished.
inline Task<void> when_all(std::vector<Task<void>> tasks) {
    co_await detail::WhenVectorAwaiter<void, false>(std::move(tasks));
}

namespace detail {

template <class T>
Task<WhenAnyResult<T>> when_any_of(std::vector<Task<T>> tasks) {
    co_return co_await WhenVectorAwaiter<T, true>(std::move(tasks));
}

} // namespace detail

// Runs the tasks concurrently; returns the first to finish, after the others were cancelled
// and have finished. `tasks` must not be empty (DEGITX_CHECK, at the call).
template <class T>
Task<WhenAnyResult<T>> when_any(std::vector<Task<T>> tasks) {
    DEGITX_CHECK_MSG(!tasks.empty(), "when_any needs at least one task");
    return detail::when_any_of(std::move(tasks));
}

// when_any over tasks of the same type given as arguments.
template <class T, class... Rest>
    requires(std::is_same_v<Rest, Task<T>> && ...)
Task<WhenAnyResult<T>> when_any(Task<T> first, Rest... rest) {
    std::vector<Task<T>> tasks;
    tasks.reserve(1 + sizeof...(Rest));
    tasks.push_back(std::move(first));
    (tasks.push_back(std::move(rest)), ...);
    return detail::when_any_of(std::move(tasks));
}

} // namespace degitx::async
