#pragma once

// http::Client: an HTTP/1.1 client (RFC 9112) for http and https URLs, with a connection pool.
//
//   DEGITX_TRY_ASSIGN(auto pool, async::ThreadPool::create());   // for name resolution
//   http::Client client(*pool, {.user_agent = "dxdemon/1.0"});
//   DEGITX_CO_TRY_ASSIGN(http::ClientResponse page,
//                        co_await client.get("https://example.com/feed.xml"));
//   page.response.status;                                  // 200
//   page.body;                                             // decompressed if it came gzipped
//
//   http::ClientRequest request{.method = "POST", .url = api_url, .body = json};
//   DEGITX_CO_TRY(request.headers.add("Content-Type", "application/json"));
//   DEGITX_CO_TRY_ASSIGN(http::ResponseStream stream, co_await client.open(std::move(request)));
//   while (true) {                                        // the body as it arrives
//       DEGITX_CO_TRY_ASSIGN(std::string_view piece, co_await stream.read_some());
//       if (piece.empty()) break;
//       ...
//   }
//
// open() sends the request and returns once the final response head has arrived (1xx responses
// are skipped); the body is read from the ResponseStream. fetch() and get() read the whole body.
// A response is a response whatever its status: 404 is a ClientResponse, not an error.
//
// Connections are pooled per origin (scheme, host, port) and reused for later requests: a
// connection returns to the pool when its response body has been read to the end and the server
// keeps it open. At most max_connections_per_origin are open to one origin; more requests wait
// for one. An idle connection is closed after idle_timeout, or sooner if the server announced a
// shorter "Keep-Alive: timeout"; expired ones are closed when the client is next used, or by
// close_idle(). A request that fails on a reused connection before any byte of the response
// arrived (the server closed it meanwhile) is sent again once on a new connection if it is
// idempotent (GET, HEAD, OPTIONS, TRACE, PUT, DELETE, or with an Idempotency-Key field).
//
// Redirects (301, 302, 303, 307, 308 with Location) are followed up to max_redirects, unless
// the request says not to. 303 turns the method into GET (HEAD stays), and so do 301 and 302 for
// POST, as browsers do; the body and its Content-* fields are then dropped. A redirect to
// another origin drops Authorization, Cookie and Proxy-Authorization. A redirect to a scheme
// other than http or https is Errc::unsupported.
//
// The client writes Host (from the URL), Content-Length (when there is a body, or for POST,
// PUT and PATCH), User-Agent (ClientOptions::user_agent, unless the request has one) and, with
// decompress, "Accept-Encoding: gzip, deflate" (unless the request has an Accept-Encoding).
// A gzip or deflate body it asked for this way is decompressed while it is read; the response
// then has no Content-Encoding and Content-Length, and decompressed() is true. Userinfo in the
// URL is not sent; the fragment neither.
//
// Limits: ClientOptions::limits bound response heads, and max_body_size bounds a body both as
// received and as delivered after decompression (Errc::limit_exceeded).
//
// Timeouts (ClientOptions): connect_timeout for resolving the name, connecting and the TLS
// handshake; io_timeout for each write of a request and each wait for response data, the
// first byte of the response included (Errc::timed_out). A whole request has no time limit:
// use async::with_timeout around it. Cancelling a request closes its connection.
//
// https needs the tls component (DEGITX_HAS_TLS; otherwise Errc::unsupported). The server's
// certificate is checked against the system's roots, or against ClientOptions::tls; the
// system's are loaded on the pool's thread when the first https request needs them.
// Decompression needs the compress component (DEGITX_HAS_COMPRESS); without it, nothing is
// asked for, and bodies come as sent.
//
// Errors: Errc::invalid_argument for a URL that is not absolute http or https, a method or
// field append_head() refuses, or a Transfer-Encoding field in the request (the client frames
// the body); the parser's errors for a response that breaks the rules (Errc::parse_error,
// Errc::limit_exceeded, Errc::unsupported); Errc::protocol_error when the server closes the
// connection before the response ends; connection errors from net and tls, with context naming
// the URL.
//
// Thread-safety: a client is used from one event loop thread; any number of requests may run
// at once. It must outlive its requests in progress; a ResponseStream may outlive the client
// (its connection is then closed instead of pooled). The ThreadPool must outlive the client.

#include <degitx/async/clock.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/config.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/headers.hpp>
#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>
#include <degitx/http/upgraded.hpp>
#include <degitx/net/connect.hpp>
#include <degitx/url/url.hpp>

