// http::Client against http::Server over loopback TCP (and a scripted raw server for what a
// well-behaved server does not do): requests and their fields, the pool, streamed bodies,
// redirects, decompression, limits, timeouts, retries on stale connections, conditional
// requests and upgrades.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/sleep.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/config.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/tcp.hpp>

#if DEGITX_HAS_COMPRESS
#include <degitx/compress/compress.hpp>
#endif

#include <gtest/gtest.h>

#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace degitx::http::test {
namespace {

using namespace std::chrono_literals;
using async::Task;

const net::Endpoint kLoopbackAnyPort{net::IpAddress::loopback(net::IpFamily::v4), 0};

#define EXPECT_OK(status) EXPECT_TRUE(status) << (status).error().message()

// What the server saw.
struct Seen {
    std::set<std::uint16_t> connections; // client ports
    int requests = 0;
};

// --- The server's routes -----------------------------------------------------------------------

// Copies a request field into the response as X-<name> (absent: not copied).
Status echo_field(const Request& request, std::string_view field, Response& response) {
    if (const std::optional<std::string_view> value = request.headers.get(field)) {
        return response.headers.add(std::format("X-{}", field), *value);
    }
    return {};
}

#if DEGITX_HAS_COMPRESS
std::string packed(std::string_view text, compress::Format format) {
    return compress::compress(text, {.format = format}).value();
}
#endif

Task<Status> route(Exchange& exchange, Seen* seen) {
    seen->connections.insert(exchange.peer().port);
    ++seen->requests;
    const Request& request = exchange.request();
    const std::string_view target = request.target;
    Response response;
    DEGITX_CO_TRY(response.headers.add("X-Method", request.method));
    DEGITX_CO_TRY(response.headers.add("X-Target", request.target));
    for (const std::string_view field :
         {"Host", "User-Agent", "Accept-Encoding", "Content-Length", "Content-Type",
          "Authorization", "If-None-Match", "If-Modified-Since"}) {
        DEGITX_CO_TRY(echo_field(request, field, response));
    }
    DEGITX_CO_TRY_ASSIGN(const std::string body, co_await exchange.read_body(1U << 20U));

    // /to/<status>?<location>: a redirect; /loop redirects to itself.
    if (const std::size_t query = target.find('?');
        target.starts_with("/to/") && query != std::string_view::npos) {
        const std::string_view digits = target.substr(4, query - 4);
        std::from_chars(digits.data(), digits.data() + digits.size(), response.status);
        DEGITX_CO_TRY(response.headers.add("Location", target.substr(query + 1)));
        co_return co_await exchange.respond(std::move(response), "moved");
    }
    if (target == "/loop") {
        response.status = 302;
        DEGITX_CO_TRY(response.headers.add("Location", "/loop"));
        co_return co_await exchange.respond(std::move(response), "moved");
    }
    if (target == "/chunks") {
        DEGITX_CO_TRY(co_await exchange.start_response(std::move(response)));
        for (const std::string_view piece : {"one ", "two ", "three"}) {
            DEGITX_CO_TRY(co_await exchange.write(piece));
        }
        Headers trailers;
        DEGITX_CO_TRY(trailers.add("X-Sum", "3"));
        co_return co_await exchange.finish(trailers);
    }
    if (target == "/slow") {
        DEGITX_CO_TRY(co_await async::sleep_for(300ms));
        co_return co_await exchange.respond(std::move(response), "slow");
    }
    if (target == "/big") {
        co_return co_await exchange.respond(std::move(response), std::string(4096, 'b'));
    }
    if (target == "/short-keep-alive") {
        DEGITX_CO_TRY(response.headers.add("Keep-Alive", "timeout=1"));
        co_return co_await exchange.respond(std::move(response), "short");
    }
    if (target == "/etag") {
        if (request.headers.get("If-None-Match") == "\"v1\"") {
            response.status = 304;
            co_return co_await exchange.respond(std::move(response));
        }
        DEGITX_CO_TRY(response.headers.add("ETag", "\"v1\""));
        DEGITX_CO_TRY(response.headers.add("Last-Modified", "Sun, 06 Nov 1994 08:49:37 GMT"));
        co_return co_await exchange.respond(std::move(response), "tagged");
    }
    if (target == "/upgrade") {
        DEGITX_CO_TRY(response.headers.add("Connection", "Upgrade"));
        DEGITX_CO_TRY(response.headers.add("Upgrade", "echo"));
        response.status = 101;
        DEGITX_CO_TRY_ASSIGN(Upgraded upgraded, co_await exchange.upgrade(std::move(response)));
        // Echo what follows, upper-cased, until the client ends its stream.
        std::string text = std::move(upgraded.buffered);
        std::array<std::byte, 256> buffer{};
        while (true) {
            if (!text.empty()) {
                for (char& c : text) {
                    c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
                }
                DEGITX_CO_TRY(co_await upgraded.stream.write_all(text));
                text.clear();
            }
            DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await upgraded.stream.read_some(buffer));
            if (n == 0) {
                co_return Status{};
            }
            text.assign(reinterpret_cast<const char*>(buffer.data()), n);
        }
    }
#if DEGITX_HAS_COMPRESS
    const std::string text = "compressible text, " + std::string(200, 'z');
    if (target == "/gzip" || target == "/deflate" || target == "/raw-deflate") {
        const compress::Format format = target == "/gzip"      ? compress::Format::gzip
                                        : target == "/deflate" ? compress::Format::zlib
                                                               : compress::Format::raw;
        DEGITX_CO_TRY(
            response.headers.add("Content-Encoding", target == "/gzip" ? "gzip" : "deflate"));
        co_return co_await exchange.respond(std::move(response), packed(text, format));
    }
    if (target == "/corrupt-gzip") {
        DEGITX_CO_TRY(response.headers.add("Content-Encoding", "gzip"));
        co_return co_await exchange.respond(std::move(response), "this is not gzip at all");
    }
    if (target == "/bomb") {
        DEGITX_CO_TRY(response.headers.add("Content-Encoding", "gzip"));
        co_return co_await exchange.respond(
            std::move(response), packed(std::string(1U << 20U, '\0'), compress::Format::gzip));
    }
    if (target == "/empty-gzip") {
        DEGITX_CO_TRY(response.headers.add("Content-Encoding", "gzip"));
        co_return co_await exchange.respond(std::move(response));
    }
#endif
    co_return co_await exchange.respond(std::move(response), body.empty() ? "ok" : body);
}

