#pragma once

#include <cstdint>

namespace degitx::async::detail {

// One readiness report of a poller: the registration's token and IoEvents bits.
struct PollEvent {
    std::uint64_t token = 0;
    std::uint8_t events = 0;
};

} // namespace degitx::async::detail
