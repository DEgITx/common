#include <degitx/core/assert.hpp>
#include <degitx/net/ip_address.hpp>
#include <degitx/tls/detail/engine.hpp>
#include <degitx/tls/detail/openssl.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

namespace degitx::tls::detail {
namespace {

// The largest piece passed to one SSL_read / SSL_write (their lengths are int).
constexpr std::size_t kMaxCall = std::size_t{1} << 30U;

int clamp_length(std::size_t size) noexcept {
    return static_cast<int>(std::min(size, kMaxCall));
}

} // namespace

BioPtr memory_bio(std::string_view text) {
    return BioPtr{BIO_new_mem_buf(text.data(), clamp_length(text.size()))};
}

Error openssl_error(Errc code, std::string_view what) {
    const unsigned long first = ERR_get_error();
    ERR_clear_error();
    if (first == 0) {
        return Error{code, what};
    }
    std::array<char, 256> text{};
    ERR_error_string_n(first, text.data(), text.size());
    return Error{code, ErrorDomain::openssl, static_cast<std::int32_t>(first & 0x7fffffffU)}
        .with_context(std::string_view{text.data()})
        .with_context(what);
}

Result<std::unique_ptr<Engine>> Engine::create(const Context& context) {
    SslPtr ssl{SSL_new(context.data().context.get())};
    if (!ssl) {
        return openssl_error(Errc::resource_exhausted, "creating a TLS connection");
    }
    BioPtr input{BIO_new(BIO_s_mem())};
    BioPtr output{BIO_new(BIO_s_mem())};
    if (!input || !output) {
        return openssl_error(Errc::resource_exhausted, "creating TLS buffers");
    }
    // An empty input means "no data yet" (retry), until feed_end().
    BIO_set_mem_eof_return(input.get(), -1);

    std::unique_ptr<Engine> engine{new Engine()};
    engine->input_ = input.get();
    engine->output_ = output.get();
    SSL_set_bio(ssl.get(), input.release(), output.release());
    engine->ssl_ = ssl.release();
    return engine;
}

Result<std::unique_ptr<Engine>> Engine::client(const Context& context, std::string_view host) {
    if (context.is_server()) {
        return Error{Errc::invalid_argument, "a server context cannot connect"};
    }
    if (host.empty() && context.data().verify_peer) {
        return Error{Errc::invalid_argument, "TLS connect: no host name to verify"};
    }
    DEGITX_TRY_ASSIGN(std::unique_ptr<Engine> engine, create(context));
    SSL* ssl = engine->ssl_;
    SSL_set_connect_state(ssl);

    std::string name{host}; // not const: SNI takes a char*
    if (const Result<net::IpAddress> address = net::IpAddress::parse(host); address) {
        // RFC 6066: no SNI for addresses; the certificate must list the address itself.
        if (context.data().verify_peer &&
            X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), name.c_str()) != 1) {
            return openssl_error(Errc::invalid_argument, "TLS connect: setting the address");
        }
    } else if (!host.empty()) {
        // Not SSL_set_tlsext_host_name: that macro casts in C style, which GCC reports in our
        // code (-Wold-style-cast). OpenSSL copies the name.
        if (SSL_ctrl(ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_host_name, name.data()) !=
            1) {
            return openssl_error(Errc::invalid_argument, "TLS connect: setting the host name");
        }
        if (context.data().verify_peer) {
            // Wildcards match one label only, and never partial labels ("f*.example.com").
            SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
            if (SSL_set1_host(ssl, name.c_str()) != 1) {
                return openssl_error(Errc::invalid_argument,
                                     "TLS connect: setting the host name to verify");
            }
        }
    }
    return engine;
}

Result<std::unique_ptr<Engine>> Engine::server(const Context& context) {
    if (!context.is_server()) {
        return Error{Errc::invalid_argument, "a client context cannot accept"};
    }
    DEGITX_TRY_ASSIGN(std::unique_ptr<Engine> engine, create(context));
    SSL_set_accept_state(engine->ssl_);
    return engine;
}

