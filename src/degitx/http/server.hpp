#pragma once

// http::Server: an HTTP/1.1 server (RFC 9112) over TCP, TLS or any net::Stream.
//
//   http::Server server([](http::Exchange& exchange) -> async::Task<Status> {
//       if (exchange.request().target != "/hello") {
//           co_return co_await exchange.respond(http::Response{.status = 404});
//       }
//       http::Response response;
//       DEGITX_CO_TRY(response.headers.add("Content-Type", "text/plain"));
//       co_return co_await exchange.respond(std::move(response), "hello");
//   });
//   DEGITX_CO_TRY_ASSIGN(net::TcpListener listener, net::TcpListener::listen(loop, endpoint));
//   co_await server.run(listener);          // until cancelled
//
// run() accepts connections and serves each in a task of its own; on a connection, requests are
// handled one after another (pipelined requests wait their turn). For each request the server
// reads the head, calls the handler with an Exchange, and makes sure a complete response
// follows: one the handler sent, or 500 if it failed or sent none.
//
// Exchange: the handler reads the request body as it arrives (read_some, or read_body for all
// of it) and answers with respond() (a whole body), with start_response(), write() and finish()
// (a body produced piece by piece), or with upgrade() (101 Switching Protocols, or a 2xx answer
// to CONNECT: the handler takes the connection and speaks the new protocol, e.g. WebSocket).
// The server writes the framing: Content-Length for respond(); for a streamed body, the
// handler's Content-Length if it set one, otherwise chunked (HTTP/1.1 clients) or the end of the
// connection (HTTP/1.0). It adds Date (ServerOptions::date) and "Connection: close" when the
// connection ends after the response. A response to HEAD has no body (respond() still sets
// Content-Length from the body given; write() drops the data); 204 and 304 have none either.
//
// "Expect: 100-continue": the server sends "100 Continue" when the handler first reads the body,
// so a request answered without reading its body (e.g. 401, 413) is not uploaded for nothing.
//
// Connections: kept alive while the client wants it (HTTP/1.1 unless "Connection: close";
// HTTP/1.0 with "Connection: keep-alive"), up to max_requests_per_connection requests. A body
// the handler did not read is read and dropped up to max_discard_size, so the connection can
// carry the next request; a longer one, or one the client was told to hold back
// (100-continue), closes it. Before closing after a response, the server ends its output and
// reads what the client still sends for a short while (up to 2 s), so the close does not reset
// the connection and destroy the response before the client has read it.
//
// Errors: a malformed request is answered with the status RequestParser::error_status() gives
// (400, 413, 414, 431, 501, 505) and the connection closed; so is a request whose body fails to
// parse or exceeds a limit while the handler reads it, when the handler then fails without
// responding. A handler failing after the response started closes the connection (the client
// sees a truncated response). Errors of the connection (reset, timeouts) close it.
//
// Timeouts (ServerOptions): idle_timeout for the first byte of a request on a new or kept-alive
// connection (then the connection is closed without a response), head_timeout for the rest of
// the head after its first byte (then 408) and for the TLS handshake, io_timeout for each read
// of the body and each write of the response. The handler's own work has no time limit: use
// async::with_timeout inside it.
//
// Stopping: cancelling run() stops accepting, closes connections waiting for a request and lets
// requests in progress finish (their responses carry "Connection: close"). After drain_timeout
// the handlers still running are cancelled. run() returns when every connection is closed.
//
// Thread-safety: a server runs on the loop of run() and must outlive it; run() is called once
// at a time. The handler runs on that loop, one call per request, concurrently across
// connections; an Exchange is valid during its handler call only.

#include <degitx/async/clock.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/headers.hpp>
#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>
#include <degitx/http/upgraded.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/endpoint.hpp>
#include <degitx/net/tcp.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace degitx::http {

class Exchange;

// Handles one request (see the file comment). An error it returns before responding is
// answered with 500 (or the status of a failed body read); after, it closes the connection.
using Handler = std::function<async::Task<Status>(Exchange&)>;

// Turns an accepted connection into the stream to serve, e.g. by a TLS handshake.
using StreamFactory = std::function<async::Task<Result<net::AnyStream>>(net::TcpSocket)>;

struct ServerOptions {
    ParserLimits limits = {};
    // Waiting for the first byte of a request (see the file comment).
    async::Clock::Duration idle_timeout = std::chrono::seconds{60};
    // From the first byte of a request to the end of its head, and for accept_stream.
    async::Clock::Duration head_timeout = std::chrono::seconds{30};
    // Each read of a request body and each write of a response.
    async::Clock::Duration io_timeout = std::chrono::seconds{60};
    // How long requests in progress may take to finish after run() is cancelled.
    async::Clock::Duration drain_timeout = std::chrono::seconds{10};
    // Connections served at once; at the limit, accepting waits for one to close.
    std::size_t max_connections = 10000;
    // Requests served on one connection before it is closed (0: no limit).
    std::size_t max_requests_per_connection = 0;
    // The most of an unread request body read and dropped to keep the connection.
    std::uint64_t max_discard_size = std::uint64_t{256} * 1024;
    // Add a Date field to responses that have none (RFC 9110 §6.6.1).
    bool date = true;
    // Applied to each accepted connection (TLS, for instance); none: serve the TCP connection.
    StreamFactory accept_stream = {}; // NOLINT(readability-redundant-member-init)
};

