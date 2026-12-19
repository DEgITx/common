#include <degitx/async/event_loop.hpp>
#include <degitx/async/platform/poller.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/scope_exit.hpp>

#include <algorithm>
#include <limits>
#include <utility>

namespace degitx::async {
namespace {

constexpr std::uint32_t kMaxSlots = std::numeric_limits<std::uint32_t>::max() - 1;

// The loop inside run_once() on this thread (EventLoop::current()).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local EventLoop* t_current_loop = nullptr;

[[nodiscard]] std::uint32_t slot_of(std::uint64_t token) noexcept {
    return static_cast<std::uint32_t>(token);
}

[[nodiscard]] std::uint32_t generation_of(std::uint64_t token) noexcept {
    return static_cast<std::uint32_t>(token >> 32U);
}

// The event bits a registration with `interest` receives.
[[nodiscard]] std::uint8_t accepted(Interest interest) noexcept {
    if (interest == Interest::none) {
        return 0;
    }
    std::uint8_t bits = IoEvents::kError | IoEvents::kHangup;
    if (has(interest, Interest::read)) {
        bits |= IoEvents::kReadable;
    }
    if (has(interest, Interest::write)) {
        bits |= IoEvents::kWritable;
    }
    return bits;
}

} // namespace

namespace detail {
Poller::~Poller() = default;
} // namespace detail

// ---- Watch ----------------------------------------------------------------------------------

Watch::Watch(Watch&& other) noexcept
    : loop_(std::exchange(other.loop_, nullptr)), slot_(other.slot_) {}

Watch& Watch::operator=(Watch&& other) noexcept {
    if (this != &other) {
        reset();
        loop_ = std::exchange(other.loop_, nullptr);
        slot_ = other.slot_;
    }
    return *this;
}

Status Watch::set_interest(Interest interest) {
    DEGITX_CHECK_MSG(loop_ != nullptr, "Watch::set_interest on an inactive watch");
    loop_->assert_loop_thread();
    return loop_->update_registration(loop_->watches_[slot_], slot_, interest);
}

Interest Watch::interest() const noexcept {
    return loop_ != nullptr ? loop_->watches_[slot_].interest : Interest::none;
}

SocketHandle Watch::socket() const noexcept {
    return loop_ != nullptr ? loop_->watches_[slot_].socket : kInvalidSocket;
}

void Watch::reset() noexcept {
    if (loop_ != nullptr) {
        std::exchange(loop_, nullptr)->release_watch(slot_);
    }
}

// ---- Timer ----------------------------------------------------------------------------------

Timer::Timer(Timer&& other) noexcept
    : loop_(std::exchange(other.loop_, nullptr)), slot_(other.slot_) {}

Timer& Timer::operator=(Timer&& other) noexcept {
    if (this != &other) {
        release();
        loop_ = std::exchange(other.loop_, nullptr);
        slot_ = other.slot_;
    }
    return *this;
}

void Timer::reset(Clock::Duration delay) noexcept {
    DEGITX_CHECK_MSG(loop_ != nullptr, "Timer::reset on an inactive timer");
    reset_at(loop_->clock().now() + delay);
}

void Timer::reset_at(Clock::TimePoint deadline) noexcept {
    DEGITX_CHECK_MSG(loop_ != nullptr, "Timer::reset on an inactive timer");
    loop_->assert_loop_thread();
    loop_->schedule_timer(slot_, deadline);
}

void Timer::cancel() noexcept {
    if (loop_ != nullptr) {
        loop_->assert_loop_thread();
        loop_->timer_heap_.erase(slot_);
    }
}

bool Timer::pending() const noexcept {
    return loop_ != nullptr && loop_->timer_heap_.contains(slot_);
}

void Timer::release() noexcept {
    if (loop_ != nullptr) {
        std::exchange(loop_, nullptr)->release_timer(slot_);
    }
}

// ---- EventLoop ------------------------------------------------------------------------------

Result<std::unique_ptr<EventLoop>> EventLoop::create(const EventLoopOptions& options) {
    Result<std::unique_ptr<detail::Poller>> poller =
        options.backend == EventLoopOptions::Backend::poll ? detail::create_poll_poller()
                                                           : detail::create_native_poller();
    if (!poller) {
        return std::move(poller).error().with_context("creating an event loop");
    }
    return std::make_unique<EventLoop>(PrivateTag{}, options, *std::move(poller));
}

EventLoop::EventLoop(PrivateTag /*tag*/, const EventLoopOptions& options,
                     std::unique_ptr<detail::Poller> poller)
    : clock_(options.clock != nullptr ? options.clock : &steady_clock()),
      on_slow_callback_(options.on_slow_callback),
      slow_after_(options.slow_after),
      poller_(std::move(poller)),
      events_(std::max<std::size_t>(options.max_events, 1)) {}

EventLoop::~EventLoop() {
    // Waits out a post() or stop() from another thread that is still inside the critical
    // section (see post()).
    const std::lock_guard lock(post_mutex_);
    DEGITX_CHECK_MSG(live_watches_ == 0 && live_timers_ == 0,
                     "EventLoop destroyed with {} watches and {} timers still alive", live_watches_,
                     live_timers_);
}

EventLoop* EventLoop::current() noexcept {
    return t_current_loop;
}

bool EventLoop::in_loop_thread() const noexcept {
    const std::thread::id owner = loop_thread_.load(std::memory_order_acquire);
    return owner == std::thread::id{} || owner == std::this_thread::get_id();
}

std::string_view EventLoop::backend_name() const noexcept {
    return poller_->name();
}

void EventLoop::assert_loop_thread() const noexcept {
    DEGITX_ASSERT_MSG(in_loop_thread(), "EventLoop used outside its loop thread");
}

template <class Callback, class... Args>
void EventLoop::call(Callback& callback, Args... args) {
    if (on_slow_callback_ == nullptr) {
        callback(args...);
        return;
    }
    const Clock::TimePoint start = clock_->now();
    callback(args...);
    const Clock::Duration took = clock_->now() - start;
    if (took >= slow_after_) {
        on_slow_callback_(took);
    }
}

Status EventLoop::run() {
    const bool claimed = claim_thread();
    const ScopeExit release([&] {
        if (claimed) {
            loop_thread_.store(std::thread::id{}, std::memory_order_release);
        }
    });
    while (!stop_requested_.exchange(false, std::memory_order_acq_rel)) {
        DEGITX_TRY(run_once(kWaitForever));
    }
    return {};
}

Result<std::size_t> EventLoop::run_once(std::chrono::nanoseconds max_wait) {
    DEGITX_CHECK_MSG(!iterating_, "EventLoop::run_once called from inside a callback");
    const bool claimed = claim_thread();
    iterating_ = true;
    EventLoop* const outer = std::exchange(t_current_loop, this);
    const ScopeExit release([&] {
        t_current_loop = outer;
        iterating_ = false;
        if (claimed) {
            loop_thread_.store(std::thread::id{}, std::memory_order_release);
        }
    });

    DEGITX_TRY_ASSIGN(const std::size_t count, poller_->wait(events_, wait_time(max_wait)));
    std::size_t ran = dispatch_io(count);
    ran += run_timers();
    ran += run_posted();
    ran += run_deferred();
    return ran;
}

bool EventLoop::claim_thread() noexcept {
    const std::thread::id self = std::this_thread::get_id();
    std::thread::id expected{};
    if (loop_thread_.compare_exchange_strong(expected, self, std::memory_order_acq_rel)) {
        return true;
    }
    DEGITX_CHECK_MSG(expected == self, "EventLoop run from two threads");
    return false;
}

void EventLoop::stop() noexcept {
    // Under the lock, which the destructor takes: run() may return on the flag alone and the
    // loop be destroyed while this thread is still in wake().
    const std::lock_guard lock(post_mutex_);
    stop_requested_.store(true, std::memory_order_release);
    poller_->wake();
}

void EventLoop::post(Task task) {
    // All under the lock: the loop takes the queue under it, so the task cannot run (and, say,
    // resume a coroutine that destroys this loop) before this thread is done with the loop.
    const std::lock_guard lock(post_mutex_);
    posted_.push_back(std::move(task));
    // One wake-up per batch: the loop clears the flag before it takes the queue, so a task
    // pushed after that finds the flag clear and wakes it again.
    if (!wake_pending_.exchange(true, std::memory_order_acq_rel)) {
        poller_->wake();
    }
}

void EventLoop::defer(Task task) {
    assert_loop_thread();
    deferred_.push_back(std::move(task));
}

std::uint64_t EventLoop::token(std::uint32_t slot) const noexcept {
    return (std::uint64_t{watches_[slot].generation} << 32U) | slot;
}

Result<Watch> EventLoop::watch(SocketHandle socket, Interest interest, IoCallback callback) {
    assert_loop_thread();
    if (socket == kInvalidSocket) {
        return Error{Errc::invalid_argument, "watch: invalid socket"};
    }
    DEGITX_CHECK_MSG(static_cast<bool>(callback), "watch: empty callback");
    std::uint32_t index = 0;
    if (!free_watches_.empty()) {
        index = free_watches_.back();
        free_watches_.pop_back();
    } else {
        DEGITX_CHECK_MSG(watches_.size() < kMaxSlots, "too many watches");
        index = static_cast<std::uint32_t>(watches_.size());
        watches_.emplace_back();
    }
    WatchSlot& slot = watches_[index];
    slot.socket = socket;
    slot.interest = Interest::none;
    slot.in_use = true;
    if (Status status = update_registration(slot, index, interest); !status) {
        free_watch(index);
        return std::move(status).error().with_context("watch");
    }
    slot.callback = std::move(callback);
    ++live_watches_;
    return Watch(this, index);
}

Status EventLoop::update_registration(WatchSlot& slot, std::uint32_t index, Interest interest) {
    if (interest == slot.interest) {
        return {};
    }
    // Interest::none leaves the poller: a quiet socket must not keep reporting errors or
    // hang-ups (level-triggered) while its owner has paused it.
    if (interest == Interest::none) {
        poller_->remove(slot.socket, token(index));
    } else if (slot.interest == Interest::none) {
        DEGITX_TRY(poller_->add(slot.socket, token(index), interest));
    } else {
        DEGITX_TRY(poller_->modify(slot.socket, token(index), interest));
    }
    slot.interest = interest;
    return {};
}

void EventLoop::release_watch(std::uint32_t index) noexcept {
    assert_loop_thread();
    WatchSlot& slot = watches_[index];
    if (slot.interest != Interest::none) {
        poller_->remove(slot.socket, token(index));
        slot.interest = Interest::none;
    }
    --live_watches_;
    if (slot.running) {
        slot.release_pending = true; // the callback is on the stack: free it when it returns
    } else {
        free_watch(index);
    }
}

// Pushing to the free list may allocate; failure terminates (§6.3).
// NOLINTNEXTLINE(bugprone-exception-escape)
void EventLoop::free_watch(std::uint32_t index) noexcept {
    WatchSlot& slot = watches_[index];
    slot.callback = nullptr;
    slot.socket = kInvalidSocket;
    slot.in_use = false;
    slot.release_pending = false;
    // A new generation: events still queued for the old registration no longer match.
    ++slot.generation;
    free_watches_.push_back(index);
}

std::size_t EventLoop::dispatch_io(std::size_t count) {
    // Merge reports for one registration (kqueue reports read and write separately; AFD may
    // complete a socket twice in one wait) so each callback runs once per iteration with all
    // its events. O(n): each slot remembers where its report of this batch is.
    ++batch_;
    std::size_t merged = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const detail::PollEvent event = events_[i];
        const std::uint32_t index = slot_of(event.token);
        if (index >= watches_.size()) {
            continue;
        }
        WatchSlot& slot = watches_[index];
        if (!slot.in_use || slot.generation != generation_of(event.token)) {
            continue;
        }
        if (slot.batch == batch_) {
            events_[slot.batch_index].events |= event.events;
        } else {
            slot.batch = batch_;
            slot.batch_index = static_cast<std::uint32_t>(merged);
            events_[merged++] = event;
        }
    }

