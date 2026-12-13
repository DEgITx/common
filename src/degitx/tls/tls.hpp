#pragma once

// degitx::tls: TLS 1.2/1.3 clients and servers over any net::Stream, with the operating system's
// root certificates. Built only with DEGITX_WITH_OPENSSL (DEGITX_HAS_TLS in <degitx/config.hpp>).
// See docs/components/tls.md.

#include <degitx/tls/context.hpp>
#include <degitx/tls/stream.hpp>
#include <degitx/tls/trust_store.hpp>
