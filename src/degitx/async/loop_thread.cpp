#include <degitx/async/loop_thread.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/sys/thread.hpp>

#include <format>
#include <system_error>
#include <utility>

namespace degitx::async {

Result<std::unique_ptr<LoopThread>> LoopThread::create(const LoopThreadOptions& options) {
    DEGITX_TRY_ASSIGN(std::unique_ptr<EventLoop> loop, EventLoop::create(options.loop));
    return std::make_unique<LoopThread>(PrivateTag{}, options.name, std::move(loop));
}

LoopThread::LoopThread(PrivateTag /*tag*/, std::string name, std::unique_ptr<EventLoop> loop)
    : name_(std::move(name)), loop_(std::move(loop)) {}

LoopThread::~LoopThread() {
    static_cast<void>(stop()); // nobody is left to hear of a loop that ended early
}

Status LoopThread::start() {
    if (started()) {
        return Error{Errc::invalid_state, std::format("the thread of loop {} is running", name_)};
    }
    stopping_.store(false, std::memory_order_relaxed);
    try {
        thread_ = std::thread([this] {
            sys::set_current_thread_name(name_);
            result_ = loop_->run();
        });
    } catch (const std::system_error& error) {
        return Error{Errc::resource_exhausted,
                     std::format("starting the thread of loop {}: {}", name_, error.what())};
    }
    return {};
}

Status LoopThread::stop() {
    if (!started()) {
        return {};
    }
    DEGITX_CHECK_MSG(thread_.get_id() != std::this_thread::get_id(),
                     "LoopThread::stop on the loop's own thread");
    stopping_.store(true, std::memory_order_relaxed);
    // Posted, so that everything posted before runs first. If the loop has ended by itself the
    // task is left in the queue; it must not stop the next run, hence the flag.
    loop_->post([this] {
        if (stopping_.load(std::memory_order_relaxed)) {
            loop_->stop();
        }
    });
    thread_.join();
    return std::exchange(result_, Status());
}

} // namespace degitx::async
