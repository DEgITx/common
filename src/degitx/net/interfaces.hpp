#pragma once

// The local network interfaces and their addresses.
//
//   DEGITX_TRY_ASSIGN(std::vector<net::NetworkInterface> interfaces, net::network_interfaces());
//   for (const auto& nic : interfaces) {
//       if (nic.up && !nic.loopback) { ... nic.addresses ... }
//   }
//
// A snapshot: getifaddrs on POSIX, GetAdaptersAddresses on Windows. Interfaces without an IP
// address are included (with no addresses). IPv6 link-local addresses carry the interface index
// as their scope. Blocking but fast (no network traffic); may be called from any thread.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/ip_address.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace degitx::net {

struct InterfaceAddress {
    IpAddress address;
    // The length of the network prefix (24 for a /24, 64 for a usual IPv6 subnet).
    std::uint8_t prefix_length = 0;
};

struct NetworkInterface {
    // The system name ("eth0", "en0"; on Windows the friendly name, "Ethernet").
    std::string name;
    // The interface index (if_nametoindex; IfIndex on Windows), 0 if unknown.
    std::uint32_t index = 0;
    bool up = false;
    bool loopback = false;
    bool multicast = false;
    std::vector<InterfaceAddress> addresses;
};

[[nodiscard]] DEGITX_API Result<std::vector<NetworkInterface>> network_interfaces();

} // namespace degitx::net
