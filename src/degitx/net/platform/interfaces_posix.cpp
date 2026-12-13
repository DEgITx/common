// getifaddrs on Linux, Android (API 24+) and Apple platforms.

#include <degitx/net/interfaces.hpp>
#include <degitx/net/platform/native.hpp>

#include <ifaddrs.h>
#include <net/if.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string_view>

namespace degitx::net {
namespace {

struct FreeIfAddrs {
    void operator()(ifaddrs* list) const noexcept { ::freeifaddrs(list); }
};

// The prefix length of a netmask for an address of `family`: its one bits. BSD netmasks may be
// shorter than their sockaddr type (sa_len counts only the significant bytes) and may carry no
// family, so the address's family decides and missing bytes are zero.
[[nodiscard]] std::uint8_t prefix_length(const sockaddr* netmask, int family) noexcept {
    if (netmask == nullptr) {
        return 0;
    }
    std::size_t size = 0;
    std::size_t offset = 0;
    std::size_t length = 0;
    if (family == AF_INET) {
        size = sizeof(sockaddr_in);
        offset = offsetof(sockaddr_in, sin_addr);
        length = 4;
    } else if (family == AF_INET6) {
        size = sizeof(sockaddr_in6);
        offset = offsetof(sockaddr_in6, sin6_addr);
        length = 16;
    } else {
        return 0;
    }
#if defined(__APPLE__)
    size = std::min<std::size_t>(size, netmask->sa_len);
#endif
    std::array<unsigned char, sizeof(sockaddr_in6)> bytes{};
    std::memcpy(bytes.data(), netmask, size);
    unsigned bits = 0;
    for (std::size_t i = offset; i < offset + length; ++i) {
        bits += static_cast<unsigned>(std::popcount(static_cast<unsigned>(bytes[i])));
    }
    return static_cast<std::uint8_t>(bits);
}

} // namespace

Result<std::vector<NetworkInterface>> network_interfaces() {
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return Error::from_errno(errno).with_context("getifaddrs");
    }
    const std::unique_ptr<ifaddrs, FreeIfAddrs> owner(list);
    std::vector<NetworkInterface> interfaces;
    for (const ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next) {
        if (entry->ifa_name == nullptr) {
            continue;
        }
        const std::string_view name(entry->ifa_name);
        NetworkInterface* nic = nullptr;
        for (NetworkInterface& known : interfaces) {
            if (known.name == name) {
                nic = &known;
                break;
            }
        }
        if (nic == nullptr) {
            NetworkInterface added;
            added.name = std::string(name);
            added.index = ::if_nametoindex(entry->ifa_name);
            added.up = (entry->ifa_flags & IFF_UP) != 0;
            added.loopback = (entry->ifa_flags & IFF_LOOPBACK) != 0;
            added.multicast = (entry->ifa_flags & IFF_MULTICAST) != 0;
            interfaces.push_back(std::move(added));
            nic = &interfaces.back();
        }
        const sockaddr* address = entry->ifa_addr;
        if (address == nullptr) {
            continue;
        }
        std::size_t size = 0;
        if (address->sa_family == AF_INET) {
            size = sizeof(sockaddr_in);
        } else if (address->sa_family == AF_INET6) {
            size = sizeof(sockaddr_in6);
        }
        if (const auto endpoint = detail::from_sockaddr(address, size)) {
            nic->addresses.push_back(InterfaceAddress{
                .address = endpoint->address,
                .prefix_length = prefix_length(entry->ifa_netmask, address->sa_family)});
        }
    }
    return interfaces;
}

} // namespace degitx::net
