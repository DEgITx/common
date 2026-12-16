#pragma once

// Headers: the fields of an HTTP message (RFC 9110 §5), in the order they were received or added.
//
//   http::Headers headers;
//   DEGITX_TRY(headers.add("Content-Type", "text/plain"));
//   headers.get("content-type");                 // "text/plain": names ignore case
//   headers.has_token("Connection", "close");    // a comma-separated list holds a token
//
// Every name is a token and every value a valid field value (no CR, LF, NUL or other controls,
// no whitespace at either end): add() and set() refuse anything else with
// Errc::invalid_argument, so text from elsewhere cannot inject a header line. Parsed headers are
// checked the same way by the parser.
//
// Fields keep their order and their names as written; nothing is merged. The text lives in one
// string with the fields as offsets into it, so a parsed message costs two allocations.
// Thread-safety: a value type.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace degitx::http {

namespace detail {
class ParserCore;
} // namespace detail

struct Field {
    std::string_view name;
    std::string_view value;
};

class Headers {
public:
    class Iterator {
    public:
        using iterator_concept = std::forward_iterator_tag;
        using iterator_category = std::input_iterator_tag; // operator* returns a value
        using value_type = Field;
        using difference_type = std::ptrdiff_t;

        Iterator() = default;

        [[nodiscard]] Field operator*() const noexcept { return (*headers_)[index_]; }
        Iterator& operator++() noexcept {
            ++index_;
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator before = *this;
            ++index_;
            return before;
        }
        [[nodiscard]] friend bool operator==(const Iterator& a, const Iterator& b) noexcept {
            return a.index_ == b.index_;
        }

    private:
        friend class Headers;
        Iterator(const Headers* headers, std::size_t index) noexcept
            : headers_(headers), index_(index) {}

        const Headers* headers_ = nullptr;
        std::size_t index_ = 0;
    };

    Headers() = default;

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    // The field at `index` (< size()).
    [[nodiscard]] DEGITX_API Field operator[](std::size_t index) const noexcept;
    [[nodiscard]] Iterator begin() const noexcept { return {this, 0}; }
    [[nodiscard]] Iterator end() const noexcept { return {this, entries_.size()}; }

    // The value of the first field called `name` (ignoring case); nullopt if there is none.
    [[nodiscard]] DEGITX_API std::optional<std::string_view>
    get(std::string_view name) const noexcept;
    [[nodiscard]] DEGITX_API bool contains(std::string_view name) const noexcept;
    [[nodiscard]] DEGITX_API std::size_t count(std::string_view name) const noexcept;
    // Whether the comma-separated lists in the fields called `name` have the element `token`,
    // both compared ignoring case, parameters after ';' ignored: has_token("Connection",
    // "close"), has_token("Transfer-Encoding", "chunked").
    [[nodiscard]] DEGITX_API bool has_token(std::string_view name,
                                            std::string_view token) const noexcept;

    // Appends a field. Errc::invalid_argument if the name is not a token or the value is not a
    // field value; Errc::limit_exceeded past 4 GiB of header text.
    [[nodiscard]] DEGITX_API Status add(std::string_view name, std::string_view value);
    // Replaces the fields called `name` with one field, at the place of the first (or at the
    // end if there was none). Errors as add().
    [[nodiscard]] DEGITX_API Status set(std::string_view name, std::string_view value);
    // Removes the fields called `name`; returns how many there were.
    DEGITX_API std::size_t remove(std::string_view name) noexcept;
    DEGITX_API void clear() noexcept;

    // The same fields in the same order; names compared ignoring case, values exactly.
    [[nodiscard]] friend bool operator==(const Headers& a, const Headers& b) noexcept {
        return a.equals(b);
    }

private:
    friend class detail::ParserCore;

    struct Entry {
        std::uint32_t name_begin = 0;
        std::uint32_t name_size = 0;
        std::uint32_t value_begin = 0;
        std::uint32_t value_size = 0;
    };

    [[nodiscard]] std::string_view view(std::uint32_t begin, std::uint32_t size) const noexcept {
        return std::string_view(text_).substr(begin, size);
    }
    [[nodiscard]] DEGITX_API Result<Entry> store(std::string_view name, std::string_view value);
    [[nodiscard]] DEGITX_API bool equals(const Headers& other) const noexcept;

    std::string text_;
    std::vector<Entry> entries_;
};

} // namespace degitx::http
