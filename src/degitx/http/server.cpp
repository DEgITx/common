#include <degitx/async/event_loop.hpp>
#include <degitx/async/sleep.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/scope_exit.hpp>
#include <degitx/core/time.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/receive_buffer.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <span>
#include <system_error>
#include <utility>

namespace degitx::http {
namespace {

using namespace std::chrono_literals;

// What one read asks the receive buffer for.
constexpr std::size_t kReadChunk = std::size_t{16} * 1024;
// Before closing after a response: how long, and how much, to read what the client still sends.
constexpr async::Clock::Duration kLingerTime = 2s;
constexpr std::size_t kLingerBytes = std::size_t{256} * 1024;
// accept() ran out of descriptors or memory: let connections close before trying again.
constexpr async::Clock::Duration kAcceptBackoff = 100ms;

constexpr std::string_view kContinue = "HTTP/1.1 100 Continue\r\n\r\n";

net::ConstBuffer bytes(std::string_view text) noexcept {
    return std::as_bytes(std::span(text));
}

// A Content-Length value the handler set: digits only.
Result<std::uint64_t> parse_length(std::string_view text) {
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
        return Error{Errc::invalid_argument, "http: the response has an invalid Content-Length"};
    }
    return value;
}

Status set_length(Headers& headers, std::uint64_t length) {
    std::array<char, 24> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), length);
    DEGITX_ASSERT(error == std::errc{});
    return headers.set("Content-Length", std::string_view(digits.data(), static_cast<std::size_t>(
                                                                             end - digits.data())));
}

// A Content-Length the handler set for a response without a body (HEAD, 304) is passed on, but
// must be well-formed.
Status check_length(const Headers& headers) {
    if (const std::optional<std::string_view> value = headers.get("Content-Length")) {
        DEGITX_TRY(parse_length(*value));
    }
    return {};
}

} // namespace

namespace detail {

// The state of one connection, and of the exchange in progress on it.
class ServerConnection {
public:
    ServerConnection(Server& server, async::EventLoop& loop, net::AnyStream stream,
                     const net::Endpoint& peer, async::StopToken idle_stop)
        : server_(&server),
          loop_(&loop),
          options_(&server.options_),
          stream_(std::move(stream)),
          peer_(peer),
          idle_stop_(idle_stop),
          parser_(server.options_.limits) {}

    ServerConnection(const ServerConnection&) = delete;
    ServerConnection& operator=(const ServerConnection&) = delete;
    ServerConnection(ServerConnection&&) = delete;
    ServerConnection& operator=(ServerConnection&&) = delete;
    ~ServerConnection() = default;

    async::Task<void> serve();

    // --- For Exchange -------------------------------------------------------------------------

    [[nodiscard]] Request& request() noexcept { return request_; }
    [[nodiscard]] const net::Endpoint& peer() const noexcept { return peer_; }
    [[nodiscard]] std::optional<std::uint64_t> content_length() const noexcept {
        return content_length_;
    }
    [[nodiscard]] bool body_complete() const noexcept { return body_done_; }
    [[nodiscard]] const Headers& trailers() const noexcept { return parser_.trailers(); }
    [[nodiscard]] bool responded() const noexcept { return head_sent_; }

    async::Task<Result<std::string_view>> read_some();
    async::Task<Result<std::string>> read_body(std::size_t max_size);
    async::Task<Status> respond(Response response, std::string_view body);
    async::Task<Status> start_response(Response response);
    async::Task<Status> write(std::string_view data);
    async::Task<Status> finish(const Headers& trailers);
    async::Task<Result<Upgraded>> upgrade(Response response);

private:
    enum class HeadOutcome : std::uint8_t {
        ready,  // a request head was parsed
        closed, // the connection ended or idled out: close without a response
        failed, // answer fail_status_ and close
    };
    enum class Framing : std::uint8_t {
        none,       // the response has no body
        length,     // Content-Length
        chunked,    // Transfer-Encoding: chunked
        until_close // the end of the connection
    };

