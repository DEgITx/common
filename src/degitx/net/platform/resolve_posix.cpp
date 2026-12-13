// getaddrinfo on Linux, Android and Apple platforms.

#include <degitx/net/platform/native.hpp>
#include <degitx/net/platform/socket_api.hpp>

#include <netdb.h>

#include <cerrno>
#include <format>
#include <memory>

namespace degitx::net::detail {
namespace {

[[nodiscard]] Errc errc_from_gai(int code) noexcept {
    switch (code) {
    case EAI_NONAME:
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
    case EAI_NODATA:
#endif
#if defined(EAI_ADDRFAMILY)
    case EAI_ADDRFAMILY:
#endif
        return Errc::not_found;
    case EAI_MEMORY:
        return Errc::resource_exhausted;
    case EAI_FAMILY:
    case EAI_SERVICE:
    case EAI_SOCKTYPE:
    case EAI_BADFLAGS:
        return Errc::invalid_argument;
    default: // EAI_AGAIN, EAI_FAIL, ...
        return Errc::io_error;
    }
}

struct FreeAddrInfo {
    void operator()(addrinfo* list) const noexcept { ::freeaddrinfo(list); }
};

} // namespace

Result<std::vector<IpAddress>> os_resolve(const std::string& host, std::optional<IpFamily> family) {
    addrinfo hints{};
    hints.ai_family = family ? native_family(*family) : AF_UNSPEC;
    // One entry per address instead of one per socket type. No AI_ADDRCONFIG: it hides
    // "localhost" on hosts without a configured address, and connect() copes with an unusable
    // family by moving on.
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    const int code = ::getaddrinfo(host.c_str(), nullptr, &hints, &list);
    const std::unique_ptr<addrinfo, FreeAddrInfo> owner(list);
    if (code != 0) {
        if (code == EAI_SYSTEM) {
            return Error::from_errno(errno).with_context(std::format("resolving '{}'", host));
        }
        return Error(errc_from_gai(code),
                     std::format("resolving '{}': {}", host, ::gai_strerror(code)));
    }
    std::vector<IpAddress> addresses;
    for (const addrinfo* entry = list; entry != nullptr; entry = entry->ai_next) {
        if (const auto endpoint =
                from_sockaddr(entry->ai_addr, static_cast<std::size_t>(entry->ai_addrlen))) {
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