// --- A scripted raw server ---------------------------------------------------------------------

// Answers the requests on each accepted connection with that connection's replies, in order,
// then closes it. A request is read as its head: the tests send none with a body.
Task<void> scripted(net::TcpListener* listener, std::vector<std::vector<std::string>> script,
                    int* requests) {
    for (const std::vector<std::string>& replies : script) {
        Result<net::TcpSocket> socket = co_await listener->accept();
        if (!socket) {
            co_return;
        }
        net::ReceiveBuffer in;
        for (const std::string& reply : replies) {
            while (in.text().find("\r\n\r\n") == std::string_view::npos) {
                const std::span<std::byte> space = in.prepare(4096);
                const Result<std::size_t> got = co_await socket->read_some(space);
                if (!got || *got == 0) {
                    co_return;
                }
                in.commit(*got);
            }
            in.consume(in.text().find("\r\n\r\n") + 4);
            ++*requests;
            if (!co_await socket->write_all(reply)) {
                co_return;
            }
        }
    }
}

// --- The fixture -------------------------------------------------------------------------------

class ClientTest : public ::testing::Test {
protected:
    void SetUp() override {
        loop_ = async::EventLoop::create().value();
        pool_ = async::ThreadPool::create({.workers = 1}).value();
        listener_ = net::TcpListener::listen(*loop_, kLoopbackAnyPort).value();
        base_ = std::format("http://{}", listener_.local_endpoint().value().to_string());
    }

    [[nodiscard]] url::Url at(std::string_view path) const {
        return url::Url::parse(base_ + std::string(path)).value();
    }

    // Runs `scenario` while an http::Server with route() serves.
    Status serve(Task<Status> scenario, ServerOptions options = {}) {
        Server server([this](Exchange& exchange) { return route(exchange, &seen_); },
                      std::move(options));
        return async::sync_wait(*loop_, with_server(&server, &listener_, std::move(scenario)));
    }

