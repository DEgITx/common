// BitSet::from_bytes on untrusted wire bytes: no crash on any input; an accepted bitfield
// writes back to exactly the bytes it was read from, and its bits agree with those bytes.
//
// Input: byte 0 picks the bit order (bit 0) and how many bits of the last byte are spare
// (bits 1-3), so most inputs have a valid length and reach the parser's checks; the rest is the
// wire form.

#include <degitx/core/assert.hpp>
#include <degitx/core/bit_set.hpp>

#include <fuzz_target.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const auto order =
        (data[0] & 1U) != 0 ? degitx::BitOrder::msb_first : degitx::BitOrder::lsb_first;
    const std::size_t spare = (data[0] >> 1U) & 7U;
    const auto wire = std::as_bytes(std::span(data + 1, size - 1));
    const std::uint64_t bits = wire.size() * 8 >= spare ? wire.size() * 8 - spare : 0;

    // Also a length that cannot match, to exercise the length check.
    DEGITX_CHECK(!degitx::BitSet::from_bytes(wire, bits + 8, order).has_value());

    const auto parsed = degitx::BitSet::from_bytes(wire, bits, order);
    if (!parsed) {
        return 0;
    }
    DEGITX_CHECK(parsed->size() == bits);
    const std::vector<std::byte> written = parsed->to_bytes(order);
    DEGITX_CHECK(std::equal(written.begin(), written.end(), wire.begin(), wire.end()));
    std::size_t counted = 0;
    for (std::size_t i = 0; i < parsed->size(); ++i) {
        const auto byte = static_cast<std::uint8_t>(wire[i / 8]);
        const unsigned mask =
            order == degitx::BitOrder::msb_first ? 0x80U >> (i % 8) : 1U << (i % 8);
        DEGITX_CHECK(parsed->test(i) == ((byte & mask) != 0));
        counted += parsed->test(i) ? 1U : 0U;
    }
    DEGITX_CHECK(parsed->count() == counted);
    const std::size_t first_unset = parsed->find_first_unset();
    DEGITX_CHECK(first_unset == degitx::BitSet::npos || !parsed->test(first_unset));
    return 0;
}
