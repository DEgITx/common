// http::Server over loopback TCP, driven by a raw client: responses and their framing, request
// bodies, keep-alive, malformed requests, handler failures, 100-continue, timeouts, upgrades,
// stopping and the connection limit.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/sleep.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/tcp.hpp>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "http/raw_client.hpp"

namespace degitx::http::test {
namespace {

using namespace std::chrono_literals;
using async::Task;

const net::Endpoint kLoopbackAnyPort{net::IpAddress::loopback(net::IpFamily::v4), 0};

Task<void> run_server(Server* server, net::TcpListener* listener, Status* served) {
    *served = co_await server->run(*listener);
}

// Runs `client` while the server serves, then stops the server.
template <class T>
Task<T> with_server(Server* server, net::TcpListener* listener, Task<T> client, Status* served) {
    async::TaskScope scope(co_await async::current_loop());
    scope.spawn(run_server(server, listener, served));
    T result = co_await std::move(client);
    scope.request_stop();
    co_await scope.join();
    co_return result;
}

class ServerTest : public ::testing::Test {
protected:
    void SetUp() override {
        loop_ = async::EventLoop::create().value();
        listener_ = net::TcpListener::listen(*loop_, kLoopbackAnyPort).value();
        target_ = listener_.local_endpoint().value();
    }

    // Serves with `handler` and `options` while `client` runs; the client's result.
    Status run(Handler handler, Task<Status> client, ServerOptions options = {}) {
        Server server(std::move(handler), std::move(options));
        Status served;
        Status result =
            async::sync_wait(*loop_, with_server(&server, &listener_, std::move(client), &served));
        EXPECT_TRUE(served) << served.error().message();
        EXPECT_EQ(server.connections(), 0U);
        return result;
    }

    std::unique_ptr<async::EventLoop> loop_;
    net::TcpListener listener_;
    net::Endpoint target_;
};

#define EXPECT_OK(status) EXPECT_TRUE(status) << (status).error().message()

// --- Handlers -----------------------------------------------------------------------------------

// Answers with the request target as the body.
Task<Status> echo_target(Exchange& exchange, int* calls) {
    ++*calls;
    Response response;
    DEGITX_CO_TRY(response.headers.add("Content-Type", "text/plain"));
    if (exchange.request().target == "/close") {
        DEGITX_CO_TRY(response.headers.add("Connection", "close"));
    }
    co_return co_await exchange.respond(std::move(response), exchange.request().target);
}

Handler targets(int* calls) {
    return [calls](Exchange& exchange) {
        return echo_target(exchange, calls);
    };
}

// Answers with the request body (read whole, up to `limit`) and its Checksum trailer.
Task<Status> echo_body(Exchange& exchange, std::size_t limit) {
    DEGITX_CO_TRY_ASSIGN(const std::string body, co_await exchange.read_body(limit));
    EXPECT_TRUE(exchange.body_complete());
    Response response;
    if (const std::optional<std::string_view> sum = exchange.trailers().get("Checksum")) {
        DEGITX_CO_TRY(response.headers.add("X-Checksum", *sum));
    }
    co_return co_await exchange.respond(std::move(response), body);
}

Handler bodies(std::size_t limit = 1024) {
    return [limit](Exchange& exchange) {
        return echo_body(exchange, limit);
    };
}

// --- Responses ----------------------------------------------------------------------------------

Task<Status> two_requests(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send(get("/hello")));
    DEGITX_CO_TRY_ASSIGN(const Reply first, co_await client.read());
    EXPECT_EQ(first.response.status, 200);
    EXPECT_EQ(first.response.reason, "OK");
    EXPECT_EQ(first.body, "/hello");
    EXPECT_EQ(first.response.headers.get("Content-Length"), "6");
    EXPECT_EQ(first.response.headers.get("Content-Type"), "text/plain");
    EXPECT_TRUE(first.response.headers.contains("Date"));
    EXPECT_FALSE(first.response.headers.contains("Connection"));
    EXPECT_TRUE(first.keep_alive);

    DEGITX_CO_TRY(co_await client.send(get("/again")));
    DEGITX_CO_TRY_ASSIGN(const Reply second, co_await client.read());
    EXPECT_EQ(second.body, "/again");
    co_return Status{};
}

TEST_F(ServerTest, RespondsAndKeepsTheConnection) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), two_requests(target_)));
    EXPECT_EQ(calls, 2);
}

