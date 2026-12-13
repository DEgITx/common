#pragma once

// A raw HTTP client for the server tests: sends text exactly as given (malformed requests too)
// and reads responses with a ResponseParser, over any stream (TCP, TLS).

#include <degitx/async/task.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/headers.hpp>
#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/endpoint.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/tcp.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::http::test {

struct Reply {
    Response response;
    std::string body;
    Headers trailers;
    bool keep_alive = false;
    bool chunked = false;
};

// "GET <target> HTTP/1.1" with a Host field, `fields` (each ending in CRLF) and the empty line.
inline std::string get(std::string_view target, std::string_view fields = {}) {
    std::string request = "GET ";
    request.append(target).append(" HTTP/1.1\r\nHost: test\r\n").append(fields).append("\r\n");
    return request;
}

class RawClient {
public:
    RawClient() = default;
    explicit RawClient(net::AnyStream stream) : stream_(std::move(stream)) {}

    [[nodiscard]] static async::Task<Result<RawClient>> connect(net::Endpoint target) {
        DEGITX_CO_TRY_ASSIGN(net::TcpSocket socket, co_await net::TcpSocket::connect(target));
        co_return RawClient(net::AnyStream(std::move(socket)));
    }

    [[nodiscard]] async::Task<Status> send(std::string_view text) {
        return stream_.write_all(text);
    }

    // The next response, interim (1xx) ones included; `method` is the request's.
    [[nodiscard]] async::Task<Result<Reply>> read(std::string_view method = "GET") {
        parser_.set_request_method(method);
        Reply reply;
        while (true) {
            DEGITX_CO_TRY_ASSIGN(const ParseResult step, parser_.parse(in_.text()));
            switch (step.status) {
            case ParseStatus::head:
                reply.response = parser_.response();
                reply.keep_alive = parser_.keep_alive();
                reply.chunked = parser_.chunked();
                in_.consume(step.consumed);
                continue;
            case ParseStatus::body:
                reply.body.append(step.body);
                in_.consume(step.consumed);
                continue;
            case ParseStatus::complete:
                in_.consume(step.consumed);
                reply.trailers = parser_.trailers();
                co_return reply;
            case ParseStatus::need_more:
                in_.consume(step.consumed);
                break;
            }
            DEGITX_CO_TRY_ASSIGN(const std::size_t received, co_await receive());
            if (received == 0) {
                DEGITX_CO_TRY_ASSIGN(const bool completed, parser_.finish());
                if (!completed) {
                    co_return Error{Errc::closed, "the server closed the connection"};
                }
                reply.trailers = parser_.trailers();
                co_return reply;
            }
        }
    }

    // Exactly `size` bytes after what the parser took (after an upgrade).
    [[nodiscard]] async::Task<Result<std::string>> read_raw(std::size_t size) {
        while (in_.size() < size) {
            DEGITX_CO_TRY_ASSIGN(const std::size_t received, co_await receive());
            if (received == 0) {
                co_return Error{Errc::closed, "the server closed the connection"};
            }
        }
        std::string out(in_.text().substr(0, size));
        in_.consume(size);
        co_return out;
    }

    // Everything until the server ends the stream, after what the parser took.
    [[nodiscard]] async::Task<Result<std::string>> read_to_end() {
        while (true) {
            DEGITX_CO_TRY_ASSIGN(const std::size_t received, co_await receive());
            if (received == 0) {
                std::string out(in_.text());
                in_.clear();
                co_return out;
            }
        }
    }

    [[nodiscard]] net::AnyStream& stream() noexcept { return stream_; }
    void close() noexcept { stream_.close(); }

private:
    async::Task<Result<std::size_t>> receive() {
        const std::span<std::byte> space = in_.prepare(4096);
        DEGITX_CO_TRY_ASSIGN(const std::size_t received, co_await stream_.read_some(space));
        in_.commit(received);
        co_return received;
    }

    net::AnyStream stream_;
    net::ReceiveBuffer in_;
    ResponseParser parser_;
};

} // namespace degitx::http::test