    std::size_t ran = 0;
    for (std::size_t i = 0; i < merged; ++i) {
        const detail::PollEvent event = events_[i];
        const std::uint32_t index = slot_of(event.token);
        WatchSlot& slot = watches_[index];
        // An earlier callback of this batch may have released or changed this watch.
        if (!slot.in_use || slot.release_pending || slot.generation != generation_of(event.token)) {
            continue;
        }
        const auto bits = static_cast<std::uint8_t>(event.events & accepted(slot.interest));
        if (bits == 0) {
            continue;
        }
        slot.running = true;
        call(slot.callback, IoEvents(bits));
        slot.running = false; // deque element: still valid however many watches were added
        ++ran;
        if (slot.release_pending) {
            free_watch(index);
        }
    }
    return ran;
}

std::uint32_t EventLoop::allocate_timer(TimerCallback callback) {
    DEGITX_CHECK_MSG(static_cast<bool>(callback), "add_timer: empty callback");
    std::uint32_t index = 0;
    if (!free_timers_.empty()) {
        index = free_timers_.back();
        free_timers_.pop_back();
    } else {
        DEGITX_CHECK_MSG(timers_.size() < kMaxSlots, "too many timers");
        index = static_cast<std::uint32_t>(timers_.size());
        timers_.emplace_back();
    }
    TimerSlot& slot = timers_[index];
    slot.callback = std::move(callback);
    slot.in_use = true;
    return index;
}

