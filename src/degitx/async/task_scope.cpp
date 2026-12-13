#include <degitx/async/task_scope.hpp>
#include <degitx/core/assert.hpp>

#include <utility>

namespace degitx::async {

TaskScope::TaskScope(EventLoop& loop, StopToken parent) noexcept : loop_(&loop) {
    parent_link_.attach(
        parent,
        [](void* context) noexcept { static_cast<TaskScope*>(context)->source_.request_stop(); },
        this);
}

TaskScope::~TaskScope() {
    DEGITX_CHECK_MSG(live_ == 0, "TaskScope destroyed with {} task(s) still running", live_);
}

void TaskScope::spawn(Task<void> task) {
    DEGITX_CHECK_MSG(task.valid(), "TaskScope::spawn of an empty Task");
    // The scope owns the frame from now on; it is destroyed when the task finishes.
    const auto handle = detail::TaskAccess::release(task);
    handle.promise().bind(*loop_, source_.token());
    handle.promise().set_completion(&on_task_done, this, /*detached=*/true);
    ++live_;
    loop_->defer([handle] { handle.resume(); });
}

std::coroutine_handle<> TaskScope::on_task_done(void* context,
                                                std::coroutine_handle<> /*done*/) noexcept {
    // The task's frame is destroyed by its final awaiter (detached).
    auto& self = *static_cast<TaskScope*>(context);
    --self.live_;
    if (self.live_ == 0) {
        return std::exchange(self.joiner_, {});
    }
    return {};
}

void TaskScope::set_joiner(std::coroutine_handle<> joiner) noexcept {
    DEGITX_CHECK_MSG(!joiner_, "TaskScope::join awaited by two tasks at once");
    joiner_ = joiner;
}

} // namespace degitx::async
