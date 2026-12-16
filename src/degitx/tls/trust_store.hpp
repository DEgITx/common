#pragma once

// TrustStore: the root certificates a TLS client trusts.
//
//   DEGITX_TRY_ASSIGN(tls::TrustStore roots, tls::TrustStore::system());
//   DEGITX_TRY(roots.add_pem(corporate_ca_pem));       // trust one more root
//
// system() loads the operating system's roots:
//   Windows   the ROOT system store (crypt32), expired certificates skipped. Windows fetches
//             missing roots on demand during its own verification, so a root that no
//             Windows program has needed yet may be absent;
//   macOS     the system anchor certificates (Security framework);
//   Android   the system CA directory (/apex/com.android.conscrypt/cacerts on Android 14+,
//             else /system/etc/security/cacerts); user-installed CAs are not visible to apps;
//   Linux     $SSL_CERT_FILE / $SSL_CERT_DIR if set, else the distribution's bundle
//             (/etc/ssl/certs/ca-certificates.crt, /etc/pki/tls/certs/ca-bundle.crt, ...),
//             else the certificate directories;
//   iOS       not supported yet (Errc::unsupported).
// It reads files or system stores and parses every certificate: a few milliseconds, blocking.
// Load it once at startup (or through async::offload), not per connection.
//
// A store is a list of parsed certificates; copies share them (reference-counted). Not
// thread-safe to modify; a store that is only read may be used from any thread.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

struct x509_st; // OpenSSL's X509

namespace degitx::tls {

class TrustStore {
public:
    // Empty: trusts nothing.
    TrustStore() noexcept = default;
    DEGITX_API TrustStore(const TrustStore& other);
    DEGITX_API TrustStore& operator=(const TrustStore& other);
    DEGITX_API TrustStore(TrustStore&& other) noexcept;
    DEGITX_API TrustStore& operator=(TrustStore&& other) noexcept;
    DEGITX_API ~TrustStore();

    // The operating system's roots (see above). Errc::not_found if none could be found.
    [[nodiscard]] DEGITX_API static Result<TrustStore> system();

    // The certificates of a PEM text (see add_pem).
    [[nodiscard]] DEGITX_API static Result<TrustStore> from_pem(std::string_view pem);

    // Adds every "CERTIFICATE" block of a PEM text; text around the blocks is ignored.
    // Errc::parse_error if there is no certificate or a block is malformed; then nothing is
    // added.
    [[nodiscard]] DEGITX_API Status add_pem(std::string_view pem);

    // Adds one DER-encoded certificate. Errc::parse_error if it is malformed.
    [[nodiscard]] DEGITX_API Status add_der(std::span<const std::byte> der);

    [[nodiscard]] std::size_t size() const noexcept { return certificates_.size(); }
    [[nodiscard]] bool empty() const noexcept { return certificates_.empty(); }

    // The certificates (X509*), for the TLS implementation.
    [[nodiscard]] std::span<x509_st* const> certificates() const noexcept { return certificates_; }

private:
    DEGITX_API void clear() noexcept;

    std::vector<x509_st*> certificates_;
};

} // namespace degitx::tls
