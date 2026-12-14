#include <degitx/async/event_loop.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/core/ascii.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/scope_exit.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/io.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/ws/connection.hpp>
#include <degitx/ws/handshake.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>

namespace degitx::ws {

namespace {

constexpr std::size_t kReadChunk = std::size_t{16} * 1024;
// A client masks a copy of the payload, written in pieces of this size.
constexpr std::size_t kMaskChunk = std::size_t{16} * 1024;
// Random bytes fetched from the OS at a time: 64 masking keys.
constexpr std::size_t kRandomBatch = 256;

net::ConstBuffer bytes_of(std::string_view text) noexcept {
    return std::as_bytes(std::span(text));
}

Opcode opcode_of(MessageType type) noexcept {
    return type == MessageType::text ? Opcode::text : Opcode::binary;
}

Error not_utf8() {
    return Error{Errc::invalid_argument, "ws: a text message that is not UTF-8"};
}

} // namespace

// --- PreparedMessage -----------------------------------------------------------------------------

Result<PreparedMessage> PreparedMessage::make(MessageType type, std::string_view data) {
    if (type == MessageType::text && !utf8_is_valid(data)) {
        return not_utf8();
    }
    std::string frame;
    append_frame(frame, opcode_of(type), data);
    const std::size_t header_size = frame.size() - data.size();
    return PreparedMessage(type, std::move(frame), header_size);
}

// --- The connection's state ----------------------------------------------------------------------

namespace detail {

class ConnectionState {
public:
    ConnectionState(http::Upgraded upgraded, Role role, const ConnectionOptions& options,
                    std::string protocol)
        : stream_(std::move(upgraded.stream)),
          role_(role),
          options_(options),
          protocol_(std::move(protocol)),
          parser_(role, options.limits) {
        if (!upgraded.buffered.empty()) {
            const std::span<std::byte> space = in_.prepare(upgraded.buffered.size());
            std::memcpy(space.data(), upgraded.buffered.data(), upgraded.buffered.size());
            in_.commit(upgraded.buffered.size());
        }
    }

    ConnectionState(const ConnectionState&) = delete;
    ConnectionState& operator=(const ConnectionState&) = delete;
    ConnectionState(ConnectionState&&) = delete;
    ConnectionState& operator=(ConnectionState&&) = delete;
    ~ConnectionState() = default;

    [[nodiscard]] Role role() const noexcept { return role_; }
    [[nodiscard]] const std::string& protocol() const noexcept { return protocol_; }
    [[nodiscard]] bool is_open() const noexcept {
        return !failure_ && !close_sent_ && !close_received_;
    }
    [[nodiscard]] std::uint16_t close_code() const noexcept { return close_code_; }
    [[nodiscard]] const std::string& close_reason() const noexcept { return close_reason_; }

    async::Task<Result<std::optional<Message>>> receive();
    async::Task<Status> send(MessageType type, std::string_view data);
    async::Task<Status> send_prepared(const PreparedMessage* message);
    async::Task<Status> close(std::uint16_t code, std::string_view reason);

private:
    // Who reads the stream.
    enum class Reader : std::uint8_t {
        none,
        user,  // a receive()
        close, // close(), dropping data messages until the peer's close frame
    };

    // Reads until a data message (returned unless `who` is Reader::close) or the peer's close.
    async::Task<Result<std::optional<Message>>> read_message(Reader who);
    // Reads more into in_, sending keep-alive pings while the peer is silent.
    async::Task<Status> read_more();
    // The peer's close frame: answers it (unless this end closed first) and ends the output.
    async::Task<void> on_close(std::uint16_t code, std::string_view reason);
    // The peer broke the protocol: sends a close frame with the parser's code, then fails.
    async::Task<Error> fail_protocol(Error error);

