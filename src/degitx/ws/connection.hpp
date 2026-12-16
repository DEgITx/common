#pragma once

// ws::Connection: a WebSocket connection (RFC 6455) over a stream that left HTTP, with
// ws::accept (server) and ws::connect (client) to open one.
//
//   Server, in an http::Server handler:
//   DEGITX_CO_TRY_ASSIGN(ws::Connection ws, co_await ws::accept(exchange));
//   while (true) {
//       DEGITX_CO_TRY_ASSIGN(std::optional<ws::Message> message, co_await ws.receive());
//       if (!message) break;                                   // the peer closed
//       DEGITX_CO_TRY(co_await ws.send(message->type, message->data));
//   }
//
//   Client:
//   DEGITX_CO_TRY_ASSIGN(ws::Connection ws,
//                        co_await ws::connect(client, url::Url::parse("wss://host/feed").value()));
//   DEGITX_CO_TRY(co_await ws.send_text(R"({"method":"hello"})"));
//   ...
//   DEGITX_CO_TRY(co_await ws.close());
//
// Receiving: receive() returns the next data message, whole (its frames joined, at most
// ConnectionOptions::limits.max_message_size bytes, text checked as UTF-8), as a view valid
// until the next receive(); a message that arrived in one piece is not copied. Control frames
// are handled inside: a ping is answered with a pong, and a close frame is answered with one
// (the closing handshake), after which receive() returns std::nullopt and close_code() /
// close_reason() tell what the peer sent.
//
// A connection must be read: control frames are answered, the keep-alive runs and the peer's
// close is seen only while a receive() is in progress. Keep one task receiving for the life
// of the connection (a server that only pushes still loops on receive()).
//
// Keep-alive: while receive() waits and nothing arrives for ping_interval, a ping is sent; if
// nothing arrives for ping_timeout after it, the connection fails with Errc::timed_out (a peer
// gone without closing its TCP connection is found this way). Any data counts as a sign of life.
//
// Sending: send() writes a whole message as one frame and completes when it has been written
// (backpressure: a peer that reads slowly makes sends wait, and a send that cannot write for
// write_timeout fails the connection with Errc::timed_out). Text must be UTF-8
// (Errc::invalid_argument otherwise). Sends from several tasks go out one after another, whole,
// in the order they started. A pong (or keep-alive ping) due while a send is writing is sent
// right after it, so the receiving task never waits behind a large send.
//
// Broadcast: a PreparedMessage is a server frame encoded once; send(prepared) writes the same
// bytes to every connection (server frames are not masked), without encoding or copying it
// again. A client encodes it anew: its frames are masked with a fresh key each.
//
// Closing: close(code, reason) sends a close frame and waits up to close_timeout for the peer's.
// Data messages that arrive meanwhile are delivered to the receiving task; when no receive()
// is in progress, close() reads itself and drops them (a receive() started meanwhile waits
// for the end of the handshake). When the handshake is complete, the output is shut down (TCP
// FIN, or TLS close_notify); the stream is closed when the connection is destroyed. After
// close() started, sends fail with Errc::closed.
//
// Errors: a peer breaking the protocol makes receive() fail with the parser's error
// (Errc::protocol_error, Errc::data_corrupted for invalid UTF-8, Errc::limit_exceeded for a
// message that is too big) after a close frame with the matching code (1002, 1007, 1009) was
// sent; a connection that ends without a close frame is Errc::protocol_error; stream errors pass
// through. A failure is final: every later operation returns it, and operations in progress in
// other tasks are cancelled with it. Cancelling a receive() while it waits for data leaves the
// connection usable; cancelling a send (or a close) that has started writing fails it, since a
// frame may have been cut.
//
// Thread-safety: a connection belongs to the event loop of its stream; its operations run in
// tasks of that loop. One receive() at a time (a second is a checked failure); any number of
// sends and closes at once. Operations refer to the connection: it must outlive them, and must
// not be moved while one runs. Message views are valid until the next receive() or close().

#include <degitx/async/clock.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/headers.hpp>
#include <degitx/http/server.hpp>
#include <degitx/http/upgraded.hpp>
#include <degitx/url/url.hpp>
#include <degitx/ws/frame.hpp>
#include <degitx/ws/parser.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::ws {

struct ConnectionOptions {
    // Limits of received messages.
    ParserLimits limits = {};
    // While receive() waits: the silence after which a ping is sent. Zero: no keep-alive.
    async::Clock::Duration ping_interval = std::chrono::seconds{30};
    // The silence after that ping that fails the connection (Errc::timed_out).
    async::Clock::Duration ping_timeout = std::chrono::seconds{30};
    // Each write of a message or control frame.
    async::Clock::Duration write_timeout = std::chrono::seconds{60};
    // The closing handshake: sending the close frame and waiting for the peer's.
    async::Clock::Duration close_timeout = std::chrono::seconds{5};
};

// A received data message. `data` is valid until the next receive() or close().
struct Message {
    MessageType type = MessageType::binary;
    std::string_view data = {}; // NOLINT(readability-redundant-member-init)
};

