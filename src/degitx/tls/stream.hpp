#pragma once

// tls::Stream: TLS over any net::Stream (usually a TcpSocket), itself a net::Stream.
//
//   DEGITX_CO_TRY_ASSIGN(net::TcpSocket tcp, co_await net::connect(pool, "example.com", 443));
//   DEGITX_CO_TRY_ASSIGN(auto tls, co_await tls::Stream<net::TcpSocket>::connect(
//                                      context, std::move(tcp), "example.com"));
//   DEGITX_CO_TRY(co_await tls.write_all("GET / HTTP/1.1\r\nHost: example.com\r\n\r\n"));
//   DEGITX_CO_TRY_ASSIGN(std::size_t n, co_await tls.read_some(buffer));   // 0: end
//
// connect() and accept() take over the transport and complete the handshake; a failed
// certificate check is Errc::permission_denied, other handshake failures Errc::protocol_error
// (or the transport's error). The stream follows the rules of its transport: it is used from
// the transport's loop, one task may read while another writes, operations are cancellable and
// take with_timeout, and the stream and buffers must outlive the operations.
//
// Failures leave the stream unusable (Errc::invalid_state afterwards), except a read that was
// cancelled while waiting for data: nothing was lost, and reading may continue. A write that
// failed or was cancelled has sent an unknown part.
//
// The end of the stream: read_some returns 0 when the peer sends close_notify, and also when
// the transport ends without it; truncated() tells the two apart. Protocols that frame their
// data (HTTP with Content-Length or chunks) detect truncation themselves; many servers close
// without close_notify, so it is not treated as an error. shutdown() sends close_notify; it
// does not wait for the peer's.

#include <degitx/async/sync.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/error.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/io.hpp>
#include <degitx/net/stream.hpp>
#include <degitx/tls/context.hpp>
#include <degitx/tls/detail/engine.hpp>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::tls {

template <net::Stream Next>
class Stream {
public:
    // Plaintext is encrypted and sent in pieces of this size, which bounds the ciphertext
    // buffered at once.
    static constexpr std::size_t kWriteChunk = std::size_t{64} * 1024;
    // Ciphertext is read from the transport in pieces of this size (one full TLS record).
    static constexpr std::size_t kReadChunk = std::size_t{17} * 1024;

    // A client handshake over `next` (connected) for `host`: SNI and the name the certificate
    // must carry (a DNS name, or an IP literal checked against the certificate's addresses).
    [[nodiscard]] static async::Task<Result<Stream>> connect(Context context, Next next,
                                                             std::string host) {
        Result<std::unique_ptr<detail::Engine>> engine = detail::Engine::client(context, host);
        if (!engine) {
            co_return std::move(engine).error();
        }
        Stream stream(std::move(next), *std::move(engine));
        if (Status status = co_await stream.handshake(); !status) {
            co_return std::move(status).error();
        }
        co_return std::move(stream);
    }

    // A server handshake over `next` (an accepted connection).
    [[nodiscard]] static async::Task<Result<Stream>> accept(Context context, Next next) {
        Result<std::unique_ptr<detail::Engine>> engine = detail::Engine::server(context);
        if (!engine) {
            co_return std::move(engine).error();
        }
        Stream stream(std::move(next), *std::move(engine));
        if (Status status = co_await stream.handshake(); !status) {
            co_return std::move(status).error();
        }
        co_return std::move(stream);
    }

    // Reads at least one byte of plaintext, waiting for it; 0 at the end of the stream (or for
    // an empty buffer).
    [[nodiscard]] async::Task<Result<std::size_t>> read_some(net::MutableBuffer buffer) {
        State& state = *state_;
        if (buffer.empty()) {
            co_return std::size_t{0};
        }
        if (state.failed) {
            co_return failed_error();
        }
        while (true) {
            Result<detail::ReadResult> result = state.engine->read(buffer);
            // Reading may produce records to send (alerts, key update replies).
            if (state.engine->has_output()) {
                if (Status flushed = co_await flush(); !flushed && result) {
                    co_return std::move(flushed).error();
                }
            }
            if (!result) {
                state.failed = true;
                co_return std::move(result).error();
            }
            if (result->bytes > 0) {
                co_return result->bytes;
            }
            if (result->end) {
                co_return std::size_t{0};
            }
            Result<std::size_t> received = co_await state.next.read_some(state.input);
            if (!received) {
                // A wait cancelled before any data arrived loses nothing.
                if (received.error() != Errc::cancelled) {
                    state.failed = true;
                }
                co_return std::move(received).error();
            }
            if (*received == 0) {
                state.engine->feed_end();
            } else {
                state.engine->feed(std::span{state.input}.first(*received));
            }
        }
    }

