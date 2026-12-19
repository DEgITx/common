// The net sockets driven by callbacks (watch, start_connect), on every event loop backend.

#include <degitx/async/task.hpp>
#include <degitx/async/when.hpp>
#include <degitx/net/tcp.hpp>
#include <degitx/net/udp.hpp>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "async/loop_fixture.hpp"
#include "async/sockets.hpp"

namespace degitx::net {
namespace {

using namespace std::chrono_literals;
using async::Interest;
using async::IoEvents;
using async::Task;

class CallbackTest : public async::test::LoopTest {};

INSTANTIATE_TEST_SUITE_P(Backends, CallbackTest, ::testing::ValuesIn(async::test::backends()),
                         async::test::backend_name);

const Address kLoopbackAnyPort{.ip = IpAddress::loopback(IpFamily::v4), .port = 0};

std::span<const std::byte> bytes(std::string_view text) {
    return std::as_bytes(std::span(text));
}

// Runs the loop until `done()`, for ten seconds at most.
template <class Done>
[[nodiscard]] bool run_until(async::EventLoop& loop, Done done) {
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline || !loop.run_once(100ms)) {
            return false;
        }
    }
    return true;
}

// Runs the loop for long enough to see a report that should not come.
void run_for(async::EventLoop& loop, std::chrono::milliseconds time) {
    const auto deadline = std::chrono::steady_clock::now() + time;
    while (std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(loop.run_once(5ms).has_value());
    }
}

// Appends what `socket` has now to `out`; false at the end of the stream or on an error.
bool read_into(TcpSocket& socket, std::string& out) {
    while (true) {
        std::array<std::byte, 16> buffer{};
        const Result<IoResult> read = socket.try_read_some(buffer);
        if (!read || (read->bytes == 0 && !read->would_block)) {
            return false;
        }
        if (read->would_block) {
            return true;
        }
        out.append(reinterpret_cast<const char*>(buffer.data()), read->bytes);
    }
}

struct Pair {
    TcpSocket a;
    TcpSocket b;
};

Pair make_pair(async::EventLoop& loop) {
    async::test::TcpPair raw = async::test::make_tcp_pair();
    return {.a = TcpSocket::adopt(loop, raw.a.release()).value(),
            .b = TcpSocket::adopt(loop, raw.b.release()).value()};
}

Task<Result<std::string>> read_one(TcpSocket* socket) {
    std::array<std::byte, 64> buffer{};
    DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await socket->read_some(buffer));
    co_return std::string(reinterpret_cast<const char*>(buffer.data()), n);
}

TEST_P(CallbackTest, ConnectsAcceptsAndEchoes) {
    const auto loop = make_loop();
    TcpListener listener = TcpListener::listen(*loop, kLoopbackAnyPort).value();
    std::optional<TcpSocket> server;
    std::string served;
    ASSERT_TRUE(listener
                    .watch(Interest::read,
                           [&](IoEvents events) {
                               EXPECT_TRUE(events.readable());
                               Result<std::optional<TcpSocket>> accepted = listener.try_accept();
                               ASSERT_TRUE(accepted.has_value());
                               if (!accepted->has_value()) {
                                   return;
                               }
                               server = std::move(*accepted);
                               ASSERT_TRUE(server
                                               ->watch(Interest::read,
                                                       [&](IoEvents) {
                                                           std::string data;
                                                           read_into(*server, data);
                                                           served += data;
                                                           EXPECT_TRUE(
                                                               server->try_write_some(bytes(data)));
                                                       })
                                               .has_value());
                           })
                    .has_value());

    TcpSocket client = TcpSocket::start_connect(*loop, listener.local_address().value()).value();
    EXPECT_TRUE(client.set_no_delay(true).has_value()); // options may be set at once
    std::string echoed;
    int connects = 0;
    ASSERT_TRUE(client
                    .watch(Interest::write,
                           [&](IoEvents events) {
                               ++connects;
                               const Status connected = client.finish_connect(events);
                               ASSERT_TRUE(connected.has_value()) << connected.error().message();
                               EXPECT_TRUE(client.try_write_some(bytes("hello")).has_value());
                               // Replaces the callback that is running.
                               ASSERT_TRUE(client
                                               .watch(Interest::read,
                                                      [&](IoEvents) { read_into(client, echoed); })
                                               .has_value());
                           })
                    .has_value());
    ASSERT_TRUE(run_until(*loop, [&] { return echoed == "hello"; })) << echoed;
    EXPECT_EQ(served, "hello");
    EXPECT_EQ(connects, 1);
}

