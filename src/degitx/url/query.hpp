#pragma once

// Query parameters: "name=value&name=value", as forms and most APIs use them
// (application/x-www-form-urlencoded).
//
//   std::string query;
//   url::append_query_param(query, "q", "rss & atom");   // "q=rss+%26+atom"
//   url::append_query_param(query, "page", "2");         // "q=rss+%26+atom&page=2"
//
//   for (const url::QueryParam& param : url::query_params(link.query().value_or(""))) {
//       DEGITX_TRY_ASSIGN(std::string name, param.decoded_name());
//       ...
//   }
//
// Iteration is lazy and allocation-free; names and values are views into the query, still
// encoded. Empty pieces ("a=1&&b=2") are skipped; a piece without '=' has an empty value.
//
// Thread-safety: value types over borrowed text.

#include <degitx/core/result.hpp>
#include <degitx/url/percent.hpp>

#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>

namespace degitx::url {

struct QueryParam {
    std::string_view name;  // encoded
    std::string_view value; // encoded

    // form_decode() of the name or value ('+' is a space).
    [[nodiscard]] Result<std::string> decoded_name() const { return form_decode(name); }
    [[nodiscard]] Result<std::string> decoded_value() const { return form_decode(value); }
};

// The parameters of a query (the text after '?', without it).
class QueryParams {
public:
    class Iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = QueryParam;
        using difference_type = std::ptrdiff_t;
        using pointer = const QueryParam*;
        using reference = const QueryParam&;

        Iterator() = default;

        [[nodiscard]] reference operator*() const noexcept { return current_; }
        [[nodiscard]] pointer operator->() const noexcept { return &current_; }
        Iterator& operator++() noexcept {
            advance();
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator copy = *this;
            advance();
            return copy;
        }
        friend bool operator==(const Iterator& a, const Iterator& b) noexcept {
            return a.rest_.data() == b.rest_.data() && a.done_ == b.done_;
        }

    private:
        friend class QueryParams;

        explicit Iterator(std::string_view query) noexcept : rest_(query) { advance(); }

        void advance() noexcept {
            while (!rest_.empty()) {
                const std::size_t amp = rest_.find('&');
                const std::string_view piece = rest_.substr(0, amp);
                rest_ = amp == std::string_view::npos ? rest_.substr(rest_.size())
                                                      : rest_.substr(amp + 1);
                if (piece.empty()) {
                    continue;
                }
                const std::size_t eq = piece.find('=');
                current_.name = piece.substr(0, eq);
                current_.value =
                    eq == std::string_view::npos ? std::string_view{} : piece.substr(eq + 1);
                return;
            }
            done_ = true;
        }

        std::string_view rest_;
        QueryParam current_;
        bool done_ = false;
    };

    explicit QueryParams(std::string_view query) noexcept : query_(query) {}

    [[nodiscard]] Iterator begin() const noexcept { return Iterator{query_}; }
    [[nodiscard]] Iterator end() const noexcept {
        Iterator end;
        end.rest_ = query_.substr(query_.size());
        end.done_ = true;
        return end;
    }

private:
    std::string_view query_;
};

[[nodiscard]] inline QueryParams query_params(std::string_view query) noexcept {
    return QueryParams{query};
}

// Appends "name=value", both form-encoded, with a '&' before it unless `query` is empty.
inline void append_query_param(std::string& query, std::string_view name, std::string_view value) {
    if (!query.empty()) {
        query += '&';
    }
    percent_encode_to(query, name, EncodeSet::form);
    query += '=';
    percent_encode_to(query, value, EncodeSet::form);
}

} // namespace degitx::url
