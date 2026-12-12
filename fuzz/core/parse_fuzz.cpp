// Number parsing: no crash on any input; accepted numbers survive a to_chars round trip.

#include <degitx/core/assert.hpp>
#include <degitx/core/parse.hpp>

#include <fuzz_target.hpp>

#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace {

template <class T>
void check_int(std::string_view text) {
    const auto parsed = degitx::parse_int<T>(text);
    if (!parsed) {
        DEGITX_CHECK(parsed.error().code() == degitx::Errc::parse_error ||
                     parsed.error().code() == degitx::Errc::out_of_range);
        return;
    }
    std::array<char, 32> buffer{};
    const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), *parsed);
    DEGITX_CHECK(error == std::errc{});
    const auto again = degitx::parse_int<T>(
        std::string_view(buffer.data(), static_cast<std::size_t>(end - buffer.data())));
    DEGITX_CHECK(again.has_value() && *again == *parsed);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    check_int<std::int64_t>(text);
    check_int<std::uint8_t>(text);
    check_int<std::uint64_t>(text);

    const auto parsed = degitx::parse_double(text);
    if (!parsed) {
        // Errc::internal would mean the grammar check and the conversion disagree.
        DEGITX_CHECK(parsed.error().code() == degitx::Errc::parse_error ||
                     parsed.error().code() == degitx::Errc::out_of_range);
        return 0;
    }
    if (std::isfinite(*parsed)) {
        std::array<char, 64> buffer{};
        const auto [end, error] =
            std::to_chars(buffer.data(), buffer.data() + buffer.size(), *parsed);
        DEGITX_CHECK(error == std::errc{});
        const auto again = degitx::parse_double(
            std::string_view(buffer.data(), static_cast<std::size_t>(end - buffer.data())));
        DEGITX_CHECK(again.has_value() &&
                     std::bit_cast<std::uint64_t>(*again) == std::bit_cast<std::uint64_t>(*parsed));
    }
    return 0;
}
