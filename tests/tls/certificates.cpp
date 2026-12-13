#include "tls/certificates.hpp"

#include <degitx/core/assert.hpp>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <atomic>
#include <memory>
#include <string>

namespace degitx::tls::test {
namespace {

struct Free {
    void operator()(X509* certificate) const noexcept { X509_free(certificate); }
    void operator()(EVP_PKEY* key) const noexcept { EVP_PKEY_free(key); }
    void operator()(BIO* bio) const noexcept { BIO_free(bio); }
};
using X509Ptr = std::unique_ptr<X509, Free>;
using KeyPtr = std::unique_ptr<EVP_PKEY, Free>;
using BioPtr = std::unique_ptr<BIO, Free>;

std::atomic<long> next_serial{1};

std::string drain(BIO* bio) {
    char* data = nullptr;
    const long size = BIO_get_mem_data(bio, &data);
    return {data, static_cast<std::size_t>(size)};
}

void add_extension(X509* certificate, X509V3_CTX* context, int nid, const std::string& value) {
    X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, context, nid, value.c_str());
    DEGITX_CHECK_MSG(extension != nullptr, "bad extension {}", value);
    X509_add_ext(certificate, extension, -1);
    X509_EXTENSION_free(extension);
}

struct Made {
    X509Ptr certificate;
    KeyPtr key;
};

// Signs with `issuer` (self-signed when null).
Made make(const std::string& common_name, const Made* issuer, bool ca, const LeafOptions& options) {
    Made made{X509Ptr{X509_new()}, KeyPtr{EVP_EC_gen("P-256")}};
    X509* certificate = made.certificate.get();
    X509_set_version(certificate, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate), next_serial++);
    X509_gmtime_adj(X509_getm_notBefore(certificate),
                    static_cast<long>(options.not_before.count()));
    X509_gmtime_adj(X509_getm_notAfter(certificate), static_cast<long>(options.not_after.count()));
    X509_set_pubkey(certificate, made.key.get());
    X509_NAME* subject = X509_get_subject_name(certificate);
    X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                               reinterpret_cast<const unsigned char*>(common_name.c_str()), -1, -1,
                               0);
    X509* issuer_certificate = issuer != nullptr ? issuer->certificate.get() : certificate;
    X509_set_issuer_name(certificate, X509_get_subject_name(issuer_certificate));

    X509V3_CTX context;
    X509V3_set_ctx(&context, issuer_certificate, certificate, nullptr, nullptr, 0);
    add_extension(certificate, &context, NID_subject_key_identifier, "hash");
    if (ca) {
        add_extension(certificate, &context, NID_basic_constraints, "critical,CA:TRUE");
        add_extension(certificate, &context, NID_key_usage, "critical,keyCertSign,cRLSign");
    } else {
        add_extension(certificate, &context, NID_authority_key_identifier, "keyid");
        add_extension(certificate, &context, NID_basic_constraints, "critical,CA:FALSE");
        add_extension(certificate, &context, NID_key_usage, "critical,digitalSignature");
        add_extension(certificate, &context, NID_ext_key_usage, "serverAuth");
        std::string names;
        for (const std::string& dns : options.dns_names) {
            names += (names.empty() ? "DNS:" : ",DNS:") + dns;
        }
        for (const std::string& ip : options.ip_addresses) {
            names += (names.empty() ? "IP:" : ",IP:") + ip;
        }
        if (!names.empty()) {
            add_extension(certificate, &context, NID_subject_alt_name, names);
        }
    }
    EVP_PKEY* signer = issuer != nullptr ? issuer->key.get() : made.key.get();
    DEGITX_CHECK(X509_sign(certificate, signer, EVP_sha256()) > 0);
    return made;
}

Issued encode(const Made& made) {
    Issued issued;
    const BioPtr certificate{BIO_new(BIO_s_mem())};
    PEM_write_bio_X509(certificate.get(), made.certificate.get());
    issued.certificate_pem = drain(certificate.get());
    const BioPtr key{BIO_new(BIO_s_mem())};
    PEM_write_bio_PrivateKey(key.get(), made.key.get(), nullptr, nullptr, 0, nullptr, nullptr);
    issued.key_pem = drain(key.get());
    unsigned char* der = nullptr;
    const int size = i2d_X509(made.certificate.get(), &der);
    issued.der.assign(reinterpret_cast<const char*>(der), static_cast<std::size_t>(size));
    OPENSSL_free(der);
    return issued;
}

Made decode(const Issued& issued) {
    const BioPtr certificate{BIO_new_mem_buf(issued.certificate_pem.data(),
                                             static_cast<int>(issued.certificate_pem.size()))};
    const BioPtr key{
        BIO_new_mem_buf(issued.key_pem.data(), static_cast<int>(issued.key_pem.size()))};
    return Made{X509Ptr{PEM_read_bio_X509(certificate.get(), nullptr, nullptr, nullptr)},
                KeyPtr{PEM_read_bio_PrivateKey(key.get(), nullptr, nullptr, nullptr)}};
}

} // namespace

Issued make_ca(const std::string& common_name) {
    return encode(
        make(common_name, nullptr, true, LeafOptions{.not_after = std::chrono::hours{48}}));
}

Issued make_leaf(const Issued& ca, const LeafOptions& options) {
    const Made issuer = decode(ca);
    const std::string name = options.dns_names.empty() ? "leaf" : options.dns_names.front();
    return encode(make(name, &issuer, false, options));
}

} // namespace degitx::tls::test
