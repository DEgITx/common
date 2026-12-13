// tls::Stream over loopback TCP: handshakes, verification failures, ALPN and SNI, full-duplex
// transfer, the end of the stream, cancellation.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/async/when.hpp>
#include <degitx/net/stream.hpp>
#include <degitx/net/tcp.hpp>
#include <degitx/tls/context.hpp>
#include <degitx/tls/stream.hpp>
#include <degitx/tls/trust_store.hpp>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tls/certificates.hpp"

namespace degitx::tls {
namespace {

using namespace std::chrono_literals;
using async::Task;
using net::Endpoint;
using net::TcpListener;
using net::TcpSocket;
using TlsStream = Stream<TcpSocket>;

static_assert(net::Stream<TlsStream>);

const Endpoint kLoopbackAnyPort{net::IpAddress::loopback(net::IpFamily::v4), 0};

std::span<const std::byte> bytes(std::string_view text) {
    return std::as_bytes(std::span{text.data(), text.size()});
}

std::string text(std::span<const std::byte> data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

Task<Result<TlsStream>> accept_one(TcpListener* listener, Context context) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket tcp, co_await listener->accept());
    co_return co_await TlsStream::accept(std::move(context), std::move(tcp));
}

Task<Result<TlsStream>> connect_to(Endpoint target, Context context, std::string host) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket tcp, co_await TcpSocket::connect(target));
    co_return co_await TlsStream::connect(std::move(context), std::move(tcp), std::move(host));
}

// Reads until the end of the stream.
Task<Result<std::string>> read_to_end(TlsStream* stream) {
    std::string out;
    std::array<std::byte, 4096> buffer{};
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await stream->read_some(buffer));
        if (n == 0) {
            co_return out;
        }
        out += text(std::span{buffer}.first(n));
    }
}

// Echoes until the end of the stream, then ends its own.
Task<Status> echo(TlsStream* stream) {
    std::array<std::byte, 16384> buffer{};
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await stream->read_some(buffer));
        if (n == 0) {
            co_return co_await stream->shutdown();
        }
        DEGITX_CO_TRY(co_await stream->write_all(std::span{buffer}.first(n)));
    }
}

class TlsTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        ca_ = std::make_unique<test::Issued>(test::make_ca("degitx test CA"));
        leaf_ = std::make_unique<test::Issued>(
            test::make_leaf(*ca_, {.dns_names = {"localhost"}, .ip_addresses = {"127.0.0.1"}}));
    }
    static void TearDownTestSuite() {
        ca_.reset();
        leaf_.reset();
    }

    void SetUp() override {
        loop_ = async::EventLoop::create().value();
        listener_ = TcpListener::listen(*loop_, kLoopbackAnyPort).value();
        target_ = listener_.local_endpoint().value();
        roots_ = TrustStore::from_pem(ca_->certificate_pem).value();
    }

    static Context server(const test::Issued& leaf, std::vector<std::string> alpn = {}) {
        return Context::server({.certificate_chain_pem = leaf.certificate_pem,
                                .private_key_pem = leaf.key_pem,
                                .alpn = std::move(alpn)})
            .value();
    }
    Context client(std::vector<std::string> alpn = {}) const {
        return Context::client({.trust = &roots_, .alpn = std::move(alpn)}).value();
    }

    // Both handshakes, run together.
    std::pair<Result<TlsStream>, Result<TlsStream>> handshake(const Context& server_context,
                                                              const Context& client_context,
                                                              const std::string& host) {
        auto [accepted, connected] =
            async::sync_wait(*loop_, async::when_all(accept_one(&listener_, server_context),
                                                     connect_to(target_, client_context, host)));
        return {std::move(accepted), std::move(connected)};
    }

    static std::unique_ptr<test::Issued> ca_;
    static std::unique_ptr<test::Issued> leaf_;
    std::unique_ptr<async::EventLoop> loop_;
    TcpListener listener_;
    Endpoint target_;
    TrustStore roots_;
};

std::unique_ptr<test::Issued> TlsTest::ca_;
std::unique_ptr<test::Issued> TlsTest::leaf_;

