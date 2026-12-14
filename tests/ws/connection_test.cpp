// ws::Connection over loopback TCP: against a raw peer that writes frames as given and parses
// what the connection sends with ws::Parser, against another Connection, and opened through
// http::Server and http::Client with ws::accept and ws::connect.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/sleep.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/async/when.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/server.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/tcp.hpp>
#include <degitx/ws/connection.hpp>
#include <degitx/ws/frame.hpp>
#include <degitx/ws/parser.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::ws::test {
namespace {

using namespace std::chrono_literals;
using async::Task;

const net::Endpoint kLoopbackAnyPort{net::IpAddress::loopback(net::IpFamily::v4), 0};
constexpr MaskKey kKey{std::byte{0x37}, std::byte{0xFA}, std::byte{0x21}, std::byte{0x3D}};

#define EXPECT_OK(status) EXPECT_TRUE(status) << (status).error().message()

// A frame as an end with role `from` sends it: masked from a client.
std::string frame(Opcode opcode, std::string_view payload, Role from, bool fin = true) {
    std::string out;
    append_frame(out, opcode, payload,
                 {.fin = fin, .mask = from == Role::client ? std::optional(kKey) : std::nullopt});
    return out;
}

std::string close_frame(std::uint16_t code, std::string_view reason, Role from) {
    std::string out;
    EXPECT_TRUE(
        append_close(out, code, reason, from == Role::client ? std::optional(kKey) : std::nullopt));
    return out;
}

// A pattern that is different at every offset of a mask key.
std::string patterned(std::size_t size, char seed = 0) {
    std::string text(size, '\0');
    for (std::size_t i = 0; i < size; ++i) {
        text[i] = static_cast<char>((i * 7 + static_cast<std::size_t>(seed)) % 251);
    }
    return text;
}

// What a raw peer read: a whole data message, or a control frame.
struct Received {
    Event event = Event::need_more;
    MessageType type = MessageType::binary;
    // The message, the control frame's payload, or the close reason.
    std::string payload;
    std::uint16_t close_code = 0;
};

// The other end of a connection without a Connection: writes bytes as given and parses what
// it reads.
class RawPeer {
public:
    // `role` is this end's: a raw client reads unmasked server frames.
    RawPeer(net::TcpSocket socket, Role role) : socket_(std::move(socket)), parser_(role) {}

    Task<Status> send(std::string_view bytes) { return socket_.write_all(bytes); }

    // The next message or control frame; Errc::closed at the end of the stream.
    Task<Result<Received>> next() {
        Received message;
        while (true) {
            DEGITX_CO_TRY_ASSIGN(const ParseResult step, parser_.parse(in_.data()));
            switch (step.event) {
            case Event::need_more: {
                in_.consume(step.consumed);
                DEGITX_CO_TRY_ASSIGN(const bool more, co_await read());
                if (!more) {
                    co_return Error{Errc::closed, "the stream ended"};
                }
                break;
            }
            case Event::data:
                message.type = step.type;
                message.payload.append(step.payload);
                in_.consume(step.consumed);
                if (step.last) {
                    message.event = Event::data;
                    co_return message;
                }
                break;
            case Event::ping:
            case Event::pong:
            case Event::close: {
                Received control{.event = step.event,
                                 .payload = std::string(
                                     step.event == Event::close ? step.close_reason : step.payload),
                                 .close_code = step.close_code};
                in_.consume(step.consumed);
                co_return control;
            }
            }
        }
    }

    // Whether the stream ends (nothing more arrives).
    Task<Result<bool>> ended() {
        DEGITX_CO_TRY_ASSIGN(const bool more, co_await read());
        co_return !more;
    }

    void close() noexcept { socket_.close(); }

private:
    Task<Result<bool>> read() {
        const std::span<std::byte> space = in_.prepare(4096);
        DEGITX_CO_TRY_ASSIGN(const std::size_t n, co_await socket_.read_some(space));
        in_.commit(n);
        co_return n > 0;
    }

