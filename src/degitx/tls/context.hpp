#pragma once

// Context: the settings shared by many TLS connections (roles, protocol versions, trust,
// certificate and key, ALPN).
//
//   DEGITX_TRY_ASSIGN(tls::Context client, tls::Context::client());        // system roots
//   DEGITX_TRY_ASSIGN(tls::Context server, tls::Context::server({
//       .certificate_chain_pem = chain_pem,     // leaf first, then intermediates
//       .private_key_pem = key_pem,
//   }));
//
// Clients verify the server's certificate chain against a TrustStore (the system's by default)
// and its name against the host passed to tls::Stream::connect. Turning verification off is
// for tests only: it gives encryption with an unknown peer.
//
// Every context allows TLS 1.2 and 1.3 (1.3 only with min_version = Version::tls13), never
// renegotiation or compression, with OpenSSL's default cipher suites.
//
// Creating a context is blocking (it may load the system roots: see trust_store.hpp). A context
// is immutable afterwards and cheap to copy (copies share it); it may be used from any thread,
// and one context serves any number of connections.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/tls/trust_store.hpp>

#include <memory>
#include <string>
#include <vector>

namespace degitx::tls {

// The "= {}" on option fields keeps Clang's -Wmissing-designated-field-initializers quiet when
// a designated initializer leaves them out; clang-tidy calls them redundant.

enum class Version : unsigned char {
    tls12,
    tls13,
};

struct ClientOptions {
    // The roots to trust; nullptr: TrustStore::system(). Copied into the context.
    const TrustStore* trust = nullptr;
    // false accepts any certificate for any name: tests only.
    bool verify_peer = true;
    Version min_version = Version::tls12;
    // Application protocols to offer (ALPN, RFC 7301), most preferred first, e.g. "h2",
    // "http/1.1". Each is 1 to 255 bytes.
    std::vector<std::string> alpn = {}; // NOLINT(readability-redundant-member-init)
};

struct ServerOptions {
    // PEM: the server's certificate, then the intermediates that lead to the root.
    std::string certificate_chain_pem = {}; // NOLINT(readability-redundant-member-init)
    // PEM: the private key of that certificate (unencrypted).
    std::string private_key_pem = {}; // NOLINT(readability-redundant-member-init)
    Version min_version = Version::tls12;
    // Application protocols supported (ALPN), most preferred first. A client offering none of
    // them gets none (the connection proceeds without ALPN).
    std::vector<std::string> alpn = {}; // NOLINT(readability-redundant-member-init)
};

namespace detail {
struct ContextData;
}

class Context {
public:
    // Errc::not_found if the system has no roots; Errc::invalid_argument for a bad option.
    [[nodiscard]] DEGITX_API static Result<Context> client(const ClientOptions& options = {});
    // Errc::parse_error for unreadable PEM, Errc::invalid_argument if the key does not match
    // the certificate or an option is bad.
    [[nodiscard]] DEGITX_API static Result<Context> server(const ServerOptions& options);

    [[nodiscard]] DEGITX_API bool is_server() const noexcept;

    // For the TLS implementation.
    [[nodiscard]] const detail::ContextData& data() const noexcept { return *data_; }

private:
    explicit Context(std::shared_ptr<const detail::ContextData> data) noexcept
        : data_(std::move(data)) {}

    std::shared_ptr<const detail::ContextData> data_;
};

} // namespace degitx::tls
