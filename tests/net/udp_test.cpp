// UdpSocket over loopback, on every event loop backend.

#include <degitx/async/task.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/net/udp.hpp>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

#include "async/loop_fixture.hpp"

namespace degitx::net {
namespace {

using namespace std::chrono_literals;
using async::Task;

class UdpTest : public async::test::LoopTest {};

INSTANTIATE_TEST_SUITE_P(Backends, UdpTest, ::testing::ValuesIn(async::test::backends()),
                         async::test::backend_name);

const Endpoint kLoopbackAnyPort{IpAddress::loopback(IpFamily::v4), 0};

std::span<const std::byte> bytes(std::string_view text) {
    return std::as_bytes(std::span(text));
}

TEST_P(UdpTest, SendsAndReceives) {
    const auto loop = make_loop();
    UdpSocket a = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    UdpSocket b = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    const Endpoint a_address = a.local_endpoint().value();
    const Endpoint b_address = b.local_endpoint().value();
    EXPECT_NE(a_address.port, b_address.port);

    const auto scenario = [](UdpSocket* left, UdpSocket* right,
                             Endpoint to) -> Task<Result<Datagram>> {
        DEGITX_CO_TRY(co_await left->send_to(bytes("datagram"), to));
        DEGITX_CO_TRY(co_await left->send_to({}, to)); // empty datagrams are datagrams too
        std::array<std::byte, 64> buffer{};
        DEGITX_CO_TRY_ASSIGN(const Datagram first, co_await right->receive_from(buffer));
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(buffer.data()), first.size),
                  "datagram");
        DEGITX_CO_TRY_ASSIGN(const Datagram empty, co_await right->receive_from(buffer));
        EXPECT_EQ(empty.size, 0U);
        co_return first;
    };
    const Result<Datagram> received = async::sync_wait(*loop, scenario(&a, &b, b_address));
    ASSERT_TRUE(received.has_value()) << received.error().message();
    EXPECT_EQ(received->from, a_address);
    EXPECT_FALSE(received->truncated);
}

TEST_P(UdpTest, ReportsTruncation) {
    const auto loop = make_loop();
    UdpSocket a = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    UdpSocket b = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    const auto scenario = [](UdpSocket* left, UdpSocket* right,
                             Endpoint to) -> Task<Result<Datagram>> {
        DEGITX_CO_TRY(co_await left->send_to(bytes("0123456789abcdef"), to));
        std::array<std::byte, 10> buffer{};
        co_return co_await right->receive_from(buffer);
    };
    const Result<Datagram> received =
        async::sync_wait(*loop, scenario(&a, &b, b.local_endpoint().value()));
    ASSERT_TRUE(received.has_value()) << received.error().message();
    EXPECT_TRUE(received->truncated);
    EXPECT_EQ(received->size, 10U);
}

TEST_P(UdpTest, TryReceiveAndCancellation) {
    const auto loop = make_loop();
    UdpSocket socket = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    std::array<std::byte, 16> buffer{};
    EXPECT_FALSE(socket.try_receive_from(buffer).value().has_value());
    EXPECT_EQ(
        async::sync_wait(*loop, async::with_timeout(socket.receive_from(buffer), 20ms)).error(),
        Errc::timed_out);

    const IoResult sent =
        socket.try_send_to(bytes("self"), socket.local_endpoint().value()).value();
    EXPECT_EQ(sent.bytes, 4U);
    const Datagram received = async::sync_wait(*loop, socket.receive_from(buffer)).value();
    EXPECT_EQ(received.size, 4U);
}

TEST_P(UdpTest, UnreachablePeerDoesNotFailReceives) {
    const auto loop = make_loop();
    UdpSocket socket = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    Endpoint closed;
    {
        const UdpSocket gone = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
        closed = gone.local_endpoint().value();
    }
    // The ICMP "port unreachable" this provokes must not fail the next receive (Windows).
    EXPECT_TRUE(async::sync_wait(*loop, socket.send_to(bytes("lost"), closed)).has_value());
    std::array<std::byte, 16> buffer{};
    const Result<Datagram> nothing =
        async::sync_wait(*loop, async::with_timeout(socket.receive_from(buffer), 50ms));
    EXPECT_EQ(nothing.error(), Errc::timed_out) << nothing.error().message();
}

TEST_P(UdpTest, OptionsAndDualStack) {
    const auto loop = make_loop();
    UdpSocket socket =
        UdpSocket::bind(*loop, kLoopbackAnyPort, {.broadcast = true, .reuse_address = true})
            .value();
    EXPECT_TRUE(socket.set_receive_buffer_size(256 * 1024).has_value());
    EXPECT_TRUE(socket.set_send_buffer_size(256 * 1024).has_value());

    Result<UdpSocket> v6 =
        UdpSocket::bind(*loop, Endpoint{IpAddress::any(IpFamily::v6), 0}, {.dual_stack = true});
    if (!v6) {
        GTEST_SKIP() << "no IPv6: " << v6.error().message();
    }
    const Endpoint to{IpAddress::loopback(IpFamily::v4), v6->local_endpoint().value().port};
    EXPECT_EQ(socket.try_send_to(bytes("4to6"), to).value().bytes, 4U);
    std::array<std::byte, 16> buffer{};
    const Datagram received = async::sync_wait(*loop, v6->receive_from(buffer)).value();
    EXPECT_TRUE(received.from.address.is_v4_mapped());
    EXPECT_EQ(received.from.port, socket.local_endpoint().value().port);
}

TEST(UdpDeathTest, ClosedSocketsAreChecked) {
    UdpSocket socket;
    std::array<std::byte, 4> buffer{};
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(socket.try_receive_from(buffer)),
                              "closed UdpSocket");
}

} // namespace
} // namespace degitx::net
