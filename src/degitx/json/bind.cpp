#include <degitx/core/arena.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/json/bind.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace degitx::json {
namespace {

// How much of a string a type error quotes.
constexpr std::size_t kQuotedBytes = 32;

// Keys written as .key in paths; others as ["key"].
bool is_plain_key(std::string_view key) noexcept {
    if (key.empty() || (key.front() >= '0' && key.front() <= '9')) {
        return false;
    }
    return std::ranges::all_of(key, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

void append_key(std::string& out, std::string_view key, bool first) {
    if (is_plain_key(key)) {
        if (!first) {
            out += '.';
        }
        out += key;
    } else {
        out += '[';
        append_string(out, key);
        out += ']';
    }
}

void append_index(std::string& out, std::size_t index) {
    std::array<char, 24> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), index);
    out += '[';
    out.append(digits.data(), end);
    out += ']';
}

// What a type error says the value was.
std::string describe(const Value& value) {
    switch (value.kind()) {
    case Kind::null:
    case Kind::boolean:
    case Kind::int64:
    case Kind::uint64:
    case Kind::float64:
        return write(value);
    case Kind::string: {
        const std::string_view text = value.as_string();
        std::string out;
        append_string(out, text.substr(0, kQuotedBytes));
        if (text.size() > kQuotedBytes) {
            out += "...";
        }
        return out;
    }
    case Kind::array:
        return "array";
    case Kind::object:
        return "object";
    }
    DEGITX_UNREACHABLE();
}

Error make_error(std::string path, std::string_view what) {
    if (path.empty()) {
        return Error{Errc::parse_error, what};
    }
    path += ": ";
    path += what;
    return Error{Errc::parse_error, path};
}

} // namespace

void Decoder::append_path(std::string& out) const {
    bool first = true;
    for (const Segment& segment : path_) {
        if (segment.is_index) {
            append_index(out, segment.index);
        } else {
            append_key(out, segment.key, first);
        }
        first = false;
    }
}

std::string Decoder::path() const {
    std::string out;
    append_path(out);
    return out;
}

Error Decoder::error(std::string_view what) const {
    return make_error(path(), what);
}

Error Decoder::member_error(std::string_view key, std::string_view what) const {
    std::string out;
    append_path(out);
    append_key(out, key, path_.empty());
    return make_error(std::move(out), what);
}

Error Decoder::type_error(std::string_view expected, const Value& got) const {
    return error(std::format("expected {}, got {}", expected, describe(got)));
}

Status Codec<bool>::read(const Value& in, bool& out, Decoder& decoder) {
    if (const std::optional<bool> value = in.get_bool()) {
        out = *value;
        return {};
    }
    return decoder.type_error("boolean", in);
}

void Codec<UtcTime>::write(Writer& out, UtcTime value) {
    out.value(format_rfc3339(value));
}

Status Codec<UtcTime>::read(const Value& in, UtcTime& out, Decoder& decoder) {
    if (const std::optional<std::string_view> text = in.get_string()) {
        if (Result<UtcTime> time = parse_rfc3339(*text)) {
            out = *time;
            return {};
        }
    }
    return decoder.type_error("RFC 3339 time", in);
}

namespace detail {

Error integer_error(const Decoder& decoder, const Value& got, std::int64_t min, std::uint64_t max) {
    // The range helps only when an integer missed it.
    if (!got.is_integer() ||
        (min == std::numeric_limits<std::int64_t>::min() &&
         max == static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))) {
        return decoder.type_error("integer", got);
    }
    if (min == 0 && max == std::numeric_limits<std::uint64_t>::max()) {
        return decoder.type_error("non-negative integer", got);
    }
    return decoder.type_error(std::format("integer in [{}, {}]", min, max), got);
}

Error enum_error(const Decoder& decoder, const Value& got,
                 std::span<const std::string_view> names) {
    std::string expected = "one of ";
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) {
            expected += ", ";
        }
        append_string(expected, names[i]);
    }
    return decoder.type_error(expected, got);
}

Status with_document(std::string_view text, const ParseOptions& options,
                     FunctionRef<Status(const Value&)> use) {
    // Messages and small configuration files fit; larger documents continue on the heap.
    std::array<std::byte, 4096> buffer; // NOLINT(cppcoreguidelines-pro-type-member-init)
    MonotonicArena arena(buffer);
    DEGITX_TRY_ASSIGN(const Value document, parse(text, options, &arena));
    return use(document);
}

Value parse_written(std::string_view text, const Value::allocator_type& alloc) {
    ParseOptions options;
    options.max_depth = std::numeric_limits<std::size_t>::max();
    Result<Value> document = parse(text, options, alloc);
    DEGITX_CHECK_MSG(document.has_value(), "json: reading back written JSON failed: {}",
                     document.error().message());
    return *std::move(document);
}

} // namespace detail
} // namespace degitx::json
