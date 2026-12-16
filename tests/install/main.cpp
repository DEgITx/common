// Built by the install.consumer test against the installed package (tests/install/CMakeLists.txt).
// Each call reaches a component whose library needs more than itself to link: the platform
// libraries of net, and OpenSSL and zlib when the package was built with them.
#include <degitx/config.hpp>
#include <degitx/core/version.hpp>
#include <degitx/crypto/sha256.hpp>
#include <degitx/json/parse.hpp>
#include <degitx/net/interfaces.hpp>
#if DEGITX_HAS_TLS
#include <degitx/tls/context.hpp>
#endif
#if DEGITX_HAS_COMPRESS
#include <degitx/compress/compress.hpp>
#endif

#include <cstddef>
#include <cstdio>

namespace {

int fail(const char* what) {
    std::fprintf(stderr, "install consumer: %s\n", what);
    return 1;
}

} // namespace

int main() {
    if (degitx::kVersion != degitx::library_version()) {
        return fail("headers and library come from different builds");
    }

    degitx::crypto::Sha256 sha;
    sha.update("abc");
    if (sha.finish()[0] != std::byte{0xba}) {
        return fail("SHA-256 of \"abc\"");
    }

    if (!degitx::json::parse(R"({"answer": 42})").has_value()) {
        return fail("json::parse");
    }

    if (!degitx::net::network_interfaces().has_value()) {
        return fail("net::network_interfaces");
    }

#if DEGITX_HAS_TLS
    // Only the link matters here: a host without system roots legitimately fails this call.
    [[maybe_unused]] auto context = degitx::tls::Context::client();
#endif

#if DEGITX_HAS_COMPRESS
    auto packed = degitx::compress::compress("hello, hello, hello");
    if (!packed.has_value()) {
        return fail("compress::compress");
    }
    auto unpacked = degitx::compress::decompress(*packed);
    if (!unpacked.has_value() || *unpacked != "hello, hello, hello") {
        return fail("compress::decompress");
    }
#endif

    std::puts("degitx install consumer: ok");
    return 0;
}
