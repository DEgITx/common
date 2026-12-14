// EventLoop with real loopback sockets: readiness semantics on every backend.

#include <degitx/async/event_loop.hpp>
#include <degitx/sys/file.hpp>

#include <gtest/gtest.h>
#include <support/temp_dir.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "async/loop_fixture.hpp"
#include "async/sockets.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

class IoTest : public LoopTest {
protected:
    // Runs iterations until `done` or two seconds pass.
    template <class Predicate>
    void run_until(EventLoop& loop, Predicate done) {
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(loop.run_once(50ms).has_value());
        }
        ASSERT_TRUE(done()) << "timed out";
    }
};

INSTANTIATE_TEST_SUITE_P(Backends, IoTest, ::testing::ValuesIn(backends()), backend_name);

TEST_P(IoTest, ReadableIsLevelTriggered) {
    auto loop = make_loop();
    TcpPair pair = make_tcp_pair();
    std::vector<IoEvents> seen;
    Result<Watch> watch =
        loop->watch(pair.b.get(), Interest::read, [&](IoEvents events) { seen.push_back(events); });
    ASSERT_TRUE(watch.has_value()) << watch.error().message();
    EXPECT_EQ(watch->interest(), Interest::read);
    EXPECT_EQ(watch->socket(), pair.b.get());

    EXPECT_EQ(loop->run_once(0s), 0U); // nothing to read yet
    ASSERT_EQ(send_some(pair.a, "hello world"), 11);
    run_until(*loop, [&] { return !seen.empty(); });
    EXPECT_TRUE(seen.back().readable());
    EXPECT_FALSE(seen.back().writable());

    // Read part of it: still readable, so reported again.
    std::array<char, 5> part{};
    ASSERT_EQ(receive_some(pair.b, part), 5);
    seen.clear();
    run_until(*loop, [&] { return !seen.empty(); });
    // Read the rest: quiet.
    EXPECT_EQ(drain(pair.b), 6U);
    ASSERT_TRUE(loop->run_once(10ms).has_value());
    seen.clear();
    EXPECT_EQ(loop->run_once(20ms), 0U);
    EXPECT_TRUE(seen.empty());
}

TEST_P(IoTest, OneReportPerMessage) {
    // The AFD backend must re-poll only after the loop has read; otherwise every message costs
    // a second, empty report (librats measured 2.00 reports per message before the fix).
    auto loop = make_loop();
    TcpPair pair = make_tcp_pair();
    int reports = 0;
    int empty_reports = 0;
    Result<Watch> watch = loop->watch(pair.b.get(), Interest::read, [&](IoEvents) {
        ++reports;
        if (drain(pair.b) == 0) {
            ++empty_reports;
        }
    });
    ASSERT_TRUE(watch.has_value());
    constexpr int kMessages = 50;
    for (int i = 0; i < kMessages; ++i) {
        ASSERT_EQ(send_some(pair.a, "message"), 7);
        const int before = reports;
        run_until(*loop, [&] { return reports > before; });
        EXPECT_EQ(loop->run_once(0s), 0U); // drained: no further report
    }
    EXPECT_EQ(reports, kMessages);
    EXPECT_EQ(empty_reports, 0);
}

TEST_P(IoTest, WritableAndInterestChanges) {
    auto loop = make_loop();
    TcpPair pair = make_tcp_pair();
    std::vector<IoEvents> seen;
    Result<Watch> watch = loop->watch(pair.a.get(), Interest::read_write,
                                      [&](IoEvents events) { seen.push_back(events); });
    ASSERT_TRUE(watch.has_value());
    run_until(*loop, [&] { return !seen.empty(); });
    EXPECT_TRUE(seen.back().writable());
    EXPECT_FALSE(seen.back().readable());

    // Writable stays reported while watched (level-triggered)...
    seen.clear();
    run_until(*loop, [&] { return !seen.empty(); });
    // ...and stops once write interest is dropped.
    ASSERT_TRUE(watch->set_interest(Interest::read).has_value());
    ASSERT_TRUE(loop->run_once(0s).has_value());
    seen.clear();
    EXPECT_EQ(loop->run_once(20ms), 0U);

    // Interest::none: quiet even with data waiting; read interest brings it back.
    ASSERT_EQ(send_some(pair.b, "x"), 1);
    ASSERT_TRUE(watch->set_interest(Interest::none).has_value());
    EXPECT_EQ(loop->run_once(30ms), 0U);
    ASSERT_TRUE(watch->set_interest(Interest::read).has_value());
    run_until(*loop, [&] { return !seen.empty(); });
    EXPECT_TRUE(seen.back().readable());
}