    // A pong or keep-alive ping: written now, or after the frame a send is writing.
    async::Task<Status> send_control(Opcode opcode, std::string_view payload);
    // With the write lock held: writes the control frames that are due.
    async::Task<Status> flush_controls();
    [[nodiscard]] bool controls_due() const noexcept {
        return (pending_pong_ || pending_ping_) && !close_sent_ && !failure_;
    }
    // With the write lock held: writes `first` and `second` (may be empty) within `timeout`.
    // Fails the connection if the write fails (a frame may have been cut) unless
    // `fail_on_error` is false.
    async::Task<Status> write(net::ConstBuffer first, net::ConstBuffer second,
                              async::Clock::Duration timeout, bool fail_on_error = true);
    async::Task<Status> wait_closed() { co_return co_await closed_.wait(); }

    // Whether a data frame may be sent.
    [[nodiscard]] Status writable() const;
    // Records the connection's failure (the first one wins), cancels operations in progress
    // and wakes close() and receive() waiting for the handshake to end; returns it.
    Error fail(Error error);
    // The masking key of the next frame: a fresh one for a client, none for a server.
    [[nodiscard]] std::optional<MaskKey> next_mask();

    net::AnyStream stream_;
    Role role_;
    ConnectionOptions options_;
    std::string protocol_;

    // Reading.
    Parser parser_;
    net::ReceiveBuffer in_;
    // Bytes of in_ that the last message returned is a view of; consumed by the next read.
    std::size_t held_ = 0;
    // A message whose frames or pieces were joined.
    std::string message_;
    Reader reader_ = Reader::none;
    bool ping_sent_ = false;

    // Writing: one task at a time holds the lock.
    async::Mutex write_lock_;
    // Control frames due while a send held the lock (a pong carries the latest ping's payload).
    std::optional<std::string> pending_pong_;
    bool pending_ping_ = false;
    std::string control_out_;
    std::string scratch_; // a client's masked payload
    std::array<std::byte, kRandomBatch> random_{};
    std::size_t random_used_ = kRandomBatch;

