// net::AnyStream over a TcpSocket and over a minimal stream without vectored writes or shutdown.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/when.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/stream.hpp>
#include <degitx/net/tcp.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::net {

// Outside the anonymous namespace: the coroutine frames of AnyStream's templates hold it, and GCC
// warns when a type with internal linkage is part of them (-Wsubobject-linkage).
namespace test {

// A stream with only read_some and write_all(ConstBuffer): writes are recorded one by one.
struct MinimalStream {
    std::shared_ptr<std::vector<std::string>> writes = std::make_shared<std::vector<std::string>>();
    std::string input = {}; // NOLINT(readability-redundant-member-init)

    async::Task<Result<std::size_t>> read_some(MutableBuffer buffer) {
        const std::size_t n = std::min(buffer.size(), input.size());
        std::memcpy(buffer.data(), input.data(), n);
        input.erase(0, n);
        co_return n;
    }
    async::Task<Status> write_all(ConstBuffer data) {
        writes->emplace_back(reinterpret_cast<const char*>(data.data()), data.size());
        co_return Status{};
    }
};

static_assert(Stream<MinimalStream>);

} // namespace test

namespace {

using test::MinimalStream;

using async::Task;

static_assert(Stream<AnyStream>);

const Endpoint kLoopbackAnyPort{IpAddress::loopback(IpFamily::v4), 0};

ConstBuffer bytes(std::string_view text) {
    return std::as_bytes(std::span(text));
}

std::string text(std::span<const std::byte> data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

TEST(AnyStreamTest, EmptyByDefault) {
    AnyStream stream;
    EXPECT_FALSE(stream.is_open());
    AnyStream other(MinimalStream{});
    EXPECT_TRUE(other.is_open());
    stream = std::move(other);
    EXPECT_TRUE(stream.is_open());
    stream.close();
    EXPECT_FALSE(stream.is_open());
}

TEST(AnyStreamTest, JoinsSmallBuffersWithoutVectoredWrite) {
    const auto loop = async::EventLoop::create().value();
    MinimalStream minimal{.input = "hello"};
    const auto writes = minimal.writes;
    AnyStream stream(std::move(minimal));

    const std::array small{bytes("GET / "), bytes(""), bytes("HTTP/1.1\r\n")};
    ASSERT_TRUE(async::sync_wait(*loop, stream.write_all(std::span<const ConstBuffer>(small))));
    ASSERT_EQ(writes->size(), 1U);
    EXPECT_EQ(writes->front(), "GET / HTTP/1.1\r\n");

    // Beyond the join limit, each buffer is written in turn (empty ones skipped).
    const std::string large(AnyStream::kJoinLimit, 'x');
    const std::array big{bytes("head"), bytes(""), bytes(large)};
    ASSERT_TRUE(async::sync_wait(*loop, stream.write_all(std::span<const ConstBuffer>(big))));
    ASSERT_EQ(writes->size(), 3U);
    EXPECT_EQ((*writes)[1], "head");
    EXPECT_EQ((*writes)[2], large);

    ASSERT_TRUE(async::sync_wait(*loop, stream.write_all(std::string_view("text"))));
    EXPECT_EQ(writes->back(), "text");

    std::array<std::byte, 16> buffer{};
    EXPECT_EQ(async::sync_wait(*loop, stream.read_some(buffer)), 5U);
    EXPECT_EQ(text(std::span(buffer).first(5)), "hello");

    EXPECT_EQ(async::sync_wait(*loop, stream.shutdown()), Errc::unsupported);
}

Task<Result<std::string>> read_to_end(AnyStream* stream) {
    std::string out;
    std::array<std::byte, 4096> buffer{};
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await stream->read_some(buffer));
        if (n == 0) {
            co_return out;
        }
        out += text(std::span(buffer).first(n));
    }
}

Task<Result<AnyStream>> accept_any(TcpListener* listener) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket socket, co_await listener->accept());
    co_return AnyStream(std::move(socket));
}

Task<Result<AnyStream>> connect_any(Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket socket, co_await TcpSocket::connect(target));
    co_return AnyStream(std::move(socket));
}

Task<Status> send_and_end(AnyStream* stream) {
    const std::array parts{bytes("one "), bytes("two "), bytes("three")};
    DEGITX_CO_TRY(co_await stream->write_all(std::span<const ConstBuffer>(parts)));
    co_return co_await stream->shutdown();
}

TEST(AnyStreamTest, OverTcp) {
    const auto loop = async::EventLoop::create().value();
    TcpListener listener = TcpListener::listen(*loop, kLoopbackAnyPort).value();
    auto [accepted, connected] =
        async::sync_wait(*loop, async::when_all(accept_any(&listener),
                                                connect_any(listener.local_endpoint().value())));
    ASSERT_TRUE(accepted.has_value()) << accepted.error().message();
    ASSERT_TRUE(connected.has_value()) << connected.error().message();

    // Vectored write, then the end of the output: the peer reads everything and the end.
    auto [sent, received] = async::sync_wait(
        *loop, async::when_all(send_and_end(&*connected), read_to_end(&*accepted)));
    ASSERT_TRUE(sent) << sent.error().message();
    ASSERT_TRUE(received.has_value()) << received.error().message();
    EXPECT_EQ(*received, "one two three");

    // Reading goes on after shutdown(); close() ends the stream for the peer.
    ASSERT_TRUE(async::sync_wait(*loop, accepted->write_all(std::string_view("back"))));
    accepted->close();
    const Result<std::string> back = async::sync_wait(*loop, read_to_end(&*connected));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(*back, "back");
}

} // namespace
} // namespace degitx::net
