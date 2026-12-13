// degitx::tls costs, over loopback TCP on one event loop (both ends in this thread).
//
//   tls_handshake   a full TLS 1.3 handshake (P-256 certificate, X25519 key exchange) plus the
//                   TCP connect, per item; tcp_connect is the TCP part alone;
//   tls_ping        32 bytes each way per item: round-trip latency (compare with the net
//                   benchmark tcp_ping);
//   tls_stream      bulk transfer (write_all 64 KiB / read_some 64 KiB): throughput (compare
//                   with tcp_stream).

#include <degitx/async/async.hpp>
#include <degitx/net/net.hpp>
#include <degitx/tls/tls.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tls/certificates.hpp"

namespace degitx::tls {
namespace {

using async::Task;
using net::Endpoint;
using net::TcpListener;
using net::TcpSocket;
using TlsStream = Stream<TcpSocket>;

const Endpoint kLoopbackAnyPort{net::IpAddress::loopback(net::IpFamily::v4), 0};

struct Setup {
    Setup() {
        const test::Issued ca = test::make_ca("bench CA");
        const test::Issued leaf = test::make_leaf(ca, {.dns_names = {"localhost"}});
        roots = TrustStore::from_pem(ca.certificate_pem).value();
        server = std::make_unique<Context>(
            Context::server(
                {.certificate_chain_pem = leaf.certificate_pem, .private_key_pem = leaf.key_pem})
                .value());
        client = std::make_unique<Context>(Context::client({.trust = &roots}).value());
        loop = async::EventLoop::create().value();
        listener = TcpListener::listen(*loop, kLoopbackAnyPort).value();
        target = listener.local_endpoint().value();
    }

    TrustStore roots;
    std::unique_ptr<Context> server;
    std::unique_ptr<Context> client;
    std::unique_ptr<async::EventLoop> loop;
    TcpListener listener;
    Endpoint target;
};

Task<Result<TlsStream>> accept_one(TcpListener* listener, Context context) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket tcp, co_await listener->accept());
    co_return co_await TlsStream::accept(std::move(context), std::move(tcp));
}

Task<Result<TlsStream>> connect_to(Endpoint target, Context context) {
    DEGITX_CO_TRY_ASSIGN(TcpSocket tcp, co_await TcpSocket::connect(target));
    co_return co_await TlsStream::connect(std::move(context), std::move(tcp), "localhost");
}

std::pair<TlsStream, TlsStream> connected_pair(Setup& setup) {
    auto [server, client] =
        async::sync_wait(*setup.loop, async::when_all(accept_one(&setup.listener, *setup.server),
                                                      connect_to(setup.target, *setup.client)));
    return {std::move(server).value(), std::move(client).value()};
}

void BM_tls_handshake(benchmark::State& state) {
    Setup setup;
    for (auto _ : state) {
        auto [server, client] = connected_pair(setup);
        benchmark::DoNotOptimize(server);
        benchmark::DoNotOptimize(client);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}
BENCHMARK(BM_tls_handshake)->Unit(benchmark::kMicrosecond);

Task<Result<TcpSocket>> accept_tcp(TcpListener* listener) {
    co_return co_await listener->accept();
}

void BM_tcp_connect(benchmark::State& state) {
    Setup setup;
    for (auto _ : state) {
        auto [server, client] =
            async::sync_wait(*setup.loop, async::when_all(accept_tcp(&setup.listener),
                                                          TcpSocket::connect(setup.target)));
        benchmark::DoNotOptimize(server);
        benchmark::DoNotOptimize(client);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}
BENCHMARK(BM_tcp_connect)->Unit(benchmark::kMicrosecond);

Task<Status> pong(TlsStream* stream, std::int64_t rounds) {
    std::array<std::byte, 32> buffer{};
    for (std::int64_t i = 0; i < rounds; ++i) {
        std::size_t got = 0;
        while (got < buffer.size()) {
            DEGITX_CO_TRY_ASSIGN(const std::size_t n,
                                 co_await stream->read_some(std::span{buffer}.subspan(got)));
            if (n == 0) {
                co_return Error{Errc::closed};
            }
            got += n;
        }
        DEGITX_CO_TRY(co_await stream->write_all(buffer));
    }
    co_return Status{};
}

Task<Status> ping(TlsStream* stream, std::int64_t rounds) {
    std::array<std::byte, 32> buffer{};
    for (std::int64_t i = 0; i < rounds; ++i) {
        DEGITX_CO_TRY(co_await stream->write_all(buffer));
        std::size_t got = 0;
        while (got < buffer.size()) {
            DEGITX_CO_TRY_ASSIGN(const std::size_t n,
                                 co_await stream->read_some(std::span{buffer}.subspan(got)));
            if (n == 0) {
                co_return Error{Errc::closed};
            }
            got += n;
        }
    }
    co_return Status{};
}

void BM_tls_ping(benchmark::State& state) {
    Setup setup;
    auto [server, client] = connected_pair(setup);
    constexpr std::int64_t kRounds = 1000;
    for (auto _ : state) {
        auto [a, b] = async::sync_wait(
            *setup.loop, async::when_all(pong(&server, kRounds), ping(&client, kRounds)));
        if (!a || !b) {
            state.SkipWithError("ping failed");
            break;
        }
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * kRounds);
}
BENCHMARK(BM_tls_ping)->Unit(benchmark::kMillisecond);

constexpr std::size_t kStreamBytes = std::size_t{64} * 1024 * 1024;

Task<Status> send_all(TlsStream* stream) {
    std::vector<std::byte> chunk(std::size_t{64} * 1024, std::byte{0x5a});
    for (std::size_t sent = 0; sent < kStreamBytes; sent += chunk.size()) {
        DEGITX_CO_TRY(co_await stream->write_all(chunk));
    }
    co_return Status{};
}

Task<Status> receive_all(TlsStream* stream) {
    std::vector<std::byte> chunk(std::size_t{64} * 1024);
    for (std::size_t received = 0; received < kStreamBytes;) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await stream->read_some(chunk));
        if (n == 0) {
            co_return Error{Errc::closed};
        }
        received += n;
    }
    co_return Status{};
}

void BM_tls_stream(benchmark::State& state) {
    Setup setup;
    auto [server, client] = connected_pair(setup);
    for (auto _ : state) {
        auto [a, b] =
            async::sync_wait(*setup.loop, async::when_all(send_all(&client), receive_all(&server)));
        if (!a || !b) {
            state.SkipWithError("transfer failed");
            break;
        }
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(kStreamBytes));
}
BENCHMARK(BM_tls_stream)->Unit(benchmark::kMillisecond);

} // namespace
} // namespace degitx::tls