    net::TcpSocket socket_;
    Parser parser_;
    net::ReceiveBuffer in_;
};

Connection over(net::TcpSocket socket, Role role, const ConnectionOptions& options = {},
                std::string buffered = {}) {
    return Connection(http::Upgraded{.stream = net::AnyStream(std::move(socket)),
                                     .buffered = std::move(buffered)},
                      role, options);
}

// Receives and sends back every message until the peer closes.
Task<Status> echo_until_closed(Connection* ws) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
        if (!message) {
            co_return Status{};
        }
        DEGITX_CO_TRY(co_await ws->send(message->type, message->data));
    }
}

// Receives until the peer closes, keeping the messages.
Task<Status> receive_all(Connection* ws, std::vector<std::string>* messages) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
        if (!message) {
            co_return Status{};
        }
        messages->emplace_back(message->data);
    }
}

class ConnectionTest : public ::testing::Test {
protected:
    void SetUp() override {
        loop_ = async::EventLoop::create().value();
        listener_ = net::TcpListener::listen(*loop_, kLoopbackAnyPort).value();
    }

    // A connected pair: the accepted socket (the server's end), the connecting one.
    std::pair<net::TcpSocket, net::TcpSocket> sockets() {
        auto [accepted, connected] = async::sync_wait(
            *loop_, async::when_all(listener_.accept(),
                                    net::TcpSocket::connect(listener_.local_endpoint().value())));
        EXPECT_TRUE(accepted.has_value() && connected.has_value());
        return {std::move(accepted).value(), std::move(connected).value()};
    }

    template <class T>
    T run(Task<T> task) {
        return async::sync_wait(*loop_, std::move(task));
    }

    std::unique_ptr<async::EventLoop> loop_;
    net::TcpListener listener_;
};

// --- Two connections ---------------------------------------------------------------------------

Task<Status> talk(Connection* ws) {
    const std::vector<std::pair<MessageType, std::string>> messages{
        {MessageType::text, "hello"},
        {MessageType::binary, std::string("\0\1\2", 3)},
        {MessageType::text, ""},
        {MessageType::text, "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"},
        {MessageType::binary, patterned(std::size_t{1} << 20U)}, // masked in pieces
    };
    for (const auto& [type, data] : messages) {
        DEGITX_CO_TRY(co_await ws->send(type, data));
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> echo, co_await ws->receive());
        EXPECT_TRUE(echo.has_value());
        if (echo) {
            EXPECT_EQ(echo->type, type);
            EXPECT_TRUE(echo->data == data) << "a message of " << data.size() << " bytes";
        }
    }
    EXPECT_TRUE(ws->is_open());
    // No receive() runs: close() reads until the answer.
    DEGITX_CO_TRY(co_await ws->close(kCloseNormal, "bye"));
    EXPECT_FALSE(ws->is_open());
    EXPECT_EQ(ws->close_code(), kCloseNormal); // the answer echoes the code
    EXPECT_EQ((co_await ws->send_text("late")).error().code(), Errc::closed);
    DEGITX_CO_TRY_ASSIGN(const std::optional<Message> after, co_await ws->receive());
    EXPECT_FALSE(after.has_value());
    co_return co_await ws->close(); // again: done already
}

TEST_F(ConnectionTest, ExchangesMessagesAndCloses) {
    auto [accepted, connected] = sockets();
    Connection server = over(std::move(accepted), Role::server);
    Connection client = over(std::move(connected), Role::client);
    EXPECT_EQ(server.role(), Role::server);
    EXPECT_EQ(client.role(), Role::client);
    EXPECT_TRUE(client.protocol().empty());
    auto [served, talked] = run(async::when_all(echo_until_closed(&server), talk(&client)));
    EXPECT_OK(served);
    EXPECT_OK(talked);
    EXPECT_EQ(server.close_code(), kCloseNormal);
    EXPECT_EQ(server.close_reason(), "bye");
    EXPECT_FALSE(server.is_open());
}

Task<Status> send_then_close(Connection* ws) {
    DEGITX_CO_TRY(co_await ws->send_text("last words"));
    co_return co_await ws->close(kCloseGoingAway);
}

TEST_F(ConnectionTest, CloseWhileAnotherTaskReceives) {
    // The receiving task sees the echo of what was sent before the close, then the end.
    auto [accepted, connected] = sockets();
    Connection server = over(std::move(accepted), Role::server);
    Connection client = over(std::move(connected), Role::client);
    std::vector<std::string> received;
    auto [served, receiving, closing] = run(async::when_all(
        echo_until_closed(&server), receive_all(&client, &received), send_then_close(&client)));
    EXPECT_OK(served);
    EXPECT_OK(receiving);
    EXPECT_OK(closing);
    EXPECT_EQ(received, std::vector<std::string>{"last words"});
    EXPECT_EQ(server.close_code(), kCloseGoingAway);
    EXPECT_EQ(client.close_code(), kCloseGoingAway);
}