Engine::~Engine() {
    SSL_free(ssl_); // frees both BIOs
}

Result<bool> Engine::handshake() {
    ERR_clear_error();
    const int result = SSL_do_handshake(ssl_);
    if (result == 1) {
        return true;
    }
    const int error = SSL_get_error(ssl_, result);
    if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) {
        return false;
    }
    if (const long verified = SSL_get_verify_result(ssl_); verified != X509_V_OK) {
        ERR_clear_error();
        return Error{Errc::permission_denied,
                     std::format("TLS handshake: certificate verification failed: {}",
                                 X509_verify_cert_error_string(verified))};
    }
    return openssl_error(Errc::protocol_error, "TLS handshake");
}

Result<ReadResult> Engine::read(std::span<std::byte> out) {
    ERR_clear_error();
    const int result = SSL_read(ssl_, out.data(), clamp_length(out.size()));
    if (result > 0) {
        return ReadResult{.bytes = static_cast<std::size_t>(result)};
    }
    switch (SSL_get_error(ssl_, result)) {
    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_WRITE:
        return ReadResult{.need_input = true};
    case SSL_ERROR_ZERO_RETURN:
        return ReadResult{.end = true};
    case SSL_ERROR_SYSCALL:
        // The transport ended without close_notify (OpenSSL 1.1 style).
        ERR_clear_error();
        truncated_ = true;
        return ReadResult{.end = true};
    case SSL_ERROR_SSL:
        if (ERR_GET_REASON(ERR_peek_error()) == SSL_R_UNEXPECTED_EOF_WHILE_READING) {
            ERR_clear_error();
            truncated_ = true;
            return ReadResult{.end = true};
        }
        return openssl_error(Errc::protocol_error, "TLS read");
    default:
        return openssl_error(Errc::protocol_error, "TLS read");
    }
}

Status Engine::write(std::span<const std::byte> data) {
    while (!data.empty()) {
        ERR_clear_error();
        const int result = SSL_write(ssl_, data.data(), clamp_length(data.size()));
        if (result <= 0) {
            return openssl_error(Errc::protocol_error, "TLS write");
        }
        data = data.subspan(static_cast<std::size_t>(result));
    }
    return {};
}

void Engine::close() noexcept {
    // 0: close_notify queued, the peer's not received yet. Waiting for it is not needed.
    (void)SSL_shutdown(ssl_);
    ERR_clear_error();
}

void Engine::feed(std::span<const std::byte> data) {
    while (!data.empty()) {
        const int written = BIO_write(input_, data.data(), clamp_length(data.size()));
        DEGITX_CHECK_MSG(written > 0, "TLS: a memory buffer refused {} bytes", data.size());
        data = data.subspan(static_cast<std::size_t>(written));
    }
}

void Engine::feed_end() noexcept {
    // From now on an empty input reads as the end of the stream.
    BIO_set_mem_eof_return(input_, 0);
}

bool Engine::has_output() const noexcept {
    return BIO_ctrl_pending(output_) > 0;
}

void Engine::take_output(std::vector<std::byte>& out) {
    const std::size_t pending = BIO_ctrl_pending(output_);
    out.resize(pending);
    std::size_t taken = 0;
    while (taken < pending) {
        const int n = BIO_read(output_, out.data() + taken, clamp_length(pending - taken));
        DEGITX_CHECK(n > 0);
        taken += static_cast<std::size_t>(n);
    }
}

std::string_view Engine::alpn() const noexcept {
    const unsigned char* name = nullptr;
    unsigned int length = 0;
    SSL_get0_alpn_selected(ssl_, &name, &length);
    if (name == nullptr) {
        return {};
    }
    return {reinterpret_cast<const char*>(name), length};
}

std::string_view Engine::version() const noexcept {
    return SSL_get_version(ssl_);
}

std::string_view Engine::server_name() const noexcept {
    const char* name = SSL_get_servername(ssl_, TLSEXT_NAMETYPE_host_name);
    return name != nullptr ? std::string_view{name} : std::string_view{};
}

} // namespace degitx::tls::detail