TEST_F(TlsTest, HandshakesAndEchoes) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "localhost");
    ASSERT_TRUE(server_stream.has_value()) << server_stream.error().message();
    ASSERT_TRUE(client_stream.has_value()) << client_stream.error().message();
    EXPECT_EQ(client_stream->version(), "TLSv1.3");
    EXPECT_EQ(server_stream->server_name(), "localhost");
    EXPECT_EQ(client_stream->alpn(), "");

    const auto talk = [](TlsStream* stream) -> Task<Result<std::string>> {
        DEGITX_CO_TRY(co_await stream->write_all("hello, "));
        DEGITX_CO_TRY(co_await stream->write_all(bytes("tls")));
        DEGITX_CO_TRY(co_await stream->shutdown());
        co_return co_await read_to_end(stream);
    };
    auto [served, echoed] =
        async::sync_wait(*loop_, async::when_all(echo(&*server_stream), talk(&*client_stream)));
    EXPECT_TRUE(served.has_value()) << served.error().message();
    ASSERT_TRUE(echoed.has_value()) << echoed.error().message();
    EXPECT_EQ(*echoed, "hello, tls");
    EXPECT_FALSE(client_stream->truncated());
    EXPECT_FALSE(server_stream->truncated());
}

TEST_F(TlsTest, VerifiesAnIpAddressWithoutSni) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "127.0.0.1");
    ASSERT_TRUE(server_stream.has_value()) << server_stream.error().message();
    ASSERT_TRUE(client_stream.has_value()) << client_stream.error().message();
    EXPECT_EQ(server_stream->server_name(), ""); // RFC 6066: no SNI for addresses
}

TEST_F(TlsTest, RejectsAnotherName) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "example.com");
    ASSERT_FALSE(client_stream.has_value());
    EXPECT_EQ(client_stream.error(), Errc::permission_denied) << client_stream.error().message();
    EXPECT_FALSE(server_stream.has_value()); // the client's alert
}

TEST_F(TlsTest, RejectsAnotherAddress) {
    const test::Issued elsewhere = test::make_leaf(*ca_, {.ip_addresses = {"10.0.0.1"}});
    auto [server_stream, client_stream] = handshake(server(elsewhere), client(), "127.0.0.1");
    ASSERT_FALSE(client_stream.has_value());
    EXPECT_EQ(client_stream.error(), Errc::permission_denied) << client_stream.error().message();
}

TEST_F(TlsTest, RejectsAnUntrustedIssuer) {
    const test::Issued stranger = test::make_ca("someone else");
    const test::Issued leaf = test::make_leaf(stranger, {.dns_names = {"localhost"}});
    auto [server_stream, client_stream] = handshake(server(leaf), client(), "localhost");
    ASSERT_FALSE(client_stream.has_value());
    EXPECT_EQ(client_stream.error(), Errc::permission_denied) << client_stream.error().message();
}

TEST_F(TlsTest, RejectsAnExpiredCertificate) {
    const test::Issued expired =
        test::make_leaf(*ca_, {.dns_names = {"localhost"}, .not_before = -48h, .not_after = -24h});
    auto [server_stream, client_stream] = handshake(server(expired), client(), "localhost");
    ASSERT_FALSE(client_stream.has_value());
    EXPECT_EQ(client_stream.error(), Errc::permission_denied);
    EXPECT_NE(client_stream.error().message().find("expired"), std::string::npos)
        << client_stream.error().message();
}

TEST_F(TlsTest, VerificationOffAcceptsAnything) {
    const test::Issued stranger = test::make_ca("someone else");
    const test::Issued leaf = test::make_leaf(stranger, {.dns_names = {"elsewhere"}});
    const Context unverified = Context::client({.verify_peer = false}).value();
    auto [server_stream, client_stream] = handshake(server(leaf), unverified, "localhost");
    EXPECT_TRUE(server_stream.has_value());
    EXPECT_TRUE(client_stream.has_value());
}

TEST_F(TlsTest, NegotiatesAlpn) {
    auto [server_stream, client_stream] =
        handshake(server(*leaf_, {"http/1.1", "h2"}), client({"h2", "http/1.1"}), "localhost");
    ASSERT_TRUE(client_stream.has_value()) << client_stream.error().message();
    ASSERT_TRUE(server_stream.has_value());
    // The server's preference wins.
    EXPECT_EQ(client_stream->alpn(), "http/1.1");
    EXPECT_EQ(server_stream->alpn(), "http/1.1");
}

