// LoopThread: an event loop with its own thread.

#include <degitx/async/loop_thread.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#include "async/sockets.hpp"

namespace degitx::async {
namespace {

using namespace std::chrono_literals;

std::unique_ptr<LoopThread> make_thread() {
    return LoopThread::create({.name = "test-loop"}).value();
}

TEST(LoopThreadTest, RunsPostedTasksOnItsOwnThread) {
    const auto thread = make_thread();
    EXPECT_FALSE(thread->started());
    EXPECT_TRUE(thread->loop().in_loop_thread()) << "the owner's until it starts";
    ASSERT_TRUE(thread->start().has_value());
    EXPECT_TRUE(thread->started());

    std::thread::id ran_on;
    EventLoop* current = nullptr;
    thread->loop().post([&] {
        ran_on = std::this_thread::get_id();
        current = EventLoop::current();
    });
    EXPECT_TRUE(thread->stop().has_value());
    EXPECT_NE(ran_on, std::thread::id{});
    EXPECT_NE(ran_on, std::this_thread::get_id());
    EXPECT_EQ(current, &thread->loop());
    EXPECT_FALSE(thread->started());
    EXPECT_TRUE(thread->loop().in_loop_thread()) << "the owner's again";
}

TEST(LoopThreadTest, StopRunsEverythingPostedBefore) {
    const auto thread = make_thread();
    for (int round = 0; round < 50; ++round) {
        ASSERT_TRUE(thread->start().has_value());
        int ran = 0;
        for (int i = 0; i < 200; ++i) {
            thread->loop().post([&ran] { ++ran; });
        }
        ASSERT_TRUE(thread->stop().has_value());
        ASSERT_EQ(ran, 200) << "round " << round;
    }
}

TEST(LoopThreadTest, TheOwnerSetsUpBeforeAndTearsDownAfter) {
    const auto thread = make_thread();
    test::TcpPair pair = test::make_tcp_pair();
    std::atomic<int> received{0};
    std::atomic<int> fired{0};
    Watch watch = thread->loop()
                      .watch(pair.b.get(), Interest::read,
                             [&](IoEvents) { received += static_cast<int>(test::drain(pair.b)); })
                      .value();
    const Timer timer = thread->loop().add_timer(1ms, [&] { ++fired; });
    ASSERT_TRUE(thread->start().has_value());
    EXPECT_EQ(test::send_some(pair.a, "ping"), 4);
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while ((received < 4 || fired < 1) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_EQ(received, 4);
    EXPECT_EQ(fired, 1);
    ASSERT_TRUE(thread->stop().has_value());
    watch.reset(); // on this thread: the loop is not running
}

TEST(LoopThreadTest, StartsAgainAfterStop) {
    const auto thread = make_thread();
    EXPECT_TRUE(thread->stop().has_value()) << "nothing to stop";
    ASSERT_TRUE(thread->start().has_value());
    EXPECT_EQ(thread->start().error(), Errc::invalid_state);
    ASSERT_TRUE(thread->stop().has_value());

    int ran = 0;
    thread->loop().post([&ran] { ++ran; }); // waits for the next start
    ASSERT_TRUE(thread->start().has_value());
    ASSERT_TRUE(thread->stop().has_value());
    EXPECT_EQ(ran, 1);
}

TEST(LoopThreadTest, ALoopThatEndedByItselfStartsAgain) {
    const auto thread = make_thread();
    ASSERT_TRUE(thread->start().has_value());
    std::atomic<bool> ended{false};
    thread->loop().post([&] {
        thread->loop().stop();
        ended = true;
    });
    while (!ended) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(5ms); // most likely past run(), so stop() finds nobody to run it
    ASSERT_TRUE(thread->stop().has_value());

    // What stop() could not deliver then must not end the new run.
    ASSERT_TRUE(thread->start().has_value());
    std::atomic<int> ran{0};
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    for (int i = 1; i <= 3; ++i) {
        std::this_thread::sleep_for(2ms);
        thread->loop().post([&ran] { ++ran; });
        while (ran < i && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        ASSERT_EQ(ran, i);
    }
    ASSERT_TRUE(thread->stop().has_value());
}

TEST(LoopThreadTest, DestructionStops) {
    std::vector<std::unique_ptr<LoopThread>> loops; // a group of loops
    std::atomic<int> ran{0};
    for (int i = 0; i < 4; ++i) {
        loops.push_back(make_thread());
        ASSERT_TRUE(loops.back()->start().has_value());
        loops.back()->loop().post([&ran] { ++ran; });
    }
    loops.clear();
    EXPECT_EQ(ran, 4);
}

TEST(LoopThreadTest, ReportsALoopThatCannotBeCreated) {
#if defined(_WIN32)
    EXPECT_EQ(LoopThread::create({.loop = {.backend = EventLoopOptions::Backend::poll}}).error(),
              Errc::unsupported);
#else
    GTEST_SKIP() << "every backend works here";
#endif
}

TEST(LoopThreadDeathTest, CannotStopItself) {
    const auto stop_itself = [] {
        const auto thread = make_thread();
        static_cast<void>(thread->start());
        thread->loop().post([&] { static_cast<void>(thread->stop()); });
        std::this_thread::sleep_for(10s);
    };
    EXPECT_DEATH_IF_SUPPORTED(stop_itself(), "own thread");
}

} // namespace
} // namespace degitx::async