    // Runs `scenario` while scripted() answers.
    Status script(std::vector<std::vector<std::string>> replies, Task<Status> scenario) {
        return async::sync_wait(*loop_, with_script(&listener_, std::move(replies),
                                                    std::move(scenario), &scripted_requests_));
    }

    static Task<Status> with_server(Server* server, net::TcpListener* listener,
                                    Task<Status> scenario) {
        async::TaskScope scope(co_await async::current_loop());
        Status served;
        scope.spawn(run_server(server, listener, &served));
        Status result = co_await std::move(scenario);
        scope.request_stop();
        co_await scope.join();
        EXPECT_OK(served);
        co_return result;
    }

    static Task<void> run_server(Server* server, net::TcpListener* listener, Status* served) {
        *served = co_await server->run(*listener);
    }

    static Task<Status> with_script(net::TcpListener* listener,
                                    std::vector<std::vector<std::string>> replies,
                                    Task<Status> scenario, int* requests) {
        async::TaskScope scope(co_await async::current_loop());
        scope.spawn(scripted(listener, std::move(replies), requests));
        Status result = co_await std::move(scenario);
        scope.request_stop();
        co_await scope.join();
        co_return result;
    }

    std::unique_ptr<async::EventLoop> loop_;
    std::unique_ptr<async::ThreadPool> pool_;
    net::TcpListener listener_;
    std::string base_;
    Seen seen_;
    int scripted_requests_ = 0;
};

// --- Requests and the pool ---------------------------------------------------------------------

Task<Status> two_gets(Client* client, url::Url first, url::Url second) {
    DEGITX_CO_TRY_ASSIGN(const ClientResponse a, co_await client->fetch({.url = first}));
    EXPECT_EQ(a.response.status, 200);
    EXPECT_EQ(a.body, "ok");
    EXPECT_EQ(a.response.headers.get("X-Method"), "GET");
    EXPECT_EQ(a.response.headers.get("X-Target"), "/a?x=1");
    EXPECT_EQ(a.response.headers.get("X-Host"), first.authority());
    EXPECT_EQ(a.response.headers.get("X-User-Agent"), "degitx-test");
    EXPECT_FALSE(a.response.headers.contains("X-Content-Length")); // GET without a body
    EXPECT_EQ(a.url.text(), first.text());
    EXPECT_EQ(a.redirects, 0U);
    EXPECT_EQ(client->connections(), 1U);
    EXPECT_EQ(client->idle_connections(), 1U);

    DEGITX_CO_TRY_ASSIGN(const ClientResponse b, co_await client->fetch({.url = second}));
    EXPECT_EQ(b.response.headers.get("X-Target"), "/"); // an empty path is "/"
    EXPECT_EQ(client->connections(), 1U);
    co_return Status{};
}

TEST_F(ClientTest, GetsAndReusesTheConnection) {
    Client client(*pool_, {.user_agent = "degitx-test"});
    EXPECT_OK(serve(two_gets(&client, at("/a?x=1#fragment"), at(""))));
    EXPECT_EQ(seen_.requests, 2);
    EXPECT_EQ(seen_.connections.size(), 1U);
}

Task<Status> post_body(Client* client, url::Url url) {
    ClientRequest request{.method = "POST", .url = url, .body = "payload"};
    DEGITX_CO_TRY(request.headers.add("Content-Type", "text/plain"));
    DEGITX_CO_TRY(request.headers.add("Content-Length", "999")); // replaced by the client
    DEGITX_CO_TRY(request.headers.add("Host", "elsewhere"));     // so is this
    DEGITX_CO_TRY_ASSIGN(const ClientResponse response, co_await client->fetch(request));
    EXPECT_EQ(response.body, "payload");
    EXPECT_EQ(response.response.headers.get("X-Content-Length"), "7");
    EXPECT_EQ(response.response.headers.get("X-Content-Type"), "text/plain");
    EXPECT_EQ(response.response.headers.get("X-Host"), url.authority());
    EXPECT_FALSE(response.response.headers.contains("X-User-Agent")); // none configured

    // An empty POST still says how long its body is.
    DEGITX_CO_TRY_ASSIGN(const ClientResponse empty,
                         co_await client->fetch({.method = "POST", .url = url}));
    EXPECT_EQ(empty.response.headers.get("X-Content-Length"), "0");

    // The client frames the body itself.
    ClientRequest framed{.method = "POST", .url = url, .body = "x"};
    DEGITX_CO_TRY(framed.headers.add("Transfer-Encoding", "chunked"));
    const Result<ClientResponse> refused = co_await client->fetch(framed);
    EXPECT_EQ(refused.error().code(), Errc::invalid_argument);
    co_return Status{};
}

