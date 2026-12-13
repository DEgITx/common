#pragma once

// A thread joined at scope exit, also when a failed ASSERT_* returns early. std::jthread does
// this, but libc++ before 20 (Apple Clang, the NDK) ships it only as an experimental feature.

#include <thread>
#include <type_traits>
#include <utility>

namespace degitx::test {

class JoiningThread {
public:
    template <class Fn>
        requires(!std::is_same_v<std::remove_cvref_t<Fn>, JoiningThread>)
    explicit JoiningThread(Fn&& fn) : thread_(std::forward<Fn>(fn)) {}
    JoiningThread(const JoiningThread&) = delete;
    JoiningThread& operator=(const JoiningThread&) = delete;
    JoiningThread(JoiningThread&&) noexcept = default;
    JoiningThread& operator=(JoiningThread&&) = delete;
    ~JoiningThread() { join(); }

    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    std::thread thread_;
};

} // namespace degitx::test