    async::Task<HeadOutcome> read_head();
    void begin_exchange();
    // After the handler: completes the response and readies the connection for the next
    // request; false if the connection is to be closed.
    async::Task<bool> end_exchange(Status handled);
    [[nodiscard]] bool body_droppable() const noexcept;
    async::Task<bool> discard_body();
    // Decides whether the connection stays open, adds Connection and Date, and writes the head
    // into out_.
    [[nodiscard]] Status prepare_head(Response& response);
    async::Task<bool> send_error(int status);
    async::Task<Result<std::size_t>> receive_some();
    async::Task<Status> send(std::string_view data);
    async::Task<Status> send(std::span<const net::ConstBuffer> buffers);
    async::Task<void> close(bool linger);

    Server* server_;
    async::EventLoop* loop_;
    const ServerOptions* options_;
    net::AnyStream stream_;
    net::Endpoint peer_;
    async::StopToken idle_stop_;
    net::ReceiveBuffer in_;
    RequestParser parser_;
    std::string out_;
    std::size_t requests_ = 0;
    bool broken_ = false;      // the connection failed: close it without more I/O
    bool peer_closed_ = false; // the client ended its stream
    int fail_status_ = 0;

    // The exchange in progress.
    Request request_;
    std::optional<std::uint64_t> content_length_;
    std::uint64_t body_read_ = 0;
    std::size_t pending_consume_ = 0; // the body piece handed out, consumed on the next read
    bool body_done_ = false;
    bool body_failed_ = false;
    int body_error_status_ = 0;     // the status a failed body read is answered with
    bool continue_pending_ = false; // 100-continue expected and not sent
    bool head_request_ = false;
    bool head_sent_ = false;
    bool finished_ = false;
    bool upgraded_ = false;
    bool keep_alive_ = false;
    Framing framing_ = Framing::none;
    std::uint64_t out_remaining_ = 0; // of a Content-Length response body
};

async::Task<void> ServerConnection::serve() {
    bool linger = false;
    while (true) {
        const HeadOutcome head = co_await read_head();
        if (head == HeadOutcome::closed) {
            break;
        }
        if (head == HeadOutcome::failed) {
            linger = co_await send_error(fail_status_);
            break;
        }
        begin_exchange();
        Exchange exchange(*this);
        const Status handled = co_await server_->handler_(exchange);
        if (upgraded_) {
            co_return; // the connection is the handler's
        }
        if (!co_await end_exchange(handled)) {
            linger = true;
            break;
        }
    }
    co_await close(linger);
}

async::Task<ServerConnection::HeadOutcome> ServerConnection::read_head() {
    bool started = false;
    async::Clock::TimePoint deadline{};
    while (true) {
        if (!in_.empty()) {
            if (!started) {
                started = true;
                deadline = loop_->clock().now() + options_->head_timeout;
            }
            const Result<ParseResult> step = parser_.parse(in_.text());
            if (!step) {
                fail_status_ = parser_.error_status();
                co_return HeadOutcome::failed;
            }
            in_.consume(step->consumed);
            if (step->status == ParseStatus::head) {
                co_return HeadOutcome::ready;
            }
        }
        Result<std::size_t> received{std::size_t{0}};
        if (!started) {
            if (server_->stopping_) {
                co_return HeadOutcome::closed;
            }
            received =
                co_await async::with_timeout(receive_some(), options_->idle_timeout, idle_stop_);
        } else {
            received = co_await async::with_deadline(receive_some(), deadline);
        }
        if (!received) {
            if (started && received.error().code() == Errc::timed_out) {
                fail_status_ = 408;
                co_return HeadOutcome::failed;
            }
            broken_ = received.error().code() != Errc::timed_out &&
                      received.error().code() != Errc::cancelled;
            co_return HeadOutcome::closed;
        }
        if (*received == 0) {
            peer_closed_ = true;
            co_return HeadOutcome::closed;
        }
    }
}

void ServerConnection::begin_exchange() {
    request_ = parser_.take_request();
    ++requests_;
    content_length_ = parser_.content_length();
    body_read_ = 0;
    pending_consume_ = 0;
    body_done_ = false;
    body_failed_ = false;
    body_error_status_ = 0;
    head_request_ = request_.method == "HEAD";
    head_sent_ = false;
    finished_ = false;
    keep_alive_ = false;
    framing_ = Framing::none;
    out_remaining_ = 0;
    if (content_length_ == 0) {
        // No body: take the parser's `complete` now (it needs no input).
        [[maybe_unused]] const Result<ParseResult> step = parser_.parse(in_.text());
        DEGITX_ASSERT(step && step->status == ParseStatus::complete && step->consumed == 0);
        body_done_ = true;
    }
    continue_pending_ = !body_done_ && request_.version == Version::http_1_1 &&
                        request_.headers.has_token("Expect", "100-continue");
}

async::Task<bool> ServerConnection::end_exchange(Status handled) {
    if (!head_sent_) {
        if (broken_ || (!handled && handled.error().code() == Errc::cancelled)) {
            co_return false;
        }
        const int status = !handled && body_error_status_ != 0 ? body_error_status_ : 500;
        [[maybe_unused]] const bool sent = co_await send_error(status);
        co_return false;
    }
    if (!handled) {
        co_return false;
    }
    if (!finished_) {
        const Status finished = co_await finish({});
        if (!finished) {
            co_return false;
        }
    }
    if (broken_ || body_failed_ || !keep_alive_) {
        co_return false;
    }
    if (!body_done_ && !co_await discard_body()) {
        co_return false;
    }
    co_return true;
}

bool ServerConnection::body_droppable() const noexcept {
    if (body_done_) {
        return true;
    }
    if (body_failed_ || continue_pending_) {
        return false;
    }
    if (content_length_) {
        return *content_length_ - body_read_ <= options_->max_discard_size;
    }
    return true; // chunked: tried, and the connection closed if it is too long
}

async::Task<bool> ServerConnection::discard_body() {
    std::uint64_t dropped = 0;
    while (!body_done_) {
        const Result<std::string_view> piece = co_await read_some();
        if (!piece) {
            co_return false;
        }
        dropped += piece->size();
        if (dropped > options_->max_discard_size) {
            co_return false;
        }
    }
    co_return true;
}

Status ServerConnection::prepare_head(Response& response) {
    const bool keep = parser_.keep_alive() && !server_->stopping_ && !broken_ &&
                      framing_ != Framing::until_close &&
                      (options_->max_requests_per_connection == 0 ||
                       requests_ < options_->max_requests_per_connection) &&
                      body_droppable() && !response.headers.has_token("Connection", "close");
    if (!keep) {
        DEGITX_TRY(response.headers.set("Connection", "close"));
    } else if (request_.version == Version::http_1_0) {
        DEGITX_TRY(response.headers.set("Connection", "keep-alive"));
    }
    if (options_->date && !response.headers.contains("Date")) {
        DEGITX_TRY(response.headers.add("Date", server_->date()));
    }
    out_.clear();
    DEGITX_TRY(append_head(response, out_));
    keep_alive_ = keep;
    return {};
}

async::Task<bool> ServerConnection::send_error(int status) {
    Response response{.status = status};
    keep_alive_ = false;
    if (!response.headers.add("Content-Length", "0") ||
        !response.headers.add("Connection", "close") ||
        (options_->date && !response.headers.add("Date", server_->date()))) {
        co_return false;
    }
    out_.clear();
    if (!append_head(response, out_)) {
        co_return false;
    }
    head_sent_ = true;
    finished_ = true;
    co_return static_cast<bool>(co_await send(out_));
}

async::Task<Result<std::string_view>> ServerConnection::read_some() {
    if (body_done_) {
        co_return std::string_view{};
    }
    if (body_failed_ || upgraded_) {
        co_return Error{Errc::invalid_state, "http: the request body cannot be read"};
    }
    in_.consume(std::exchange(pending_consume_, 0));
    if (continue_pending_) {
        continue_pending_ = false;
        if (!head_sent_) {
            const Status sent = co_await send(kContinue);
            if (!sent) {
                body_failed_ = true;
                co_return sent.error();
            }
        }
    }
    while (true) {
        const Result<ParseResult> step = parser_.parse(in_.text());
        if (!step) {
            body_failed_ = true;
            body_error_status_ = parser_.error_status();
            co_return step.error();
        }
        switch (step->status) {
        case ParseStatus::body:
            pending_consume_ = step->consumed;
            body_read_ += step->body.size();
            co_return step->body;
        case ParseStatus::complete:
            in_.consume(step->consumed);
            body_done_ = true;
            co_return std::string_view{};
        case ParseStatus::need_more:
            in_.consume(step->consumed);
            break;
        case ParseStatus::head:
            DEGITX_UNREACHABLE(); // a head follows a complete message only
        }
        const Result<std::size_t> received =
            co_await async::with_timeout(receive_some(), options_->io_timeout);
        if (!received) {
            body_failed_ = true;
            if (received.error().code() == Errc::timed_out) {
                body_error_status_ = 408;
            } else {
                broken_ = true;
            }
            co_return received.error();
        }
        if (*received == 0) {
            body_failed_ = true;
            broken_ = true;
            peer_closed_ = true;
            co_return Error{Errc::protocol_error,
                            "http: the client closed the connection in the request body"};
        }
    }
}

async::Task<Result<std::string>> ServerConnection::read_body(std::size_t max_size) {
    if (content_length_ && *content_length_ - body_read_ > max_size) {
        body_error_status_ = 413;
        co_return Error{Errc::limit_exceeded, "http: the request body is too large"};
    }
    std::string body;
    if (content_length_) {
        body.reserve(static_cast<std::size_t>(*content_length_ - body_read_));
    }
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::string_view piece, co_await read_some());
        if (piece.empty()) {
            co_return body;
        }
        if (piece.size() > max_size - body.size()) {
            body_error_status_ = 413;
            co_return Error{Errc::limit_exceeded, "http: the request body is too large"};
        }
        body.append(piece);
    }
}

