#pragma once

// Decoding bencode (BEP 3), the format of BitTorrent metainfo and of the DHT's KRPC messages.
//
//   bencode::Document doc;
//   DEGITX_TRY(bencode::decode(datagram, doc));
//   bencode::Node args = doc.root().find("a");                    // empty if absent
//   std::optional<std::string_view> id = args.find("id").get_string();
//   std::span<const std::byte> info = doc.root().find("info").raw();  // the bytes to hash
//
// Zero-copy: a Document is an index of the bytes it was decoded from, built in one pass, and
// strings are views into those bytes. The bytes must outlive the Document and every Node and
// view taken from it. A Node is a handle of two pointers (copy it freely) that stays valid while
// its Document is alive and not decoded into again, also after the Document is moved into
// another Document with the same allocator.
//
// Reading hostile input needs no error handling at every step: find(), at() and the iteration
// ranges of a node of the wrong kind, or of an empty node, give an empty node or an empty range,
// and get_integer() / get_string() give nullopt. The as_*() accessors check the kind and abort on
// a mismatch (they are for data already validated).
//
// What decode() accepts:
//   - integers in the int64 range, written canonically: no leading zeros, no "-0";
//   - strings of any bytes; their length may have leading zeros ("03:abc"), as some encoders
//     write them;
//   - dictionary keys in any order (canonical bencode sorts them, not every encoder does); a
//     repeated key is an error. A dictionary whose keys arrive sorted costs nothing extra; one
//     whose keys do not is sorted once, O(n log n), to find repeats;
//   - exactly one value spanning the whole input, unless DecodeOptions::allow_trailing_data.
// Errors are Errc::parse_error ("invalid bencode at offset 12: ...") or Errc::limit_exceeded.
//
// Lookups are linear: find() compares the keys of the dictionary in turn, at() and size() of a
// list or dictionary count its elements. Bencode dictionaries are small (KRPC messages, metainfo
// fields); a consumer that looks up many keys in a large one iterates items() once instead.
//
// Thread-safety: a Document and its nodes may be read from several threads at once.

#include <degitx/core/assert.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace degitx::bencode {

enum class Type : std::uint8_t {
    integer,
    string,
    list,
    dict,
};

struct DecodeOptions {
    // Maximum nesting of lists and dictionaries; a top-level list or dictionary is level 1.
    std::size_t max_depth = 100;
    // Maximum number of values (integers, strings, keys included, lists and dictionaries).
    std::size_t max_values = 2'000'000;
    // Maximum input size in bytes. Inputs of 4 GiB and more are refused in any case.
    std::size_t max_size = (std::numeric_limits<std::size_t>::max)();
    // Decode the value at the start of the input and ignore the bytes after it (a BitTorrent
    // ut_metadata message is a dictionary followed by raw data). The value's length is
    // doc.root().raw().size().
    bool allow_trailing_data = false;
};

namespace detail {

// One decoded item: an integer, a string, the start of a list or dictionary, or the end of one.
// After the root comes an end token at the end of the root value, so the bytes of every item are
// [offset, next item's offset).
struct Token {
    // Leaves the token unset: the decoder sizes its storage ahead and writes every token it keeps.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,modernize-use-equals-default): unset
    Token() noexcept {}

    // Position of the item's first byte: 'i', the first digit of a string's length, 'l', 'd',
    // or the 'e' that ends a list or dictionary.
    std::uint32_t offset;
    // The kind (Type, or kEnd) in the low 3 bits. Above them, for a string the size of its
    // header ("12:"), for a list or dictionary the distance in tokens to the item after it.
    std::uint32_t info;
};

inline constexpr std::uint32_t kEnd = 4;
inline constexpr std::uint32_t kKindBits = 3;
inline constexpr std::uint32_t kKindMask = (1U << kKindBits) - 1;

// Fills a Document (decode.cpp).
struct DocumentAccess;

} // namespace detail

class Node;

// One key and its value in a dictionary.
struct Entry;

// The elements of a list, in order. Empty unless the node is a list.
class Elements;

// The entries of a dictionary, in input order. Empty unless the node is a dictionary.
class Items;

class Node {
public:
    // An empty node: what find() and at() return when there is nothing to return.
    Node() noexcept = default;

    [[nodiscard]] explicit operator bool() const noexcept { return token_ != nullptr; }

    // Precondition: not empty.
    [[nodiscard]] Type type() const noexcept {
        DEGITX_ASSERT(token_ != nullptr);
        return static_cast<Type>(kind());
    }