TEST_F(ClientTest, SendsBodiesAndFramesThem) {
    Client client(*pool_);
    EXPECT_OK(serve(post_body(&client, at("/echo"))));
}

Task<Status> head_and_errors(Client* client, url::Url url) {
    DEGITX_CO_TRY_ASSIGN(const ClientResponse head,
                         co_await client->fetch({.method = "HEAD", .url = url}));
    EXPECT_EQ(head.response.status, 200);
    EXPECT_TRUE(head.body.empty());
    EXPECT_EQ(client->idle_connections(), 1U); // a body-less response frees the connection

    const Result<ClientResponse> ftp = co_await client->get("ftp://example.com/file");
    EXPECT_EQ(ftp.error().code(), Errc::invalid_argument);
    const Result<ClientResponse> garbage = co_await client->get("not a url");
    EXPECT_EQ(garbage.error().code(), Errc::parse_error);
    const Result<ClientResponse> bad_method =
        co_await client->fetch({.method = "GET /x", .url = url});
    EXPECT_EQ(bad_method.error().code(), Errc::invalid_argument);
    co_return Status{};
}

TEST_F(ClientTest, HeadRequestsAndInvalidRequests) {
    Client client(*pool_);
    EXPECT_OK(serve(head_and_errors(&client, at("/echo"))));
}

Task<Status> streamed(Client* client, url::Url url) {
    DEGITX_CO_TRY_ASSIGN(ResponseStream stream, co_await client->open({.url = url}));
    EXPECT_EQ(stream.response().status, 200);
    EXPECT_FALSE(stream.body_complete());
    std::string body;
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::string_view piece, co_await stream.read_some());
        if (piece.empty()) {
            break;
        }
        body.append(piece);
    }
    EXPECT_EQ(body, "one two three");
    EXPECT_TRUE(stream.body_complete());
    EXPECT_EQ(stream.trailers().get("X-Sum"), "3");
    EXPECT_EQ(client->idle_connections(), 1U); // back in the pool once the body ended
    co_return Status{};
}

TEST_F(ClientTest, StreamsChunkedBodies) {
    Client client(*pool_);
    EXPECT_OK(serve(streamed(&client, at("/chunks"))));
}

Task<Status> concurrent(Client* client, url::Url slow, url::Url fast) {
    async::TaskScope scope(co_await async::current_loop());
    Status first;
    Status second;
    const auto fetch = [](Client* c, url::Url u, Status* out) -> Task<void> {
        const Result<ClientResponse> response = co_await c->fetch({.url = std::move(u)});
        *out = response ? Status{} : Status{response.error()};
    };
    scope.spawn(fetch(client, std::move(slow), &first));
    scope.spawn(fetch(client, std::move(fast), &second));
    co_await scope.join();
    EXPECT_OK(first);
    EXPECT_OK(second);
    EXPECT_EQ(client->connections(), 1U);
    co_return Status{};
}

TEST_F(ClientTest, LimitsConnectionsPerOrigin) {
    Client client(*pool_, {.max_connections_per_origin = 1});
    EXPECT_OK(serve(concurrent(&client, at("/slow"), at("/echo"))));
    EXPECT_EQ(seen_.requests, 2);
    EXPECT_EQ(seen_.connections.size(), 1U); // the second request waited for the connection
}