Task<Status> receive_end(Connection* ws) {
    // Starts while close() reads: waits for the end of the handshake.
    DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
    EXPECT_FALSE(message.has_value());
    co_return Status{};
}

TEST_F(ConnectionTest, ReceiveDuringCloseWaitsForTheEnd) {
    auto [accepted, connected] = sockets();
    Connection server = over(std::move(accepted), Role::server);
    Connection client = over(std::move(connected), Role::client);
    auto [served, closed, received] =
        run(async::when_all(echo_until_closed(&server), client.close(), receive_end(&client)));
    EXPECT_OK(served);
    EXPECT_OK(closed);
    EXPECT_OK(received);
    EXPECT_EQ(server.close_code(), kCloseNormal);
}

Task<Status> send_concurrently(Connection* ws, int senders) {
    // Masked by the client in several pieces each. The data outlives the sends.
    std::vector<std::string> data;
    std::vector<Task<Status>> sends;
    for (int i = 0; i < senders; ++i) {
        data.emplace_back(std::size_t{100} * 1024, static_cast<char>(i));
    }
    for (const std::string& message : data) {
        sends.push_back(ws->send_binary(message));
    }
    const std::vector<Status> sent = co_await async::when_all(std::move(sends));
    for (const Status& status : sent) {
        DEGITX_CO_TRY(status);
    }
    co_return co_await ws->close();
}

TEST_F(ConnectionTest, ConcurrentSendsStayWholeAndInOrder) {
    auto [accepted, connected] = sockets();
    Connection server = over(std::move(accepted), Role::server);
    Connection client = over(std::move(connected), Role::client);
    std::vector<std::string> received;
    constexpr int kSenders = 8;
    auto [receiving, sending] =
        run(async::when_all(receive_all(&server, &received), send_concurrently(&client, kSenders)));
    EXPECT_OK(receiving);
    EXPECT_OK(sending);
    ASSERT_EQ(received.size(), std::size_t{kSenders});
    for (int i = 0; i < kSenders; ++i) {
        EXPECT_EQ(received[static_cast<std::size_t>(i)],
                  std::string(std::size_t{100} * 1024, static_cast<char>(i)));
    }
}

// --- Against a raw peer --------------------------------------------------------------------------

Task<Status> fragments(Connection* ws, RawPeer* peer) {
    // The first message came with the opening handshake (Upgraded::buffered).
    DEGITX_CO_TRY_ASSIGN(std::optional<Message> message, co_await ws->receive());
    EXPECT_EQ(message->data, "early");

    // A fragmented text message with a ping between its frames, sent a byte at a time.
    const std::string bytes = frame(Opcode::text, "Hel", Role::client, false) +
                              frame(Opcode::ping, "p1", Role::client) +
                              frame(Opcode::continuation, "lo", Role::client);
    for (const char byte : bytes) {
        DEGITX_CO_TRY(co_await peer->send(std::string_view(&byte, 1)));
    }
    DEGITX_CO_TRY_ASSIGN(message, co_await ws->receive());
    EXPECT_EQ(message->type, MessageType::text);
    EXPECT_EQ(message->data, "Hello");
    DEGITX_CO_TRY_ASSIGN(Received pong, co_await peer->next());
    EXPECT_EQ(pong.event, Event::pong);
    EXPECT_EQ(pong.payload, "p1");

    // An unsolicited pong is ignored.
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::pong, "?", Role::client) +
                                      frame(Opcode::binary, "data", Role::client)));
    DEGITX_CO_TRY_ASSIGN(message, co_await ws->receive());
    EXPECT_EQ(message->type, MessageType::binary);
    EXPECT_EQ(message->data, "data");

    // The peer closes: the answer echoes its code, then the output ends.
    DEGITX_CO_TRY(co_await peer->send(close_frame(kCloseGoingAway, "away", Role::client)));
    DEGITX_CO_TRY_ASSIGN(message, co_await ws->receive());
    EXPECT_FALSE(message.has_value());
    EXPECT_EQ(ws->close_code(), kCloseGoingAway);
    EXPECT_EQ(ws->close_reason(), "away");
    DEGITX_CO_TRY_ASSIGN(const Received answer, co_await peer->next());
    EXPECT_EQ(answer.event, Event::close);
    EXPECT_EQ(answer.close_code, kCloseGoingAway);
    DEGITX_CO_TRY_ASSIGN(const bool ended, co_await peer->ended());
    EXPECT_TRUE(ended);
    co_return Status{};
}

