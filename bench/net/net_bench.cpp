// degitx::net costs.
//
//   parse_v4 / parse_v6 / format_v6 / parse_address
//                       text forms of addresses (per address); inet_pton_v4 / inet_pton_v6 are
//                       the OS parser as the baseline;
//   send_buffer_small   append a 40-byte message, gather, pop it: the steady drip of small
//                       messages (allocates nothing after the first);
//   send_buffer_burst   64 small messages packed, then one gather and pop of everything;
//   receive_buffer      prepare + commit + consume of a 16 KiB read;
//   tcp_ping            32 bytes each way between two TcpSockets over loopback per item:
//                       round-trip latency through the coroutine API (compare with the async
//                       benchmark readiness_ping, the same without TcpSocket);
//   tcp_ping_callback   the same from callbacks (watch and the try_ operations);
//   tcp_connect         one connection over loopback, set up and closed; max_ms is the slowest;
//   tcp_stream          bulk transfer over loopback (write_all 64 KiB / read_some into a
//                       ReceiveBuffer): throughput;
//   udp_single          datagrams of 1200 bytes over loopback, one call each (try_send_to and
//                       try_receive_from): the baseline of the batches;
//   udp_batch/0, /1     the same through a UdpSendBatch and a UdpReceiveBatch, without and with
//                       UdpOptions::offload;
//   udp_send_one/0, /1  a single small datagram sent alone, through try_send_to and through a
//                       batch: what a batch costs where it saves nothing;
//   udp_send_batch      filling a batch, the system calls left out (per datagram).

#include <degitx/async/async.hpp>
#include <degitx/net/net.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <chrono>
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

void BM_parse_address(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(Address::parse("[2001:db8::1]:8443"));
    }
}
BENCHMARK(BM_parse_address);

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
        TcpListener::listen(loop, Address{IpAddress::loopback(IpFamily::v4), 0}).value();
    const Address target = listener.local_address().value();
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