Task<Status> pipelined(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send(get("/a") + get("/b") + "\r\n" + get("/c")));
    for (const std::string_view expected : {"/a", "/b", "/c"}) {
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.body, expected);
    }
    co_return Status{};
}

TEST_F(ServerTest, AnswersPipelinedRequestsInOrder) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), pipelined(target_)));
    EXPECT_EQ(calls, 3);
}

Task<Status> no_date(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send(get("/")));
    DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
    EXPECT_FALSE(reply.response.headers.contains("Date"));
    co_return Status{};
}

TEST_F(ServerTest, DateCanBeLeftOut) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), no_date(target_), {.date = false}));
}

// --- Request bodies -----------------------------------------------------------------------------

Task<Status> post_bodies(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(
        co_await client.send("POST /p HTTP/1.1\r\nHost: t\r\nContent-Length: 5\r\n\r\nhel"));
    DEGITX_CO_TRY(co_await client.send("lo"));
    DEGITX_CO_TRY_ASSIGN(const Reply length, co_await client.read());
    EXPECT_EQ(length.response.status, 200);
    EXPECT_EQ(length.body, "hello");

    DEGITX_CO_TRY(
        co_await client.send("POST /p HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n"
                             "\r\n3\r\nabc\r\n2;x=1\r\nde\r\n0\r\nChecksum: 42\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply chunked, co_await client.read());
    EXPECT_EQ(chunked.body, "abcde");
    EXPECT_EQ(chunked.response.headers.get("X-Checksum"), "42");

    // An empty body.
    DEGITX_CO_TRY(co_await client.send("POST /p HTTP/1.1\r\nHost: t\r\nContent-Length: 0\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply empty, co_await client.read());
    EXPECT_EQ(empty.body, "");
    EXPECT_EQ(empty.response.headers.get("Content-Length"), "0");
    co_return Status{};
}

TEST_F(ServerTest, ReadsRequestBodies) {
    EXPECT_OK(run(bodies(), post_bodies(target_)));
}

// Reads the body piece by piece and answers with the pieces joined by '|'.
Task<Status> join_pieces(Exchange& exchange) {
    EXPECT_EQ(exchange.content_length(), std::nullopt);
    std::string joined;
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::string_view piece, co_await exchange.read_some());
        if (piece.empty()) {
            break;
        }
        joined.append(piece).append("|");
    }
    co_return co_await exchange.respond(Response{}, joined);
}

Task<Status> chunks_one_by_one(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send(
        "POST /p HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n"));
    DEGITX_CO_TRY(co_await async::sleep_for(20ms));
    DEGITX_CO_TRY(co_await client.send("2\r\nde\r\n0\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
    EXPECT_EQ(reply.body, "abc|de|");
    co_return Status{};
}

TEST_F(ServerTest, StreamsRequestBodies) {
    EXPECT_OK(
        run([](Exchange& exchange) { return join_pieces(exchange); }, chunks_one_by_one(target_)));
}

// --- Failures -----------------------------------------------------------------------------------

struct Rejected {
    std::string request;
    int status;
};

// Each request on a connection of its own: answered with `status`, then the connection closes.
Task<Status> rejected(net::Endpoint target, std::vector<Rejected> cases) {
    for (const Rejected& rejection : cases) {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await client.send(rejection.request));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.response.status, rejection.status) << rejection.request;
        EXPECT_EQ(reply.response.headers.get("Connection"), "close") << rejection.request;
        EXPECT_EQ(reply.response.headers.get("Content-Length"), "0") << rejection.request;
        EXPECT_FALSE(reply.keep_alive);
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "") << rejection.request;
    }
    co_return Status{};
}

TEST_F(ServerTest, RejectsMalformedRequests) {
    int calls = 0;
    const ParserLimits limits{
        .max_head_size = 256, .max_header_count = 4, .max_body_size = 16, .max_trailer_size = 64};
    EXPECT_OK(
        run(targets(&calls),
            rejected(target_,
                     {
                         {"GET / HTTP/1.1\nHost: t\r\n\r\n", 400},
                         {"GET / HTTP/1.1\r\n\r\n", 400},
                         {"GET / HTTP/2.0\r\nHost: t\r\n\r\n", 505},
                         {"POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: gzip, "
                          "chunked\r\n\r\n",
                          501},
                         {"GET /" + std::string(300, 'a') + " HTTP/1.1\r\n", 414},
                         {"GET / HTTP/1.1\r\nHost: t\r\nA: 1\r\nB: 2\r\nC: 3\r\nD: 4\r\n\r\n", 431},
                         {"POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 17\r\n\r\n", 413},
                     }),
            {.limits = limits}));
    EXPECT_EQ(calls, 0);
}

