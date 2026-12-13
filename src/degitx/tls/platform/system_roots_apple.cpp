// macOS: the system anchor certificates of the Security framework. iOS has no API that lists
// them; it needs verification through SecTrust, which is not implemented yet.

#include <degitx/tls/platform/system_roots.hpp>

#include <TargetConditionals.h>

#if TARGET_OS_OSX
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

#include <cstddef>
#include <span>

namespace degitx::tls::detail {

Status add_system_roots(TrustStore& store) {
#if TARGET_OS_OSX
    CFArrayRef anchors = nullptr;
    if (const OSStatus status = ::SecTrustCopyAnchorCertificates(&anchors);
        status != errSecSuccess || anchors == nullptr) {
        return Error{Errc::not_found, "reading the system anchor certificates failed"};
    }
    const CFIndex count = ::CFArrayGetCount(anchors);
    for (CFIndex i = 0; i < count; ++i) {
        // CoreFoundation arrays hold untyped const pointers; these are certificates.
        auto certificate =
            static_cast<SecCertificateRef>(const_cast<void*>(::CFArrayGetValueAtIndex(anchors, i)));
        CFDataRef der = ::SecCertificateCopyData(certificate);
        if (der == nullptr) {
            continue;
        }
        const std::span<const std::byte> bytes = std::as_bytes(
            std::span{::CFDataGetBytePtr(der), static_cast<std::size_t>(::CFDataGetLength(der))});
        (void)store.add_der(bytes); // skip what OpenSSL cannot read
        ::CFRelease(der);
    }
    ::CFRelease(anchors);
    return {};
#else
    (void)store;
    return Error{Errc::unsupported, "system root certificates are not available on iOS yet"};
#endif
}

} // namespace degitx::tls::detail