async::Task<Status> ServerConnection::respond(Response response, std::string_view body) {
    if (head_sent_) {
        co_return Error{Errc::invalid_state, "http: a response was already started"};
    }
    const int status = response.status;
    if (status < 200 || status > 599) {
        co_return Error{Errc::invalid_argument, "http: respond() takes a final status"};
    }
    if ((status == 204 || status == 304) && !body.empty()) {
        co_return Error{Errc::invalid_argument, "http: a 204 or 304 response has no body"};
    }
    Headers& headers = response.headers;
    headers.remove("Transfer-Encoding");
    if (status == 204) {
        headers.remove("Content-Length");
    } else if (status == 304 ||
               (head_request_ && body.empty() && headers.contains("Content-Length"))) {
        // The handler's Content-Length describes the body a GET would get.
        DEGITX_CO_TRY(check_length(headers));
    } else {
        DEGITX_CO_TRY(set_length(headers, body.size()));
    }
    framing_ = Framing::none;
    DEGITX_CO_TRY(prepare_head(response));
    head_sent_ = true;
    finished_ = true;
    if (head_request_ || body.empty()) {
        co_return co_await send(out_);
    }
    const std::array parts{bytes(out_), bytes(body)};
    co_return co_await send(std::span<const net::ConstBuffer>(parts));
}

