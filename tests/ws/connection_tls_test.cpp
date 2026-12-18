// ws::connect to a wss URL and ws::accept behind an http::Server over TLS: one task sends large
// messages while another receives their echoes, so the TLS stream reads and writes at once.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/async/when.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/tcp.hpp>
#include <degitx/tls/context.hpp>
#include <degitx/tls/stream.hpp>
#include <degitx/tls/trust_store.hpp>
#include <degitx/ws/connection.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "tls/certificates.hpp"

namespace degitx::ws::test {
namespace {

using async::Task;
using TlsStream = tls::Stream<net::TcpSocket>;

constexpr int kMessages = 4;

Task<Result<net::AnyStream>> tls_accept(tls::Context context, net::TcpSocket socket) {
    DEGITX_CO_TRY_ASSIGN(TlsStream stream,
                         co_await TlsStream::accept(std::move(context), std::move(socket)));
    co_return net::AnyStream(std::move(stream));
}

Task<Status> echo(http::Exchange& exchange) {
    DEGITX_CO_TRY_ASSIGN(Connection ws, co_await accept(exchange));
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws.receive());
        if (!message) {
            co_return Status{};
        }
        DEGITX_CO_TRY(co_await ws.send(message->type, message->data));
    }
}

std::string message_number(int i) {
    return std::string(std::size_t{1} << 20U, static_cast<char>('a' + i));
}

Task<Status> send_all(Connection* ws, const std::vector<std::string>* messages) {
    for (const std::string& message : *messages) {
        DEGITX_CO_TRY(co_await ws->send_binary(message));
    }
    co_return Status{};
}

Task<Status> receive_echoes(Connection* ws, const std::vector<std::string>* messages) {
    for (const std::string& expected : *messages) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> echoed, co_await ws->receive());
        EXPECT_TRUE(echoed.has_value() && echoed->data == expected);
    }
    co_return Status{};
}

Task<Status> talk(http::Client* client, std::string url) {
    DEGITX_CO_TRY_ASSIGN(Connection ws, co_await connect(*client, url::Url::parse(url).value()));
    std::vector<std::string> messages;
    for (int i = 0; i < kMessages; ++i) {
        messages.push_back(message_number(i));
    }
    // Not unpacked with a structured binding: GCC 15 (-O3) then warns (-Wmaybe-uninitialized)
    // that the coroutine frame's cleanup reads the awaited tuple before it is built.
    auto results =
        co_await async::when_all(send_all(&ws, &messages), receive_echoes(&ws, &messages));
    DEGITX_CO_TRY(std::get<0>(results));
    DEGITX_CO_TRY(std::get<1>(results));
    co_return co_await ws.close();
}

Task<void> serve(http::Server* server, net::TcpListener* listener, Status* served) {
    *served = co_await server->run(*listener);
}

Task<Status> scenario(http::Server* server, net::TcpListener* listener, Task<Status> client) {
    async::TaskScope scope(co_await async::current_loop());
    Status served;
    scope.spawn(serve(server, listener, &served));
    Status result = co_await std::move(client);
    scope.request_stop();
    co_await scope.join();
    EXPECT_TRUE(served) << served.error().message();
    co_return result;
}

TEST(ConnectionTlsTest, ReadsAndWritesAtOnceOverTls) {
    const tls::test::Issued ca = tls::test::make_ca("degitx test CA");
    const tls::test::Issued leaf = tls::test::make_leaf(ca, {.ip_addresses = {"127.0.0.1"}});
    const tls::Context server_context =
        tls::Context::server(
            {.certificate_chain_pem = leaf.certificate_pem, .private_key_pem = leaf.key_pem})
            .value();
    const tls::TrustStore roots = tls::TrustStore::from_pem(ca.certificate_pem).value();

    const auto loop = async::EventLoop::create().value();
    const auto pool = async::ThreadPool::create({.workers = 1}).value();
    net::TcpListener listener =
        net::TcpListener::listen(*loop, {net::IpAddress::loopback(net::IpFamily::v4), 0}).value();
    http::Server server([](http::Exchange& exchange) { return echo(exchange); },
                        {.accept_stream = [server_context](net::TcpSocket socket) {
                            return tls_accept(server_context, std::move(socket));
                        }});
    http::Client client(*pool, {.tls = tls::Context::client({.trust = &roots}).value()});
    const std::string url =
        std::format("wss://{}/echo", listener.local_endpoint().value().to_string());
    const Status result = async::sync_wait(*loop, scenario(&server, &listener, talk(&client, url)));
    EXPECT_TRUE(result) << result.error().message();
}

} // namespace
} // namespace degitx::ws::test
