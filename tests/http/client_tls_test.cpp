// http::Client over TLS: https URLs, the server's certificate checked against ClientOptions::tls
// or the system's roots, connections reused like plain ones.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/tcp.hpp>
#include <degitx/tls/context.hpp>
#include <degitx/tls/stream.hpp>
#include <degitx/tls/trust_store.hpp>

#include <gtest/gtest.h>

#include <format>
#include <memory>
#include <string>
#include <utility>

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
    co_return co_await exchange.respond(Response{}, "secure " + exchange.request().target);
}

Task<Status> fetch_twice(Client* trusting, Client* system, std::string base) {
    for (const std::string_view path : {"/one", "/two"}) {
        DEGITX_CO_TRY_ASSIGN(const ClientResponse response,
                             co_await trusting->get(base + std::string(path)));
        EXPECT_EQ(response.body, "secure " + std::string(path));
    }
    EXPECT_EQ(trusting->connections(), 1U);
    // The test CA is not among the system's roots. iOS has no system roots to load yet.
    const Result<ClientResponse> refused = co_await system->get(base + "/three");
    EXPECT_EQ(refused.error().code(),
              DEGITX_OS_IOS == 1 ? Errc::unsupported : Errc::permission_denied)
        << refused.error().message();
    co_return Status{};
}

Task<void> serve(Server* server, net::TcpListener* listener, Status* served) {
    *served = co_await server->run(*listener);
}

Task<Status> scenario(Server* server, net::TcpListener* listener, Task<Status> client) {
    async::TaskScope scope(co_await async::current_loop());
    Status served;
    scope.spawn(serve(server, listener, &served));
    Status result = co_await std::move(client);
    scope.request_stop();
    co_await scope.join();
    EXPECT_TRUE(served) << served.error().message();
    co_return result;
}

TEST(ClientTlsTest, FetchesOverTls) {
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
    Server server([](Exchange& exchange) { return hello(exchange); },
                  {.accept_stream = [server_context](net::TcpSocket socket) {
                      return tls_accept(server_context, std::move(socket));
                  }});
    Client trusting(*pool, {.tls = tls::Context::client({.trust = &roots}).value()});
    Client system(*pool);
    const std::string base =
        std::format("https://{}", listener.local_endpoint().value().to_string());
    const Status result = async::sync_wait(
        *loop, scenario(&server, &listener, fetch_twice(&trusting, &system, base)));
    EXPECT_TRUE(result) << result.error().message();
}

} // namespace
} // namespace degitx::http::test