TEST_P(IoTest, PeerCloseIsReadableEndOfStream) {
    auto loop = make_loop();
    TcpPair pair = make_tcp_pair();
    std::optional<IoEvents> seen;
    Result<Watch> watch =
        loop->watch(pair.b.get(), Interest::read, [&](IoEvents events) { seen = events; });
    ASSERT_TRUE(watch.has_value());
    ASSERT_EQ(send_some(pair.a, "last words"), 10);
    pair.a.close();
    run_until(*loop, [&] { return seen.has_value(); });
    EXPECT_TRUE(seen->readable());
    std::size_t received = drain(pair.b); // the data before the end is still there
    // The data can be reported before the FIN arrives (poll on macOS in CI): then the read
    // would block, and the end of stream comes with a later report.
    std::array<char, 8> buffer{};
    for (int reports = 0; receive_some(pair.b, buffer) != 0 && reports < 10; ++reports) {
        seen.reset();
        run_until(*loop, [&] { return seen.has_value(); });
        received += drain(pair.b);
    }
    EXPECT_EQ(received, 10U);
    EXPECT_EQ(receive_some(pair.b, buffer), 0); // then the end of stream
}

TEST_P(IoTest, ResetIsReported) {
    auto loop = make_loop();
    TcpPair pair = make_tcp_pair();
    std::optional<IoEvents> seen;
    Result<Watch> watch =
        loop->watch(pair.b.get(), Interest::read, [&](IoEvents events) { seen = events; });
    ASSERT_TRUE(watch.has_value());
    close_with_reset(pair.a);
    run_until(*loop, [&] { return seen.has_value(); });
    // Every backend says readable (the read reports the reset); most add error or hang-up.
    EXPECT_TRUE(seen->readable() || seen->error() || seen->hangup());
    std::array<char, 8> buffer{};
    EXPECT_EQ(receive_some(pair.b, buffer), -2);
}

TEST_P(IoTest, ListenerAndConnect) {
    auto loop = make_loop();
    std::uint16_t port = 0;
    Socket listener = make_listener(port);
    bool acceptable = false;
    Result<Watch> accept_watch = loop->watch(
        listener.get(), Interest::read, [&](IoEvents events) { acceptable = events.readable(); });
    ASSERT_TRUE(accept_watch.has_value());
    EXPECT_EQ(loop->run_once(0s), 0U);

    Socket client = start_connect(port);
    std::optional<IoEvents> connected;
    Result<Watch> connect_watch =
        loop->watch(client.get(), Interest::write, [&](IoEvents events) { connected = events; });
    ASSERT_TRUE(connect_watch.has_value());
    run_until(*loop, [&] { return acceptable && connected.has_value(); });
    EXPECT_TRUE(connected->writable());
    EXPECT_FALSE(connected->error());
    EXPECT_EQ(pending_error(client), 0);
    Socket server = accept_one(listener);
    EXPECT_TRUE(server.valid());
}

TEST_P(IoTest, RefusedConnectIsAnError) {
    auto loop = make_loop();
    std::uint16_t port = 0;
    {
        const Socket closed = make_listener(port); // a port nobody listens on any more
    }
    Socket client = start_connect(port);
    std::optional<IoEvents> seen;
    Result<Watch> watch =
        loop->watch(client.get(), Interest::write, [&](IoEvents events) { seen = events; });
    ASSERT_TRUE(watch.has_value());
    // Windows retries a refused loopback connect for about two seconds.
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!seen && std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(loop->run_once(100ms).has_value());
    }
    ASSERT_TRUE(seen.has_value());
    EXPECT_TRUE(seen->error() || seen->hangup()) << int{seen->bits()};
    EXPECT_NE(pending_error(client), 0);
}

TEST_P(IoTest, DatagramsAreReadable) {
    auto loop = make_loop();
    std::uint16_t port = 0;
    Socket receiver = make_udp(port);
    std::uint16_t sender_port = 0;
    Socket sender = make_udp(sender_port);
    int reports = 0;
    Result<Watch> watch = loop->watch(receiver.get(), Interest::read, [&](IoEvents events) {
        EXPECT_TRUE(events.readable());
        ++reports;
        drain(receiver);
    });
    ASSERT_TRUE(watch.has_value());
    ASSERT_TRUE(send_datagram(sender, port, "datagram"));
    run_until(*loop, [&] { return reports == 1; });
    EXPECT_EQ(loop->run_once(20ms), 0U);
}

