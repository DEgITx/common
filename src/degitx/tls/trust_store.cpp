#include <degitx/tls/detail/openssl.hpp>
#include <degitx/tls/platform/system_roots.hpp>
#include <degitx/tls/trust_store.hpp>

#include <utility>

namespace degitx::tls {

TrustStore::TrustStore(const TrustStore& other) : certificates_(other.certificates_) {
    for (X509* certificate : certificates_) {
        X509_up_ref(certificate);
    }
}

TrustStore& TrustStore::operator=(const TrustStore& other) {
    if (this != &other) {
        TrustStore copy(other);
        *this = std::move(copy);
    }
    return *this;
}

TrustStore::TrustStore(TrustStore&& other) noexcept
    : certificates_(std::exchange(other.certificates_, {})) {}

TrustStore& TrustStore::operator=(TrustStore&& other) noexcept {
    if (this != &other) {
        clear();
        certificates_ = std::exchange(other.certificates_, {});
    }
    return *this;
}

TrustStore::~TrustStore() {
    clear();
}

void TrustStore::clear() noexcept {
    for (X509* certificate : certificates_) {
        X509_free(certificate);
    }
    certificates_.clear();
}

Result<TrustStore> TrustStore::system() {
    TrustStore store;
    DEGITX_TRY(detail::add_system_roots(store));
    if (store.empty()) {
        return Error{Errc::not_found, "no trusted root certificates found on this system"};
    }
    return store;
}

Result<TrustStore> TrustStore::from_pem(std::string_view pem) {
    TrustStore store;
    DEGITX_TRY(store.add_pem(pem));
    return store;
}

Status TrustStore::add_pem(std::string_view pem) {
    const detail::BioPtr bio = detail::memory_bio(pem);
    if (!bio) {
        return detail::openssl_error(Errc::resource_exhausted, "reading PEM certificates");
    }
    std::vector<x509_st*> added;
    const auto discard = [&added] {
        for (X509* certificate : added) {
            X509_free(certificate);
        }
    };
    ERR_clear_error();
    while (X509* certificate = PEM_read_bio_X509_AUX(bio.get(), nullptr, nullptr, nullptr)) {
        added.push_back(certificate);
    }
    // The loop ends at the end of the text ("no start line") or at a malformed block. _AUX
    // also reads "TRUSTED CERTIFICATE" blocks (some distributions' bundles).
    const int reason = ERR_GET_REASON(ERR_peek_last_error());
    if (reason != PEM_R_NO_START_LINE) {
        discard();
        return detail::openssl_error(Errc::parse_error, "reading PEM certificates");
    }
    ERR_clear_error();
    if (added.empty()) {
        return Error{Errc::parse_error, "reading PEM certificates: no certificate found"};
    }
    certificates_.insert(certificates_.end(), added.begin(), added.end());
    return {};
}

Status TrustStore::add_der(std::span<const std::byte> der) {
    const auto* data = reinterpret_cast<const unsigned char*>(der.data());
    ERR_clear_error();
    X509* certificate = d2i_X509(nullptr, &data, static_cast<long>(der.size()));
    if (certificate == nullptr) {
        return detail::openssl_error(Errc::parse_error, "reading a DER certificate");
    }
    certificates_.push_back(certificate);
    return {};
}

} // namespace degitx::tls