TEST_F(ConnectionTest, JoinsFragmentsAndAnswersPings) {
    auto [accepted, connected] = sockets();
    Connection ws =
        over(std::move(accepted), Role::server, {}, frame(Opcode::text, "early", Role::client));
    RawPeer peer(std::move(connected), Role::client);
    EXPECT_OK(run(fragments(&ws, &peer)));
}

Task<Status> empty_close(Connection* ws, RawPeer* peer) {
    // A close frame without a code is answered with one without a code.
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::close, "", Role::server)));
    DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
    EXPECT_FALSE(message.has_value());
    EXPECT_EQ(ws->close_code(), kCloseNoStatus);
    DEGITX_CO_TRY_ASSIGN(const Received answer, co_await peer->next());
    EXPECT_EQ(answer.event, Event::close);
    EXPECT_EQ(answer.close_code, kCloseNoStatus);
    co_return Status{};
}

TEST_F(ConnectionTest, ClientsAnswerCloseFramesWithoutACode) {
    auto [accepted, connected] = sockets();
    RawPeer peer(std::move(accepted), Role::server);
    Connection ws = over(std::move(connected), Role::client);
    EXPECT_OK(run(empty_close(&ws, &peer)));
}

struct Violation {
    std::string bytes;
    Errc error;
    std::uint16_t close_code;
};

Task<Status> violate(Connection* ws, RawPeer* peer, Violation violation) {
    DEGITX_CO_TRY(co_await peer->send(violation.bytes));
    const Result<std::optional<Message>> received = co_await ws->receive();
    EXPECT_EQ(received.error().code(), violation.error);
    // The close frame names the reason.
    DEGITX_CO_TRY_ASSIGN(const Received answer, co_await peer->next());
    EXPECT_EQ(answer.event, Event::close);
    EXPECT_EQ(answer.close_code, violation.close_code);
    // The failure is final.
    EXPECT_FALSE(ws->is_open());
    EXPECT_EQ((co_await ws->receive()).error().code(), violation.error);
    EXPECT_EQ((co_await ws->send_text("x")).error().code(), violation.error);
    EXPECT_EQ((co_await ws->close()).error().code(), violation.error);
    co_return Status{};
}

TEST_F(ConnectionTest, ProtocolViolationsFailWithTheirCloseCode) {
    const std::vector<Violation> violations{
        {frame(Opcode::text, "unmasked", Role::server), Errc::protocol_error, kCloseProtocolError},
        {frame(Opcode::text, "\xC3\x28", Role::client), Errc::data_corrupted, kCloseInvalidPayload},
        {frame(Opcode::binary, "eleven byte", Role::client), Errc::limit_exceeded,
         kCloseMessageTooBig},
    };
    for (const Violation& violation : violations) {
        SCOPED_TRACE(to_string(violation.error));
        auto [accepted, connected] = sockets();
        Connection ws =
            over(std::move(accepted), Role::server, {.limits = {.max_message_size = 10}});
        RawPeer peer(std::move(connected), Role::client);
        EXPECT_OK(run(violate(&ws, &peer, violation)));
    }
}

Task<Status> vanish(Connection* ws, RawPeer* peer) {
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::text, "bye", Role::client)));
    peer->close();
    DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
    EXPECT_EQ(message->data, "bye");
    const Result<std::optional<Message>> after = co_await ws->receive();
    EXPECT_EQ(after.error().code(), Errc::protocol_error);
    co_return Status{};
}

TEST_F(ConnectionTest, AnEndWithoutACloseFrameIsAnError) {
    auto [accepted, connected] = sockets();
    Connection ws = over(std::move(accepted), Role::server);
    RawPeer peer(std::move(connected), Role::client);
    EXPECT_OK(run(vanish(&ws, &peer)));
}

