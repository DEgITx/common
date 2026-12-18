// resolve(), connect() with Happy Eyeballs, network_interfaces().

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/net/connect.hpp>
#include <degitx/net/interfaces.hpp>
#include <degitx/net/resolve.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace degitx::net {
namespace {

using namespace std::chrono_literals;
using async::Task;

std::unique_ptr<async::EventLoop> make_loop() {
    return async::EventLoop::create().value();
}

std::unique_ptr<async::ThreadPool> make_pool() {
    return async::ThreadPool::create({.workers = 1, .name = "net-test"}).value();
}

// Keeps the pool's only worker busy until released. The state is shared with the worker, which
// may still be leaving its wait when this object is gone.
class BlockedPool {
public:
    explicit BlockedPool(async::ThreadPool& pool) : state_(std::make_shared<State>()) {
        pool.submit([state = state_] {
            std::unique_lock lock(state->mutex);
            state->started = true;
            state->changed.notify_all();
            state->changed.wait(lock, [&state] { return state->released; });
        });
        std::unique_lock lock(state_->mutex);
        state_->changed.wait(lock, [this] { return state_->started; });
    }
    BlockedPool(const BlockedPool&) = delete;
    BlockedPool& operator=(const BlockedPool&) = delete;
    ~BlockedPool() { release(); }

    void release() {
        const std::lock_guard lock(state_->mutex);
        state_->released = true;
        state_->changed.notify_all();
    }

private:
    struct State {
        std::mutex mutex;
        std::condition_variable changed;
        bool started = false;
        bool released = false;
    };
    std::shared_ptr<State> state_;
};

// --- resolve ---------------------------------------------------------------------------------

TEST(ResolveTest, NumericAddressesNeedNoLookup) {
    const auto loop = make_loop();
    const auto pool = make_pool();
    const BlockedPool blocked(*pool); // a lookup would never finish
    const auto v4 = async::sync_wait(*loop, resolve(*pool, "10.1.2.3")).value();
    EXPECT_EQ(v4, std::vector<IpAddress>{IpAddress::v4(10, 1, 2, 3)});
    const auto v6 = async::sync_wait(*loop, resolve(*pool, "::1")).value();
    EXPECT_EQ(v6, std::vector<IpAddress>{IpAddress::loopback(IpFamily::v6)});
    EXPECT_EQ(async::sync_wait(*loop, resolve(*pool, "::1", {.family = IpFamily::v4})).error(),
              Errc::not_found);
}

TEST(ResolveTest, Localhost) {
    const auto loop = make_loop();
    const auto pool = make_pool();
    const Result<std::vector<IpAddress>> all =
        async::sync_wait(*loop, resolve(*pool, std::string("localhost")));
    ASSERT_TRUE(all.has_value()) << all.error().message();
    ASSERT_FALSE(all->empty());
    for (const IpAddress& address : *all) {
        EXPECT_TRUE(address.is_loopback()) << address.to_string();
    }
    const Result<std::vector<IpAddress>> v4 =
        async::sync_wait(*loop, resolve(*pool, "localhost", {.family = IpFamily::v4}));
    ASSERT_TRUE(v4.has_value()) << v4.error().message();
    for (const IpAddress& address : *v4) {
        EXPECT_TRUE(address.is_v4());
    }
    EXPECT_TRUE(resolve_blocking("localhost").has_value());
}

TEST(ResolveTest, Errors) {
    const auto loop = make_loop();
    const auto pool = make_pool();
    EXPECT_EQ(async::sync_wait(*loop, resolve(*pool, "")).error(), Errc::invalid_argument);
    EXPECT_EQ(async::sync_wait(*loop, resolve(*pool, std::string_view("a\0b", 3))).error(),
              Errc::invalid_argument);
    // RFC 6761: names under .invalid never resolve. Without a DNS server the resolver may report
    // a failure instead.
    const Result<std::vector<IpAddress>> unknown =
        async::sync_wait(*loop, resolve(*pool, "no-such-host.invalid"));
    ASSERT_FALSE(unknown.has_value());
    EXPECT_TRUE(unknown.error() == Errc::not_found || unknown.error() == Errc::io_error)
        << unknown.error().message();
    EXPECT_NE(unknown.error().message().find("no-such-host.invalid"), std::string::npos)
        << unknown.error().message();
}

TEST(ResolveTest, CancellationAbandonsTheLookup) {
    const auto loop = make_loop();
    const auto pool = make_pool();
    BlockedPool blocked(*pool); // the lookup cannot even start
    const auto started = std::chrono::steady_clock::now();
    const Result<std::vector<IpAddress>> result =
        async::sync_wait(*loop, async::with_timeout(resolve(*pool, "localhost"), 20ms));
    EXPECT_EQ(result.error(), Errc::timed_out);
    EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
    blocked.release(); // the lookup runs now; its result is dropped
    // Let a stray delivery reach the loop, if one were (wrongly) posted.
    for (int i = 0; i < 5; ++i) {
        static_cast<void>(loop->run_once(10ms));
    }
}

// --- connect ---------------------------------------------------------------------------------

Address ep(std::string_view text) {
    return Address::parse(text).value();
}

TEST(ConnectTest, InterleavesFamilies) {
    const std::vector<Address> input = {ep("[::1]:1"), ep("[::2]:1"), ep("1.0.0.1:1"),
                                        ep("1.0.0.2:1"), ep("[::3]:1")};
    EXPECT_EQ(detail::interleave_families(input),
              (std::vector<Address>{ep("[::1]:1"), ep("1.0.0.1:1"), ep("[::2]:1"), ep("1.0.0.2:1"),
                                    ep("[::3]:1")}));
    const std::vector<Address> v4_first = {ep("1.0.0.1:1"), ep("[::1]:1"), ep("[::2]:1")};
    EXPECT_EQ(detail::interleave_families(v4_first),
              (std::vector<Address>{ep("1.0.0.1:1"), ep("[::1]:1"), ep("[::2]:1")}));
    const std::vector<Address> one_family = {ep("1.0.0.2:1"), ep("1.0.0.1:1")};
    EXPECT_EQ(detail::interleave_families(one_family), one_family);
}

// A listener on 127.0.0.1 and a port on which nothing listens.
struct Targets {
    TcpListener listener;
    Address open;
    Address closed;
};

Targets make_targets(async::EventLoop& loop) {
    Targets targets;
    targets.listener =
        TcpListener::listen(loop, Address{IpAddress::loopback(IpFamily::v4), 0}).value();
    targets.open = targets.listener.local_address().value();
    const TcpListener gone =
        TcpListener::listen(loop, Address{IpAddress::loopback(IpFamily::v4), 0}).value();
    targets.closed = gone.local_address().value();
    return targets;
}

TEST(ConnectTest, FirstToAcceptWins) {
    const auto loop = make_loop();
    const Targets targets = make_targets(*loop);
    const Result<TcpSocket> socket =
        async::sync_wait(*loop, connect({targets.closed, targets.open}, {.attempt_delay = 50ms}));
    ASSERT_TRUE(socket.has_value()) << socket.error().message();
    EXPECT_EQ(socket->peer_address().value(), targets.open);
}

TEST(ConnectTest, EveryAttemptFailing) {
    const auto loop = make_loop();
    const Targets targets = make_targets(*loop);
    const Result<TcpSocket> socket =
        async::sync_wait(*loop, connect({targets.closed, targets.closed}, {.attempt_delay = 50ms}));
    ASSERT_FALSE(socket.has_value());
    EXPECT_EQ(socket.error(), Errc::connection_refused) << socket.error().message();
    EXPECT_EQ(async::sync_wait(*loop, connect(std::vector<Address>{})).error(),
              Errc::invalid_argument);
}

// TEST-NET-1 (RFC 5737) is never routed: a connect there hangs or fails at once.
const Address kBlackhole = ep("192.0.2.1:9");

TEST(ConnectTest, ASlowAttemptDoesNotStallTheNext) {
    const auto loop = make_loop();
    const Targets targets = make_targets(*loop);
    const auto started = std::chrono::steady_clock::now();
    const Result<TcpSocket> socket =
        async::sync_wait(*loop, connect({kBlackhole, targets.open}, {.attempt_delay = 50ms}));
    ASSERT_TRUE(socket.has_value()) << socket.error().message();
    EXPECT_EQ(socket->peer_address().value(), targets.open);
    EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
}

TEST(ConnectTest, TimeoutCancelsEveryAttempt) {
    const auto loop = make_loop();
    const Result<TcpSocket> socket = async::sync_wait(
        *loop, async::with_timeout(
                   connect({kBlackhole, ep("192.0.2.2:9")}, {.attempt_delay = 10ms}), 100ms));
    ASSERT_FALSE(socket.has_value());
    // timed_out, unless this network rejects TEST-NET at once.
    EXPECT_NE(socket.error(), Errc::cancelled) << socket.error().message();
}

TEST(ConnectTest, ByName) {
    const auto loop = make_loop();
    const auto pool = make_pool();
    const Targets targets = make_targets(*loop);
    // "localhost" may resolve to ::1 first, where nothing listens: the IPv4 attempt still wins.
    const Result<TcpSocket> socket =
        async::sync_wait(*loop, connect(*pool, "localhost", targets.open.port));
    ASSERT_TRUE(socket.has_value()) << socket.error().message();
    EXPECT_EQ(socket->peer_address().value(), targets.open);

    const Result<TcpSocket> refused =
        async::sync_wait(*loop, connect(*pool, "127.0.0.1", targets.closed.port));
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message().find("connecting to 127.0.0.1:"), std::string::npos)
        << refused.error().message();
}