async::Task<Status> ServerConnection::start_response(Response response) {
    if (head_sent_) {
        co_return Error{Errc::invalid_state, "http: a response was already started"};
    }
    const int status = response.status;
    if (status < 200 || status > 599) {
        co_return Error{Errc::invalid_argument, "http: start_response() takes a final status"};
    }
    Headers& headers = response.headers;
    headers.remove("Transfer-Encoding");
    out_remaining_ = 0;
    if (status == 204) {
        headers.remove("Content-Length");
        framing_ = Framing::none;
    } else if (status == 304 || head_request_) {
        DEGITX_CO_TRY(check_length(headers));
        framing_ = Framing::none;
    } else if (const std::optional<std::string_view> length = headers.get("Content-Length")) {
        DEGITX_CO_TRY_ASSIGN(out_remaining_, parse_length(*length));
        DEGITX_CO_TRY(set_length(headers, out_remaining_)); // one field, in canonical form
        framing_ = Framing::length;
    } else if (request_.version == Version::http_1_1) {
        DEGITX_CO_TRY(headers.add("Transfer-Encoding", "chunked"));
        framing_ = Framing::chunked;
    } else {
        framing_ = Framing::until_close;
    }
    DEGITX_CO_TRY(prepare_head(response));
    head_sent_ = true;
    co_return co_await send(out_);
}

