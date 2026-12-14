// degitx::http costs.
//
//   parse_request         a 13-field browser request, head only (bytes/s and requests/s);
//                         includes copying the head into the Request
//   parse_request_split   the same request arriving in 64-byte pieces
//   parse_response_length a response with a 64 KiB Content-Length body (the body is not copied)
//   parse_response_chunked the same body in 4 KiB chunks
//   write_request_head    append_head() of that request into a reused string
//   headers_get           looking up a field that is the last of thirteen, ignoring case
//   server_request        Server over loopback TCP, client and server on one loop: that request,
//                         answered with a 5-byte body, one at a time on a kept-alive connection
//                         (compare net's tcp_ping: the same round trip without HTTP)
//   server_pipelined      the same, 16 requests sent at once
//   client_request        Client::fetch() of that server's response, one at a time on a pooled
//                         connection (the client's own request head: Host, Accept-Encoding)

#include <degitx/async/event_loop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/headers.hpp>
#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/tcp.hpp>

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::http {
namespace {

constexpr std::string_view kRequest =
    "GET /news/2026/12/13/some-article-with-a-long-slug.html?utm_source=rss&utm_medium=feed "
    "HTTP/1.1\r\n"
    "Host: www.example.com\r\n"
    "Connection: keep-alive\r\n"
    "sec-ch-ua: \"Chromium\";v=\"131\", \"Not_A Brand\";v=\"24\"\r\n"
    "sec-ch-ua-mobile: ?0\r\n"
    "sec-ch-ua-platform: \"Windows\"\r\n"
    "Upgrade-Insecure-Requests: 1\r\n"
    "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like "
    "Gecko) Chrome/131.0.0.0 Safari/537.36\r\n"
    "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,"
    "*/*;q=0.8\r\n"
    "Sec-Fetch-Site: none\r\n"
    "Sec-Fetch-Mode: navigate\r\n"
    "Accept-Encoding: gzip, deflate, br, zstd\r\n"
    "Accept-Language: en-US,en;q=0.9,ru;q=0.8\r\n"
    "Cookie: session=0123456789abcdef0123456789abcdef; theme=dark\r\n"
    "\r\n";

void parse_all(RequestParser& parser, std::string_view input) {
    for (;;) {
        Result<ParseResult> step = parser.parse(input);
        if (!step || step->status == ParseStatus::need_more) {
            benchmark::DoNotOptimize(step);
            return;
        }
        input.remove_prefix(step->consumed);
        benchmark::DoNotOptimize(step);
    }
}

void BM_parse_request(benchmark::State& state) {
    RequestParser parser;
    for (auto _ : state) {
        parse_all(parser, kRequest);
        const Request* request = &parser.request();
        benchmark::DoNotOptimize(request);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kRequest.size()));
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_parse_request);

void BM_parse_request_split(benchmark::State& state) {
    RequestParser parser;
    for (auto _ : state) {
        for (std::size_t offset = 0; offset < kRequest.size(); offset += 64) {
            parse_all(parser, kRequest.substr(offset, 64));
        }
        const Request* request = &parser.request();
        benchmark::DoNotOptimize(request);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(kRequest.size()));
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_parse_request_split);

std::string response_with_length() {
    std::string wire = "HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n"
                       "Content-Length: 65536\r\nCache-Control: max-age=60\r\n\r\n";
    wire.append(65536, 'x');
    return wire;
}

std::string response_chunked() {
    std::string wire = "HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n"
                       "Transfer-Encoding: chunked\r\nCache-Control: max-age=60\r\n\r\n";
    const std::string chunk(4096, 'x');
    for (int i = 0; i < 16; ++i) {
        append_chunk(chunk, wire);
    }
    append_last_chunk({}, wire);
    return wire;
}

void parse_response(benchmark::State& state, const std::string& wire) {
    ResponseParser parser;
    for (auto _ : state) {
        std::string_view input = wire;
        std::size_t body = 0;
        for (;;) {
            Result<ParseResult> step = parser.parse(input);
            if (!step || step->status == ParseStatus::complete) {
                break;
            }
            input.remove_prefix(step->consumed);
            body += step->body.size();
        }
        benchmark::DoNotOptimize(body);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(wire.size()));
}

void BM_parse_response_length(benchmark::State& state) {
    parse_response(state, response_with_length());
}
BENCHMARK(BM_parse_response_length);

void BM_parse_response_chunked(benchmark::State& state) {
    parse_response(state, response_chunked());
}
BENCHMARK(BM_parse_response_chunked);

void BM_write_request_head(benchmark::State& state) {
    RequestParser parser;
    parse_all(parser, kRequest);
    const Request request = parser.request();
    std::string out;
    for (auto _ : state) {
        out.clear();
        Status status = append_head(request, out);
        benchmark::DoNotOptimize(status);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(out.size()));
}
BENCHMARK(BM_write_request_head);

void BM_headers_get(benchmark::State& state) {
    RequestParser parser;
    parse_all(parser, kRequest);
    const Headers& headers = parser.request().headers;
    for (auto _ : state) {
        std::optional<std::string_view> value = headers.get("cookie");
        benchmark::DoNotOptimize(value);
    }
}
BENCHMARK(BM_headers_get);

async::Task<Status> hello(Exchange& exchange) {
    Response response;
    DEGITX_CO_TRY(response.headers.add("Content-Type", "text/plain"));
    co_return co_await exchange.respond(std::move(response), "hello");
}

async::Task<void> serve(Server* server, net::TcpListener* listener) {
    [[maybe_unused]] const Status served = co_await server->run(*listener);
}

async::Task<void> join(async::TaskScope* scope) {
    co_await scope->join();
}

// Sends `batch` requests at once and reads their responses, `rounds` times.
async::Task<Status> request_rounds(net::TcpSocket* socket, std::int64_t rounds, int batch) {
    std::string requests;
    for (int i = 0; i < batch; ++i) {
        requests.append(kRequest);
    }
    ResponseParser parser;
    net::ReceiveBuffer in;
    for (std::int64_t round = 0; round < rounds; ++round) {
        DEGITX_CO_TRY(co_await socket->write_all(requests));
        int complete = 0;
        while (complete < batch) {
            DEGITX_CO_TRY_ASSIGN(const ParseResult step, parser.parse(in.text()));
            in.consume(step.consumed);
            if (step.status == ParseStatus::complete) {
                ++complete;
            } else if (step.status == ParseStatus::need_more) {
                DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await socket->read_some(in));
                if (n == 0) {
                    co_return Error{Errc::closed};
                }
            }
        }
    }
    co_return Status{};
}