Timer EventLoop::add_timer(Clock::Duration delay, TimerCallback callback) {
    return add_timer_at(clock_->now() + delay, std::move(callback));
}

Timer EventLoop::add_timer_at(Clock::TimePoint deadline, TimerCallback callback) {
    assert_loop_thread();
    const std::uint32_t index = allocate_timer(std::move(callback));
    schedule_timer(index, deadline);
    ++live_timers_;
    return {this, index};
}

// Allocation failure in the heap terminates (§6.3).
// NOLINTNEXTLINE(bugprone-exception-escape)
void EventLoop::schedule_timer(std::uint32_t index, Clock::TimePoint deadline) noexcept {
    timer_heap_.schedule(index, deadline, timer_sequence_++);
}

void EventLoop::release_timer(std::uint32_t index) noexcept {
    assert_loop_thread();
    timer_heap_.erase(index);
    --live_timers_;
    TimerSlot& slot = timers_[index];
    if (slot.running) {
        slot.release_pending = true;
    } else {
        free_timer(index);
    }
}

// Pushing to the free list may allocate; failure terminates (§6.3).
// NOLINTNEXTLINE(bugprone-exception-escape)
void EventLoop::free_timer(std::uint32_t index) noexcept {
    TimerSlot& slot = timers_[index];
    slot.callback = nullptr;
    slot.in_use = false;
    slot.release_pending = false;
    free_timers_.push_back(index);
}