TEST_F(ServerTest, BodyFailuresAreAnswered) {
    EXPECT_OK(
        run(bodies(4),
            rejected(
                target_,
                {
                    // Longer than the handler reads: refused before reading.
                    {"POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 5\r\n\r\nhello", 413},
                    {"POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n"
                     "3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n",
                     413},
                    // Beyond ParserLimits, and malformed.
                    {"POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n"
                     "11\r\n",
                     413},
                    {"POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", 400},
                }),
            {.limits = {.max_body_size = 16}}));
}

Task<Status> failing(Exchange& exchange) {
    if (exchange.request().target == "/error") {
        co_return Error{Errc::internal, "the handler failed"};
    }
    co_return Status{}; // and sent nothing
}

TEST_F(ServerTest, FailedHandlersGive500) {
    EXPECT_OK(run([](Exchange& exchange) { return failing(exchange); },
                  rejected(target_, {{get("/error"), 500}, {get("/silent"), 500}})));
}

// --- Responses without a body -------------------------------------------------------------------

Task<Status> bodiless(Exchange& exchange) {
    const std::string& target = exchange.request().target;
    Response response;
    if (target == "/204") {
        response.status = 204;
        DEGITX_CO_TRY(response.headers.add("Content-Length", "5")); // removed
        co_return co_await exchange.respond(std::move(response));
    }
    if (target == "/304") {
        response.status = 304;
        DEGITX_CO_TRY(response.headers.add("Content-Length", "10")); // kept
        co_return co_await exchange.respond(std::move(response));
    }
    if (target == "/sized" && exchange.request().method == "HEAD") {
        DEGITX_CO_TRY(response.headers.add("Content-Length", "1000"));
        co_return co_await exchange.respond(std::move(response));
    }
    if (target == "/misuse") {
        EXPECT_EQ(co_await exchange.respond(Response{.status = 204}, "x"), Errc::invalid_argument);
        EXPECT_EQ(co_await exchange.respond(Response{.status = 101}), Errc::invalid_argument);
        EXPECT_EQ(co_await exchange.respond(Response{.status = 99}), Errc::invalid_argument);
        EXPECT_EQ(co_await exchange.write("x"), Errc::invalid_state);
        EXPECT_EQ(co_await exchange.finish(), Errc::invalid_state);
        EXPECT_FALSE(exchange.responded());
        DEGITX_CO_TRY(co_await exchange.respond(Response{}, "ok"));
        EXPECT_TRUE(exchange.responded());
        EXPECT_EQ(co_await exchange.respond(Response{}), Errc::invalid_state);
        EXPECT_EQ(co_await exchange.start_response(Response{}), Errc::invalid_state);
        co_return Status{};
    }
    co_return co_await exchange.respond(std::move(response), "twelve bytes");
}