Task<Status> answer_pings(RawPeer* peer) {
    for (int i = 0; i < 3; ++i) {
        DEGITX_CO_TRY_ASSIGN(const Received ping, co_await peer->next());
        EXPECT_EQ(ping.event, Event::ping);
        DEGITX_CO_TRY(co_await peer->send(frame(Opcode::pong, ping.payload, Role::client)));
    }
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::text, "alive", Role::client)));
    // Then silence: the next ping goes unanswered.
    DEGITX_CO_TRY_ASSIGN(const Received ping, co_await peer->next());
    EXPECT_EQ(ping.event, Event::ping);
    co_return Status{};
}

Task<Status> keep_alive(Connection* ws) {
    DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
    EXPECT_EQ(message->data, "alive");
    const Result<std::optional<Message>> silent = co_await ws->receive();
    EXPECT_EQ(silent.error().code(), Errc::timed_out);
    EXPECT_EQ((co_await ws->send_text("x")).error().code(), Errc::timed_out);
    co_return Status{};
}

TEST_F(ConnectionTest, KeepAlivePingsFindSilentPeers) {
    auto [accepted, connected] = sockets();
    Connection ws =
        over(std::move(accepted), Role::server, {.ping_interval = 100ms, .ping_timeout = 100ms});
    RawPeer peer(std::move(connected), Role::client);
    auto [kept, answered] = run(async::when_all(keep_alive(&ws), answer_pings(&peer)));
    EXPECT_OK(kept);
    EXPECT_OK(answered);
}

Task<Status> interrupted(Connection* ws, RawPeer* peer) {
    // A receive() cancelled while it waits leaves the connection as it was, also in the middle
    // of a fragmented message.
    Result<std::optional<Message>> received = co_await async::with_timeout(ws->receive(), 50ms);
    EXPECT_EQ(received.error().code(), Errc::timed_out);
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::text, "one ", Role::client, false)));
    received = co_await async::with_timeout(ws->receive(), 50ms);
    EXPECT_EQ(received.error().code(), Errc::timed_out);
    EXPECT_TRUE(ws->is_open());
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::continuation, "two", Role::client)));
    DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
    EXPECT_EQ(message->data, "one two");
    co_return Status{};
}

TEST_F(ConnectionTest, CancelledReceivesLoseNothing) {
    auto [accepted, connected] = sockets();
    Connection ws = over(std::move(accepted), Role::server);
    RawPeer peer(std::move(connected), Role::client);
    EXPECT_OK(run(interrupted(&ws, &peer)));
}

Task<Status> unanswered_close(Connection* ws, RawPeer* peer) {
    const Status closed = co_await ws->close(kCloseNormal, "going");
    EXPECT_EQ(closed.error().code(), Errc::timed_out);
    DEGITX_CO_TRY_ASSIGN(const Received sent, co_await peer->next());
    EXPECT_EQ(sent.event, Event::close);
    EXPECT_EQ(sent.close_code, kCloseNormal);
    EXPECT_EQ(sent.payload, "going");
    EXPECT_EQ((co_await ws->send_text("x")).error().code(), Errc::timed_out);
    co_return Status{};
}

TEST_F(ConnectionTest, CloseTimesOutWithoutAnAnswer) {
    auto [accepted, connected] = sockets();
    Connection ws = over(std::move(accepted), Role::server, {.close_timeout = 100ms});
    RawPeer peer(std::move(connected), Role::client);
    EXPECT_OK(run(unanswered_close(&ws, &peer)));
}

Task<Status> receive_until_closed(Connection* ws) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await ws->receive());
        if (!message) {
            co_return Status{};
        }
    }
}

Task<Status> send_big(Connection* ws, std::string_view data) {
    co_return co_await ws->send_binary(data);
}