Task<Status> idle_expiry(Client* client, url::Url url, url::Url short_lived) {
    DEGITX_CO_TRY(co_await client->fetch({.url = url}));
    EXPECT_EQ(client->idle_connections(), 1U);
    DEGITX_CO_TRY(co_await async::sleep_for(1200ms)); // past idle_timeout and the sweep interval
    DEGITX_CO_TRY(co_await client->fetch({.url = url}));
    // "Keep-Alive: timeout=1" leaves no time to reuse the connection.
    DEGITX_CO_TRY(co_await client->fetch({.url = short_lived}));
    EXPECT_EQ(client->idle_connections(), 0U);
    EXPECT_EQ(client->connections(), 0U);
    co_return Status{};
}

TEST_F(ClientTest, IdleConnectionsExpire) {
    Client client(*pool_, {.idle_timeout = 100ms});
    EXPECT_OK(serve(idle_expiry(&client, at("/echo"), at("/short-keep-alive"))));
    EXPECT_EQ(seen_.connections.size(), 2U);
}

Task<Status> close_idle(Client* client, url::Url url) {
    DEGITX_CO_TRY(co_await client->fetch({.url = url}));
    EXPECT_EQ(client->idle_connections(), 1U);
    client->close_idle();
    EXPECT_EQ(client->idle_connections(), 0U);
    EXPECT_EQ(client->connections(), 0U);
    DEGITX_CO_TRY(co_await client->fetch({.url = url}));
    co_return Status{};
}

TEST_F(ClientTest, CloseIdle) {
    Client client(*pool_);
    EXPECT_OK(serve(close_idle(&client, at("/echo"))));
    EXPECT_EQ(seen_.connections.size(), 2U);
}

// --- Redirects ---------------------------------------------------------------------------------

Task<Status> redirects(Client* client, std::string base) {
    const auto url = [&base](std::string_view path) {
        return url::Url::parse(base + std::string(path)).value();
    };
    // Followed, keeping the method for 307 and 308.
    for (const std::string_view status : {"301", "302", "307", "308"}) {
        DEGITX_CO_TRY_ASSIGN(
            const ClientResponse moved,
            co_await client->fetch(
                {.url = url(std::format("/to/{}?/echo?status={}", status, status))}));
        EXPECT_EQ(moved.response.status, 200);
        EXPECT_EQ(moved.redirects, 1U);
        EXPECT_EQ(moved.url.text(), base + std::format("/echo?status={}", status));
        EXPECT_EQ(moved.response.headers.get("X-Method"), "GET");
    }
    // POST: 307 keeps it with its body, 302 and 303 turn it into GET without one.
    for (const auto& [status, method, body] :
         {std::tuple{"307", "POST", "data"}, std::tuple{"302", "GET", "ok"},
          std::tuple{"303", "GET", "ok"}}) {
        ClientRequest request{
            .method = "POST", .url = url(std::format("/to/{}?/echo", status)), .body = "data"};
        DEGITX_CO_TRY(request.headers.add("Content-Type", "text/plain"));
        DEGITX_CO_TRY_ASSIGN(const ClientResponse moved, co_await client->fetch(request));
        EXPECT_EQ(moved.response.headers.get("X-Method"), method) << status;
        EXPECT_EQ(moved.body, body) << status;
        EXPECT_EQ(moved.response.headers.contains("X-Content-Type"),
                  std::string_view(method) == "POST")
            << status;
    }
    // A chain, relative locations included.
    DEGITX_CO_TRY_ASSIGN(const ClientResponse chain,
                         co_await client->fetch({.url = url("/to/302?/to/301?../echo")}));
    EXPECT_EQ(chain.redirects, 2U);
    EXPECT_EQ(chain.response.headers.get("X-Target"), "/echo");

    // Not followed: on request, or past the limit (the last redirect is the response).
    DEGITX_CO_TRY_ASSIGN(
        const ClientResponse kept,
        co_await client->fetch({.url = url("/to/302?/echo"), .follow_redirects = false}));
    EXPECT_EQ(kept.response.status, 302);
    EXPECT_EQ(kept.body, "moved");
    DEGITX_CO_TRY_ASSIGN(const ClientResponse loop, co_await client->fetch({.url = url("/loop")}));
    EXPECT_EQ(loop.response.status, 302);
    EXPECT_EQ(loop.redirects, 2U);

    // Only to http and https.
    const Result<ClientResponse> ftp = co_await client->fetch({.url = url("/to/302?ftp://x/")});
    EXPECT_EQ(ftp.error().code(), Errc::unsupported);
    co_return Status{};
}

