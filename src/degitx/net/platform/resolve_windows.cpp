// GetAddrInfoW: Unicode host names (getaddrinfo would read them in the ANSI code page).

#include <degitx/core/utf16.hpp>
#include <degitx/net/platform/native.hpp>
#include <degitx/net/platform/socket_api.hpp>

#include <format>
#include <memory>

namespace degitx::net::detail {
namespace {

struct FreeAddrInfo {
    void operator()(ADDRINFOW* list) const noexcept { ::FreeAddrInfoW(list); }
};

} // namespace

Result<std::vector<IpAddress>> os_resolve(const std::string& host, std::optional<IpFamily> family) {
    DEGITX_TRY(init_sockets());
    Result<std::u16string> wide = utf8_to_utf16(host);
    if (!wide) {
        return std::move(wide).error().with_context(std::format("resolving '{}'", host));
    }
    ADDRINFOW hints{};
    hints.ai_family = family ? native_family(*family) : AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM; // one entry per address; no AI_ADDRCONFIG (see POSIX)
    ADDRINFOW* list = nullptr;
    const int code =
        ::GetAddrInfoW(reinterpret_cast<const wchar_t*>(wide->c_str()), nullptr, &hints, &list);
    const std::unique_ptr<ADDRINFOW, FreeAddrInfo> owner(list);
    if (code != 0) {
        Errc category = errc_from_win32(static_cast<std::uint32_t>(code));
        if (code == WSAHOST_NOT_FOUND || code == WSANO_DATA || code == WSANO_RECOVERY) {
            category = code == WSANO_RECOVERY ? Errc::io_error : Errc::not_found;
        } else if (code == WSATRY_AGAIN) {
            category = Errc::io_error;
        }
        return Error(category, ErrorDomain::win32, code)
            .with_context(std::format("resolving '{}'", host));
    }
    std::vector<IpAddress> addresses;
    for (const ADDRINFOW* entry = list; entry != nullptr; entry = entry->ai_next) {
        if (const auto endpoint = from_sockaddr(entry->ai_addr, entry->ai_addrlen)) {
            addresses.push_back(endpoint->address);
        }
    }
    remove_duplicates(addresses);
    if (addresses.empty()) {
        return Error(Errc::not_found, std::format("resolving '{}': no IP addresses", host));
    }
    return addresses;
}

} // namespace degitx::net::detail