    [[nodiscard]] bool is_integer() const noexcept { return is(Type::integer); }
    [[nodiscard]] bool is_string() const noexcept { return is(Type::string); }
    [[nodiscard]] bool is_list() const noexcept { return is(Type::list); }
    [[nodiscard]] bool is_dict() const noexcept { return is(Type::dict); }

    // The value, or nullopt for a node of another kind or an empty one.
    [[nodiscard]] std::optional<std::int64_t> get_integer() const noexcept {
        if (!is_integer()) {
            return std::nullopt;
        }
        return integer_value();
    }
    [[nodiscard]] std::optional<std::string_view> get_string() const noexcept {
        if (!is_string()) {
            return std::nullopt;
        }
        return string_value();
    }

    // The value; aborts if the node is not of that kind.
    [[nodiscard]] std::int64_t as_integer() const {
        expect(Type::integer);
        return integer_value();
    }
    [[nodiscard]] std::string_view as_string() const {
        expect(Type::string);
        return string_value();
    }

    // The value of `key` in a dictionary; an empty node if this is not a dictionary or the key is
    // absent.
    [[nodiscard]] Node find(const std::string_view& key) const noexcept {
        if (!is_dict()) {
            return {};
        }
        return find_key(key.data(), key.size());
    }

    // The element at `index` of a list; an empty node if this is not a list or it is shorter.
    [[nodiscard]] DEGITX_API Node at(std::size_t index) const noexcept;

    // Bytes of a string, elements of a list, entries of a dictionary; 0 for an integer or an
    // empty node. O(n) for a list or dictionary.
    [[nodiscard]] DEGITX_API std::size_t size() const noexcept;

    [[nodiscard]] Elements elements() const noexcept;
    [[nodiscard]] Items items() const noexcept;

    // The node's bytes in the input, exactly as they were: what BitTorrent hashes to get an
    // info-hash. Empty for an empty node.
    [[nodiscard]] std::span<const std::byte> raw() const noexcept {
        if (token_ == nullptr) {
            return {};
        }
        return {data_ + token_->offset, next()->offset - token_->offset};
    }

private:
    friend class Document;
    friend class Elements;
    friend class Items;
    friend struct Entry;

    Node(const detail::Token* token, const std::byte* data) noexcept : token_(token), data_(data) {}

    [[nodiscard]] std::uint32_t kind() const noexcept { return token_->info & detail::kKindMask; }
    [[nodiscard]] bool is(Type type) const noexcept {
        return token_ != nullptr && kind() == static_cast<std::uint32_t>(type);
    }
    // The item after this one: its next sibling, or the end of its list or dictionary.
    [[nodiscard]] const detail::Token* next() const noexcept {
        const std::uint32_t kind = this->kind();
        if (kind == static_cast<std::uint32_t>(Type::list) ||
            kind == static_cast<std::uint32_t>(Type::dict)) {
            return token_ + (token_->info >> detail::kKindBits);
        }
        return token_ + 1;
    }
    [[nodiscard]] std::string_view string_value() const noexcept {
        const std::uint32_t begin = token_->offset + (token_->info >> detail::kKindBits);
        return {reinterpret_cast<const char*>(data_) + begin, (token_ + 1)->offset - begin};
    }
    [[nodiscard]] DEGITX_API std::int64_t integer_value() const noexcept;
    [[nodiscard]] DEGITX_API Node find_key(const char* key, std::size_t size) const noexcept;
    DEGITX_API void expect(Type type) const;

    const detail::Token* token_ = nullptr;
    const std::byte* data_ = nullptr;
};

struct Entry {
    std::string_view key;
    Node value;
};

class Elements {
public:
    class Iterator {
    public:
        using value_type = Node;
        using difference_type = std::ptrdiff_t;
        using iterator_concept = std::forward_iterator_tag;
        using iterator_category = std::input_iterator_tag; // operator* returns a value

        Iterator() noexcept = default;
        [[nodiscard]] Node operator*() const noexcept { return {token_, data_}; }
        Iterator& operator++() noexcept {
            token_ = Node(token_, data_).next();
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator previous = *this;
            ++*this;
            return previous;
        }
        [[nodiscard]] friend bool operator==(const Iterator& a, const Iterator& b) noexcept {
            return a.token_ == b.token_;
        }

    private:
        friend class Elements;
        Iterator(const detail::Token* token, const std::byte* data) noexcept
            : token_(token), data_(data) {}

        const detail::Token* token_ = nullptr;
        const std::byte* data_ = nullptr;
    };