std::size_t EventLoop::run_timers() {
    if (timer_heap_.empty()) {
        return 0;
    }
    const Clock::TimePoint now = clock_->now();
    // Timers scheduled from here on wait for the next iteration, even if already due: a timer
    // that re-arms itself with no delay must not keep this loop spinning.
    const std::uint64_t first_new = timer_sequence_;
    std::size_t ran = 0;
    while (!timer_heap_.empty()) {
        const detail::TimerHeap::Entry& top = timer_heap_.top();
        if (top.deadline > now || top.sequence >= first_new) {
            break;
        }
        const std::uint32_t index = top.id;
        timer_heap_.pop();
        TimerSlot& slot = timers_[index];
        slot.running = true;
        call(slot.callback);
        slot.running = false;
        ++ran;
        if (slot.release_pending) {
            free_timer(index);
        }
    }
    return ran;
}

std::size_t EventLoop::run_posted() {
    // Clear the flag first (see post()). If it was clear, nothing was posted, or a post is
    // between its push and its wake-up and will be seen next iteration.
    if (!wake_pending_.exchange(false, std::memory_order_acq_rel)) {
        return 0;
    }
    {
        const std::lock_guard lock(post_mutex_);
        running_tasks_.swap(posted_);
    }
    const std::size_t count = running_tasks_.size();
    for (Task& task : running_tasks_) {
        call(task);
    }
    running_tasks_.clear();
    return count;
}

std::size_t EventLoop::run_deferred() {
    if (deferred_.empty()) {
        return 0;
    }
    // Tasks deferred by these run in the next iteration (which then does not wait).
    running_tasks_.swap(deferred_);
    const std::size_t count = running_tasks_.size();
    for (Task& task : running_tasks_) {
        call(task);
    }
    running_tasks_.clear();
    return count;
}

std::chrono::nanoseconds EventLoop::wait_time(std::chrono::nanoseconds max_wait) const {
    if (!deferred_.empty() || stop_requested_.load(std::memory_order_acquire)) {
        return std::chrono::nanoseconds::zero();
    }
    if (timer_heap_.empty()) {
        return max_wait;
    }
    const Clock::TimePoint deadline = timer_heap_.top().deadline;
    const Clock::TimePoint now = clock_->now();
    if (deadline <= now) {
        return std::chrono::nanoseconds::zero();
    }
    if (clock_->is_manual()) {
        return max_wait; // the deadline comes when a test advances the clock, not by waiting
    }
    return std::min<std::chrono::nanoseconds>(max_wait, deadline - now);
}

} // namespace degitx::async
