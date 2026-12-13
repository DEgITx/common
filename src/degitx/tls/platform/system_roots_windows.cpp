// Windows: the ROOT system store.

#include <degitx/tls/platform/system_roots.hpp>

// Order matters (wincrypt needs windows first): keep clang-format from sorting.
// clang-format off
#include <windows.h>
#include <wincrypt.h>
// clang-format on

#include <cstddef>
#include <span>

namespace degitx::tls::detail {

Status add_system_roots(TrustStore& store) {
    HCERTSTORE system = ::CertOpenSystemStoreW(0, L"ROOT");
    if (system == nullptr) {
        return Error::from_win32(::GetLastError())
            .with_context("opening the ROOT certificate store");
    }
    for (PCCERT_CONTEXT certificate = ::CertEnumCertificatesInStore(system, nullptr);
         certificate != nullptr; certificate = ::CertEnumCertificatesInStore(system, certificate)) {
        if ((certificate->dwCertEncodingType & X509_ASN_ENCODING) == 0) {
            continue;
        }
        // An expired root cannot anchor a valid chain, and OpenSSL might pick it over a
        // renewed root with the same name.
        if (::CertVerifyTimeValidity(nullptr, certificate->pCertInfo) != 0) {
            continue;
        }
        const std::span<const std::byte> der =
            std::as_bytes(std::span{certificate->pbCertEncoded, certificate->cbCertEncoded});
        (void)store.add_der(der); // skip what OpenSSL cannot read
    }
    ::CertCloseStore(system, 0);
    return {};
}

} // namespace degitx::tls::detail
