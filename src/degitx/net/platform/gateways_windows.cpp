// The default routes of the IP forwarding table (GetIpForwardTable2).

#include <degitx/net/interfaces.hpp>
#include <degitx/net/platform/gateways.hpp>
#include <degitx/net/platform/native.hpp>

#include <iphlpapi.h>
#include <netioapi.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace degitx::net {
namespace {

struct FreeTable {
    void operator()(MIB_IPFORWARD_TABLE2* table) const noexcept { ::FreeMibTable(table); }
};

} // namespace

Result<std::vector<IpAddress>> default_gateways() {
    MIB_IPFORWARD_TABLE2* raw = nullptr;
    const NETIO_STATUS status = ::GetIpForwardTable2(AF_UNSPEC, &raw);
    if (status == ERROR_NOT_FOUND) {
        return std::vector<IpAddress>();
    }
    if (status != NO_ERROR) {
        return Error::from_win32(status).with_context("GetIpForwardTable2");
    }
    const std::unique_ptr<MIB_IPFORWARD_TABLE2, FreeTable> table(raw);
    std::vector<detail::GatewayRoute> routes;
    const auto* rows = static_cast<const MIB_IPFORWARD_ROW2*>(table->Table);
    for (const MIB_IPFORWARD_ROW2& row : std::span(rows, table->NumEntries)) {
        if (row.DestinationPrefix.PrefixLength != 0) {
            continue;
        }
        const auto hop = detail::from_sockaddr(reinterpret_cast<const sockaddr*>(&row.NextHop),
                                               sizeof(row.NextHop));
        if (!hop || hop->ip.is_unspecified()) {
            continue; // on-link: there is no router
        }
        MIB_IPINTERFACE_ROW nic{};
        nic.Family = row.NextHop.si_family;
        nic.InterfaceLuid = row.InterfaceLuid;
        if (::GetIpInterfaceEntry(&nic) != NO_ERROR || nic.Connected == FALSE) {
            continue; // the route of an interface that is down stays in the table
        }
        IpAddress gateway = hop->ip;
        if (gateway.is_v6() && gateway.is_link_local()) {
            gateway =
                IpAddress::v6(std::to_array(row.NextHop.Ipv6.sin6_addr.u.Byte), row.InterfaceIndex);
        }
        // Windows compares the sums.
        routes.push_back(detail::GatewayRoute{.metric = std::uint64_t{row.Metric} + nic.Metric,
                                              .gateway = gateway});
    }
    return detail::preferred_gateways(std::move(routes));
}

} // namespace degitx::net