namespace detail {
class ServerConnection;
} // namespace detail

// One request and its response, given to the handler (see the file comment). Operations that
// return a task are awaited one at a time; their views and arguments are used before they
// complete.
class Exchange {
public:
    Exchange(const Exchange&) = delete;
    Exchange& operator=(const Exchange&) = delete;
    Exchange(Exchange&&) = delete;
    Exchange& operator=(Exchange&&) = delete;
    ~Exchange() = default;

    [[nodiscard]] DEGITX_API const Request& request() const noexcept;
    // Mutable, so the handler can move parts out.
    [[nodiscard]] DEGITX_API Request& request() noexcept;
    // The client's address (unspecified if the OS could not tell).
    [[nodiscard]] DEGITX_API const net::Endpoint& peer() const noexcept;

    // --- The request body ---------------------------------------------------------------------

    // The body's length; nullopt for a chunked body. 0: there is none.
    [[nodiscard]] DEGITX_API std::optional<std::uint64_t> content_length() const noexcept;
    // The next piece of the body: a view valid until the next call; empty once the body is
    // complete. Fails with Errc::parse_error or Errc::limit_exceeded for a body that breaks the
    // rules or ParserLimits, Errc::timed_out after io_timeout, and with the connection's errors
    // (a client gone in the middle: Errc::protocol_error).
    [[nodiscard]] DEGITX_API async::Task<Result<std::string_view>> read_some();
    // The rest of the body; Errc::limit_exceeded (answered with 413 if the handler then fails)
    // when it is longer than `max_size`, which is checked before reading a Content-Length body.
    [[nodiscard]] DEGITX_API async::Task<Result<std::string>> read_body(std::size_t max_size);
    // Whether the whole body has been read (true at once without a body).
    [[nodiscard]] DEGITX_API bool body_complete() const noexcept;
    // The trailer fields of a chunked body, once it is complete.
    [[nodiscard]] DEGITX_API const Headers& trailers() const noexcept;

    // --- The response -------------------------------------------------------------------------

    // Sends `response` with `body` and Content-Length. Errc::invalid_argument for a 1xx status
    // (use upgrade() for 101), a body with 204 or 304, or a part append_head() refuses;
    // Errc::invalid_state if a response was started.
    [[nodiscard]] DEGITX_API async::Task<Status> respond(Response response,
                                                         std::string_view body = {});

    // Sends the head of a response whose body follows through write() and finish(). Framing
    // as in the file comment; a Content-Length the handler set must be digits.
    [[nodiscard]] DEGITX_API async::Task<Status> start_response(Response response);
    // Sends a piece of the body. Errc::invalid_argument beyond the Content-Length set, or for a
    // response that has no body (204, 304; data for HEAD is dropped); Errc::invalid_state before
    // start_response() or after finish().
    [[nodiscard]] DEGITX_API async::Task<Status> write(std::string_view data);
    // Ends the body, with trailer fields if it is chunked (ignored otherwise). Errc::invalid_state
    // if less than the Content-Length was written (the connection is closed). Called by the
    // server when the handler returns success without it.
    [[nodiscard]] DEGITX_API async::Task<Status> finish(const Headers& trailers = {});

    // Sends `response` (101, or 2xx to CONNECT) and hands over the connection. The request must
    // have no body. Errc::invalid_argument for another status, Errc::invalid_state after a
    // response started or for a request with a body. After it, the exchange is done: the
    // connection is the handler's, and the server forgets it when the handler returns.
    [[nodiscard]] DEGITX_API async::Task<Result<Upgraded>> upgrade(Response response);

    // Whether the head of a response has been sent.
    [[nodiscard]] DEGITX_API bool responded() const noexcept;

private:
    friend class detail::ServerConnection;

    explicit Exchange(detail::ServerConnection& connection) noexcept : connection_(&connection) {}

    detail::ServerConnection* connection_;
};

class Server {
public:
    DEGITX_API explicit Server(Handler handler, ServerOptions options = {});

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;
    ~Server() = default;

    // Serves the connections `listener` accepts until cancelled, then stops as the file comment
    // describes. Failures of single connections do not end it; an error of the listener does
    // (returned after the connections are closed). Errc::invalid_state if already running.
    [[nodiscard]] DEGITX_API async::Task<Status> run(net::TcpListener& listener);

    // Connections being served.
    [[nodiscard]] std::size_t connections() const noexcept { return connections_; }
    [[nodiscard]] const ServerOptions& options() const noexcept { return options_; }

private:
    friend class detail::ServerConnection;

    DEGITX_API async::Task<void> serve_socket(net::TcpSocket socket, async::StopToken idle_stop,
                                              async::Semaphore* slots);
    // The Date value for now, formatted once per second.
    [[nodiscard]] DEGITX_API std::string_view date();

    Handler handler_;
    ServerOptions options_;
    bool running_ = false;
    bool stopping_ = false;
    std::size_t connections_ = 0;
    std::int64_t date_second_ = -1;
    std::string date_;
};

} // namespace degitx::http