#if DEGITX_HAS_TLS
#include <degitx/tls/context.hpp>
#endif

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace degitx::http {

struct ClientOptions {
    // For response heads, and max_body_size for bodies (see the file comment).
    ParserLimits limits = {};
    // Resolving the name, connecting (Happy Eyeballs) and the TLS handshake, together.
    async::Clock::Duration connect_timeout = std::chrono::seconds{30};
    // Each write of a request and each wait for response data.
    async::Clock::Duration io_timeout = std::chrono::seconds{60};
    // How long a pooled connection may stay unused.
    async::Clock::Duration idle_timeout = std::chrono::seconds{30};
    // Connections open to one origin, in use and idle together (> 0).
    std::size_t max_connections_per_origin = 6;
    // Redirects followed for one request.
    std::size_t max_redirects = 10;
    // Ask for gzip and deflate and decompress what comes (needs DEGITX_HAS_COMPRESS).
    bool decompress = true;
    // The User-Agent sent when the request has none; empty: none.
    std::string user_agent = {}; // NOLINT(readability-redundant-member-init)
    net::ConnectOptions connect = {};
#if DEGITX_HAS_TLS
    // For https: the context to verify servers with; nullopt: one with the system's roots.
    std::optional<tls::Context> tls = std::nullopt;
#endif
};

struct ClientRequest {
    std::string method = "GET";
    // Absolute, http or https.
    url::Url url = {};     // NOLINT(readability-redundant-member-init)
    Headers headers = {};  // NOLINT(readability-redundant-member-init)
    std::string body = {}; // NOLINT(readability-redundant-member-init)
    bool follow_redirects = true;
};

// A response with its whole body.
struct ClientResponse {
    Response response = {}; // NOLINT(readability-redundant-member-init)
    std::string body = {};  // NOLINT(readability-redundant-member-init)
    // Of a chunked body.
    Headers trailers = {}; // NOLINT(readability-redundant-member-init)
    // The URL that answered: the request's, or the last redirect's.
    url::Url url = {}; // NOLINT(readability-redundant-member-init)
    std::size_t redirects = 0;
    bool decompressed = false;
};

namespace detail {
class ClientExchange;
class ClientState;
} // namespace detail

// A response whose body is read as it arrives (see the file comment). Move-only. Destroying it
// before the body is complete closes the connection.
class ResponseStream {
public:
    DEGITX_API ResponseStream(ResponseStream&& other) noexcept;
    DEGITX_API ResponseStream& operator=(ResponseStream&& other) noexcept;
    ResponseStream(const ResponseStream&) = delete;
    ResponseStream& operator=(const ResponseStream&) = delete;
    DEGITX_API ~ResponseStream();

    [[nodiscard]] DEGITX_API const Response& response() const noexcept;
    // Mutable, so the caller can move parts out.
    [[nodiscard]] DEGITX_API Response& response() noexcept;
    // The URL that answered (after redirects).
    [[nodiscard]] DEGITX_API const url::Url& url() const noexcept;
    [[nodiscard]] DEGITX_API std::size_t redirects() const noexcept;
    // The body is decompressed as it is read (the response's Content-Encoding is removed).
    [[nodiscard]] DEGITX_API bool decompressed() const noexcept;

    // The next piece of the body: a view valid until the next call; empty once the body is
    // complete. Errors as in the file comment; after one, the stream only fails.
    [[nodiscard]] DEGITX_API async::Task<Result<std::string_view>> read_some();
    // The rest of the body; Errc::limit_exceeded when it is longer than `max_size`.
    [[nodiscard]] DEGITX_API async::Task<Result<std::string>> read_body(std::size_t max_size);
    [[nodiscard]] DEGITX_API bool body_complete() const noexcept;
    // The trailer fields of a chunked body, once it is complete.
    [[nodiscard]] DEGITX_API const Headers& trailers() const noexcept;

    // After 101 Switching Protocols (or 2xx to CONNECT): takes the connection, which never
    // returns to the pool. Errc::invalid_state for another response, or a second time.
    [[nodiscard]] DEGITX_API Result<Upgraded> upgrade();

private:
    friend class detail::ClientState;

    DEGITX_API explicit ResponseStream(std::unique_ptr<detail::ClientExchange> exchange) noexcept;

    std::unique_ptr<detail::ClientExchange> exchange_;
};

class Client {
public:
    // `pool` resolves host names (see net::resolve); it must outlive the client.
    DEGITX_API explicit Client(async::ThreadPool& pool, ClientOptions options = {});

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    Client(Client&&) = delete;
    Client& operator=(Client&&) = delete;
    DEGITX_API ~Client();

    // Sends `request`, follows redirects, and returns the final response with its body still to
    // be read.
    [[nodiscard]] DEGITX_API async::Task<Result<ResponseStream>> open(ClientRequest request);
    // open(), then the whole body (at most limits.max_body_size).
    [[nodiscard]] DEGITX_API async::Task<Result<ClientResponse>> fetch(ClientRequest request);
    // fetch() of a GET; Errc::parse_error for a URL that does not parse.
    [[nodiscard]] DEGITX_API async::Task<Result<ClientResponse>> get(std::string_view url);

    // Closes the pooled connections not in use.
    DEGITX_API void close_idle() noexcept;
    // Open connections: in use and idle.
    [[nodiscard]] DEGITX_API std::size_t connections() const noexcept;
    [[nodiscard]] DEGITX_API std::size_t idle_connections() const noexcept;
    [[nodiscard]] DEGITX_API const ClientOptions& options() const noexcept;

private:
    std::shared_ptr<detail::ClientState> state_;
};

// Conditional requests (RFC 9110 §13): keep the validators of a response, send them with the
// next request for the same resource, and a 304 Not Modified answer means the copy is current.
//
//   http::Validators seen = http::Validators::from(page.response.headers);
//   ...later:
//   http::ClientRequest again{.url = feed};
//   DEGITX_CO_TRY(seen.apply(again.headers));
//   ... response 304: nothing changed
struct Validators {
    // ETag and Last-Modified as sent (an ETag keeps its quotes and W/ prefix).
    std::string etag = {};          // NOLINT(readability-redundant-member-init)
    std::string last_modified = {}; // NOLINT(readability-redundant-member-init)

    // The ETag and Last-Modified fields of a response (empty where absent).
    [[nodiscard]] DEGITX_API static Validators from(const Headers& response_headers);
    // Sets If-None-Match and If-Modified-Since in a request (those with a value).
    [[nodiscard]] DEGITX_API Status apply(Headers& request_headers) const;
    [[nodiscard]] bool empty() const noexcept { return etag.empty() && last_modified.empty(); }
};

} // namespace degitx::http
