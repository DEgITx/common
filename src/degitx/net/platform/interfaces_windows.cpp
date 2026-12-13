// GetAdaptersAddresses.

#include <degitx/core/utf16.hpp>
#include <degitx/net/interfaces.hpp>
#include <degitx/net/platform/native.hpp>

#include <iphlpapi.h>

#include <memory>
#include <string_view>

namespace degitx::net {

Result<std::vector<NetworkInterface>> network_interfaces() {
    constexpr ULONG kFlags =
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    // The list grows between the size query and the call when adapters appear: retry.
    ULONG size = 16 * 1024;
    std::unique_ptr<std::byte[]> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 4 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer = std::make_unique_for_overwrite<std::byte[]>(size);
        result =
            ::GetAdaptersAddresses(AF_UNSPEC, kFlags, nullptr,
                                   reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.get()), &size);
    }
    if (result == ERROR_NO_DATA) {
        return std::vector<NetworkInterface>();
    }
    if (result != ERROR_SUCCESS) {
        return Error::from_win32(result).with_context("GetAdaptersAddresses");
    }
    std::vector<NetworkInterface> interfaces;
    for (const auto* adapter = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.get());
         adapter != nullptr; adapter = adapter->Next) {
        NetworkInterface nic;
        if (adapter->FriendlyName != nullptr) {
            nic.name = utf16_to_utf8_lossy(
                std::u16string_view(reinterpret_cast<const char16_t*>(adapter->FriendlyName)));
        }
        nic.index = adapter->IfIndex != 0 ? adapter->IfIndex : adapter->Ipv6IfIndex;
        nic.up = adapter->OperStatus == IfOperStatusUp;
        nic.loopback = adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK;
        nic.multicast = (adapter->Flags & IP_ADAPTER_NO_MULTICAST) == 0;
        for (const IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress;
             unicast != nullptr; unicast = unicast->Next) {
            const SOCKET_ADDRESS& address = unicast->Address;
            if (const auto endpoint = detail::from_sockaddr(
                    address.lpSockaddr, static_cast<std::size_t>(address.iSockaddrLength))) {
                nic.addresses.push_back(InterfaceAddress{
                    .address = endpoint->address,
                    .prefix_length = static_cast<std::uint8_t>(unicast->OnLinkPrefixLength)});
            }
        }
        interfaces.push_back(std::move(nic));
    }
    return interfaces;
}

} // namespace degitx::net