    [[nodiscard]] Iterator begin() const noexcept { return {first_, data_}; }
    [[nodiscard]] Iterator end() const noexcept { return {last_, data_}; }
    [[nodiscard]] bool empty() const noexcept { return first_ == last_; }

private:
    friend class Node;
    Elements() noexcept = default;
    Elements(const detail::Token* first, const detail::Token* last, const std::byte* data) noexcept
        : first_(first), last_(last), data_(data) {}

    const detail::Token* first_ = nullptr;
    const detail::Token* last_ = nullptr;
    const std::byte* data_ = nullptr;
};

class Items {
public:
    class Iterator {
    public:
        using value_type = Entry;
        using difference_type = std::ptrdiff_t;
        using iterator_concept = std::forward_iterator_tag;
        using iterator_category = std::input_iterator_tag; // operator* returns a value

        Iterator() noexcept = default;
        [[nodiscard]] Entry operator*() const noexcept {
            return {.key = Node(token_, data_).string_value(), .value = Node(token_ + 1, data_)};
        }
        Iterator& operator++() noexcept {
            token_ = Node(token_ + 1, data_).next();
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator previous = *this;
            ++*this;
            return previous;
        }
        [[nodiscard]] friend bool operator==(const Iterator& a, const Iterator& b) noexcept {
            return a.token_ == b.token_;
        }

    private:
        friend class Items;
        Iterator(const detail::Token* token, const std::byte* data) noexcept
            : token_(token), data_(data) {}

        const detail::Token* token_ = nullptr; // the key
        const std::byte* data_ = nullptr;
    };

    [[nodiscard]] Iterator begin() const noexcept { return {first_, data_}; }
    [[nodiscard]] Iterator end() const noexcept { return {last_, data_}; }
    [[nodiscard]] bool empty() const noexcept { return first_ == last_; }

private:
    friend class Node;
    Items() noexcept = default;
    Items(const detail::Token* first, const detail::Token* last, const std::byte* data) noexcept
        : first_(first), last_(last), data_(data) {}

    const detail::Token* first_ = nullptr;
    const detail::Token* last_ = nullptr;
    const std::byte* data_ = nullptr;
};

inline Elements Node::elements() const noexcept {
    if (!is_list()) {
        return {};
    }
    return {token_ + 1, next() - 1, data_};
}

inline Items Node::items() const noexcept {
    if (!is_dict()) {
        return {};
    }
    return {token_ + 1, next() - 1, data_};
}

// A decoded value: the index of the input's items. Holds no copy of the input.
class Document {
public:
    using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

    Document() noexcept = default;
    explicit Document(const allocator_type& alloc) noexcept : tokens_(alloc) {}

    // The decoded value; an empty node before a successful decode.
    [[nodiscard]] Node root() const noexcept {
        if (tokens_.empty()) {
            return {};
        }
        return {tokens_.data(), data_};
    }

    [[nodiscard]] allocator_type get_allocator() const noexcept { return tokens_.get_allocator(); }

private:
    friend struct detail::DocumentAccess;

    std::pmr::vector<detail::Token> tokens_;
    const std::byte* data_ = nullptr;
};

// Decodes `data` into `doc`, reusing its storage: a Document decoded into again and again
// allocates only until it has grown to the largest input. On failure `doc` is empty.
[[nodiscard]] DEGITX_API Status decode(std::span<const std::byte> data, Document& doc,
                                       const DecodeOptions& options = {});

[[nodiscard]] inline Status decode(std::span<const std::uint8_t> data, Document& doc,
                                   const DecodeOptions& options = {}) {
    return decode(std::as_bytes(data), doc, options);
}

[[nodiscard]] inline Status decode(std::string_view data, Document& doc,
                                   const DecodeOptions& options = {}) {
    return decode(std::as_bytes(std::span(data)), doc, options);
}

// Decodes `data` into a new Document whose index is allocated with `alloc`.
[[nodiscard]] inline Result<Document> decode(std::span<const std::byte> data,
                                             const DecodeOptions& options = {},
                                             const Document::allocator_type& alloc = {}) {
    Document doc(alloc);
    DEGITX_TRY(decode(data, doc, options));
    return doc;
}

[[nodiscard]] inline Result<Document> decode(std::span<const std::uint8_t> data,
                                             const DecodeOptions& options = {},
                                             const Document::allocator_type& alloc = {}) {
    return decode(std::as_bytes(data), options, alloc);
}

[[nodiscard]] inline Result<Document> decode(std::string_view data,
                                             const DecodeOptions& options = {},
                                             const Document::allocator_type& alloc = {}) {
    return decode(std::as_bytes(std::span(data)), options, alloc);
}

} // namespace degitx::bencode
