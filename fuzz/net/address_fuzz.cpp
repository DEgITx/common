// IpAddress, Address and split_host_port on untrusted text: whatever parses formats back to text
// that parses to the same value, and (with glibc) addresses parse exactly when inet_pton accepts
// them.

#include <degitx/core/assert.hpp>
#include <degitx/net/address.hpp>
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

using degitx::net::Address;
using degitx::net::IpAddress;

void check_ip(std::string_view text) {
    const degitx::Result<IpAddress> ip = IpAddress::parse(text);
    if (ip) {
        const std::string formatted = ip->to_string();
        const degitx::Result<IpAddress> again = IpAddress::parse(formatted);
        DEGITX_CHECK_MSG(again.has_value() && *again == *ip, "'{}' does not round-trip", formatted);
        DEGITX_CHECK(again->to_string() == formatted);
        DEGITX_CHECK(ip->unmapped().to_v6().unmapped() == ip->unmapped());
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
    DEGITX_CHECK_MSG(accepted == ip.has_value(), "'{}': inet_pton {}, parse {}", terminated,
                     accepted, ip.has_value());
    if (accepted) {
        DEGITX_CHECK(ip->is_v6() == v6);
        DEGITX_CHECK(std::memcmp(ip->bytes().data(), bytes.data(), ip->size()) == 0);
    }
#endif
}

void check_address(std::string_view text) {
    const degitx::Result<Address> address = Address::parse(text);
    const degitx::Result<degitx::net::HostPort> split = degitx::net::split_host_port(text);
    if (address) {
        const std::string formatted = address->to_string();
        DEGITX_CHECK_MSG(formatted == text || Address::parse(formatted).value() == *address,
                         "'{}' does not round-trip", formatted);
        // Every address is also a host and port.
        DEGITX_CHECK(split.has_value() && split->port == address->port);
        DEGITX_CHECK(IpAddress::parse(split->host).value() == address->ip);
    }
    if (split) {
        DEGITX_CHECK(!split->host.empty());
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    check_ip(text);
    check_address(text);
    return 0;
}