TEST_F(ClientTest, FollowsRedirects) {
    Client client(*pool_, {.max_redirects = 2});
    EXPECT_OK(serve(redirects(&client, base_)));
    EXPECT_EQ(seen_.connections.size(), 1U); // redirect bodies were read: the connection stayed
}

Task<Status> cross_origin(Client* client, url::Url start) {
    ClientRequest request{.url = std::move(start)};
    DEGITX_CO_TRY(request.headers.add("Authorization", "Bearer secret"));
    DEGITX_CO_TRY(request.headers.add("Cookie", "a=b"));
    DEGITX_CO_TRY_ASSIGN(const ClientResponse response, co_await client->fetch(request));
    EXPECT_EQ(response.redirects, 1U);
    EXPECT_FALSE(response.response.headers.contains("X-Authorization"));
    co_return Status{};
}

TEST_F(ClientTest, RedirectsToAnotherOriginDropCredentials) {
    // "localhost" and "127.0.0.1" are different origins on the same server.
    const std::uint16_t port = listener_.local_endpoint().value().port;
    Client client(*pool_, {.connect = {.family = net::IpFamily::v4}});
    const url::Url start = at(std::format("/to/302?http://localhost:{}/echo", port));
    EXPECT_OK(serve(cross_origin(&client, start)));
}

// --- Decompression -----------------------------------------------------------------------------

#if DEGITX_HAS_COMPRESS

Task<Status> decompressed(Client* client, std::string base) {
    const std::string text = "compressible text, " + std::string(200, 'z');
    for (const std::string_view path : {"/gzip", "/deflate", "/raw-deflate"}) {
        DEGITX_CO_TRY_ASSIGN(const ClientResponse response,
                             co_await client->get(base + std::string(path)));
        EXPECT_EQ(response.body, text) << path;
        EXPECT_TRUE(response.decompressed) << path;
        EXPECT_FALSE(response.response.headers.contains("Content-Encoding")) << path;
        EXPECT_FALSE(response.response.headers.contains("Content-Length")) << path;
        EXPECT_EQ(response.response.headers.get("X-Accept-Encoding"), "gzip, deflate");
    }
    DEGITX_CO_TRY_ASSIGN(const ClientResponse empty, co_await client->get(base + "/empty-gzip"));
    EXPECT_TRUE(empty.body.empty());

    // Asked for by the caller: passed on as it came.
    ClientRequest raw{.url = url::Url::parse(base + "/gzip").value()};
    DEGITX_CO_TRY(raw.headers.add("Accept-Encoding", "gzip"));
    DEGITX_CO_TRY_ASSIGN(const ClientResponse packed_body, co_await client->fetch(raw));
    EXPECT_FALSE(packed_body.decompressed);
    EXPECT_EQ(packed_body.response.headers.get("Content-Encoding"), "gzip");
    EXPECT_EQ(compress::decompress(packed_body.body).value(), text);

    const Result<ClientResponse> corrupt = co_await client->get(base + "/corrupt-gzip");
    EXPECT_EQ(corrupt.error().code(), Errc::data_corrupted);
    co_return Status{};
}

TEST_F(ClientTest, DecompressesWhatItAskedFor) {
    Client client(*pool_);
    EXPECT_OK(serve(decompressed(&client, base_)));
}

