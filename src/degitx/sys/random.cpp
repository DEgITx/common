#include <degitx/sys/random.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace degitx::sys {

std::uint64_t secure_random_u64() {
    std::array<std::byte, sizeof(std::uint64_t)> bytes{};
    secure_random(bytes);
    std::uint64_t value = 0;
    std::memcpy(&value, bytes.data(), sizeof(value));
    return value;
}

} // namespace degitx::sys