void BM_tcp_ping_callback(benchmark::State& state) {
    const auto loop = make_loop();
    auto [a, b] = connected_pair(*loop);
    std::int64_t rounds = 0;
    bool failed = false;
    // Reads a message and sends it back; messages this small come and go whole.
    const auto bounce = [&failed](TcpSocket& socket) {
        std::array<std::byte, 32> buffer{};
        const Result<IoResult> read = socket.try_read_some(buffer);
        if (!read || read->would_block || !socket.try_write_some(buffer)) {
            failed = true;
        }
    };
    static_cast<void>(b.watch(async::Interest::read, [&](async::IoEvents) { bounce(b); }));
    static_cast<void>(a.watch(async::Interest::read, [&](async::IoEvents) {
        ++rounds;
        bounce(a);
    }));
    const std::array<std::byte, 32> first{};
    static_cast<void>(a.try_write_some(first));
    for (auto _ : state) {
        const std::int64_t target = rounds + 1;
        while (rounds < target && !failed) {
            benchmark::DoNotOptimize(loop->run_once());
        }
        if (failed) {
            state.SkipWithError("socket error");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_tcp_ping_callback)->UseRealTime();

void BM_tcp_connect(benchmark::State& state) {
    const auto loop = make_loop();
    TcpListener listener =
        TcpListener::listen(*loop, Address{IpAddress::loopback(IpFamily::v4), 0}).value();
    const Address target = listener.local_address().value();
    std::chrono::duration<double, std::milli> slowest{0};
    for (auto _ : state) {
        const auto start = std::chrono::steady_clock::now();
        auto [client, server] =
            async::sync_wait(*loop, async::when_all(TcpSocket::connect(target), listener.accept()));
        if (!client || !server) {
            state.SkipWithError("socket error");
            break;
        }
        slowest = std::max<decltype(slowest)>(slowest, std::chrono::steady_clock::now() - start);
        client->close_with_reset(); // no TIME_WAIT: the ports must last
    }
    state.counters["max_ms"] = slowest.count();
}
BENCHMARK(BM_tcp_connect)->UseRealTime()->Unit(benchmark::kMicrosecond);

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

constexpr std::size_t kDatagram = 1200;
constexpr std::int64_t kDatagrams = 48; // in flight at once: fits any receive buffer

struct UdpPair {
    std::unique_ptr<async::EventLoop> loop = make_loop();
    UdpSocket sender;
    UdpSocket receiver;
    Address to;

    explicit UdpPair(const UdpOptions& options) {
        const Address any_port{.ip = IpAddress::loopback(IpFamily::v4), .port = 0};
        sender = UdpSocket::bind(*loop, any_port, options).value();
        receiver = UdpSocket::bind(*loop, any_port, options).value();
        static_cast<void>(receiver.set_receive_buffer_size(1 << 20));
        to = receiver.local_address().value();
    }
};

void BM_udp_single(benchmark::State& state) {
    UdpPair sockets({});
    const std::array<std::byte, kDatagram> datagram{};
    std::array<std::byte, 1500> buffer{};
    for (auto _ : state) {
        for (std::int64_t i = 0; i < kDatagrams; ++i) {
            benchmark::DoNotOptimize(sockets.sender.try_send_to(datagram, sockets.to));
        }
        for (std::int64_t received = 0; received < kDatagrams;) {
            if (sockets.receiver.try_receive_from(buffer).value()) {
                ++received;
            }
        }
    }
    state.SetItemsProcessed(state.iterations() * kDatagrams);
    state.SetBytesProcessed(state.iterations() * kDatagrams * static_cast<std::int64_t>(kDatagram));
}
BENCHMARK(BM_udp_single)->UseRealTime();

void BM_udp_batch(benchmark::State& state) {
    UdpPair sockets({.offload = state.range(0) != 0});
    const std::array<std::byte, kDatagram> datagram{};
    UdpSendBatch outgoing;
    UdpReceiveBatch incoming(1500);
    std::int64_t receives = 0;
    for (auto _ : state) {
        for (std::int64_t i = 0; i < kDatagrams; ++i) {
            benchmark::DoNotOptimize(outgoing.add(datagram, sockets.to));
        }
        benchmark::DoNotOptimize(sockets.sender.try_send(outgoing));
        for (std::int64_t received = 0; received < kDatagrams; ++receives) {
            static_cast<void>(sockets.receiver.try_receive(incoming));
            for (const BatchDatagram& each : incoming) {
                benchmark::DoNotOptimize(each.data.data());
                ++received;
            }
        }
    }
    state.SetItemsProcessed(state.iterations() * kDatagrams);
    state.SetBytesProcessed(state.iterations() * kDatagrams * static_cast<std::int64_t>(kDatagram));
    state.counters["receives"] =
        benchmark::Counter(static_cast<double>(receives), benchmark::Counter::kAvgIterations);
    state.counters["cut"] = sockets.sender.offload().segmented_send ? 1 : 0;
    state.counters["merged"] = sockets.receiver.offload().merged_receive ? 1 : 0;
}
BENCHMARK(BM_udp_batch)->Arg(0)->Arg(1)->UseRealTime();

void BM_udp_send_one(benchmark::State& state) {
    UdpPair sockets({});
    const std::array<std::byte, 40> datagram{};
    UdpSendBatch batch;
    const bool batched = state.range(0) != 0;
    for (auto _ : state) {
        if (batched) {
            benchmark::DoNotOptimize(batch.add(datagram, sockets.to));
            benchmark::DoNotOptimize(sockets.sender.try_send(batch));
        } else {
            benchmark::DoNotOptimize(sockets.sender.try_send_to(datagram, sockets.to));
        }
    }
}
BENCHMARK(BM_udp_send_one)->Arg(0)->Arg(1);

void BM_udp_send_batch(benchmark::State& state) {
    UdpSendBatch batch;
    const Address to{.ip = IpAddress::loopback(IpFamily::v4), .port = 1000};
    const std::array<std::byte, 64> datagram{};
    for (auto _ : state) {
        for (std::int64_t i = 0; i < kDatagrams; ++i) {
            benchmark::DoNotOptimize(batch.add(datagram, to));
        }
        batch.clear();
    }
    state.SetItemsProcessed(state.iterations() * kDatagrams);
}
BENCHMARK(BM_udp_send_batch);

} // namespace
} // namespace degitx::net
