// JSON: the streaming and DOM parsers agree, and every parsed document survives
// write -> parse unchanged in compact, pretty and ASCII-only form, with valid UTF-8 output.
// Struct binding reads every document without crashing; what it accepts writes back and reads
// back equal.

#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/json/json.hpp>

#include <fuzz_target.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

enum class Mode : std::uint8_t {
    a,
    b
};
DEGITX_JSON_ENUM(Mode, a, b);

struct Node {
    std::string s;
    std::int32_t i = 0;
    std::uint8_t u = 0;
    double d = 0;
    bool b = false;
    std::optional<Mode> mode;
    std::vector<std::int64_t> list;
    std::map<std::string, std::optional<float>> map;
    std::array<bool, 2> pair{};
    std::vector<Node> children;
    degitx::json::Value any;

    bool operator==(const Node&) const = default;
};
DEGITX_JSON_FIELDS(Node, s, i, u, d, b, mode, list, map, pair, children, any);

void check_binding(const degitx::json::Value& doc) {
    namespace json = degitx::json;
    const json::DecodeOptions options{.missing_fields = json::MissingFields::keep};
    degitx::Result<Node> node = json::from_value<Node>(doc, options);
    if (!node) {
        DEGITX_CHECK(node.error().code() == degitx::Errc::parse_error);
        return;
    }
    const std::string text = json::write(*node);
    json::ParseOptions strict;
    strict.max_depth = static_cast<std::size_t>(-1);
    const degitx::Result<Node> back = json::parse<Node>(text, strict, options);
    DEGITX_CHECK_MSG(back.has_value(), "{}", back ? "" : back.error().message());
    DEGITX_CHECK(*back == *node);
}

struct Counter {
    bool on_null() { return count(); }
    bool on_bool(bool /*value*/) { return count(); }
    bool on_int64(std::int64_t /*value*/) { return count(); }
    bool on_uint64(std::uint64_t value) {
        DEGITX_CHECK(value > static_cast<std::uint64_t>(INT64_MAX));
        return count();
    }
    bool on_double(double /*value*/) { return count(); }
    bool on_string(std::string_view value) {
        DEGITX_CHECK(degitx::utf8_is_valid(value));
        return count();
    }
    bool on_key(std::string_view key) {
        DEGITX_CHECK(degitx::utf8_is_valid(key));
        return true;
    }
    bool on_begin_object() { return count(); }
    bool on_end_object() { return true; }
    bool on_begin_array() { return count(); }
    bool on_end_array() { return true; }

    bool count() {
        ++values;
        return true;
    }
    std::size_t values = 0;
};

void check_round_trip(const degitx::json::Value& doc, const degitx::json::WriteOptions& options) {
    const std::string text = degitx::json::write(doc, options);
    DEGITX_CHECK(degitx::utf8_is_valid(text));
    if (options.escape_unicode) {
        for (const char c : text) {
            DEGITX_CHECK(static_cast<unsigned char>(c) < 0x80);
        }
    }
    degitx::json::ParseOptions strict;
    strict.max_depth = static_cast<std::size_t>(-1);
    const degitx::Result<degitx::json::Value> back = degitx::json::parse(text, strict);
    DEGITX_CHECK_MSG(back.has_value(), "{}", back ? "" : back.error().message());
    DEGITX_CHECK(*back == doc);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    // The first byte selects the options.
    const std::uint8_t flags = data[0];
    const std::string_view text(reinterpret_cast<const char*>(data) + 1, size - 1);
    degitx::json::ParseOptions options;
    options.allow_comments = (flags & 1U) != 0;
    options.allow_trailing_commas = (flags & 2U) != 0;
    options.max_depth = 64;
    options.duplicate_keys = degitx::json::DuplicateKeys::keep_last;

    Counter counter;
    const degitx::Status sax = degitx::json::parse_sax(text, counter, options);
    const degitx::Result<degitx::json::Value> doc = degitx::json::parse(text, options);
    DEGITX_CHECK(sax.has_value() == doc.has_value());
    if (!doc) {
        DEGITX_CHECK(doc.error().code() == degitx::Errc::parse_error ||
                     doc.error().code() == degitx::Errc::limit_exceeded);
        return 0;
    }

    check_round_trip(*doc, {});
    check_round_trip(*doc, {.indent = 2});
    check_round_trip(*doc, {.escape_unicode = true});
    check_binding(*doc);

    // A copy is equal and independent of the original's allocator.
    const degitx::json::Value copy = *doc;
    DEGITX_CHECK(copy == *doc);
    return 0;
}