TEST_P(CallbackTest, RefusedConnectIsReported) {
    const auto loop = make_loop();
    Address target;
    {
        const TcpListener listener = TcpListener::listen(*loop, kLoopbackAnyPort).value();
        target = listener.local_address().value();
    }
    TcpSocket client = TcpSocket::start_connect(*loop, target).value();
    std::optional<Status> outcome;
    ASSERT_TRUE(client
                    .watch(Interest::write,
                           [&](IoEvents events) {
                               outcome = client.finish_connect(events);
                               client.close(); // from its own callback
                           })
                    .has_value());
    ASSERT_TRUE(run_until(*loop, [&] { return outcome.has_value(); }));
    const Status refused = outcome.value_or(Status());
    EXPECT_EQ(refused, Errc::connection_refused);
    EXPECT_FALSE(client.is_open());
}

TEST_P(CallbackTest, InterestCanBeChangedAndPaused) {
    const auto loop = make_loop();
    Pair pair = make_pair(*loop);
    int readable = 0;
    int writable = 0;
    ASSERT_TRUE(pair.b
                    .watch(Interest::read,
                           [&](IoEvents events) {
                               readable += events.readable() ? 1 : 0;
                               writable += events.writable() ? 1 : 0;
                           })
                    .has_value());
    ASSERT_TRUE(pair.a.try_write_some(bytes("x")).has_value());
    // Level-triggered: reported as long as nobody reads it.
    ASSERT_TRUE(run_until(*loop, [&] { return readable >= 3; }));
    EXPECT_EQ(writable, 0);

    ASSERT_TRUE(pair.b.set_interest(Interest::none).has_value());
    ASSERT_TRUE(loop->run_once(0s).has_value());
    const int before = readable;
    run_for(*loop, 30ms);
    EXPECT_EQ(readable, before);

    ASSERT_TRUE(pair.b.set_interest(Interest::read_write).has_value());
    ASSERT_TRUE(run_until(*loop, [&] { return readable > before && writable > 0; }));

    pair.b.unwatch();
    const int total = readable + writable;
    run_for(*loop, 30ms);
    EXPECT_EQ(readable + writable, total);
}

TEST_P(CallbackTest, TasksAndCallbacksTakeTurnsOnOneSocket) {
    const auto loop = make_loop();
    Pair pair = make_pair(*loop);
    for (int round = 0; round < 3; ++round) {
        // The task's wait leaves a registration behind, which the watch must take over.
        auto [read, sent] = async::sync_wait(
            *loop, async::when_all(read_one(&pair.b), pair.a.write_all("for a task")));
        ASSERT_TRUE(sent.has_value());
        EXPECT_EQ(read.value(), "for a task");

        std::string seen;
        ASSERT_TRUE(
            pair.b.watch(Interest::read, [&](IoEvents) { read_into(pair.b, seen); }).has_value());
        ASSERT_TRUE(pair.a.try_write_some(bytes("for a callback")).has_value());
        ASSERT_TRUE(run_until(*loop, [&] { return seen == "for a callback"; })) << seen;
        pair.b.unwatch();
    }
}