Task<Status> bomb(Client* client, url::Url url) {
    const Result<ClientResponse> response = co_await client->fetch({.url = url});
    EXPECT_EQ(response.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(client->connections(), 0U); // a failed body closes its connection
    co_return Status{};
}

TEST_F(ClientTest, DecompressedBodiesHaveTheBodyLimit) {
    Client client(*pool_, {.limits = {.max_body_size = 64 * 1024}});
    EXPECT_OK(serve(bomb(&client, at("/bomb"))));
}

#endif

// --- Limits, timeouts, cancellation ------------------------------------------------------------

Task<Status> limits(Client* client, Client* strict, url::Url big) {
    // Content-Length above the limit is refused with the head.
    const Result<ClientResponse> whole = co_await strict->fetch({.url = big});
    EXPECT_EQ(whole.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(strict->connections(), 0U);

    DEGITX_CO_TRY_ASSIGN(ResponseStream stream, co_await client->open({.url = big}));
    const Result<std::string> body = co_await stream.read_body(100);
    EXPECT_EQ(body.error().code(), Errc::limit_exceeded);
    const Result<std::string_view> after = co_await stream.read_some();
    EXPECT_EQ(after.error().code(), Errc::invalid_state);
    EXPECT_EQ(client->connections(), 0U);
    co_return Status{};
}

TEST_F(ClientTest, BodyLimits) {
    Client client(*pool_);
    Client strict(*pool_, {.limits = {.max_body_size = 1000}});
    EXPECT_OK(serve(limits(&client, &strict, at("/big"))));
}

Task<Status> timeouts(Client* client, url::Url slow, url::Url fast) {
    const Result<ClientResponse> late = co_await client->fetch({.url = slow});
    EXPECT_EQ(late.error().code(), Errc::timed_out);
    EXPECT_EQ(client->connections(), 0U);

    // Cancelled from outside: the connection is closed too.
    const Result<ClientResponse> cancelled =
        co_await async::with_timeout(client->fetch({.url = slow}), 50ms);
    EXPECT_EQ(cancelled.error().code(), Errc::timed_out);
    EXPECT_EQ(client->connections(), 0U);

    DEGITX_CO_TRY(co_await client->fetch({.url = fast}));
    co_return Status{};
}

TEST_F(ClientTest, Timeouts) {
    Client client(*pool_, {.io_timeout = 100ms});
    EXPECT_OK(serve(timeouts(&client, at("/slow"), at("/echo"))));
}

Task<Status> outliving(std::unique_ptr<Client> client, url::Url url) {
    DEGITX_CO_TRY_ASSIGN(ResponseStream stream, co_await client->open({.url = url}));
    client.reset(); // the stream keeps working without the client
    DEGITX_CO_TRY_ASSIGN(const std::string body, co_await stream.read_body(1000));
    EXPECT_EQ(body, "one two three");
    co_return Status{};
}

TEST_F(ClientTest, StreamsOutliveTheClient) {
    EXPECT_OK(serve(outliving(std::make_unique<Client>(*pool_), at("/chunks"))));
}

// --- Conditional requests ----------------------------------------------------------------------

Task<Status> conditional(Client* client, url::Url url) {
    DEGITX_CO_TRY_ASSIGN(const ClientResponse first, co_await client->fetch({.url = url}));
    EXPECT_EQ(first.response.status, 200);
    const Validators seen = Validators::from(first.response.headers);
    EXPECT_EQ(seen.etag, "\"v1\"");
    EXPECT_EQ(seen.last_modified, "Sun, 06 Nov 1994 08:49:37 GMT");

    ClientRequest again{.url = url};
    DEGITX_CO_TRY(seen.apply(again.headers));
    DEGITX_CO_TRY_ASSIGN(const ClientResponse second, co_await client->fetch(again));
    EXPECT_EQ(second.response.status, 304);
    EXPECT_TRUE(second.body.empty());
    EXPECT_EQ(second.response.headers.get("X-If-Modified-Since"), seen.last_modified);
    co_return Status{};
}

TEST_F(ClientTest, ConditionalRequests) {
    Client client(*pool_);
    EXPECT_OK(serve(conditional(&client, at("/etag"))));

    EXPECT_TRUE(Validators::from(Headers{}).empty());
    Headers headers;
    EXPECT_OK(Validators{.etag = "W/\"x\""}.apply(headers));
    EXPECT_EQ(headers.get("If-None-Match"), "W/\"x\"");
    EXPECT_FALSE(headers.contains("If-Modified-Since"));
}

// --- Upgrades ----------------------------------------------------------------------------------

Task<Status> upgrade(Client* client, url::Url url) {
    ClientRequest request{.url = std::move(url)};
    DEGITX_CO_TRY(request.headers.add("Connection", "Upgrade"));
    DEGITX_CO_TRY(request.headers.add("Upgrade", "echo"));
    DEGITX_CO_TRY_ASSIGN(ResponseStream stream, co_await client->open(std::move(request)));
    EXPECT_EQ(stream.response().status, 101);
    DEGITX_CO_TRY_ASSIGN(Upgraded upgraded, stream.upgrade());
    EXPECT_EQ(stream.upgrade().error().code(), Errc::invalid_state);
    EXPECT_EQ(client->connections(), 0U); // the connection left the pool
    DEGITX_CO_TRY(co_await upgraded.stream.write_all("hello"));
    std::string echoed = upgraded.buffered;
    std::array<std::byte, 64> buffer{};
    while (echoed.size() < 5) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await upgraded.stream.read_some(buffer));
        if (n == 0) {
            break;
        }
        echoed.append(reinterpret_cast<const char*>(buffer.data()), n);
    }
    EXPECT_EQ(echoed, "HELLO");
    upgraded.stream.close();
    co_return Status{};
}