Task<Status> without_bodies(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send("HEAD /x HTTP/1.1\r\nHost: t\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply head, co_await client.read("HEAD"));
    EXPECT_EQ(head.response.headers.get("Content-Length"), "12");
    EXPECT_EQ(head.body, "");

    DEGITX_CO_TRY(co_await client.send("HEAD /sized HTTP/1.1\r\nHost: t\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply sized, co_await client.read("HEAD"));
    EXPECT_EQ(sized.response.headers.get("Content-Length"), "1000");

    DEGITX_CO_TRY(co_await client.send(get("/204")));
    DEGITX_CO_TRY_ASSIGN(const Reply no_content, co_await client.read());
    EXPECT_EQ(no_content.response.status, 204);
    EXPECT_FALSE(no_content.response.headers.contains("Content-Length"));

    DEGITX_CO_TRY(co_await client.send(get("/304")));
    DEGITX_CO_TRY_ASSIGN(const Reply not_modified, co_await client.read());
    EXPECT_EQ(not_modified.response.status, 304);
    EXPECT_EQ(not_modified.response.headers.get("Content-Length"), "10");
    EXPECT_EQ(not_modified.body, "");

    DEGITX_CO_TRY(co_await client.send(get("/misuse")));
    DEGITX_CO_TRY_ASSIGN(const Reply misuse, co_await client.read());
    EXPECT_EQ(misuse.body, "ok");

    // Still in step: a body after all that.
    DEGITX_CO_TRY(co_await client.send(get("/x")));
    DEGITX_CO_TRY_ASSIGN(const Reply full, co_await client.read());
    EXPECT_EQ(full.body, "twelve bytes");
    co_return Status{};
}

TEST_F(ServerTest, ResponsesWithoutBodies) {
    EXPECT_OK(run([](Exchange& exchange) { return bodiless(exchange); }, without_bodies(target_)));
}

// --- Streamed responses -------------------------------------------------------------------------

Task<Status> streamed(Exchange& exchange) {
    const std::string& target = exchange.request().target;
    Response response;
    if (target == "/length" || target == "/short" || target == "/long") {
        DEGITX_CO_TRY(response.headers.add("Content-Length", "4"));
    }
    DEGITX_CO_TRY(co_await exchange.start_response(std::move(response)));
    EXPECT_TRUE(exchange.responded());
    if (target == "/chunked") {
        DEGITX_CO_TRY(co_await exchange.write("ab"));
        DEGITX_CO_TRY(co_await exchange.write(""));
        DEGITX_CO_TRY(co_await exchange.write("cde"));
        Headers trailers;
        DEGITX_CO_TRY(trailers.add("X-Sum", "5"));
        DEGITX_CO_TRY(co_await exchange.finish(trailers));
        EXPECT_EQ(co_await exchange.write("late"), Errc::invalid_state);
        co_return co_await exchange.finish(); // again: nothing to do
    }
    if (target == "/length") {
        DEGITX_CO_TRY(co_await exchange.write("ab"));
        co_return co_await exchange.write("cd"); // the server finishes
    }
    if (target == "/long") {
        EXPECT_EQ(co_await exchange.write("abcde"), Errc::invalid_argument);
        co_return co_await exchange.write("abcd");
    }
    if (target == "/short") {
        co_return co_await exchange.write("ab"); // and the server cannot finish
    }
    co_return co_await exchange.write("auto");
}

Task<Status> streamed_responses(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send(get("/chunked")));
    DEGITX_CO_TRY_ASSIGN(const Reply chunked, co_await client.read());
    EXPECT_TRUE(chunked.chunked);
    EXPECT_EQ(chunked.body, "abcde");
    EXPECT_EQ(chunked.trailers.get("X-Sum"), "5");

    DEGITX_CO_TRY(co_await client.send(get("/length")));
    DEGITX_CO_TRY_ASSIGN(const Reply length, co_await client.read());
    EXPECT_FALSE(length.chunked);
    EXPECT_EQ(length.body, "abcd");

    DEGITX_CO_TRY(co_await client.send(get("/long")));
    DEGITX_CO_TRY_ASSIGN(const Reply long_body, co_await client.read());
    EXPECT_EQ(long_body.body, "abcd");

    DEGITX_CO_TRY(co_await client.send(get("/auto")));
    DEGITX_CO_TRY_ASSIGN(const Reply automatic, co_await client.read());
    EXPECT_EQ(automatic.body, "auto");

    DEGITX_CO_TRY(co_await client.send("HEAD /chunked HTTP/1.1\r\nHost: t\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply head, co_await client.read("HEAD"));
    EXPECT_EQ(head.body, "");

    // Shorter than its Content-Length: the connection closes in the middle of the body.
    DEGITX_CO_TRY(co_await client.send(get("/short")));
    EXPECT_EQ(co_await client.read(), Errc::protocol_error);

    // HTTP/1.0 cannot take chunks: the body runs until the end of the connection.
    DEGITX_CO_TRY_ASSIGN(RawClient old, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await old.send("GET /chunked HTTP/1.0\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply until_close, co_await old.read());
    EXPECT_FALSE(until_close.chunked);
    EXPECT_FALSE(until_close.response.headers.contains("Transfer-Encoding"));
    EXPECT_EQ(until_close.response.headers.get("Connection"), "close");
    EXPECT_EQ(until_close.body, "abcde");
    co_return Status{};
}

TEST_F(ServerTest, StreamsResponses) {
    EXPECT_OK(
        run([](Exchange& exchange) { return streamed(exchange); }, streamed_responses(target_)));
}

// --- Connections --------------------------------------------------------------------------------

// Sends `request`, expects `connection` as the response's Connection field, and then whether
// the server closes.
Task<Status> expect_connection(RawClient& client, std::string request,
                               std::optional<std::string_view> connection, bool closes) {
    DEGITX_CO_TRY(co_await client.send(request));
    DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
    EXPECT_EQ(reply.response.headers.get("Connection"), connection) << request;
    EXPECT_EQ(reply.keep_alive, !closes) << request;
    if (closes) {
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "");
    }
    co_return Status{};
}

Task<Status> connection_rules(net::Endpoint target) {
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await expect_connection(client, "GET / HTTP/1.0\r\n\r\n", "close", true));
    }
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        const std::string keep = "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n";
        DEGITX_CO_TRY(co_await expect_connection(client, keep, "keep-alive", false));
        DEGITX_CO_TRY(co_await expect_connection(client, keep, "keep-alive", false));
        DEGITX_CO_TRY(co_await expect_connection(client, "GET / HTTP/1.0\r\n\r\n", "close", true));
    }
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await expect_connection(client, get("/"), std::nullopt, false));
        DEGITX_CO_TRY(
            co_await expect_connection(client, get("/", "Connection: close\r\n"), "close", true));
    }
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await expect_connection(client, get("/close"), "close", true));
    }
    co_return Status{};
}