TEST_P(CallbackTest, TheWatchMovesWithTheSocket) {
    const auto loop = make_loop();
    Pair pair = make_pair(*loop);
    auto seen = std::make_shared<std::string>(); // freed with the callback
    TcpSocket moved;
    ASSERT_TRUE(pair.b.watch(Interest::read, [&moved, seen](IoEvents) { read_into(moved, *seen); })
                    .has_value());
    moved = std::move(pair.b);
    ASSERT_TRUE(pair.a.try_write_some(bytes("after the move")).has_value());
    ASSERT_TRUE(run_until(*loop, [&] { return *seen == "after the move"; })) << *seen;
    EXPECT_EQ(seen.use_count(), 2);
    moved.close();
    EXPECT_EQ(seen.use_count(), 1) << "closing must destroy the callback";
}

TEST_P(CallbackTest, TheCallbackMayDestroyItsSocket) {
    const auto loop = make_loop();
    Pair pair = make_pair(*loop);
    auto victim = std::make_unique<TcpSocket>(std::move(pair.b));
    int calls = 0;
    ASSERT_TRUE(victim
                    ->watch(Interest::read,
                            [&](IoEvents) {
                                ++calls; // before: the captures stay valid until it returns
                                victim.reset();
                                ++calls;
                            })
                    .has_value());
    ASSERT_TRUE(pair.a.try_write_some(bytes("x")).has_value());
    ASSERT_TRUE(run_until(*loop, [&] { return calls == 2; }));
    EXPECT_EQ(victim, nullptr);
    run_for(*loop, 20ms);
    EXPECT_EQ(calls, 2);
}

TEST_P(CallbackTest, DatagramsAreWatched) {
    const auto loop = make_loop();
    UdpSocket a = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    UdpSocket b = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    std::string seen;
    ASSERT_TRUE(b.watch(Interest::read, [&](IoEvents) {
                     std::array<std::byte, 16> buffer{};
                     while (const auto datagram = b.try_receive_from(buffer).value()) {
                         EXPECT_EQ(datagram->from, a.local_address().value());
                         seen.append(reinterpret_cast<const char*>(buffer.data()), datagram->size);
                     }
                 }).has_value());
    ASSERT_TRUE(a.try_send_to(bytes("one"), b.local_address().value()).has_value());
    ASSERT_TRUE(a.try_send_to(bytes("two"), b.local_address().value()).has_value());
    EXPECT_TRUE(run_until(*loop, [&] { return seen == "onetwo"; })) << seen;
    EXPECT_TRUE(b.set_interest(Interest::none).has_value());
    b.unwatch();
}

TEST_P(CallbackTest, UnsentLimit) {
    const auto loop = make_loop();
    Pair pair = make_pair(*loop);
    EXPECT_TRUE(pair.a.set_unsent_limit(128 * 1024).has_value());
    EXPECT_TRUE(pair.a.try_write_some(bytes("x")).has_value());
}

TEST(CallbackDeathTest, TasksAndCallbacksDoNotShareASocket) {
    const auto wait_while_watched = [] {
        const auto loop = async::EventLoop::create().value();
        Pair pair = make_pair(*loop);
        static_cast<void>(pair.b.watch(Interest::read, [](IoEvents) {}));
        static_cast<void>(async::sync_wait(*loop, read_one(&pair.b)));
    };
    EXPECT_DEATH_IF_SUPPORTED(wait_while_watched(), "a callback watches");

    const auto watch_while_waiting = [] {
        const auto loop = async::EventLoop::create().value();
        Pair pair = make_pair(*loop);
        // Later than the task's first step, which starts its wait.
        const async::Timer later = loop->add_timer(
            5ms, [&] { static_cast<void>(pair.b.watch(Interest::read, [](IoEvents) {})); });
        static_cast<void>(async::sync_wait(*loop, read_one(&pair.b)));
    };
    EXPECT_DEATH_IF_SUPPORTED(watch_while_waiting(), "while a task waits");

    TcpSocket closed;
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(closed.watch(Interest::read, [](IoEvents) {})),
                              "closed socket");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(closed.set_interest(Interest::read)),
                              "without a watch");
}

} // namespace
} // namespace degitx::net