Task<Status> ping_during_a_send(RawPeer* peer, std::string_view big) {
    // The connection is writing a message too big for the socket buffers when a ping arrives:
    // the pong follows the message, never in the middle of it.
    DEGITX_CO_TRY(co_await peer->send(frame(Opcode::ping, "x", Role::client)));
    DEGITX_CO_TRY(co_await async::sleep_for(50ms));
    DEGITX_CO_TRY_ASSIGN(const Received message, co_await peer->next());
    EXPECT_EQ(message.event, Event::data);
    EXPECT_TRUE(message.payload == big);
    DEGITX_CO_TRY_ASSIGN(const Received pong, co_await peer->next());
    EXPECT_EQ(pong.event, Event::pong);
    EXPECT_EQ(pong.payload, "x");
    DEGITX_CO_TRY(co_await peer->send(close_frame(kCloseNormal, "", Role::client)));
    DEGITX_CO_TRY_ASSIGN(const Received answer, co_await peer->next());
    EXPECT_EQ(answer.event, Event::close);
    co_return Status{};
}

TEST_F(ConnectionTest, PongsWaitForTheMessageBeingSent) {
    auto [accepted, connected] = sockets();
    Connection ws = over(std::move(accepted), Role::server);
    RawPeer peer(std::move(connected), Role::client);
    const std::string big = patterned(std::size_t{8} << 20U);
    auto [received, sent, pinged] = run(async::when_all(
        receive_until_closed(&ws), send_big(&ws, big), ping_during_a_send(&peer, big)));
    EXPECT_OK(received);
    EXPECT_OK(sent);
    EXPECT_OK(pinged);
}

// --- Prepared messages and arguments -------------------------------------------------------------

Task<Status> broadcast(std::vector<Connection>* servers, std::vector<Connection>* clients) {
    const PreparedMessage news = PreparedMessage::make(MessageType::text, "news").value();
    EXPECT_EQ(news.type(), MessageType::text);
    EXPECT_EQ(news.payload(), "news");
    EXPECT_EQ(news.frame(), frame(Opcode::text, "news", Role::server));
    for (Connection& server : *servers) {
        DEGITX_CO_TRY(co_await server.send(news));
    }
    for (Connection& client : *clients) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await client.receive());
        EXPECT_EQ(message->type, MessageType::text);
        EXPECT_EQ(message->data, "news");
        // A client sends a prepared message masked.
        DEGITX_CO_TRY(co_await client.send(news));
    }
    for (Connection& server : *servers) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Message> message, co_await server.receive());
        EXPECT_EQ(message->data, "news");
    }
    co_return Status{};
}

TEST_F(ConnectionTest, PreparedMessagesAreEncodedOnce) {
    std::vector<Connection> servers;
    std::vector<Connection> clients;
    for (int i = 0; i < 3; ++i) {
        auto [accepted, connected] = sockets();
        servers.push_back(over(std::move(accepted), Role::server));
        clients.push_back(over(std::move(connected), Role::client));
    }
    EXPECT_OK(run(broadcast(&servers, &clients)));
}

Task<Status> bad_arguments(Connection* ws) {
    EXPECT_EQ(PreparedMessage::make(MessageType::text, "\xFF").error().code(),
              Errc::invalid_argument);
    EXPECT_TRUE(PreparedMessage::make(MessageType::binary, "\xFF").has_value());
    EXPECT_EQ((co_await ws->send_text("\xC0\x80")).error().code(), Errc::invalid_argument);
    EXPECT_EQ((co_await ws->close(kCloseNoStatus)).error().code(), Errc::invalid_argument);
    EXPECT_EQ((co_await ws->close(kCloseNormal, std::string(124, 'r'))).error().code(),
              Errc::invalid_argument);
    EXPECT_TRUE(ws->is_open()); // refused arguments change nothing
    co_return Status{};
}

TEST_F(ConnectionTest, RefusesBadArguments) {
    auto [accepted, connected] = sockets();
    Connection ws = over(std::move(accepted), Role::server);
    EXPECT_OK(run(bad_arguments(&ws)));
}

// --- Through http::Server and http::Client -------------------------------------------------------

Task<Status> route(http::Exchange& exchange) {
    if (exchange.request().target != "/ws") {
        co_return co_await exchange.respond(http::Response{.status = 404});
    }
    DEGITX_CO_TRY_ASSIGN(Connection ws,
                         co_await accept(exchange, {.protocols = {"chat", "superchat"}}));
    // Tells the client the subprotocol chosen, then echoes.
    DEGITX_CO_TRY(co_await ws.send_text(ws.protocol().empty() ? "-" : ws.protocol()));
    co_return co_await echo_until_closed(&ws);
}

