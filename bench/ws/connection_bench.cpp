// ws::Connection costs over in-memory streams (no system calls: the library's own work).
//
//   broadcast_prepared/N   one 100-byte text message to N server connections: encoded once
//                          as a PreparedMessage, the same frame written to each
//   broadcast_each/N       the same with send(text, data): checked and framed per connection
//   client_send_1k         a client sending 1 KiB binary messages: a fresh masking key and a
//                          masked copy each
//   receive_small          a server receiving 100-byte text messages from masked frames that
//                          arrive 16 KiB at a time: reads, unmasking, UTF-8, keep-alive timer

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/upgraded.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/io.hpp>
#include <degitx/ws/connection.hpp>
#include <degitx/ws/frame.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Stream types for AnyStream's coroutine templates live in a named namespace (GCC's
// -Wsubobject-linkage rejects anonymous-namespace types in them).
namespace degitx::ws::bench {

// Takes every write; has nothing to read.
class NullStream {
public:
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    async::Task<Result<std::size_t>> read_some(net::MutableBuffer /*buffer*/) {
        co_return std::size_t{0};
    }
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    async::Task<Status> write_all(net::ConstBuffer data) {
        benchmark::DoNotOptimize(data.data());
        co_return Status{};
    }
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    async::Task<Status> write_all(std::span<const net::ConstBuffer> buffers) {
        benchmark::DoNotOptimize(buffers.data());
        co_return Status{};
    }
};

// Reads return `wire` over and over; writes are taken.
class ReplayStream {
public:
    explicit ReplayStream(std::shared_ptr<const std::string> wire) : wire_(std::move(wire)) {}

    async::Task<Result<std::size_t>> read_some(net::MutableBuffer buffer) {
        const std::size_t n = std::min(buffer.size(), wire_->size() - at_);
        std::memcpy(buffer.data(), wire_->data() + at_, n);
        at_ = (at_ + n) % wire_->size();
        co_return n;
    }
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    async::Task<Status> write_all(net::ConstBuffer /*data*/) { co_return Status{}; }

private:
    std::shared_ptr<const std::string> wire_;
    std::size_t at_ = 0;
};

} // namespace degitx::ws::bench

namespace degitx::ws {
namespace {

using async::Task;

std::string message_text() {
    std::string text =
        "news: \xD0\x9D\xD0\xBE\xD0\xB2\xD0\xBE\xD1\x81\xD1\x82\xD0\xB8 \xE2\x82\xAC ";
    while (text.size() < 100) {
        text.push_back(static_cast<char>('a' + text.size() % 26));
    }
    return text;
}

template <class S>
Connection over(S stream, Role role) {
    return Connection(http::Upgraded{.stream = net::AnyStream(std::move(stream))}, role);
}

std::vector<Connection> server_connections(std::size_t count) {
    std::vector<Connection> connections;
    for (std::size_t i = 0; i < count; ++i) {
        connections.push_back(over(bench::NullStream{}, Role::server));
    }
    return connections;
}

Task<Status> broadcast_prepared(std::vector<Connection>* connections, std::string_view text) {
    DEGITX_CO_TRY_ASSIGN(const PreparedMessage message,
                         PreparedMessage::make(MessageType::text, text));
    for (Connection& connection : *connections) {
        DEGITX_CO_TRY(co_await connection.send(message));
    }
    co_return Status{};
}

Task<Status> broadcast_each(std::vector<Connection>* connections, std::string_view text) {
    for (Connection& connection : *connections) {
        DEGITX_CO_TRY(co_await connection.send_text(text));
    }
    co_return Status{};
}

template <auto Broadcast>
void run_broadcast(benchmark::State& state) {
    const auto loop = async::EventLoop::create().value();
    std::vector<Connection> connections =
        server_connections(static_cast<std::size_t>(state.range(0)));
    const std::string text = message_text();
    for (auto _ : state) {
        if (!async::sync_wait(*loop, Broadcast(&connections, text))) {
            state.SkipWithError("send failed");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}

void BM_broadcast_prepared(benchmark::State& state) {
    run_broadcast<broadcast_prepared>(state);
}
BENCHMARK(BM_broadcast_prepared)->Arg(100)->Arg(1000);

void BM_broadcast_each(benchmark::State& state) {
    run_broadcast<broadcast_each>(state);
}
BENCHMARK(BM_broadcast_each)->Arg(100)->Arg(1000);

constexpr int kBatch = 1000;

Task<Status> send_batch(Connection* connection, std::string_view data) {
    for (int i = 0; i < kBatch; ++i) {
        DEGITX_CO_TRY(co_await connection->send_binary(data));
    }
    co_return Status{};
}

void BM_client_send_1k(benchmark::State& state) {
    const auto loop = async::EventLoop::create().value();
    Connection client = over(bench::NullStream{}, Role::client);
    const std::string data(1024, 'x');
    for (auto _ : state) {
        if (!async::sync_wait(*loop, send_batch(&client, data))) {
            state.SkipWithError("send failed");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations() * kBatch);
    state.SetBytesProcessed(state.iterations() * kBatch * static_cast<std::int64_t>(data.size()));
}
BENCHMARK(BM_client_send_1k);

Task<Status> receive_batch(Connection* connection) {
    for (int i = 0; i < kBatch; ++i) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await connection->receive());
        benchmark::DoNotOptimize(message->data.data());
    }
    co_return Status{};
}

void BM_receive_small(benchmark::State& state) {
    const auto loop = async::EventLoop::create().value();
    constexpr MaskKey kKey{std::byte{0x37}, std::byte{0xFA}, std::byte{0x21}, std::byte{0x3D}};
    const std::string text = message_text();
    auto wire = std::make_shared<std::string>();
    for (int i = 0; i < kBatch; ++i) {
        append_frame(*wire, Opcode::text, text, {.mask = kKey});
    }
    Connection server = over(bench::ReplayStream(wire), Role::server);
    for (auto _ : state) {
        if (!async::sync_wait(*loop, receive_batch(&server))) {
            state.SkipWithError("receive failed");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations() * kBatch);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(wire->size()));
}
BENCHMARK(BM_receive_small);

} // namespace
} // namespace degitx::ws