void server_requests(benchmark::State& state, int batch) {
    const auto loop = async::EventLoop::create().value();
    net::TcpListener listener =
        net::TcpListener::listen(*loop, {net::IpAddress::loopback(net::IpFamily::v4), 0}).value();
    const net::Endpoint target = listener.local_endpoint().value();
    Server server([](Exchange& exchange) { return hello(exchange); });
    async::TaskScope scope(*loop);
    scope.spawn(serve(&server, &listener));
    net::TcpSocket client = async::sync_wait(*loop, net::TcpSocket::connect(target)).value();
    static_cast<void>(client.set_no_delay(true));

    constexpr std::int64_t kRounds = 100;
    for (auto _ : state) {
        if (!async::sync_wait(*loop, request_rounds(&client, kRounds, batch))) {
            state.SkipWithError("request failed");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations() * kRounds * batch);
    client.close();
    scope.request_stop();
    async::sync_wait(*loop, join(&scope));
}

void BM_server_request(benchmark::State& state) {
    server_requests(state, 1);
}
BENCHMARK(BM_server_request)->UseRealTime();

void BM_server_pipelined(benchmark::State& state) {
    server_requests(state, 16);
}
BENCHMARK(BM_server_pipelined)->UseRealTime();

async::Task<Status> fetch_rounds(Client* client, const url::Url* url, std::int64_t rounds) {
    for (std::int64_t round = 0; round < rounds; ++round) {
        DEGITX_CO_TRY_ASSIGN(const ClientResponse response, co_await client->fetch({.url = *url}));
        if (response.body.size() != 5) {
            co_return Error{Errc::protocol_error};
        }
    }
    co_return Status{};
}

void BM_client_request(benchmark::State& state) {
    const auto loop = async::EventLoop::create().value();
    const auto pool = async::ThreadPool::create({.workers = 1}).value();
    net::TcpListener listener =
        net::TcpListener::listen(*loop, {net::IpAddress::loopback(net::IpFamily::v4), 0}).value();
    const url::Url url =
        url::Url::parse(std::format("http://{}/", listener.local_endpoint().value().to_string()))
            .value();
    Server server([](Exchange& exchange) { return hello(exchange); });
    async::TaskScope scope(*loop);
    scope.spawn(serve(&server, &listener));
    Client client(*pool);

    constexpr std::int64_t kRounds = 100;
    for (auto _ : state) {
        if (!async::sync_wait(*loop, fetch_rounds(&client, &url, kRounds))) {
            state.SkipWithError("request failed");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations() * kRounds);
    client.close_idle();
    scope.request_stop();
    async::sync_wait(*loop, join(&scope));
}
BENCHMARK(BM_client_request)->UseRealTime();

} // namespace
} // namespace degitx::http