    // Writes all of `data`.
    [[nodiscard]] async::Task<Status> write_all(net::ConstBuffer data) {
        State& state = *state_;
        if (state.failed) {
            co_return failed_error();
        }
        while (!data.empty()) {
            const std::size_t n = (std::min)(data.size(), kWriteChunk);
            if (Status encrypted = state.engine->write(data.first(n)); !encrypted) {
                state.failed = true;
                co_return encrypted;
            }
            data = data.subspan(n);
            if (Status flushed = co_await flush(); !flushed) {
                co_return flushed;
            }
        }
        co_return Status{};
    }
    [[nodiscard]] async::Task<Status> write_all(std::string_view text) {
        return write_all(std::as_bytes(std::span{text.data(), text.size()}));
    }

    // Sends close_notify (the end of this side's data). Reading stays possible.
    [[nodiscard]] async::Task<Status> shutdown() {
        const State& state = *state_;
        if (state.failed) {
            co_return failed_error();
        }
        state.engine->close();
        co_return co_await flush();
    }

    // The transport, e.g. to close a TcpSocket after shutdown().
    [[nodiscard]] Next& next() noexcept { return state_->next; }

    // The negotiated application protocol (ALPN); empty if none.
    [[nodiscard]] std::string_view alpn() const noexcept { return state_->engine->alpn(); }
    // "TLSv1.2" or "TLSv1.3".
    [[nodiscard]] std::string_view version() const noexcept { return state_->engine->version(); }
    // On a server: the host name the client asked for (SNI); empty if none.
    [[nodiscard]] std::string_view server_name() const noexcept {
        return state_->engine->server_name();
    }
    // The peer ended the stream without close_notify.
    [[nodiscard]] bool truncated() const noexcept { return state_->engine->truncated(); }

private:
    // On the heap: the async::Mutex cannot move, and a Stream must.
    struct State {
        State(Next transport, std::unique_ptr<detail::Engine> tls_engine)
            : next(std::move(transport)), engine(std::move(tls_engine)), input(kReadChunk) {}

        Next next;
        std::unique_ptr<detail::Engine> engine;
        async::Mutex write_lock; // one writer of ciphertext at a time, in order
        std::vector<std::byte> input;
        std::vector<std::byte> output;
        bool failed = false;
    };

    Stream(Next next, std::unique_ptr<detail::Engine> engine)
        : state_(std::make_unique<State>(std::move(next), std::move(engine))) {}

    static Error failed_error() {
        return Error{Errc::invalid_state, "the TLS stream failed earlier"};
    }

    async::Task<Status> handshake() {
        State& state = *state_;
        while (true) {
            Result<bool> done = state.engine->handshake();
            // Send what the step produced, an alert included when it failed.
            if (state.engine->has_output()) {
                if (Status flushed = co_await flush(); !flushed && done) {
                    co_return flushed;
                }
            }
            if (!done) {
                state.failed = true;
                co_return std::move(done).error();
            }
            if (*done) {
                co_return Status{};
            }
            Result<std::size_t> received = co_await state.next.read_some(state.input);
            if (!received) {
                state.failed = true;
                co_return std::move(received).error();
            }
            if (*received == 0) {
                state.failed = true;
                co_return Error{Errc::connection_reset,
                                "the peer closed the connection during the TLS handshake"};
            }
            state.engine->feed(std::span{state.input}.first(*received));
        }
    }

    // Sends all pending ciphertext. Whoever holds the lock sends everything produced so far,
    // so records leave in the order they were made.
    async::Task<Status> flush() {
        State& state = *state_;
        Result<async::Mutex::Guard> guard = co_await state.write_lock.lock();
        if (!guard) {
            state.failed = true;
            co_return std::move(guard).error();
        }
        while (state.engine->has_output()) {
            state.engine->take_output(state.output);
            if (Status written = co_await state.next.write_all(net::ConstBuffer{state.output});
                !written) {
                state.failed = true;
                co_return written;
            }
        }
        co_return Status{};
    }

    std::unique_ptr<State> state_;
};

} // namespace degitx::tls