TEST_F(ServerTest, KeepsConnectionsAsTheClientAsks) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), connection_rules(target_)));
}

Task<Status> request_limit(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await expect_connection(client, get("/"), std::nullopt, false));
    DEGITX_CO_TRY(co_await expect_connection(client, get("/"), "close", true));
    co_return Status{};
}

TEST_F(ServerTest, RequestsPerConnection) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), request_limit(target_), {.max_requests_per_connection = 2}));
}

Task<Status> continue_expected(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await client.send(
        "POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 5\r\nExpect: 100-continue\r\n\r\n"));
    DEGITX_CO_TRY_ASSIGN(const Reply interim, co_await client.read());
    EXPECT_EQ(interim.response.status, 100);
    DEGITX_CO_TRY(co_await client.send("hello"));
    DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
    EXPECT_EQ(reply.response.status, 200);
    EXPECT_EQ(reply.body, "hello");
    EXPECT_TRUE(reply.keep_alive);
    co_return Status{};
}

TEST_F(ServerTest, SendsContinueWhenTheBodyIsRead) {
    EXPECT_OK(run(bodies(), continue_expected(target_)));
}

Task<Status> continue_refused(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
    // Answered without reading the body: no 100, and the connection closes (the client may or
    // may not send the body).
    DEGITX_CO_TRY(co_await expect_connection(
        client, "POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 5\r\nExpect: 100-continue\r\n\r\n",
        "close", true));
    co_return Status{};
}

TEST_F(ServerTest, NoContinueWhenTheBodyIsNotRead) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), continue_refused(target_)));
}

Task<Status> unread_bodies(net::Endpoint target) {
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        const std::string small =
            "POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 10\r\n\r\n0123456789";
        DEGITX_CO_TRY(co_await expect_connection(client, small, std::nullopt, false));
        const std::string chunked =
            "POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n"
            "5\r\n01234\r\n0\r\n\r\n";
        DEGITX_CO_TRY(co_await expect_connection(client, chunked, std::nullopt, false));
        DEGITX_CO_TRY(co_await expect_connection(client, get("/"), std::nullopt, false));
    }
    {
        // Longer than max_discard_size: the server says so and closes.
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        const std::string large =
            "POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 20\r\n\r\n" + std::string(20, 'x');
        DEGITX_CO_TRY(co_await expect_connection(client, large, "close", true));
    }
    {
        // A chunked body turns out too long only while it is dropped: the server just closes.
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        const std::string large = "POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n"
                                  "14\r\n" +
                                  std::string(20, 'x') + "\r\n0\r\n\r\n";
        DEGITX_CO_TRY(co_await expect_connection(client, large, std::nullopt, false));
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "");
    }
    co_return Status{};
}

