#pragma once

// The TLS state machine of one connection, without I/O: ciphertext goes in with feed() and
// comes out with take_output(); tls::Stream moves it over the transport. Not thread-safe.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/tls/context.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

struct ssl_st; // OpenSSL's SSL
struct bio_st; // OpenSSL's BIO

namespace degitx::tls::detail {

struct ReadResult {
    std::size_t bytes = 0;   // plaintext delivered
    bool need_input = false; // nothing to deliver until more ciphertext is fed
    bool end = false;        // the peer ended the stream (close_notify or transport end)
};

class Engine {
public:
    // A client for `host` (SNI and certificate name; an IP literal is checked against the
    // certificate's IP addresses and sent without SNI). Errc::invalid_argument for an empty
    // host when the context verifies peers.
    [[nodiscard]] DEGITX_API static Result<std::unique_ptr<Engine>> client(const Context& context,
                                                                           std::string_view host);
    [[nodiscard]] DEGITX_API static Result<std::unique_ptr<Engine>> server(const Context& context);

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;
    DEGITX_API ~Engine();

    // Advances the handshake: true when it is complete, false when it needs input. A failed
    // certificate check is Errc::permission_denied; other failures Errc::protocol_error.
    [[nodiscard]] DEGITX_API Result<bool> handshake();

    [[nodiscard]] DEGITX_API Result<ReadResult> read(std::span<std::byte> out);

    // Encrypts all of `data` into the output.
    [[nodiscard]] DEGITX_API Status write(std::span<const std::byte> data);

    // Queues close_notify.
    DEGITX_API void close() noexcept;

    // Ciphertext from the transport; feed_end() when the transport has ended.
    DEGITX_API void feed(std::span<const std::byte> data);
    DEGITX_API void feed_end() noexcept;

    [[nodiscard]] DEGITX_API bool has_output() const noexcept;
    // Replaces `out` with all pending ciphertext.
    DEGITX_API void take_output(std::vector<std::byte>& out);

    // The negotiated application protocol; empty without ALPN.
    [[nodiscard]] DEGITX_API std::string_view alpn() const noexcept;
    // "TLSv1.2" or "TLSv1.3" after the handshake.
    [[nodiscard]] DEGITX_API std::string_view version() const noexcept;
    // The name the client asked for (SNI), on the server; empty if none.
    [[nodiscard]] DEGITX_API std::string_view server_name() const noexcept;
    // The stream ended without close_notify (the data may have been cut short).
    [[nodiscard]] bool truncated() const noexcept { return truncated_; }

private:
    Engine() noexcept = default;
    [[nodiscard]] DEGITX_API static Result<std::unique_ptr<Engine>> create(const Context& context);

    ssl_st* ssl_ = nullptr;
    bio_st* input_ = nullptr;  // owned by ssl_
    bio_st* output_ = nullptr; // owned by ssl_
    bool truncated_ = false;
};

} // namespace degitx::tls::detail
