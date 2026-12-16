// Readiness: tasks waiting for real loopback sockets, on every backend.

#include <degitx/async/readiness.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "async/loop_fixture.hpp"
#include "async/sockets.hpp"
#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

class ReadinessTest : public LoopTest {};

INSTANTIATE_TEST_SUITE_P(Backends, ReadinessTest, ::testing::ValuesIn(backends()), backend_name);

Task<void> wait_once(Readiness* io, Interest direction, std::optional<Result<IoEvents>>* out,
                     bool* done) {
    out->emplace(co_await io->wait(direction));
    *done = true;
}

TEST_P(ReadinessTest, ReadableAfterThePeerSends) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> io = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(io.has_value()) << io.error().message();
    EXPECT_EQ(io->socket(), pair.a.get());
    std::optional<Result<IoEvents>> events;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&*io, Interest::read, &events, &done));
    pump(*loop);
    EXPECT_FALSE(done) << "nothing to read yet";
    ASSERT_EQ(send_some(pair.b, "ping"), 4);
    ASSERT_TRUE(run_until(*loop, done));
    ASSERT_TRUE(events->has_value());
    EXPECT_TRUE((*events)->readable());
    EXPECT_EQ(drain(pair.a), 4U);
}

TEST_P(ReadinessTest, WritableAtOnce) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> io = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(io.has_value());
    std::optional<Result<IoEvents>> events;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&*io, Interest::write, &events, &done));
    ASSERT_TRUE(run_until(*loop, done));
    ASSERT_TRUE(events->has_value());
    EXPECT_TRUE((*events)->writable());
}

TEST_P(ReadinessTest, ReaderAndWriterWaitTogether) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> io = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(io.has_value());
    std::optional<Result<IoEvents>> read_events;
    std::optional<Result<IoEvents>> write_events;
    bool read_done = false;
    bool write_done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&*io, Interest::read, &read_events, &read_done));
    scope.spawn(wait_once(&*io, Interest::write, &write_events, &write_done));
    ASSERT_TRUE(run_until(*loop, write_done));
    EXPECT_FALSE(read_done);
    ASSERT_EQ(send_some(pair.b, "x"), 1);
    ASSERT_TRUE(run_until(*loop, read_done));
    EXPECT_TRUE((*read_events)->readable());
}

TEST_P(ReadinessTest, CancellationEndsTheWait) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> io = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(io.has_value());
    std::optional<Result<IoEvents>> events;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&*io, Interest::read, &events, &done));
    pump(*loop);
    scope.request_stop();
    pump(*loop);
    ASSERT_TRUE(done);
    EXPECT_EQ(*events, Errc::cancelled);
    // The direction is free again.
    done = false;
    TaskScope again(*loop);
    again.spawn(wait_once(&*io, Interest::read, &events, &done));
    ASSERT_EQ(send_some(pair.b, "y"), 1);
    ASSERT_TRUE(run_until(*loop, done));
    EXPECT_TRUE((*events)->readable());
}

TEST_P(ReadinessTest, PeerCloseEndsTheWait) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> io = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(io.has_value());
    std::optional<Result<IoEvents>> events;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&*io, Interest::read, &events, &done));
    pump(*loop);
    pair.b.close();
    ASSERT_TRUE(run_until(*loop, done));
    ASSERT_TRUE(events->has_value());
    EXPECT_TRUE((*events)->readable() || (*events)->hangup());
}

// Reads `count` messages of one byte, answering each, through the Readiness only.
Task<void> echo(Readiness* io, const Socket* socket, int count, int* answered) {
    std::array<char, 16> buffer{};
    while (*answered < count) {
        const std::ptrdiff_t got = receive_some(*socket, buffer);
        if (got <= 0) {
            DEGITX_CHECK((co_await io->readable()).has_value());
            continue;
        }
        DEGITX_CHECK(send_some(*socket, std::string_view(buffer.data(), 1)) == 1);
        ++*answered;
    }
}

Task<void> ping(Readiness* io, const Socket* socket, int count, int* received, bool* done) {
    std::array<char, 16> buffer{};
    for (int i = 0; i < count; ++i) {
        DEGITX_CHECK(send_some(*socket, "p") == 1);
        while (true) {
            const std::ptrdiff_t got = receive_some(*socket, buffer);
            if (got > 0) {
                ++*received;
                break;
            }
            DEGITX_CHECK((co_await io->readable()).has_value());
        }
    }
    *done = true;
}

TEST_P(ReadinessTest, PingPong) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> a = Readiness::create(*loop, pair.a.get());
    Result<Readiness> b = Readiness::create(*loop, pair.b.get());
    ASSERT_TRUE(a.has_value() && b.has_value());
    constexpr int kMessages = 1000;
    int answered = 0;
    int received = 0;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(echo(&*b, &pair.b, kMessages, &answered));
    scope.spawn(ping(&*a, &pair.a, kMessages, &received, &done));
    ASSERT_TRUE(run_until(*loop, done));
    pump(*loop);
    EXPECT_EQ(received, kMessages);
    EXPECT_EQ(answered, kMessages);
    EXPECT_EQ(scope.size(), 0U);
}

TEST_P(ReadinessTest, AnUnwatchedReadyDirectionIsDroppedAfterOneReport) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> io = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(io.has_value());
    std::optional<Result<IoEvents>> events;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&*io, Interest::read, &events, &done));
    ASSERT_EQ(send_some(pair.b, "data"), 4);
    ASSERT_TRUE(run_until(*loop, done));
    pump(*loop);
    // The data stays unread and nobody waits: at most one more report, then the loop is quiet
    // (level-triggered, so it would spin if the registration were kept).
    std::size_t reports = 0;
    for (int i = 0; i < 5; ++i) {
        const Result<std::size_t> ran = loop->run_once(10ms);
        ASSERT_TRUE(ran.has_value());
        reports += *ran;
    }
    EXPECT_LE(reports, 1U);
}

TEST_P(ReadinessTest, MovedReadinessKeepsWorking) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    TcpPair pair = make_tcp_pair();
    Result<Readiness> created = Readiness::create(*loop, pair.a.get());
    ASSERT_TRUE(created.has_value());
    Readiness io = std::move(*created);
    EXPECT_TRUE(io.active());
    std::optional<Result<IoEvents>> events;
    bool done = false;
    TaskScope scope(*loop);
    scope.spawn(wait_once(&io, Interest::read, &events, &done));
    pump(*loop);
    Readiness moved = std::move(io); // while a task waits
    ASSERT_EQ(send_some(pair.b, "m"), 1);
    ASSERT_TRUE(run_until(*loop, done));
    EXPECT_TRUE((*events)->readable());
    moved.reset();
    EXPECT_FALSE(moved.active());
    EXPECT_EQ(moved.socket(), kInvalidSocket);
}

TEST_P(ReadinessTest, TwoReadersFail) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            auto loop = make_loop();
            TcpPair pair = make_tcp_pair();
            Result<Readiness> io = Readiness::create(*loop, pair.a.get());
            std::optional<Result<IoEvents>> a;
            std::optional<Result<IoEvents>> b;
            bool done = false;
            TaskScope scope(*loop);
            scope.spawn(wait_once(&*io, Interest::read, &a, &done));
            scope.spawn(wait_once(&*io, Interest::read, &b, &done));
            pump(*loop);
        },
        "same direction");
}

} // namespace
} // namespace degitx::async::test