TEST_F(ServerTest, DropsUnreadBodiesToKeepTheConnection) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), unread_bodies(target_), {.max_discard_size = 16}));
}

// --- Timeouts -----------------------------------------------------------------------------------

Task<Status> slow_clients(net::Endpoint target) {
    {
        // Idle: closed without a response.
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "");
    }
    {
        // Idle after a response, too.
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await client.send(get("/")));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.response.status, 200);
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "");
    }
    {
        // A head that does not end: 408.
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await client.send("GET / HTTP/1.1\r\nHost: t\r\n"));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.response.status, 408);
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "");
    }
    {
        // A body that does not arrive: the handler's read fails, 408.
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(
            co_await client.send("POST /body HTTP/1.1\r\nHost: t\r\nContent-Length: 9\r\n\r\nabc"));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.response.status, 408);
        EXPECT_EQ(reply.response.headers.get("Connection"), "close");
    }
    co_return Status{};
}

Task<Status> body_or_target(Exchange& exchange) {
    if (exchange.request().target == "/body") {
        return echo_body(exchange, 1024);
    }
    return exchange.respond(Response{}, "fast");
}

TEST_F(ServerTest, TimesOutSlowClients) {
    EXPECT_OK(run([](Exchange& exchange) { return body_or_target(exchange); },
                  slow_clients(target_),
                  {.idle_timeout = 50ms, .head_timeout = 50ms, .io_timeout = 50ms}));
}

// --- Upgrades -----------------------------------------------------------------------------------

// Switches to an echo protocol: echoes everything until the client ends its stream.
Task<Status> upgrade_echo(Exchange& exchange) {
    const Request& request = exchange.request();
    if (request.target == "/misuse") {
        EXPECT_EQ(co_await exchange.upgrade(Response{.status = 200}), Errc::invalid_argument);
        EXPECT_EQ(co_await exchange.upgrade(Response{.status = 101}), Errc::invalid_state);
        co_return co_await exchange.respond(Response{.status = 400});
    }
    Response response{.status = request.method == "CONNECT" ? 200 : 101};
    if (response.status == 101) {
        DEGITX_CO_TRY(response.headers.add("Upgrade", "echo"));
        DEGITX_CO_TRY(response.headers.add("Connection", "Upgrade"));
    }
    DEGITX_CO_TRY_ASSIGN(Upgraded upgraded, co_await exchange.upgrade(std::move(response)));
    EXPECT_EQ(co_await exchange.respond(Response{}), Errc::invalid_state);
    DEGITX_CO_TRY(co_await upgraded.stream.write_all(upgraded.buffered));
    std::array<std::byte, 1024> buffer{};
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await upgraded.stream.read_some(buffer));
        if (n == 0) {
            co_return co_await upgraded.stream.shutdown();
        }
        DEGITX_CO_TRY(co_await upgraded.stream.write_all(std::span(buffer).first(n)));
    }
}

Task<Status> upgrades(net::Endpoint target) {
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        // The bytes after the request belong to the new protocol.
        DEGITX_CO_TRY(
            co_await client.send(get("/ws", "Upgrade: echo\r\nConnection: Upgrade\r\n") + "early"));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.response.status, 101);
        EXPECT_EQ(reply.response.headers.get("Upgrade"), "echo");
        EXPECT_FALSE(reply.response.headers.contains("Content-Length"));
        DEGITX_CO_TRY_ASSIGN(const std::string early, co_await client.read_raw(5));
        EXPECT_EQ(early, "early");
        DEGITX_CO_TRY(co_await client.send("ping"));
        DEGITX_CO_TRY_ASSIGN(const std::string pong, co_await client.read_raw(4));
        EXPECT_EQ(pong, "ping");
        DEGITX_CO_TRY(co_await client.stream().shutdown());
        DEGITX_CO_TRY_ASSIGN(const std::string rest, co_await client.read_to_end());
        EXPECT_EQ(rest, "");
    }
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await client.send(
            "CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n\r\n"));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read("CONNECT"));
        EXPECT_EQ(reply.response.status, 200);
        DEGITX_CO_TRY(co_await client.send("tunnel"));
        DEGITX_CO_TRY_ASSIGN(const std::string echoed, co_await client.read_raw(6));
        EXPECT_EQ(echoed, "tunnel");
    }
    {
        DEGITX_CO_TRY_ASSIGN(RawClient client, co_await RawClient::connect(target));
        DEGITX_CO_TRY(co_await client.send(
            "POST /misuse HTTP/1.1\r\nHost: t\r\nContent-Length: 2\r\n\r\nab"));
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await client.read());
        EXPECT_EQ(reply.response.status, 400);
    }
    co_return Status{};
}