async::Task<Status> ServerConnection::write(std::string_view data) {
    if (!head_sent_ || finished_) {
        co_return Error{Errc::invalid_state, "http: no response body is being written"};
    }
    if (data.empty()) {
        co_return Status{};
    }
    switch (framing_) {
    case Framing::none:
        if (head_request_) {
            co_return Status{};
        }
        co_return Error{Errc::invalid_argument, "http: this response has no body"};
    case Framing::length:
        if (data.size() > out_remaining_) {
            co_return Error{Errc::invalid_argument,
                            "http: the response body is longer than its Content-Length"};
        }
        out_remaining_ -= data.size();
        co_return co_await send(data);
    case Framing::chunked: {
        out_.clear();
        append_chunk_header(data.size(), out_);
        const std::array parts{bytes(out_), bytes(data), bytes("\r\n")};
        co_return co_await send(std::span<const net::ConstBuffer>(parts));
    }
    case Framing::until_close:
        co_return co_await send(data);
    }
    DEGITX_UNREACHABLE();
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): awaited at once
async::Task<Status> ServerConnection::finish(const Headers& trailers) {
    if (!head_sent_) {
        co_return Error{Errc::invalid_state, "http: no response was started"};
    }
    if (finished_) {
        co_return Status{};
    }
    finished_ = true;
    if (framing_ == Framing::length && out_remaining_ != 0) {
        broken_ = true;
        co_return Error{Errc::invalid_state,
                        "http: the response body is shorter than its Content-Length"};
    }
    if (framing_ == Framing::chunked) {
        out_.clear();
        append_last_chunk(trailers, out_);
        co_return co_await send(out_);
    }
    co_return Status{};
}

async::Task<Result<Upgraded>> ServerConnection::upgrade(Response response) {
    if (head_sent_) {
        co_return Error{Errc::invalid_state, "http: a response was already started"};
    }
    const bool tunnel = request_.method == "CONNECT" && response.status / 100 == 2;
    if (response.status != 101 && !tunnel) {
        co_return Error{Errc::invalid_argument, "http: upgrade() takes 101, or 2xx to CONNECT"};
    }
    if (!body_done_) {
        co_return Error{Errc::invalid_state, "http: a request with a body cannot be upgraded"};
    }
    Headers& headers = response.headers;
    headers.remove("Content-Length");
    headers.remove("Transfer-Encoding");
    if (options_->date && !headers.contains("Date")) {
        DEGITX_CO_TRY(headers.add("Date", server_->date()));
    }
    out_.clear();
    DEGITX_CO_TRY(append_head(response, out_));
    head_sent_ = true;
    finished_ = true;
    DEGITX_CO_TRY(co_await send(out_));
    upgraded_ = true;
    Upgraded upgraded{.stream = std::move(stream_), .buffered = std::string(in_.text())};
    in_.reset();
    co_return upgraded;
}

async::Task<Result<std::size_t>> ServerConnection::receive_some() {
    const std::span<std::byte> space = in_.prepare(kReadChunk);
    DEGITX_CO_TRY_ASSIGN(const std::size_t received, co_await stream_.read_some(space));
    in_.commit(received);
    co_return received;
}

async::Task<Status> ServerConnection::send(std::string_view data) {
    Status sent = co_await async::with_timeout(stream_.write_all(data), options_->io_timeout);
    if (!sent) {
        broken_ = true;
    }
    co_return sent;
}

async::Task<Status> ServerConnection::send(std::span<const net::ConstBuffer> buffers) {
    Status sent = co_await async::with_timeout(stream_.write_all(buffers), options_->io_timeout);
    if (!sent) {
        broken_ = true;
    }
    co_return sent;
}

async::Task<void> ServerConnection::close(bool linger) {
    if (linger && !broken_ && !peer_closed_) {
        // End the output, then read what the client still sends until it closes: closing with
        // unread data would reset the connection, which can destroy the response in transit.
        const Status ended =
            co_await async::with_timeout(stream_.shutdown(), kLingerTime, idle_stop_);
        if (ended) {
            const async::Clock::TimePoint deadline = loop_->clock().now() + kLingerTime;
            std::size_t drained = 0;
            while (drained < kLingerBytes) {
                in_.clear();
                const Result<std::size_t> received =
                    co_await async::with_deadline(receive_some(), deadline, idle_stop_);
                if (!received || *received == 0) {
                    break;
                }
                drained += *received;
            }
        }
    }
    stream_.close();
}

} // namespace detail

// --- Exchange -----------------------------------------------------------------------------------

