#pragma once

// Private: loading the operating system's root certificates (platform/system_roots_*.cpp).

#include <degitx/core/result.hpp>
#include <degitx/tls/trust_store.hpp>

namespace degitx::tls::detail {

// Adds the system's roots to `store`. Unreadable individual certificates are skipped; an error
// means the system store itself could not be read.
[[nodiscard]] Status add_system_roots(TrustStore& store);

} // namespace degitx::tls::detail