TEST_F(TlsTest, NoCommonAlpnProceedsWithout) {
    auto [server_stream, client_stream] =
        handshake(server(*leaf_, {"imap"}), client({"h2"}), "localhost");
    ASSERT_TRUE(client_stream.has_value()) << client_stream.error().message();
    EXPECT_EQ(client_stream->alpn(), "");
}

TEST_F(TlsTest, Tls13Only) {
    const Context server_context = Context::server({.certificate_chain_pem = leaf_->certificate_pem,
                                                    .private_key_pem = leaf_->key_pem,
                                                    .min_version = Version::tls13})
                                       .value();
    const Context client_context =
        Context::client({.trust = &roots_, .min_version = Version::tls13}).value();
    auto [server_stream, client_stream] = handshake(server_context, client_context, "localhost");
    ASSERT_TRUE(client_stream.has_value()) << client_stream.error().message();
    EXPECT_EQ(server_stream->version(), "TLSv1.3");
}

TEST_F(TlsTest, RolesMustMatchTheContext) {
    // Refused before any I/O, so an unconnected socket will do.
    const Result<TlsStream> connected =
        async::sync_wait(*loop_, TlsStream::connect(server(*leaf_), TcpSocket{}, "localhost"));
    ASSERT_FALSE(connected.has_value());
    EXPECT_EQ(connected.error(), Errc::invalid_argument);
    const Result<TlsStream> accepted =
        async::sync_wait(*loop_, TlsStream::accept(client(), TcpSocket{}));
    ASSERT_FALSE(accepted.has_value());
    EXPECT_EQ(accepted.error(), Errc::invalid_argument);
}

TEST_F(TlsTest, AClientNeedsAHostToVerify) {
    const Result<TlsStream> connected =
        async::sync_wait(*loop_, TlsStream::connect(client(), TcpSocket{}, ""));
    ASSERT_FALSE(connected.has_value());
    EXPECT_EQ(connected.error(), Errc::invalid_argument);
}

constexpr std::size_t kTotal = std::size_t{4} * 1024 * 1024;

char pattern(std::size_t i) {
    return static_cast<char>('a' + ((i * 7) % 26));
}

TEST_F(TlsTest, TransfersMegabytesBothWaysAtOnce) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "localhost");
    ASSERT_TRUE(server_stream.has_value() && client_stream.has_value());

    // One task writes while another reads the echo on the same stream.
    const auto writer = [](TlsStream* stream) -> Task<Status> {
        std::string chunk(100'000, '\0');
        for (std::size_t sent = 0; sent < kTotal; sent += chunk.size()) {
            const std::size_t n = std::min(chunk.size(), kTotal - sent);
            for (std::size_t i = 0; i < n; ++i) {
                chunk[i] = pattern(sent + i);
            }
            DEGITX_CO_TRY(co_await stream->write_all(std::string_view{chunk}.substr(0, n)));
        }
        co_return co_await stream->shutdown();
    };
    const auto reader = [](TlsStream* stream) -> Task<Result<std::size_t>> {
        std::array<std::byte, 8192> buffer{};
        std::size_t received = 0;
        while (true) {
            DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await stream->read_some(buffer));
            if (n == 0) {
                co_return received;
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (static_cast<char>(buffer[i]) != pattern(received + i)) {
                    co_return Error{Errc::data_corrupted, "echo differs"};
                }
            }
            received += n;
        }
    };
    auto [served, written, read] =
        async::sync_wait(*loop_, async::when_all(echo(&*server_stream), writer(&*client_stream),
                                                 reader(&*client_stream)));
    EXPECT_TRUE(served.has_value()) << served.error().message();
    EXPECT_TRUE(written.has_value()) << written.error().message();
    ASSERT_TRUE(read.has_value()) << read.error().message();
    EXPECT_EQ(*read, kTotal);
}

TEST_F(TlsTest, EndWithoutCloseNotifyIsTruncated) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "localhost");
    ASSERT_TRUE(server_stream.has_value() && client_stream.has_value());

    const auto abrupt = [](TlsStream* stream) -> Task<Status> {
        DEGITX_CO_TRY(co_await stream->write_all("last words"));
        stream->next().close(); // no close_notify
        co_return Status{};
    };
    auto [closed, received] = async::sync_wait(
        *loop_, async::when_all(abrupt(&*server_stream), read_to_end(&*client_stream)));
    EXPECT_TRUE(closed.has_value());
    ASSERT_TRUE(received.has_value()) << received.error().message();
    EXPECT_EQ(*received, "last words");
    EXPECT_TRUE(client_stream->truncated());
}

