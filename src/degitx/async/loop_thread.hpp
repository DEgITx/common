#pragma once

// LoopThread: an event loop and the thread that runs it.
//
//   DEGITX_TRY_ASSIGN(std::unique_ptr<async::LoopThread> network,
//                     async::LoopThread::create({.name = "network"}));
//   DEGITX_TRY_ASSIGN(listener_, net::TcpListener::listen(network->loop(), address));
//   DEGITX_TRY(network->start());
//   network->loop().post([this] { ... });      // from any thread
//   ...
//   network->loop().post([this] { listener_.close(); });
//   DEGITX_TRY(network->stop());               // runs what was posted, then joins
//
// Several loops are a vector of these.
//
// Threads: before start() and after stop() the loop belongs to the owner, who may set up and tear
// down sockets, watches and timers on it directly. In between it belongs to its thread: from
// outside only post() works. start(), stop() and destruction are for one owner at a time.

#include <degitx/async/event_loop.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <atomic>
#include <memory>
#include <string>
#include <thread>

namespace degitx::async {

struct LoopThreadOptions {
    // The thread's name (sys::set_current_thread_name; Linux keeps 15 bytes).
    std::string name = "degitx-loop";
    EventLoopOptions loop = {};
};

class LoopThread {
    struct PrivateTag {};

public:
    // Creates the loop; the thread starts with start(). EventLoop::create() errors.
    [[nodiscard]] DEGITX_API static Result<std::unique_ptr<LoopThread>>
    create(const LoopThreadOptions& options = {});

    LoopThread(const LoopThread&) = delete;
    LoopThread& operator=(const LoopThread&) = delete;
    LoopThread(LoopThread&&) = delete;
    LoopThread& operator=(LoopThread&&) = delete;
    // For create() only (the tag is private).
    DEGITX_API LoopThread(PrivateTag tag, std::string name, std::unique_ptr<EventLoop> loop);

    // stop(), then destroys the loop: its watches and timers must be gone (see ~EventLoop).
    DEGITX_API ~LoopThread();

    [[nodiscard]] EventLoop& loop() const noexcept { return *loop_; }

    // Starts the thread. Errc::invalid_state if it was started already, Errc::resource_exhausted
    // if the OS has no thread to give. A stopped LoopThread may be started again.
    [[nodiscard]] DEGITX_API Status start();

    // Runs the tasks posted before this call, then ends the loop and joins its thread. Tasks
    // posted later wait for the next start(), or are destroyed with the loop. Returns the error
    // if waiting for events failed and ended the loop early. Nothing happens if the thread is not
    // running. Not from the loop's own thread (DEGITX_CHECK).
    DEGITX_API Status stop();

    [[nodiscard]] bool started() const noexcept { return thread_.joinable(); }

private:
    std::string name_;
    std::unique_ptr<EventLoop> loop_;
    std::thread thread_;
    Status result_; // of run(); written by the thread, read after the join
    std::atomic<bool> stopping_{false};
};

} // namespace degitx::async
