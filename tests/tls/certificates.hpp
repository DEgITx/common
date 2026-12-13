#pragma once

// Test certificates, made at run time with OpenSSL: a CA and leaves it signs (P-256, SHA-256).
// Nothing is stored in the repository, so nothing expires there.

#include <chrono>
#include <string>
#include <vector>

namespace degitx::tls::test {

struct Issued {
    std::string certificate_pem;
    std::string key_pem;
    std::string der; // the certificate, DER
};

[[nodiscard]] Issued make_ca(const std::string& common_name);

struct LeafOptions {
    std::vector<std::string> dns_names = {};
    std::vector<std::string> ip_addresses = {};
    // Validity relative to now.
    std::chrono::seconds not_before = std::chrono::hours{-1};
    std::chrono::seconds not_after = std::chrono::hours{24};
};

// A server certificate for `options`' names, signed by `ca`.
[[nodiscard]] Issued make_leaf(const Issued& ca, const LeafOptions& options);

} // namespace degitx::tls::test