// A message encoded once as a server frame, for sending to many connections (see the file
// comment). Immutable; share it as std::shared_ptr<const PreparedMessage> among the sending
// tasks, each keeping it alive until its send() completes.
class PreparedMessage {
public:
    // Errc::invalid_argument for text that is not UTF-8.
    [[nodiscard]] DEGITX_API static Result<PreparedMessage> make(MessageType type,
                                                                 std::string_view data);

    [[nodiscard]] MessageType type() const noexcept { return type_; }
    [[nodiscard]] std::string_view payload() const noexcept {
        return std::string_view(frame_).substr(header_size_);
    }
    // The whole frame: the header, then the payload.
    [[nodiscard]] std::string_view frame() const noexcept { return frame_; }

private:
    PreparedMessage(MessageType type, std::string frame, std::size_t header_size) noexcept
        : type_(type), frame_(std::move(frame)), header_size_(header_size) {}

    MessageType type_;
    std::string frame_;
    std::size_t header_size_;
};

namespace detail {
class ConnectionState;
} // namespace detail

class Connection {
public:
    // A connection over `upgraded` (whose buffered bytes are the first the peer sent) after a
    // completed opening handshake. `role` is this end's; `protocol` the subprotocol agreed on.
    DEGITX_API Connection(http::Upgraded upgraded, Role role, const ConnectionOptions& options = {},
                          std::string protocol = {});

    DEGITX_API Connection(Connection&& other) noexcept;
    DEGITX_API Connection& operator=(Connection&& other) noexcept;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    // Closes the stream (without a closing handshake if none took place). No operation may run.
    DEGITX_API ~Connection();

    [[nodiscard]] DEGITX_API Role role() const noexcept;
    // The subprotocol agreed on in the opening handshake; empty if none.
    [[nodiscard]] DEGITX_API const std::string& protocol() const noexcept;

    // The next data message; std::nullopt once the peer's close frame has arrived (see the file
    // comment).
    [[nodiscard]] DEGITX_API async::Task<Result<std::optional<Message>>> receive();

    // Sends a whole message (see the file comment).
    [[nodiscard]] DEGITX_API async::Task<Status> send(MessageType type, std::string_view data);
    [[nodiscard]] async::Task<Status> send_text(std::string_view text) {
        return send(MessageType::text, text);
    }
    [[nodiscard]] async::Task<Status> send_binary(std::string_view data) {
        return send(MessageType::binary, data);
    }
    // Sends a prepared message: its frame as it is (server), or encoded anew (client).
    [[nodiscard]] DEGITX_API async::Task<Status> send(const PreparedMessage& message);

    // The closing handshake (see the file comment). Errc::invalid_argument for a code that may
    // not be sent or a reason that is not UTF-8 or longer than 123 bytes; Errc::timed_out when
    // the peer does not answer within close_timeout (the connection then fails). Calling it
    // again, or after the peer closed, is OK.
    [[nodiscard]] DEGITX_API async::Task<Status> close(std::uint16_t code = kCloseNormal,
                                                       std::string_view reason = {});

    // Neither end has started closing and the connection has not failed.
    [[nodiscard]] DEGITX_API bool is_open() const noexcept;
    // The code of the peer's close frame (kCloseNoStatus if it had none); 0 until it arrives.
    [[nodiscard]] DEGITX_API std::uint16_t close_code() const noexcept;
    [[nodiscard]] DEGITX_API const std::string& close_reason() const noexcept;

private:
    std::unique_ptr<detail::ConnectionState> state_;
};

// --- Opening a connection ------------------------------------------------------------------------

struct AcceptOptions {
    // The subprotocols the server speaks, most preferred first: the first one the client offers
    // is chosen; none when the client offers none of them (or nothing is listed).
    std::vector<std::string> protocols = {}; // NOLINT(readability-redundant-member-init)
    ConnectionOptions connection = {};
};

// Answers a WebSocket request in an http::Server handler: checks it, sends 101 and returns the
// connection. A request that is not a valid WebSocket request is answered with 400 (426 with
// "Sec-WebSocket-Version: 13" for another protocol version), and its error returned
// (Errc::invalid_argument, Errc::unsupported); the handler then returns, ending the exchange.
[[nodiscard]] DEGITX_API async::Task<Result<Connection>> accept(http::Exchange& exchange,
                                                                AcceptOptions options = {});

struct ConnectOptions {
    // Subprotocols to offer, most preferred first.
    std::vector<std::string> protocols = {}; // NOLINT(readability-redundant-member-init)
    // More fields for the request (Origin, Authorization, Cookie...).
    http::Headers headers = {}; // NOLINT(readability-redundant-member-init)
    ConnectionOptions connection = {};
};

// Opens a WebSocket to a ws:// or wss:// URL (http:// and https:// are taken as the same) through
// `client`, which provides connecting, TLS and timeouts (ClientOptions). Redirects are not
// followed. Errc::invalid_argument for another scheme or a field add_request_fields refuses;
// Errc::permission_denied when the server answers with another status than 101 (the status is
// in the message); Errc::protocol_error for a 101 that breaks the handshake rules; the client's
// errors otherwise.
[[nodiscard]] DEGITX_API async::Task<Result<Connection>>
connect(http::Client& client, const url::Url& url, ConnectOptions options = {});

} // namespace degitx::ws
