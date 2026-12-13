// IpAddress, Endpoint and split_host_port on untrusted text: whatever parses formats back to text
// that parses to the same value, and (with glibc) addresses parse exactly when inet_pton accepts
// them.

#include <degitx/core/assert.hpp>
#include <degitx/net/endpoint.hpp>
#include <degitx/net/ip_address.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#if defined(__GLIBC__)
#include <arpa/inet.h>

#include <array>
#include <cstring>
#endif

namespace {

using degitx::net::Endpoint;
using degitx::net::IpAddress;

void check_address(std::string_view text) {
    const degitx::Result<IpAddress> address = IpAddress::parse(text);
    if (address) {
        const std::string formatted = address->to_string();
        const degitx::Result<IpAddress> again = IpAddress::parse(formatted);
        DEGITX_CHECK_MSG(again.has_value() && *again == *address, "'{}' does not round-trip",
                         formatted);
        DEGITX_CHECK(again->to_string() == formatted);
        DEGITX_CHECK(address->unmapped().to_v6().unmapped() == address->unmapped());
    }
#if defined(__GLIBC__)
    // inet_pton knows no zones and stops at a NUL.
    if (text.find('%') != std::string_view::npos || text.find('\0') != std::string_view::npos) {
        return;
    }
    const std::string terminated(text);
    const bool v6 = text.find(':') != std::string_view::npos;
    std::array<unsigned char, 16> bytes{};
    const bool accepted =
        ::inet_pton(v6 ? AF_INET6 : AF_INET, terminated.c_str(), bytes.data()) == 1;
    DEGITX_CHECK_MSG(accepted == address.has_value(), "'{}': inet_pton {}, parse {}", terminated,
                     accepted, address.has_value());
    if (accepted) {
        DEGITX_CHECK(address->is_v6() == v6);
        DEGITX_CHECK(std::memcmp(address->bytes().data(), bytes.data(), address->size()) == 0);
    }
#endif
}

void check_endpoint(std::string_view text) {
    const degitx::Result<Endpoint> endpoint = Endpoint::parse(text);
    const degitx::Result<degitx::net::HostPort> split = degitx::net::split_host_port(text);
    if (endpoint) {
        const std::string formatted = endpoint->to_string();
        DEGITX_CHECK_MSG(formatted == text || Endpoint::parse(formatted).value() == *endpoint,
                         "'{}' does not round-trip", formatted);
        // Every endpoint is also a host and port.
        DEGITX_CHECK(split.has_value() && split->port == endpoint->port);
        DEGITX_CHECK(IpAddress::parse(split->host).value() == endpoint->address);
    }
    if (split) {
        DEGITX_CHECK(!split->host.empty());
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    check_address(text);
    check_endpoint(text);
    return 0;
}
