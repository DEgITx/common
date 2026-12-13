// degitx::net costs.
//
//   parse_v4 / parse_v6 / format_v6 / parse_endpoint
//                       text forms of addresses (per address); inet_pton_v4 / inet_pton_v6 are
//                       the OS parser as the baseline;
//   send_buffer_small   append a 40-byte message, gather, pop it: the steady drip of small
//                       messages (allocates nothing after the first);
//   send_buffer_burst   64 small messages packed, then one gather and pop of everything;
//   receive_buffer      prepare + commit + consume of a 16 KiB read;
//   tcp_ping            32 bytes each way between two TcpSockets over loopback per item:
//                       round-trip latency through the coroutine API (compare with the async
//                       benchmark readiness_ping, the same without TcpSocket);
//   tcp_stream          bulk transfer over loopback (write_all 64 KiB / read_some into a
//                       ReceiveBuffer): throughput.

#include <degitx/async/async.hpp>
#include <degitx/net/net.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

namespace degitx::net {
namespace {

using async::Task;

void BM_parse_v4(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(IpAddress::parse("192.168.100.200"));
    }
}
BENCHMARK(BM_parse_v4);

void BM_parse_v6(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(IpAddress::parse("2001:db8:85a3::8a2e:370:7334"));
    }
}
BENCHMARK(BM_parse_v6);

void BM_inet_pton_v4(benchmark::State& state) {
    std::array<unsigned char, 16> bytes{};
    for (auto _ : state) {
        benchmark::DoNotOptimize(::inet_pton(AF_INET, "192.168.100.200", bytes.data()));
    }
}
BENCHMARK(BM_inet_pton_v4);

void BM_inet_pton_v6(benchmark::State& state) {
    std::array<unsigned char, 16> bytes{};
    for (auto _ : state) {
        benchmark::DoNotOptimize(
            ::inet_pton(AF_INET6, "2001:db8:85a3::8a2e:370:7334", bytes.data()));
    }
}
BENCHMARK(BM_inet_pton_v6);

void BM_format_v6(benchmark::State& state) {
    const IpAddress address = IpAddress::parse("2001:db8:85a3::8a2e:370:7334").value();
    std::string text;
    for (auto _ : state) {
        text.clear();
        address.append_to(text);
        benchmark::DoNotOptimize(text.data());
    }
}
BENCHMARK(BM_format_v6);

void BM_parse_endpoint(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(Endpoint::parse("[2001:db8::1]:8443"));
    }
}
BENCHMARK(BM_parse_endpoint);

void BM_send_buffer_small(benchmark::State& state) {
    SendBuffer buffer;
    const std::string message(40, 'm');
    std::array<ConstBuffer, kMaxIoBuffers> slices{};
    for (auto _ : state) {
        buffer.append(std::string_view(message));
        std::size_t count = buffer.gather(slices);
        benchmark::DoNotOptimize(count);
        buffer.pop_front(buffer.size());
    }
}
BENCHMARK(BM_send_buffer_small);

void BM_send_buffer_burst(benchmark::State& state) {
    SendBuffer buffer;
    const std::string message(40, 'm');
    std::array<ConstBuffer, kMaxIoBuffers> slices{};
    constexpr int kMessages = 64;
    for (auto _ : state) {
        for (int i = 0; i < kMessages; ++i) {
            buffer.append(std::string_view(message));
        }
        benchmark::DoNotOptimize(buffer.gather(slices));
        buffer.pop_front(buffer.size());
    }
    state.SetItemsProcessed(state.iterations() * kMessages);
}
BENCHMARK(BM_send_buffer_burst);

void BM_receive_buffer(benchmark::State& state) {
    ReceiveBuffer buffer;
    constexpr std::size_t kRead = std::size_t{16} * 1024;
    for (auto _ : state) {
        const auto space = buffer.prepare(kRead);
        benchmark::DoNotOptimize(space.data());
        buffer.commit(kRead);
        buffer.consume(kRead);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kRead));
}
BENCHMARK(BM_receive_buffer);

std::unique_ptr<async::EventLoop> make_loop() {
    return async::EventLoop::create().value();
}

// A connected pair of TcpSockets on `loop`.
std::pair<TcpSocket, TcpSocket> connected_pair(async::EventLoop& loop) {
    TcpListener listener =
        TcpListener::listen(loop, Endpoint{IpAddress::loopback(IpFamily::v4), 0}).value();
    const Endpoint target = listener.local_endpoint().value();
    auto [client, server] =
        async::sync_wait(loop, async::when_all(TcpSocket::connect(target), listener.accept()));
    TcpSocket a = std::move(client).value();
    TcpSocket b = std::move(server).value();
    static_cast<void>(a.set_no_delay(true));
    static_cast<void>(b.set_no_delay(true));
    return {std::move(a), std::move(b)};
}

Task<Status> echo(TcpSocket* socket, std::int64_t rounds) {
    std::array<std::byte, 32> buffer{};
    for (std::int64_t i = 0; i < rounds; ++i) {
        DEGITX_CO_TRY(co_await socket->read_exact(buffer));
        DEGITX_CO_TRY(co_await socket->write_all(buffer));
    }
    co_return Status();
}

Task<Status> ping(TcpSocket* socket, std::int64_t rounds) {
    std::array<std::byte, 32> buffer{};
    for (std::int64_t i = 0; i < rounds; ++i) {
        DEGITX_CO_TRY(co_await socket->write_all(buffer));
        DEGITX_CO_TRY(co_await socket->read_exact(buffer));
    }
    co_return Status();
}

void BM_tcp_ping(benchmark::State& state) {
    const auto loop = make_loop();
    auto [a, b] = connected_pair(*loop);
    constexpr std::int64_t kRounds = 1000;
    for (auto _ : state) {
        auto [pinged, echoed] =
            async::sync_wait(*loop, async::when_all(ping(&a, kRounds), echo(&b, kRounds)));
        if (!pinged || !echoed) {
            state.SkipWithError("socket error");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations() * kRounds);
}
BENCHMARK(BM_tcp_ping)->UseRealTime();

constexpr std::size_t kStreamBytes = std::size_t{64} * 1024 * 1024;

Task<Status> send_stream(TcpSocket* socket) {
    std::array<std::byte, 64 * 1024> block{};
    for (std::size_t sent = 0; sent < kStreamBytes; sent += block.size()) {
        DEGITX_CO_TRY(co_await socket->write_all(block));
    }
    co_return Status();
}

Task<Status> receive_stream(TcpSocket* socket) {
    ReceiveBuffer buffer;
    std::size_t received = 0;
    while (received < kStreamBytes) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await socket->read_some(buffer, 64 * 1024));
        if (n == 0) {
            co_return Error(Errc::closed);
        }
        received += buffer.size();
        buffer.consume(buffer.size());
    }
    co_return Status();
}

void BM_tcp_stream(benchmark::State& state) {
    const auto loop = make_loop();
    auto [a, b] = connected_pair(*loop);
    for (auto _ : state) {
        auto [sent, received] =
            async::sync_wait(*loop, async::when_all(send_stream(&a), receive_stream(&b)));
        if (!sent || !received) {
            state.SkipWithError("socket error");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kStreamBytes));
}
BENCHMARK(BM_tcp_stream)->UseRealTime()->Unit(benchmark::kMillisecond);

} // namespace
} // namespace degitx::net