TEST_F(ServerTest, HandsUpgradedConnectionsToTheHandler) {
    EXPECT_OK(run([](Exchange& exchange) { return upgrade_echo(exchange); }, upgrades(target_)));
}

// --- Stopping and limits ------------------------------------------------------------------------

struct Gate {
    async::Event started;
    async::Event release;
};

// "/wait" waits for the gate; other requests are answered at once.
Task<Status> gated(Exchange& exchange, Gate* gate) {
    if (exchange.request().target == "/wait") {
        gate->started.set();
        DEGITX_CO_TRY(co_await gate->release.wait());
    }
    co_return co_await exchange.respond(Response{}, "done");
}

Task<Status> stop_while_busy(Server* server, net::TcpListener* listener, net::Endpoint target,
                             Gate* gate, bool release) {
    async::TaskScope serving(co_await async::current_loop());
    Status served;
    serving.spawn(run_server(server, listener, &served));

    // An idle connection (it was served once, so it is accepted) and a busy one.
    DEGITX_CO_TRY_ASSIGN(RawClient idle, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await idle.send(get("/")));
    DEGITX_CO_TRY(co_await idle.read());
    DEGITX_CO_TRY_ASSIGN(RawClient busy, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await busy.send(get("/wait")));
    DEGITX_CO_TRY(co_await gate->started.wait());
    EXPECT_EQ(server->connections(), 2U);
    EXPECT_EQ(co_await server->run(*listener), Errc::invalid_state);

    serving.request_stop();
    DEGITX_CO_TRY_ASSIGN(const std::string idle_rest, co_await idle.read_to_end());
    EXPECT_EQ(idle_rest, "");
    if (release) {
        gate->release.set();
        DEGITX_CO_TRY_ASSIGN(const Reply reply, co_await busy.read());
        EXPECT_EQ(reply.body, "done");
        EXPECT_EQ(reply.response.headers.get("Connection"), "close");
    } else {
        // Past drain_timeout the handler is cancelled, and the connection closed unanswered.
        EXPECT_EQ(co_await busy.read(), Errc::closed);
    }
    co_await serving.join();
    EXPECT_TRUE(served) << served.error().message();
    EXPECT_EQ(server->connections(), 0U);
    co_return Status{};
}

TEST_F(ServerTest, StopLetsRequestsInProgressFinish) {
    Gate gate;
    Server server([&gate](Exchange& exchange) { return gated(exchange, &gate); });
    EXPECT_OK(async::sync_wait(*loop_, stop_while_busy(&server, &listener_, target_, &gate, true)));
}

TEST_F(ServerTest, StopCancelsHandlersAfterTheDrainTimeout) {
    Gate gate;
    Server server([&gate](Exchange& exchange) { return gated(exchange, &gate); },
                  {.drain_timeout = 50ms});
    EXPECT_OK(
        async::sync_wait(*loop_, stop_while_busy(&server, &listener_, target_, &gate, false)));
}

Task<Status> one_at_a_time(net::Endpoint target) {
    DEGITX_CO_TRY_ASSIGN(RawClient first, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await first.send(get("/1")));
    DEGITX_CO_TRY_ASSIGN(const Reply one, co_await first.read());
    EXPECT_EQ(one.body, "/1");

    // The second connection waits in the listen queue while the first is open.
    DEGITX_CO_TRY_ASSIGN(RawClient second, co_await RawClient::connect(target));
    DEGITX_CO_TRY(co_await second.send(get("/2")));
    EXPECT_EQ(co_await async::with_timeout(second.read(), 100ms), Errc::timed_out);
    first.close();
    DEGITX_CO_TRY_ASSIGN(const Reply two, co_await second.read());
    EXPECT_EQ(two.body, "/2");
    co_return Status{};
}

TEST_F(ServerTest, LimitsConnections) {
    int calls = 0;
    EXPECT_OK(run(targets(&calls), one_at_a_time(target_), {.max_connections = 1}));
}

} // namespace
} // namespace degitx::http::test