TEST_F(ClientTest, Upgrades) {
    Client client(*pool_);
    EXPECT_OK(serve(upgrade(&client, at("/upgrade"))));
}

Task<Status> not_upgraded(Client* client, url::Url url) {
    DEGITX_CO_TRY_ASSIGN(ResponseStream stream, co_await client->open({.url = std::move(url)}));
    EXPECT_EQ(stream.upgrade().error().code(), Errc::invalid_state);
    co_return Status{};
}

TEST_F(ClientTest, OnlyUpgradeResponsesUpgrade) {
    Client client(*pool_);
    EXPECT_OK(serve(not_upgraded(&client, at("/echo"))));
}

// --- What servers in the wild do ---------------------------------------------------------------

constexpr std::string_view kKeptReply = "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nkept";

Task<Status> retries(Client* client, url::Url url) {
    // The server answers, then closes the connection the client pooled.
    DEGITX_CO_TRY_ASSIGN(const ClientResponse first, co_await client->fetch({.url = url}));
    EXPECT_EQ(first.body, "kept");
    EXPECT_EQ(client->idle_connections(), 1U);
    // An idempotent request is sent again on a new connection.
    DEGITX_CO_TRY_ASSIGN(const ClientResponse second, co_await client->fetch({.url = url}));
    EXPECT_EQ(second.body, "kept");
    // A POST is not: the error is the caller's to handle.
    const Result<ClientResponse> post = co_await client->fetch({.method = "POST", .url = url});
    EXPECT_FALSE(post.has_value());
    co_return Status{};
}

TEST_F(ClientTest, RetriesIdempotentRequestsOnStaleConnections) {
    Client client(*pool_);
    const std::string kept(kKeptReply);
    EXPECT_OK(script({{kept}, {kept}}, retries(&client, at("/"))));
    EXPECT_EQ(scripted_requests_, 2);
}

Task<Status> wild(Client* client, url::Url url) {
    // Informational responses are skipped.
    DEGITX_CO_TRY_ASSIGN(const ClientResponse hints, co_await client->fetch({.url = url}));
    EXPECT_EQ(hints.response.status, 200);
    EXPECT_EQ(hints.body, "final");
    // A body that runs until the close.
    DEGITX_CO_TRY_ASSIGN(const ClientResponse until_close, co_await client->fetch({.url = url}));
    EXPECT_EQ(until_close.body, "until the end");
    EXPECT_EQ(client->connections(), 0U);
    // A body cut short.
    const Result<ClientResponse> cut = co_await client->fetch({.url = url});
    EXPECT_EQ(cut.error().code(), Errc::protocol_error);
    // No response at all on a new connection: not retried.
    const Result<ClientResponse> none = co_await client->fetch({.url = url});
    EXPECT_EQ(none.error().code(), Errc::protocol_error);
    // A malformed response.
    const Result<ClientResponse> malformed = co_await client->fetch({.url = url});
    EXPECT_EQ(malformed.error().code(), Errc::parse_error);
    co_return Status{};
}

TEST_F(ClientTest, ServersInTheWild) {
    Client client(*pool_);
    EXPECT_OK(script(
        {
            {"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n"
             "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nfinal"},
            {"HTTP/1.1 200 OK\r\n\r\nuntil the end"},
            {"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort"},
            {""},
            {"HTTP/1.1 2OO OK\r\n\r\n"},
        },
        wild(&client, at("/"))));
}

} // namespace
} // namespace degitx::http::test