// --- network_interfaces ----------------------------------------------------------------------

TEST(NetworkInterfacesTest, ListsALoopbackAddress) {
    const Result<std::vector<NetworkInterface>> interfaces = network_interfaces();
    ASSERT_TRUE(interfaces.has_value()) << interfaces.error().message();
    bool loopback = false;
    for (const NetworkInterface& nic : *interfaces) {
        EXPECT_FALSE(nic.name.empty());
        for (const InterfaceAddress& address : nic.addresses) {
            EXPECT_LE(address.prefix_length, address.ip.is_v4() ? 32 : 128);
            loopback = loopback || address.ip == IpAddress::loopback(IpFamily::v4);
        }
    }
    EXPECT_TRUE(loopback);
}

TEST(DefaultGatewaysTest, AreAddressesOfRouters) {
    const Result<std::vector<IpAddress>> gateways = default_gateways();
#if DEGITX_OS_IOS
    EXPECT_EQ(gateways.error().code(), Errc::unsupported);
#else
    ASSERT_TRUE(gateways.has_value()) << gateways.error().message();
    // A host may have none; what there is must be usable as an address to send to.
    for (const IpAddress& gateway : *gateways) {
        EXPECT_FALSE(gateway.is_unspecified() || gateway.is_loopback() || gateway.is_multicast())
            << gateway.to_string();
        if (gateway.is_v6() && gateway.is_link_local()) {
            EXPECT_NE(gateway.scope_id(), 0U) << gateway.to_string();
        }
        EXPECT_EQ(std::ranges::count(*gateways, gateway), 1) << gateway.to_string();
    }
#endif
}

} // namespace
} // namespace degitx::net