TEST_F(TlsTest, ACancelledReadLosesNothing) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "localhost");
    ASSERT_TRUE(server_stream.has_value() && client_stream.has_value());

    std::array<std::byte, 64> buffer{};
    const Result<std::size_t> timed_out =
        async::sync_wait(*loop_, async::with_timeout(client_stream->read_some(buffer), 20ms));
    ASSERT_FALSE(timed_out.has_value());
    EXPECT_EQ(timed_out.error(), Errc::timed_out);

    const auto late = [](TlsStream* stream) -> Task<Status> {
        co_return co_await stream->write_all("late");
    };
    auto [sent, received] = async::sync_wait(
        *loop_, async::when_all(late(&*server_stream), client_stream->read_some(buffer)));
    EXPECT_TRUE(sent.has_value());
    ASSERT_TRUE(received.has_value()) << received.error().message();
    EXPECT_EQ(text(std::span{buffer}.first(*received)), "late");
}

TEST_F(TlsTest, EmptyReadReturnsAtOnce) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "localhost");
    ASSERT_TRUE(client_stream.has_value());
    const Result<std::size_t> n =
        async::sync_wait(*loop_, client_stream->read_some(net::MutableBuffer{}));
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(*n, 0U);
}

// A peer that is not TLS: reads the ClientHello, answers in plain HTTP and ends.
Task<Status> plain_http_peer(TcpListener* listener) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket peer, co_await listener->accept());
    std::array<std::byte, 4096> buffer{};
    DEGITX_CO_TRY(co_await peer.read_some(buffer));
    DEGITX_CO_TRY(co_await peer.write_all("HTTP/1.1 400 Bad Request\r\n\r\n"));
    DEGITX_CO_TRY(peer.shutdown_write());
    while (true) {
        Result<std::size_t> n = co_await peer.read_some(buffer);
        if (!n || *n == 0) {
            co_return Status{};
        }
    }
}

TEST_F(TlsTest, APeerThatIsNotTls) {
    auto [peer, client_stream] =
        async::sync_wait(*loop_, async::when_all(plain_http_peer(&listener_),
                                                 connect_to(target_, client(), "localhost")));
    EXPECT_TRUE(peer.has_value());
    ASSERT_FALSE(client_stream.has_value());
    EXPECT_EQ(client_stream.error(), Errc::protocol_error) << client_stream.error().message();
}

// Reads the ClientHello and closes.
Task<Status> hang_up(TcpListener* listener) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket peer, co_await listener->accept());
    std::array<std::byte, 4096> buffer{};
    DEGITX_CO_TRY(co_await peer.read_some(buffer));
    peer.close();
    co_return Status{};
}

TEST_F(TlsTest, APeerThatHangsUpDuringTheHandshake) {
    auto [peer, client_stream] = async::sync_wait(
        *loop_, async::when_all(hang_up(&listener_), connect_to(target_, client(), "localhost")));
    EXPECT_TRUE(peer.has_value());
    ASSERT_FALSE(client_stream.has_value());
    EXPECT_EQ(client_stream.error(), Errc::connection_reset) << client_stream.error().message();
}

TEST_F(TlsTest, AFailedStreamStaysFailed) {
    auto [server_stream, client_stream] = handshake(server(*leaf_), client(), "localhost");
    ASSERT_TRUE(server_stream.has_value() && client_stream.has_value());
    // Garbage in place of a record breaks the client's stream for good.
    const auto garbage = [](TlsStream* stream) -> Task<Status> {
        constexpr std::string_view kRecord{"\x17\x03\x03\x00\x05hello", 10};
        co_return co_await stream->next().write_all(kRecord);
    };
    std::array<std::byte, 64> buffer{};
    auto [sent, received] = async::sync_wait(
        *loop_, async::when_all(garbage(&*server_stream), client_stream->read_some(buffer)));
    EXPECT_TRUE(sent.has_value());
    ASSERT_FALSE(received.has_value());
    EXPECT_EQ(received.error(), Errc::protocol_error) << received.error().message();

    const Status after = async::sync_wait(*loop_, client_stream->write_all("more"));
    ASSERT_FALSE(after.has_value());
    EXPECT_EQ(after.error(), Errc::invalid_state);
}

} // namespace
} // namespace degitx::tls
