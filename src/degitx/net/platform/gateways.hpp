#pragma once

// What the platform sources of default_gateways() share. Private to degitx::net.

#include <degitx/net/ip_address.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace degitx::net::detail {

// A default route with a next hop.
struct GatewayRoute {
    std::uint64_t metric = 0; // lower is preferred
    IpAddress gateway;
};

// The gateways in order of preference, each once.
[[nodiscard]] inline std::vector<IpAddress> preferred_gateways(std::vector<GatewayRoute> routes) {
    std::ranges::stable_sort(routes, {}, &GatewayRoute::metric);
    std::vector<IpAddress> gateways;
    for (const GatewayRoute& route : routes) {
        if (std::ranges::find(gateways, route.gateway) == gateways.end()) {
            gateways.push_back(route.gateway);
        }
    }
    return gateways;
}

} // namespace degitx::net::detail