const Request& Exchange::request() const noexcept {
    return connection_->request();
}
Request& Exchange::request() noexcept {
    return connection_->request();
}
const net::Endpoint& Exchange::peer() const noexcept {
    return connection_->peer();
}
std::optional<std::uint64_t> Exchange::content_length() const noexcept {
    return connection_->content_length();
}
async::Task<Result<std::string_view>> Exchange::read_some() {
    return connection_->read_some();
}
async::Task<Result<std::string>> Exchange::read_body(std::size_t max_size) {
    return connection_->read_body(max_size);
}
bool Exchange::body_complete() const noexcept {
    return connection_->body_complete();
}
const Headers& Exchange::trailers() const noexcept {
    return connection_->trailers();
}
async::Task<Status> Exchange::respond(Response response, std::string_view body) {
    return connection_->respond(std::move(response), body);
}
async::Task<Status> Exchange::start_response(Response response) {
    return connection_->start_response(std::move(response));
}
async::Task<Status> Exchange::write(std::string_view data) {
    return connection_->write(data);
}
async::Task<Status> Exchange::finish(const Headers& trailers) {
    return connection_->finish(trailers);
}
async::Task<Result<Upgraded>> Exchange::upgrade(Response response) {
    return connection_->upgrade(std::move(response));
}
bool Exchange::responded() const noexcept {
    return connection_->responded();
}

// --- Server -------------------------------------------------------------------------------------

Server::Server(Handler handler, ServerOptions options)
    : handler_(std::move(handler)), options_(std::move(options)) {
    DEGITX_CHECK(handler_ != nullptr);
    DEGITX_CHECK(options_.max_connections > 0);
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): outlives the task
async::Task<Status> Server::run(net::TcpListener& listener) {
    if (running_) {
        co_return Error{Errc::invalid_state, "http: the server is already running"};
    }
    running_ = true;
    stopping_ = false;
    async::EventLoop& loop = co_await async::current_loop();
    // Stopped when the server stops: ends the waits of idle connections.
    async::StopSource idle_stop;
    async::Semaphore slots(options_.max_connections);
    Status result;
    {
        // Not linked to run()'s cancellation: connections are stopped in two steps below.
        async::TaskScope connections(loop);
        while (true) {
            const Status slot = co_await slots.acquire();
            if (!slot) {
                break;
            }
            Result<net::TcpSocket> socket = co_await listener.accept();
            if (!socket) {
                slots.release();
                const Errc code = socket.error().code();
                if (code == Errc::cancelled) {
                    break;
                }
                if (code == Errc::connection_aborted || code == Errc::connection_reset) {
                    continue; // the client gave up before it was accepted
                }
                if (code == Errc::resource_exhausted) {
                    const Status slept = co_await async::sleep_for(kAcceptBackoff);
                    if (!slept) {
                        break;
                    }
                    continue;
                }
                result = socket.error();
                break;
            }
            connections.spawn(serve_socket(std::move(*socket), idle_stop.token(), &slots));
        }
        stopping_ = true;
        idle_stop.request_stop();
        const async::Timer drain =
            loop.add_timer(options_.drain_timeout, [&connections] { connections.request_stop(); });
        co_await connections.join();
    }
    running_ = false;
    stopping_ = false;
    co_return result;
}

async::Task<void> Server::serve_socket(net::TcpSocket socket, async::StopToken idle_stop,
                                       async::Semaphore* slots) {
    ++connections_;
    const ScopeExit done{[this, slots]() noexcept {
        --connections_;
        slots->release();
    }};
    async::EventLoop& loop = co_await async::current_loop();
    const net::Endpoint peer = socket.peer_endpoint().value_or(net::Endpoint{});
    [[maybe_unused]] const Status no_delay = socket.set_no_delay(true);
    net::AnyStream stream;
    if (options_.accept_stream) {
        Result<net::AnyStream> made = co_await async::with_timeout(
            options_.accept_stream(std::move(socket)), options_.head_timeout, idle_stop);
        if (!made) {
            co_return;
        }
        stream = std::move(*made);
    } else {
        stream = net::AnyStream(std::move(socket));
    }
    detail::ServerConnection connection(*this, loop, std::move(stream), peer, idle_stop);
    co_await connection.serve();
}

std::string_view Server::date() {
    const UtcTime now = utc_now();
    const std::int64_t second =
        std::chrono::floor<std::chrono::seconds>(now).time_since_epoch().count();
    if (second != date_second_) {
        date_ = format_http_date(now);
        date_second_ = second;
    }
    return date_;
}

} // namespace degitx::http