    // Closing.
    bool close_sent_ = false;
    bool close_received_ = false;
    std::uint16_t close_code_ = 0;
    std::string close_reason_;
    // Set when the closing handshake ends, or the connection fails.
    async::Event closed_;
    std::optional<Error> failure_;
    // Cancels the reads and writes in progress when the connection fails.
    async::StopSource stop_;
};

// --- Receiving -----------------------------------------------------------------------------------

async::Task<Result<std::optional<Message>>> ConnectionState::receive() {
    if (reader_ == Reader::close) {
        // close() is reading until the peer's close frame: wait for the end of it.
        DEGITX_CO_TRY(co_await closed_.wait());
        if (failure_) {
            co_return *failure_;
        }
        co_return std::optional<Message>{};
    }
    DEGITX_CHECK(reader_ == Reader::none); // one receive() at a time
    co_return co_await read_message(Reader::user);
}

async::Task<Result<std::optional<Message>>> ConnectionState::read_message(Reader who) {
    reader_ = who;
    const ScopeExit no_reader{[this]() noexcept { reader_ = Reader::none; }};
    if (failure_) {
        co_return *failure_;
    }
    if (close_received_) {
        co_return std::optional<Message>{};
    }
    in_.consume(std::exchange(held_, 0));
    if (!parser_.in_message()) {
        message_.clear(); // the last message returned (a cancelled read keeps a partial one)
    }
    while (true) {
        Result<ParseResult> parsed = parser_.parse(in_.data());
        if (!parsed) {
            co_return co_await fail_protocol(std::move(parsed).error());
        }
        const ParseResult& step = *parsed;
        switch (step.event) {
        case Event::need_more:
            in_.consume(step.consumed);
            DEGITX_CO_TRY(co_await read_more());
            break;
        case Event::data:
            if (who == Reader::close) {
                in_.consume(step.consumed);
                break;
            }
            if (step.first && step.last) {
                // The whole message in one piece: a view into in_, consumed by the next call.
                held_ = step.consumed;
                co_return Message{.type = step.type, .data = step.payload};
            }
            message_.append(step.payload);
            in_.consume(step.consumed);
            if (step.last) {
                co_return Message{.type = step.type, .data = message_};
            }
            break;
        case Event::ping: {
            // The payload is kept in the parser: copy it before the next parse.
            const std::string payload(step.payload);
            in_.consume(step.consumed);
            DEGITX_CO_TRY(co_await send_control(Opcode::pong, payload));
            break;
        }
        case Event::pong:
            in_.consume(step.consumed);
            break;
        case Event::close:
            in_.consume(step.consumed);
            co_await on_close(step.close_code, step.close_reason);
            if (failure_) {
                co_return *failure_;
            }
            co_return std::optional<Message>{};
        }
    }
}

async::Task<Status> ConnectionState::read_more() {
    const std::span<std::byte> space = in_.prepare(kReadChunk);
    while (true) {
        Result<std::size_t> received{std::size_t{0}};
        if (options_.ping_interval > async::Clock::Duration::zero()) {
            const async::Clock::Duration silence =
                ping_sent_ ? options_.ping_timeout : options_.ping_interval;
            received =
                co_await async::with_timeout(stream_.read_some(space), silence, stop_.token());
        } else {
            received = co_await async::with_deadline(stream_.read_some(space),
                                                     async::Clock::TimePoint::max(), stop_.token());
        }
        if (failure_) {
            co_return *failure_; // failed by another operation, which cancelled this read
        }
        if (received) {
            if (*received == 0) {
                co_return fail(
                    Error{Errc::protocol_error, "ws: the connection ended without a close frame"});
            }
            in_.commit(*received);
            ping_sent_ = false;
            co_return Status{};
        }
        const Errc code = received.error().code();
        if (code == Errc::timed_out) {
            if (ping_sent_) {
                co_return fail(Error{Errc::timed_out, "ws: no answer to a keep-alive ping"});
            }
            ping_sent_ = true;
            DEGITX_CO_TRY(co_await send_control(Opcode::ping, {}));
            continue;
        }
        if (code == Errc::cancelled) {
            co_return std::move(received).error(); // the caller's: nothing was lost
        }
        co_return fail(std::move(received).error());
    }
}

async::Task<void> ConnectionState::on_close(std::uint16_t code, std::string_view reason) {
    close_received_ = true;
    close_code_ = code;
    close_reason_ = reason;
    // The write lock also orders the end of the output after a send in progress.
    const Result<async::Mutex::Guard> lock = co_await write_lock_.lock();
    if (lock && !failure_) {
        if (!close_sent_) {
            // The answer echoes the code. A failure to write it does not fail the connection:
            // the peer has closed, and some close the stream right after their close frame.
            close_sent_ = true;
            pending_pong_.reset();
            pending_ping_ = false;
            std::string frame;
            if (code == kCloseNoStatus) {
                append_frame(frame, Opcode::close, {}, {.mask = next_mask()});
            } else {
                [[maybe_unused]] const Status written = append_close(frame, code, {}, next_mask());
                DEGITX_ASSERT(written); // the parser accepts only codes that may be sent
            }
            [[maybe_unused]] const Status sent =
                co_await write(bytes_of(frame), {}, options_.close_timeout, false);
        }
        [[maybe_unused]] const Status ended =
            co_await async::with_timeout(stream_.shutdown(), options_.close_timeout, stop_.token());
    }
    closed_.set();
}

async::Task<Error> ConnectionState::fail_protocol(Error error) {
    if (failure_) {
        co_return *failure_;
    }
    const Result<async::Mutex::Guard> lock = co_await write_lock_.lock();
    if (lock && !failure_ && !close_sent_) {
        close_sent_ = true;
        std::string frame;
        [[maybe_unused]] const Status written =
            append_close(frame, parser_.error_close_code(), {}, next_mask());
        DEGITX_ASSERT(written);
        [[maybe_unused]] const Status sent =
            co_await write(bytes_of(frame), {}, options_.close_timeout, false);
    }
    co_return fail(std::move(error));
}

// --- Sending -------------------------------------------------------------------------------------

Status ConnectionState::writable() const {
    if (failure_) {
        return *failure_;
    }
    if (close_sent_) {
        return Error{Errc::closed, "ws: the connection is closing"};
    }
    return {};
}

async::Task<Status> ConnectionState::send(MessageType type, std::string_view data) {
    if (type == MessageType::text && !utf8_is_valid(data)) {
        co_return not_utf8();
    }
    DEGITX_CO_TRY_ASSIGN(const async::Mutex::Guard lock, co_await write_lock_.lock());
    DEGITX_CO_TRY(writable());
    if (controls_due()) {
        DEGITX_CO_TRY(co_await flush_controls());
    }
    const Opcode opcode = opcode_of(type);
    std::array<char, kMaxHeaderSize> header{};
    if (role_ == Role::server) {
        const std::size_t header_size = write_header(opcode, data.size(), {}, header);
        DEGITX_CO_TRY(co_await write(bytes_of(std::string_view(header.data(), header_size)),
                                     bytes_of(data), options_.write_timeout));
    } else {
        // The payload is masked in a copy (the caller's data is const), a piece at a time.
        const MaskKey key = *next_mask();
        const std::size_t header_size = write_header(opcode, data.size(), {.mask = key}, header);
        scratch_.assign(header.data(), header_size);
        std::size_t offset = 0;
        do {
            const std::size_t piece = std::min(kMaskChunk, data.size() - offset);
            const std::size_t start = scratch_.size();
            scratch_.append(data.substr(offset, piece));
            apply_mask(std::span(scratch_).subspan(start), key, offset);
            offset += piece;
            DEGITX_CO_TRY(co_await write(bytes_of(scratch_), {}, options_.write_timeout));
            scratch_.clear();
        } while (offset < data.size());
    }
    if (controls_due()) {
        co_return co_await flush_controls();
    }
    co_return Status{};
}

async::Task<Status> ConnectionState::send_prepared(const PreparedMessage* message) {
    if (role_ == Role::client) {
        co_return co_await send(message->type(), message->payload()); // masked anew
    }
    DEGITX_CO_TRY_ASSIGN(const async::Mutex::Guard lock, co_await write_lock_.lock());
    DEGITX_CO_TRY(writable());
    if (controls_due()) {
        DEGITX_CO_TRY(co_await flush_controls());
    }
    DEGITX_CO_TRY(co_await write(bytes_of(message->frame()), {}, options_.write_timeout));
    if (controls_due()) {
        co_return co_await flush_controls();
    }
    co_return Status{};
}

async::Task<Status> ConnectionState::send_control(Opcode opcode, std::string_view payload) {
    if (opcode == Opcode::pong) {
        pending_pong_ = std::string(payload); // only the latest ping needs an answer
    } else {
        pending_ping_ = true;
    }
    const std::optional<async::Mutex::Guard> lock = write_lock_.try_lock();
    if (!lock) {
        co_return Status{}; // the task holding the lock writes it after its frame
    }
    if (controls_due()) {
        co_return co_await flush_controls();
    }
    co_return Status{};
}

async::Task<Status> ConnectionState::flush_controls() {
    while (controls_due()) {
        control_out_.clear();
        if (pending_pong_) {
            append_frame(control_out_, Opcode::pong, *pending_pong_, {.mask = next_mask()});
            pending_pong_.reset();
        }
        if (pending_ping_) {
            append_frame(control_out_, Opcode::ping, {}, {.mask = next_mask()});
            pending_ping_ = false;
        }
        DEGITX_CO_TRY(co_await write(bytes_of(control_out_), {}, options_.write_timeout));
    }
    if (failure_) {
        co_return *failure_;
    }
    co_return Status{};
}

async::Task<Status> ConnectionState::write(net::ConstBuffer first, net::ConstBuffer second,
                                           async::Clock::Duration timeout, bool fail_on_error) {
    if (failure_) {
        co_return *failure_;
    }
    // The buffers live in this coroutine's frame while the stream writes them.
    const std::array<net::ConstBuffer, 2> buffers{first, second};
    const std::span<const net::ConstBuffer> used = std::span(buffers).first(second.empty() ? 1 : 2);
    Status written = co_await async::with_timeout(stream_.write_all(used), timeout, stop_.token());
    if (written || !fail_on_error) {
        co_return written;
    }
    co_return fail(std::move(written).error());
}

// --- Closing -------------------------------------------------------------------------------------

async::Task<Status> ConnectionState::close(std::uint16_t code, std::string_view reason) {
    std::string frame;
    DEGITX_CO_TRY(append_close(frame, code, reason, next_mask()));
    if (failure_) {
        co_return *failure_;
    }
    if (closed_.is_set()) {
        co_return Status{}; // the handshake has ended
    }
    async::EventLoop& loop = co_await async::current_loop();
    const async::Clock::TimePoint deadline = loop.clock().now() + options_.close_timeout;
    const auto left = [&] {
        return std::max(deadline - loop.clock().now(), async::Clock::Duration::zero());
    };

    // Send the close frame, unless one was sent (by another close(), or as the answer).
    if (!close_sent_) {
        Result<async::Mutex::Guard> lock = co_await write_lock_.lock();
        if (!lock) {
            co_return fail(std::move(lock).error());
        }
        if (failure_) {
            co_return *failure_;
        }
        if (!close_sent_) {
            close_sent_ = true;
            pending_pong_.reset();
            pending_ping_ = false;
            DEGITX_CO_TRY(co_await write(bytes_of(frame), {}, left()));
        }
    }

    // Wait for the peer's close frame: the receiving task sees it, or close() reads until it.
    Status waited;
    if (reader_ == Reader::none) {
        Result<std::optional<Message>> read =
            co_await async::with_deadline(read_message(Reader::close), deadline);
        if (!read) {
            waited = std::move(read).error();
        }
    } else {
        waited = co_await async::with_deadline(wait_closed(), deadline, stop_.token());
    }
    if (failure_) {
        co_return *failure_;
    }
    if (!waited) {
        // Timed out, or cancelled while waiting: the handshake cannot end any more.
        co_return fail(std::move(waited).error().with_context("ws: closing"));
    }
    co_return Status{};
}

// --- State ---------------------------------------------------------------------------------------

Error ConnectionState::fail(Error error) {
    if (!failure_) {
        failure_ = std::move(error);
        stop_.request_stop();
        closed_.set();
    }
    return *failure_;
}

std::optional<MaskKey> ConnectionState::next_mask() {
    if (role_ == Role::server) {
        return std::nullopt;
    }
    if (random_used_ + MaskKey{}.size() > random_.size()) {
        sys::secure_random(random_);
        random_used_ = 0;
    }
    MaskKey key{};
    std::memcpy(key.data(), random_.data() + random_used_, key.size());
    random_used_ += key.size();
    return key;
}

} // namespace detail

// --- Connection ----------------------------------------------------------------------------------

Connection::Connection(http::Upgraded upgraded, Role role, const ConnectionOptions& options,
                       std::string protocol)
    : state_(std::make_unique<detail::ConnectionState>(std::move(upgraded), role, options,
                                                       std::move(protocol))) {}

Connection::Connection(Connection&& other) noexcept = default;
Connection& Connection::operator=(Connection&& other) noexcept = default;
Connection::~Connection() = default;

Role Connection::role() const noexcept {
    DEGITX_CHECK(state_ != nullptr);
    return state_->role();
}

const std::string& Connection::protocol() const noexcept {
    DEGITX_CHECK(state_ != nullptr);
    return state_->protocol();
}

async::Task<Result<std::optional<Message>>> Connection::receive() {
    DEGITX_CHECK(state_ != nullptr);
    return state_->receive();
}

async::Task<Status> Connection::send(MessageType type, std::string_view data) {
    DEGITX_CHECK(state_ != nullptr);
    return state_->send(type, data);
}

async::Task<Status> Connection::send(const PreparedMessage& message) {
    DEGITX_CHECK(state_ != nullptr);
    return state_->send_prepared(&message);
}

async::Task<Status> Connection::close(std::uint16_t code, std::string_view reason) {
    DEGITX_CHECK(state_ != nullptr);
    return state_->close(code, reason);
}

bool Connection::is_open() const noexcept {
    DEGITX_CHECK(state_ != nullptr);
    return state_->is_open();
}

std::uint16_t Connection::close_code() const noexcept {
    DEGITX_CHECK(state_ != nullptr);
    return state_->close_code();
}

const std::string& Connection::close_reason() const noexcept {
    DEGITX_CHECK(state_ != nullptr);
    return state_->close_reason();
}

// --- Opening -------------------------------------------------------------------------------------

namespace {

// The coroutines behind accept() and connect(), with their arguments as pointers and values.
async::Task<Result<Connection>> accept_on(http::Exchange* exchange, AcceptOptions options) {
    const http::Request& request = exchange->request();
    Result<std::string_view> key = check_request(request);
    if (!key) {
        http::Response refusal{.status = 400};
        if (key.error().code() == Errc::unsupported) {
            refusal.status = 426;
            DEGITX_CO_TRY(refusal.headers.add("Sec-WebSocket-Version", kVersion));
        }
        DEGITX_CO_TRY(co_await exchange->respond(std::move(refusal)));
        co_return std::move(key).error();
    }
    std::string protocol;
    for (const std::string& candidate : options.protocols) {
        if (offers_protocol(request, candidate)) {
            protocol = candidate;
            break;
        }
    }
    DEGITX_CO_TRY_ASSIGN(http::Response response, accept_response(*key, protocol));
    DEGITX_CO_TRY_ASSIGN(http::Upgraded upgraded, co_await exchange->upgrade(std::move(response)));
    co_return Connection(std::move(upgraded), Role::server, options.connection,
                         std::move(protocol));
}

async::Task<Result<Connection>> connect_with(http::Client* client, url::Url url,
                                             ConnectOptions options) {
    // The scheme starts an absolute URL: swap it for the HTTP one.
    const std::string_view scheme = url.scheme();
    const std::string_view rest = url.text().substr(scheme.size());
    std::string http_url;
    if (iequals(scheme, "ws") || iequals(scheme, "http")) {
        http_url = "http";
    } else if (iequals(scheme, "wss") || iequals(scheme, "https")) {
        http_url = "https";
    } else {
        co_return Error{Errc::invalid_argument, "ws: the URL is not ws, wss, http or https"}
            .with_context("ws: {}", url.text());
    }
    http_url += rest;
    DEGITX_CO_TRY_ASSIGN(url::Url target, url::Url::parse(http_url));

    const std::string key = make_key();
    http::ClientRequest request{.method = "GET",
                                .url = std::move(target),
                                .headers = std::move(options.headers),
                                .follow_redirects = false};
    DEGITX_CO_TRY(add_request_fields(request.headers, key, options.protocols));
    DEGITX_CO_TRY_ASSIGN(http::ResponseStream stream, co_await client->open(std::move(request)));
    Result<std::string> protocol = check_response(stream.response(), key, options.protocols);
    if (!protocol) {
        co_return std::move(protocol).error().with_context("ws: {}", url.text());
    }
    DEGITX_CO_TRY_ASSIGN(http::Upgraded upgraded, stream.upgrade());
    co_return Connection(std::move(upgraded), Role::client, options.connection,
                         std::move(*protocol));
}

} // namespace

async::Task<Result<Connection>> accept(http::Exchange& exchange, AcceptOptions options) {
    return accept_on(&exchange, std::move(options));
}

async::Task<Result<Connection>> connect(http::Client& client, const url::Url& url,
                                        ConnectOptions options) {
    return connect_with(&client, url, std::move(options));
}

} // namespace degitx::ws