TEST_P(IoTest, ManySocketsReportExactlyTheReadyOnes) {
    constexpr std::size_t kPairs = 100;
    auto loop = make_loop();
    std::vector<TcpPair> pairs;
    std::vector<Watch> watches;
    std::vector<int> hits(kPairs, 0);
    for (std::size_t i = 0; i < kPairs; ++i) {
        pairs.push_back(make_tcp_pair());
        Result<Watch> watch = loop->watch(pairs[i].b.get(), Interest::read, [&, i](IoEvents) {
            ++hits[i];
            drain(pairs[i].b);
        });
        ASSERT_TRUE(watch.has_value());
        watches.push_back(*std::move(watch));
    }
    std::size_t expected = 0;
    for (std::size_t i = 0; i < kPairs; i += 7) {
        ASSERT_EQ(send_some(pairs[i].a, "ping"), 4);
        ++expected;
    }
    run_until(*loop, [&] {
        return static_cast<std::size_t>(std::count(hits.begin(), hits.end(), 1)) == expected;
    });
    for (std::size_t i = 0; i < kPairs; ++i) {
        EXPECT_EQ(hits[i], i % 7 == 0 ? 1 : 0) << i;
    }
    watches.clear();
}

TEST_P(IoTest, CallbacksMayReleaseWatchesOfTheSameBatch) {
    auto loop = make_loop();
    TcpPair first = make_tcp_pair();
    TcpPair second = make_tcp_pair();
    TcpPair third = make_tcp_pair();
    std::optional<Watch> watch_first;
    std::optional<Watch> watch_second;
    std::optional<Watch> replacement;
    int first_calls = 0;
    int second_calls = 0;
    int replacement_calls = 0;
    // Whichever runs first releases the other (and itself), then registers a new watch, which
    // may reuse a freed slot: neither the released one nor the new one may see the old event.
    const auto react = [&](int& calls) {
        ++calls;
        watch_first.reset();
        watch_second.reset();
        Result<Watch> fresh =
            loop->watch(third.b.get(), Interest::read, [&](IoEvents) { ++replacement_calls; });
        ASSERT_TRUE(fresh.has_value());
        replacement = *std::move(fresh);
    };
    watch_first =
        *loop->watch(first.b.get(), Interest::read, [&](IoEvents) { react(first_calls); });
    watch_second =
        *loop->watch(second.b.get(), Interest::read, [&](IoEvents) { react(second_calls); });
    ASSERT_EQ(send_some(first.a, "1"), 1);
    ASSERT_EQ(send_some(second.a, "2"), 1);
    std::this_thread::sleep_for(20ms); // let both arrive, so one wait sees both
    run_until(*loop, [&] { return first_calls + second_calls > 0; });
    EXPECT_EQ(first_calls + second_calls, 1);
    EXPECT_EQ(replacement_calls, 0);
    ASSERT_TRUE(loop->run_once(20ms).has_value());
    EXPECT_EQ(first_calls + second_calls, 1);
    EXPECT_EQ(replacement_calls, 0); // third has no data
}

TEST_P(IoTest, MovedWatchKeepsWorking) {
    auto loop = make_loop();
    TcpPair pair = make_tcp_pair();
    int calls = 0;
    Watch moved;
    {
        Result<Watch> watch = loop->watch(pair.b.get(), Interest::read, [&](IoEvents) {
            ++calls;
            drain(pair.b);
        });
        ASSERT_TRUE(watch.has_value());
        moved = *std::move(watch);
    }
    EXPECT_TRUE(moved.active());
    ASSERT_EQ(send_some(pair.a, "x"), 1);
    run_until(*loop, [&] { return calls == 1; });
    moved.reset();
    EXPECT_FALSE(moved.active());
    ASSERT_EQ(send_some(pair.a, "y"), 1);
    EXPECT_EQ(loop->run_once(30ms), 0U);
}

TEST_P(IoTest, RejectsWhatCannotBeWatched) {
    auto loop = make_loop();
    Result<Watch> invalid = loop->watch(kInvalidSocket, Interest::read, [](IoEvents) {});
    ASSERT_FALSE(invalid.has_value());
    EXPECT_EQ(invalid.error(), Errc::invalid_argument);
#if defined(_WIN32) || defined(__linux__)
    if (GetParam() == Backend::native) {
        // AFD polls sockets only; epoll refuses regular files.
        const degitx::test::TempDir dir;
        Result<sys::File> file = sys::File::open(dir.file("plain"), sys::OpenMode::write);
        ASSERT_TRUE(file.has_value()) << file.error().message();
        Result<Watch> watch = loop->watch(static_cast<SocketHandle>(file->native_handle()),
                                          Interest::read, [](IoEvents) {});
        EXPECT_FALSE(watch.has_value());
    }
#endif
}

} // namespace
} // namespace degitx::async::test
