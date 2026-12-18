// bencode: decoding never crashes; every node's raw() bytes decode on their own to the same
// value; lookups agree with iteration; the canonical re-encoding (keys sorted) decodes to an equal
// value and encodes again to the same bytes.

#include <degitx/bencode/bencode.hpp>
#include <degitx/core/assert.hpp>

#include <fuzz_target.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace bencode = degitx::bencode;

std::vector<bencode::Entry> sorted_items(const bencode::Node& node) {
    std::vector<bencode::Entry> items(node.items().begin(), node.items().end());
    std::ranges::sort(items, {}, &bencode::Entry::key);
    return items;
}

// Equal values; dictionaries compare as maps, whatever the order of their keys.
bool equal(const bencode::Node& a, const bencode::Node& b) {
    if (a.type() != b.type()) {
        return false;
    }
    switch (a.type()) {
    case bencode::Type::integer:
        return a.as_integer() == b.as_integer();
    case bencode::Type::string:
        return a.as_string() == b.as_string();
    case bencode::Type::list:
        return std::ranges::equal(a.elements(), b.elements(), equal);
    case bencode::Type::dict:
        return std::ranges::equal(sorted_items(a), sorted_items(b),
                                  [](const bencode::Entry& x, const bencode::Entry& y) {
                                      return x.key == y.key && equal(x.value, y.value);
                                  });
    }
    return false;
}

void write_canonical(bencode::Writer<std::string>& w, const bencode::Node& node) {
    switch (node.type()) {
    case bencode::Type::integer:
        w.value(node.as_integer());
        break;
    case bencode::Type::string:
        w.value(node.as_string());
        break;
    case bencode::Type::list:
        w.begin_list();
        for (const bencode::Node element : node.elements()) {
            write_canonical(w, element);
        }
        w.end_list();
        break;
    case bencode::Type::dict:
        w.begin_dict();
        for (const bencode::Entry& entry : sorted_items(node)) {
            w.key(entry.key);
            write_canonical(w, entry.value);
        }
        w.end_dict();
        break;
    }
}

std::string canonical(const bencode::Node& node) {
    std::string out;
    bencode::Writer w(out);
    write_canonical(w, node);
    DEGITX_CHECK(w.complete());
    return out;
}

void check_node(const bencode::Node& node, const bencode::DecodeOptions& options) {
    DEGITX_CHECK(node);
    const std::span<const std::byte> raw = node.raw();
    const degitx::Result<bencode::Document> alone = bencode::decode(raw, options);
    DEGITX_CHECK_MSG(alone.has_value(), "{}", alone ? "" : alone.error().message());
    DEGITX_CHECK(alone->root().raw().size() == raw.size());
    DEGITX_CHECK(equal(alone->root(), node));

    std::size_t count = 0;
    if (node.is_list()) {
        for (const bencode::Node element : node.elements()) {
            DEGITX_CHECK(node.at(count).raw().data() == element.raw().data());
            ++count;
            check_node(element, options);
        }
        DEGITX_CHECK(!node.at(count));
    } else if (node.is_dict()) {
        for (const auto& [key, value] : node.items()) {
            DEGITX_CHECK(node.find(key).raw().data() == value.raw().data());
            ++count;
            check_node(value, options);
        }
    } else if (node.is_string()) {
        count = node.as_string().size();
    }
    DEGITX_CHECK(node.size() == count);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    // The first byte selects the options.
    const std::uint8_t flags = data[0];
    const std::span<const std::uint8_t> input(data + 1, size - 1);
    const bencode::DecodeOptions options{.max_depth = 64, .allow_trailing_data = (flags & 1U) != 0};

    bencode::Document doc;
    const degitx::Status status = bencode::decode(input, doc, options);
    if (!status) {
        DEGITX_CHECK(status.error().code() == degitx::Errc::parse_error ||
                     status.error().code() == degitx::Errc::limit_exceeded);
        DEGITX_CHECK(!doc.root());
        return 0;
    }
    const bencode::Node root = doc.root();
    DEGITX_CHECK(root.raw().data() == std::as_bytes(input).data());
    DEGITX_CHECK(options.allow_trailing_data || root.raw().size() == input.size());
    check_node(root, {.max_depth = 64});

    const std::string once = canonical(root);
    const degitx::Result<bencode::Document> again = bencode::decode(once, {.max_depth = 64});
    DEGITX_CHECK_MSG(again.has_value(), "{}", again ? "" : again.error().message());
    DEGITX_CHECK(equal(again->root(), root));
    DEGITX_CHECK(canonical(again->root()) == once);
    return 0;
}
