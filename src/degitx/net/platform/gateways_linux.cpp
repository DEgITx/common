// The default routes on Linux and Android, from an rtnetlink dump (rtnetlink(7)). Not
// /proc/net/route: it lists only the IPv4 routes of the main table, and Android closes it to
// applications.

#include <degitx/net/interfaces.hpp>
#include <degitx/net/platform/gateways.hpp>
#include <degitx/net/platform/native.hpp>
#include <degitx/sys/file.hpp>

#include <linux/netlink.h>
#include <linux/rtnetlink.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <concepts>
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

// The struct at the start of `bytes`, copied out: the kernel aligns messages to 4 bytes only.
template <class T>
std::optional<T> read_struct(Bytes bytes) noexcept {
    if (bytes.size() < sizeof(T)) {
        return std::nullopt;
    }
    T value{};
    std::memcpy(&value, bytes.data(), sizeof(T));
    return value;
}

// `bytes` past a record of `length` bytes and the padding that follows it.
Bytes after(Bytes bytes, std::size_t length) noexcept {
    const std::size_t padded = (length + 3) & ~std::size_t{3};
    return bytes.subspan(std::min(padded, bytes.size()));
}

// Calls visit(type, value) for each attribute.
template <std::invocable<unsigned, Bytes> Visit>
void for_each_attribute(Bytes attributes, Visit visit) {
    while (const auto header = read_struct<rtattr>(attributes)) {
        if (header->rta_len < sizeof(rtattr) || header->rta_len > attributes.size()) {
            return;
        }
        visit(header->rta_type,
              attributes.subspan(sizeof(rtattr), header->rta_len - sizeof(rtattr)));
        attributes = after(attributes, header->rta_len);
    }
}

void add_gateway(std::vector<detail::GatewayRoute>& routes, std::uint32_t metric, Bytes bytes,
                 int interface) {
    const Result<IpAddress> address = IpAddress::from_bytes(bytes);
    if (!address || address->is_unspecified()) {
        return;
    }
    IpAddress gateway = *address;
    if (gateway.is_v6() && gateway.is_link_local()) {
        std::array<std::uint8_t, 16> raw{};
        std::memcpy(raw.data(), bytes.data(), raw.size());
        gateway = IpAddress::v6(raw, static_cast<std::uint32_t>(interface));
    }
    routes.push_back(detail::GatewayRoute{.metric = metric, .gateway = gateway});
}

// The gateways of one RTM_NEWROUTE message, if it is a default route.
void read_route(Bytes message, std::vector<detail::GatewayRoute>& routes) {
    const auto route = read_struct<rtmsg>(message);
    if (!route || route->rtm_dst_len != 0 || route->rtm_type != RTN_UNICAST) {
        return;
    }
    std::uint32_t metric = 0;
    int interface = 0;
    Bytes gateway;
    Bytes next_hops; // of a route that spreads over several
    for_each_attribute(after(message, sizeof(rtmsg)), [&](unsigned type, Bytes value) {
        if (type == RTA_GATEWAY) {
            gateway = value;
        } else if (type == RTA_MULTIPATH) {
            next_hops = value;
        } else if (type == RTA_PRIORITY) {
            metric = read_struct<std::uint32_t>(value).value_or(0);
        } else if (type == RTA_OIF) {
            interface = read_struct<int>(value).value_or(0);
        }
    });
    if (!gateway.empty()) {
        add_gateway(routes, metric, gateway, interface);
    }
    while (const auto hop = read_struct<rtnexthop>(next_hops)) {
        if (hop->rtnh_len < sizeof(rtnexthop) || hop->rtnh_len > next_hops.size()) {
            return;
        }
        for_each_attribute(next_hops.subspan(sizeof(rtnexthop), hop->rtnh_len - sizeof(rtnexthop)),
                           [&](unsigned type, Bytes value) {
                               if (type == RTA_GATEWAY) {
                                   add_gateway(routes, metric, value, hop->rtnh_ifindex);
                               }
                           });
        next_hops = after(next_hops, hop->rtnh_len);
    }
}

// Reads the messages of one datagram; true at the end of the dump.
Result<bool> read_messages(Bytes messages, std::vector<detail::GatewayRoute>& routes) {
    while (const auto header = read_struct<nlmsghdr>(messages)) {
        if (header->nlmsg_len < sizeof(nlmsghdr) || header->nlmsg_len > messages.size()) {
            return Error{Errc::io_error, "reading the routing table: malformed netlink message"};
        }
        const Bytes body = messages.subspan(sizeof(nlmsghdr), header->nlmsg_len - sizeof(nlmsghdr));
        if (header->nlmsg_type == NLMSG_DONE) {
            return true;
        }
        if (header->nlmsg_type == NLMSG_ERROR) {
            const auto error = read_struct<int>(body); // a negative errno
            return Error::from_errno(error ? -*error : EIO)
                .with_context("reading the routing table");
        }
        if (header->nlmsg_type == RTM_NEWROUTE) {
            read_route(body, routes);
        }
        messages = after(messages, header->nlmsg_len);
    }
    return false;
}

struct DumpRequest {
    nlmsghdr header;
    rtmsg route;
};

} // namespace

Result<std::vector<IpAddress>> default_gateways() {
    const int fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0) {
        return Error::from_errno(errno).with_context("opening a netlink socket");
    }
    const sys::File socket = sys::File::adopt(static_cast<sys::NativeHandle>(fd)); // closes it

    DumpRequest request{};
    request.header.nlmsg_len = sizeof(request);
    request.header.nlmsg_type = RTM_GETROUTE;
    request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    request.route.rtm_family = AF_UNSPEC;
    sockaddr_nl kernel{};
    kernel.nl_family = AF_NETLINK;
    if (::sendto(fd, &request, sizeof(request), 0, reinterpret_cast<const sockaddr*>(&kernel),
                 sizeof(kernel)) < 0) {
        return Error::from_errno(errno).with_context("asking for the routing table");
    }

    // The kernel fits a dump into datagrams of at most 32 KiB, and answers while it is being read:
    // there is nothing to wait for.
    std::vector<std::byte> buffer(std::size_t{32} * 1024);
    std::vector<detail::GatewayRoute> routes;
    for (bool done = false; !done;) {
        const ssize_t count = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Error::from_errno(errno).with_context("reading the routing table");
        }
        DEGITX_TRY_ASSIGN(
            done, read_messages(Bytes(buffer).first(static_cast<std::size_t>(count)), routes));
    }

    return detail::preferred_gateways(std::move(routes));
}

} // namespace degitx::net
