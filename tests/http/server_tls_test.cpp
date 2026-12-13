// http::Server over TLS: ServerOptions::accept_stream runs the handshake, the rest is the same.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/tcp.hpp>
#include <degitx/tls/context.hpp>
#include <degitx/tls/stream.hpp>
#include <degitx/tls/trust_store.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "http/raw_client.hpp"
#include "tls/certificates.hpp"

namespace degitx::http::test {
namespace {

using async::Task;
using TlsStream = tls::Stream<net::TcpSocket>;

Task<Result<net::AnyStream>> tls_accept(tls::Context context, net::TcpSocket socket) {
    DEGITX_CO_TRY_ASSIGN(TlsStream stream,
                         co_await TlsStream::accept(std::move(context), std::move(socket)));
    co_return net::AnyStream(std::move(stream));
}

Task<Status> hello(Exchange& exchange) {
    co_return co_await exchange.respond(Response{}, "over tls " + exchange.request().target);
}

Task<Status> tls_client(net::Endpoint target, tls::Context context) {
    DEGITX_CO_TRY_ASSIGN(net::TcpSocket socket, co_await net::TcpSocket::connect(target));
    DEGITX_CO_TRY_ASSIGN(TlsStream stream, co_await TlsStream::connect(
                                               std::move(context), std::move(socket), "localhost"));
    RawClient client{net::AnyStream(std::move(stream))};
    for (const std::string_view path : {"/one", "/two"}) {
        DEGITX_CO_TRY(co_await client.send(get(path)));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.body, "over tls " + std::string(path));
        EXPECT_TRUE(reply.keep_alive);
    }
    co_return Status{};
}

Task<void> serve(Server* server, net::TcpListener* listener, Status* served) {
    *served = co_await server->run(*listener);
}

Task<Status> scenario(Server* server, net::TcpListener* listener, tls::Context client) {
    async::TaskScope scope(co_await async::current_loop());
    Status served;
    scope.spawn(serve(server, listener, &served));
    Status result = co_await tls_client(listener->local_endpoint().value(), std::move(client));
    scope.request_stop();
    co_await scope.join();
    EXPECT_TRUE(served) << served.error().message();
    co_return result;
}

TEST(ServerTlsTest, ServesOverTls) {
    const tls::test::Issued ca = tls::test::make_ca("degitx test CA");
    const tls::test::Issued leaf = tls::test::make_leaf(ca, {.dns_names = {"localhost"}});
    const tls::Context server_context =
        tls::Context::server(
            {.certificate_chain_pem = leaf.certificate_pem, .private_key_pem = leaf.key_pem})
            .value();
    const tls::TrustStore roots = tls::TrustStore::from_pem(ca.certificate_pem).value();
    const tls::Context client_context = tls::Context::client({.trust = &roots}).value();

    const auto loop = async::EventLoop::create().value();
    net::TcpListener listener =
        net::TcpListener::listen(*loop, {net::IpAddress::loopback(net::IpFamily::v4), 0}).value();
    Server server([](Exchange& exchange) { return hello(exchange); },
                  {.accept_stream = [server_context](net::TcpSocket socket) {
                      return tls_accept(server_context, std::move(socket));
                  }});
    const Status result = async::sync_wait(*loop, scenario(&server, &listener, client_context));
    EXPECT_TRUE(result) << result.error().message();
}

} // namespace
} // namespace degitx::http::test
