#pragma once

// Private (included by the tls .cpp files only): OpenSSL headers, owning pointers and errors.
// Public headers never include OpenSSL.

#include <degitx/core/error.hpp>
#include <degitx/tls/context.hpp>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <memory>
#include <string>
#include <string_view>

namespace degitx::tls::detail {

struct SslCtxFree {
    void operator()(SSL_CTX* context) const noexcept { SSL_CTX_free(context); }
};
struct SslFree {
    void operator()(SSL* ssl) const noexcept { SSL_free(ssl); }
};
struct BioFree {
    void operator()(BIO* bio) const noexcept { BIO_free(bio); }
};
struct X509Free {
    void operator()(X509* certificate) const noexcept { X509_free(certificate); }
};
struct EvpPkeyFree {
    void operator()(EVP_PKEY* key) const noexcept { EVP_PKEY_free(key); }
};

using SslCtxPtr = std::unique_ptr<SSL_CTX, SslCtxFree>;
using SslPtr = std::unique_ptr<SSL, SslFree>;
using BioPtr = std::unique_ptr<BIO, BioFree>;
using X509Ptr = std::unique_ptr<X509, X509Free>;
using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, EvpPkeyFree>;

// What a Context holds. Immutable once built.
struct ContextData {
    SslCtxPtr context;
    bool server = false;
    bool verify_peer = true;
    std::string alpn_wire; // the server's ALPN list in wire format (length-prefixed names)
};

// A read-only memory BIO over `text` (which must outlive it).
[[nodiscard]] BioPtr memory_bio(std::string_view text);

// An Error for the failure OpenSSL just reported: the category `code`, the first queued
// OpenSSL error as native code and its text as context, then `what`. Empties the thread's
// OpenSSL error queue (it would otherwise explain the next, unrelated failure).
[[nodiscard]] Error openssl_error(Errc code, std::string_view what);

} // namespace degitx::tls::detail