Task<Status> open_and_talk(http::Client* client, std::string base) {
    const url::Url url = url::Url::parse(std::format("ws://{}/ws", base)).value();
    DEGITX_CO_TRY_ASSIGN(Connection ws,
                         co_await connect(*client, url, {.protocols = {"superchat", "chat"}}));
    EXPECT_EQ(ws.role(), Role::client);
    EXPECT_EQ(ws.protocol(), "chat"); // the server's preference
    DEGITX_CO_TRY_ASSIGN(std::optional<Message> message, co_await ws.receive());
    EXPECT_EQ(message->data, "chat");
    DEGITX_CO_TRY(co_await ws.send_text("over http"));
    DEGITX_CO_TRY_ASSIGN(message, co_await ws.receive());
    EXPECT_EQ(message->data, "over http");
    DEGITX_CO_TRY(co_await ws.close());

    // Without subprotocols; an http URL works the same.
    const url::Url plain = url::Url::parse(std::format("http://{}/ws", base)).value();
    DEGITX_CO_TRY_ASSIGN(Connection second, co_await connect(*client, plain));
    DEGITX_CO_TRY_ASSIGN(message, co_await second.receive());
    EXPECT_EQ(message->data, "-");
    co_return co_await second.close();
}

Task<Status> refusals(http::Client* client, std::string base) {
    // Not a WebSocket endpoint.
    const Result<Connection> missing =
        co_await connect(*client, url::Url::parse(std::format("ws://{}/nope", base)).value());
    EXPECT_EQ(missing.error().code(), Errc::permission_denied);
    EXPECT_NE(missing.error().message().find("404"), std::string::npos)
        << missing.error().message();
    const Result<Connection> ftp =
        co_await connect(*client, url::Url::parse(std::format("ftp://{}/ws", base)).value());
    EXPECT_EQ(ftp.error().code(), Errc::invalid_argument);

    // A plain GET of the endpoint: 400. Another protocol version: 426 naming ours.
    const url::Url url = url::Url::parse(std::format("http://{}/ws", base)).value();
    DEGITX_CO_TRY_ASSIGN(const http::ClientResponse plain, co_await client->fetch({.url = url}));
    EXPECT_EQ(plain.response.status, 400);
    http::ClientRequest old{.url = url};
    DEGITX_CO_TRY(old.headers.add("Upgrade", "websocket"));
    DEGITX_CO_TRY(old.headers.add("Connection", "Upgrade"));
    DEGITX_CO_TRY(old.headers.add("Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ=="));
    DEGITX_CO_TRY(old.headers.add("Sec-WebSocket-Version", "8"));
    DEGITX_CO_TRY_ASSIGN(const http::ClientResponse versioned,
                         co_await client->fetch(std::move(old)));
    EXPECT_EQ(versioned.response.status, 426);
    EXPECT_EQ(versioned.response.headers.get("Sec-WebSocket-Version"), "13");
    co_return Status{};
}

class OverHttpTest : public ::testing::Test {
protected:
    void SetUp() override {
        loop_ = async::EventLoop::create().value();
        pool_ = async::ThreadPool::create({.workers = 1}).value();
        listener_ = net::TcpListener::listen(*loop_, kLoopbackAnyPort).value();
        base_ = listener_.local_endpoint().value().to_string();
    }

    // Runs `scenario` while an http::Server with route() serves.
    Status serve(Task<Status> scenario) {
        http::Server server(route);
        return async::sync_wait(*loop_, with_server(&server, &listener_, std::move(scenario)));
    }

    static Task<Status> with_server(http::Server* server, net::TcpListener* listener,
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

    static Task<void> run_server(http::Server* server, net::TcpListener* listener, Status* served) {
        *served = co_await server->run(*listener);
    }

    std::unique_ptr<async::EventLoop> loop_;
    std::unique_ptr<async::ThreadPool> pool_;
    net::TcpListener listener_;
    std::string base_;
};

TEST_F(OverHttpTest, AcceptsAndConnects) {
    http::Client client(*pool_);
    EXPECT_OK(serve(open_and_talk(&client, base_)));
}

TEST_F(OverHttpTest, RefusesWhatIsNotAWebSocket) {
    http::Client client(*pool_);
    EXPECT_OK(serve(refusals(&client, base_)));
}

} // namespace
} // namespace degitx::ws::test
