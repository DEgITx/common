#include <degitx/tls/context.hpp>
#include <degitx/tls/detail/openssl.hpp>

#include <memory>
#include <span>
#include <string>
#include <utility>

namespace degitx::tls {
namespace {

using detail::ContextData;
using detail::openssl_error;

int protocol_version(Version version) noexcept {
    return version == Version::tls13 ? TLS1_3_VERSION : TLS1_2_VERSION;
}

// ALPN names in wire format: each name preceded by its length (RFC 7301 §3.1).
Result<std::string> alpn_wire(std::span<const std::string> names) {
    std::string wire;
    for (const std::string& name : names) {
        if (name.empty() || name.size() > 255) {
            return Error{Errc::invalid_argument, "ALPN protocol names are 1 to 255 bytes"};
        }
        wire.push_back(static_cast<char>(name.size()));
        wire += name;
    }
    return wire;
}

// Settings both roles share.
Result<std::unique_ptr<ContextData>> new_context(Version min_version) {
    auto data = std::make_unique<ContextData>();
    ERR_clear_error();
    data->context.reset(SSL_CTX_new(TLS_method()));
    if (!data->context) {
        return openssl_error(Errc::resource_exhausted, "creating a TLS context");
    }
    SSL_CTX* context = data->context.get();
    if (SSL_CTX_set_min_proto_version(context, protocol_version(min_version)) != 1) {
        return openssl_error(Errc::internal, "setting the minimum TLS version");
    }
    // No renegotiation: it is a security liability, and tls::Stream relies on writes never
    // needing to read. No compression (CRIME); OpenSSL 3 has it off already.
    SSL_CTX_set_options(context, SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_COMPRESSION);
    return data;
}

// The server's ALPN choice: its most preferred protocol that the client offers.
int select_alpn(SSL* /*ssl*/, const unsigned char** out, unsigned char* out_length,
                const unsigned char* offered, unsigned int offered_length, void* argument) {
    const auto* supported = static_cast<const std::string*>(argument);
    unsigned char* chosen = nullptr;
    // SSL_select_next_proto walks its first list and returns the first name the second has.
    if (SSL_select_next_proto(&chosen, out_length,
                              reinterpret_cast<const unsigned char*>(supported->data()),
                              static_cast<unsigned int>(supported->size()), offered,
                              offered_length) != OPENSSL_NPN_NEGOTIATED) {
        return SSL_TLSEXT_ERR_NOACK;
    }
    *out = chosen;
    return SSL_TLSEXT_ERR_OK;
}

} // namespace

bool Context::is_server() const noexcept {
    return data_->server;
}

Result<Context> Context::client(const ClientOptions& options) {
    DEGITX_TRY_ASSIGN(std::unique_ptr<ContextData> data, new_context(options.min_version));
    SSL_CTX* context = data->context.get();
    data->verify_peer = options.verify_peer;

    if (options.verify_peer) {
        TrustStore system;
        const TrustStore* trust = options.trust;
        if (trust == nullptr) {
            DEGITX_TRY_ASSIGN(system, TrustStore::system());
            trust = &system;
        }
        if (trust->empty()) {
            return Error{Errc::invalid_argument, "TLS client: the trust store is empty"};
        }
        X509_STORE* store = SSL_CTX_get_cert_store(context);
        for (X509* certificate : trust->certificates()) {
            // Duplicates (the same root from two sources) are harmless.
            (void)X509_STORE_add_cert(store, certificate);
        }
        ERR_clear_error();
        SSL_CTX_set_verify(context, SSL_VERIFY_PEER, nullptr);
    } else {
        SSL_CTX_set_verify(context, SSL_VERIFY_NONE, nullptr);
    }

    if (!options.alpn.empty()) {
        DEGITX_TRY_ASSIGN(const std::string wire, alpn_wire(options.alpn));
        // Returns 0 on success, unlike most of OpenSSL.
        if (SSL_CTX_set_alpn_protos(context, reinterpret_cast<const unsigned char*>(wire.data()),
                                    static_cast<unsigned int>(wire.size())) != 0) {
            return openssl_error(Errc::internal, "setting the ALPN protocols");
        }
    }
    return Context{std::shared_ptr<const ContextData>{std::move(data)}};
}

Result<Context> Context::server(const ServerOptions& options) {
    DEGITX_TRY_ASSIGN(std::unique_ptr<ContextData> data, new_context(options.min_version));
    SSL_CTX* context = data->context.get();
    data->server = true;
    data->verify_peer = false; // client certificates are not requested

    // The chain: the leaf, then any intermediates.
    const detail::BioPtr chain = detail::memory_bio(options.certificate_chain_pem);
    const detail::X509Ptr leaf{PEM_read_bio_X509(chain.get(), nullptr, nullptr, nullptr)};
    if (!leaf) {
        return openssl_error(Errc::parse_error, "TLS server: reading the certificate");
    }
    if (SSL_CTX_use_certificate(context, leaf.get()) != 1) {
        return openssl_error(Errc::invalid_argument, "TLS server: using the certificate");
    }
    while (X509* intermediate = PEM_read_bio_X509(chain.get(), nullptr, nullptr, nullptr)) {
        if (SSL_CTX_add0_chain_cert(context, intermediate) != 1) { // takes it on success
            X509_free(intermediate);
            return openssl_error(Errc::invalid_argument, "TLS server: adding an intermediate");
        }
    }
    if (ERR_GET_REASON(ERR_peek_last_error()) != PEM_R_NO_START_LINE) {
        return openssl_error(Errc::parse_error, "TLS server: reading the certificate chain");
    }
    ERR_clear_error();

    const detail::BioPtr key_text = detail::memory_bio(options.private_key_pem);
    const detail::EvpPkeyPtr key{
        PEM_read_bio_PrivateKey(key_text.get(), nullptr, nullptr, nullptr)};
    if (!key) {
        return openssl_error(Errc::parse_error, "TLS server: reading the private key");
    }
    if (SSL_CTX_use_PrivateKey(context, key.get()) != 1 ||
        SSL_CTX_check_private_key(context) != 1) {
        return openssl_error(Errc::invalid_argument,
                             "TLS server: the private key does not match the certificate");
    }

    if (!options.alpn.empty()) {
        DEGITX_TRY_ASSIGN(data->alpn_wire, alpn_wire(options.alpn));
        // The string lives in the ContextData, as long as the SSL_CTX.
        SSL_CTX_set_alpn_select_cb(context, select_alpn, &data->alpn_wire);
    }
    return Context{std::shared_ptr<const ContextData>{std::move(data)}};
}

} // namespace degitx::tls
