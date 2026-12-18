// The default routes on macOS, from the routing table sysctl (route(4)). The iOS SDK has no
// <net/route.h>, so there is nothing to read the table with there.

#include <degitx/net/interfaces.hpp>
#include <degitx/net/platform/gateways.hpp>
#include <degitx/net/platform/native.hpp>

#include <TargetConditionals.h>

#if TARGET_OS_OSX

#include <net/route.h>
#include <sys/sysctl.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace degitx::net {
namespace {

using Bytes = std::span<const std::byte>;

// The address of a sockaddr in a routing message. Trailing zero bytes may be left out (sa_len is
// what is there), and the kernel keeps the zone of a link-local address in its second group.
std::optional<IpAddress> read_address(Bytes bytes) noexcept {
    if (bytes.size() < 2) {
        return std::nullopt;
    }
    sockaddr_storage storage{};
    std::memcpy(&storage, bytes.data(), std::min(bytes.size(), sizeof(storage)));
    const auto address =
        detail::from_sockaddr(reinterpret_cast<const sockaddr*>(&storage), sizeof(storage));
    if (!address) {
        return std::nullopt;
    }
    if (address->ip.is_v6() && address->ip.is_link_local()) {
        std::array<std::uint8_t, 16> raw{};
        std::memcpy(raw.data(), address->ip.bytes().data(), raw.size());
        const auto zone = (static_cast<std::uint32_t>(raw[2]) << 8U) | raw[3];
        raw[2] = 0;
        raw[3] = 0;
        return IpAddress::v6(raw, zone != 0 ? zone : address->ip.scope_id());
    }
    return address->ip;
}

// The gateway of one message, if it is a default route: to 0.0.0.0 or ::, with an empty netmask
// (a VPN likes to add 0.0.0.0/1, whose destination is all zeros too).
void read_route(Bytes message, std::vector<detail::GatewayRoute>& routes) {
    rt_msghdr header{};
    if (message.size() < sizeof(header)) {
        return;
    }
    std::memcpy(&header, message.data(), sizeof(header));
    constexpr int kNeeded = RTA_DST | RTA_GATEWAY;
    if ((header.rtm_flags & RTF_GATEWAY) == 0 || (header.rtm_addrs & kNeeded) != kNeeded) {
        return;
    }
    std::optional<IpAddress> destination;
    std::optional<IpAddress> gateway;
    bool whole_internet = true;
    Bytes addresses = message.subspan(sizeof(header));
    // The addresses follow in the order of their bits in rtm_addrs.
    for (int bit = 1; bit <= RTA_NETMASK && !addresses.empty(); bit <<= 1) {
        if ((header.rtm_addrs & bit) == 0) {
            continue;
        }
        const std::size_t length =
            std::min(std::to_integer<std::size_t>(addresses.front()), addresses.size()); // sa_len
        const Bytes address = addresses.first(length);
        if (bit == RTA_DST) {
            destination = read_address(address);
        } else if (bit == RTA_GATEWAY) {
            gateway = read_address(address);
        } else if (bit == RTA_NETMASK && length > 2) {
            // Past the length and the family, which a netmask may leave unset.
            whole_internet = std::ranges::all_of(address.subspan(2),
                                                 [](std::byte b) { return b == std::byte{0}; });
        }
        // Padded to 4 bytes; an empty one still takes 4.
        const std::size_t padded = length == 0 ? 4 : (length + 3) & ~std::size_t{3};
        addresses = addresses.subspan(std::min(padded, addresses.size()));
    }
    if (whole_internet && destination && destination->is_unspecified() && gateway &&
        !gateway->is_unspecified()) {
        routes.push_back(detail::GatewayRoute{
            // Scoped routes are those of the interfaces besides the primary one.
            .metric = (header.rtm_flags & RTF_IFSCOPE) != 0 ? 1U : 0U,
            .gateway = *gateway});
    }
}

} // namespace

Result<std::vector<IpAddress>> default_gateways() {
    std::array<int, 6> query = {CTL_NET, PF_ROUTE, 0, AF_UNSPEC, NET_RT_FLAGS, RTF_GATEWAY};
    std::vector<std::byte> table;
    std::size_t size = 0;
    // The table may grow between the two calls: retry.
    for (int attempt = 0;; ++attempt) {
        if (::sysctl(query.data(), query.size(), nullptr, &size, nullptr, 0) != 0) {
            return Error::from_errno(errno).with_context("reading the routing table");
        }
        size += size / 4;
        table.resize(size);
        if (::sysctl(query.data(), query.size(), table.data(), &size, nullptr, 0) == 0) {
            break;
        }
        if (errno != ENOMEM || attempt == 3) {
            return Error::from_errno(errno).with_context("reading the routing table");
        }
    }

    std::vector<detail::GatewayRoute> routes;
    Bytes messages = Bytes(table).first(size);
    while (messages.size() >= sizeof(std::uint16_t)) {
        std::uint16_t length = 0; // rtm_msglen, the first field
        std::memcpy(&length, messages.data(), sizeof(length));
        if (length == 0 || length > messages.size()) {
            break;
        }
        read_route(messages.first(length), routes);
        messages = messages.subspan(length);
    }
    return detail::preferred_gateways(std::move(routes));
}

} // namespace degitx::net

#else // iOS

namespace degitx::net {

Result<std::vector<IpAddress>> default_gateways() {
    return Error{Errc::unsupported, "the default gateways cannot be read on this platform"};
}

} // namespace degitx::net

#endif
