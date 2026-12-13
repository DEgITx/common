#pragma once

// Runs a test once per event loop backend: native everywhere, poll(2) too on POSIX.

#include <degitx/async/event_loop.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <ostream>
#include <string>
#include <vector>

namespace degitx::async::test {

using Backend = EventLoopOptions::Backend;

inline std::vector<Backend> backends() {
#if defined(_WIN32)
    return {Backend::native};
#else
    return {Backend::native, Backend::poll};
#endif
}

inline std::string backend_name(const ::testing::TestParamInfo<Backend>& info) {
    return info.param == Backend::native ? "native" : "poll";
}

} // namespace degitx::async::test

namespace degitx::async {

// Test names and messages show the backend, not "1-byte object <00>".
inline void PrintTo(EventLoopOptions::Backend backend, std::ostream* out) {
    *out << (backend == EventLoopOptions::Backend::native ? "native" : "poll");
}

} // namespace degitx::async

namespace degitx::async::test {

class LoopTest : public ::testing::TestWithParam<Backend> {
protected:
    std::unique_ptr<EventLoop> make_loop(Clock* clock = nullptr) const {
        auto loop = EventLoop::create({.backend = GetParam(), .clock = clock});
        EXPECT_TRUE(loop.has_value()) << loop.error().message();
        return loop ? *std::move(loop) : nullptr;
    }
};

} // namespace degitx::async::test
