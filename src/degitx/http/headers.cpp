#include <degitx/core/ascii.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/http/detail/syntax.hpp>
#include <degitx/http/headers.hpp>

#include <algorithm>
#include <functional>
#include <limits>

namespace degitx::http {

Field Headers::operator[](std::size_t index) const noexcept {
    DEGITX_ASSERT(index < entries_.size());
    const Entry& entry = entries_[index];
    return {.name = view(entry.name_begin, entry.name_size),
            .value = view(entry.value_begin, entry.value_size)};
}

std::optional<std::string_view> Headers::get(std::string_view name) const noexcept {
    for (const Entry& entry : entries_) {
        if (iequals(view(entry.name_begin, entry.name_size), name)) {
            return view(entry.value_begin, entry.value_size);
        }
    }
    return std::nullopt;
}

bool Headers::contains(std::string_view name) const noexcept {
    return get(name).has_value();
}

std::size_t Headers::count(std::string_view name) const noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(entries_, [&](const Entry& entry) {
        return iequals(view(entry.name_begin, entry.name_size), name);
    }));
}

bool Headers::has_token(std::string_view name, std::string_view token) const noexcept {
    if (token.empty()) {
        return false; // empty list elements do not count
    }
    for (const Field field : *this) {
        if (!iequals(field.name, name)) {
            continue;
        }
        std::string_view rest = field.value;
        while (!rest.empty()) {
            const std::size_t comma = rest.find(',');
            std::string_view element = rest.substr(0, comma);
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            element = element.substr(0, element.find(';'));
            if (iequals(detail::trim_ows(element), token)) {
                return true;
            }
        }
    }
    return false;
}

Result<Headers::Entry> Headers::store(std::string_view name, std::string_view value) {
    if (!detail::is_token(name)) {
        return Error{Errc::invalid_argument, "http: header name is not a token"};
    }
    if (!detail::is_field_value(value)) {
        return Error{Errc::invalid_argument, "http: invalid header value"};
    }
    constexpr std::size_t kMax = std::numeric_limits<std::uint32_t>::max();
    if (text_.size() > kMax - name.size() - value.size()) {
        return Error{Errc::limit_exceeded, "http: headers too large"};
    }
    // The arguments may view this text (add("X", *get("Y"))): appending could reallocate it
    // under them, so such views are copied first.
    const auto inside = [&](std::string_view part) {
        const std::less<> before;
        return !part.empty() && !before(part.data(), text_.data()) &&
               before(part.data(), text_.data() + text_.size());
    };
    if (inside(name) || inside(value)) {
        const std::string copy = std::string(name).append(value);
        return store(std::string_view(copy).substr(0, name.size()),
                     std::string_view(copy).substr(name.size()));
    }
    Entry entry{.name_begin = static_cast<std::uint32_t>(text_.size()),
                .name_size = static_cast<std::uint32_t>(name.size()),
                .value_begin = static_cast<std::uint32_t>(text_.size() + name.size()),
                .value_size = static_cast<std::uint32_t>(value.size())};
    text_.append(name);
    text_.append(value);
    return entry;
}

Status Headers::add(std::string_view name, std::string_view value) {
    DEGITX_TRY_ASSIGN(const Entry entry, store(name, value));
    entries_.push_back(entry);
    return {};
}

Status Headers::set(std::string_view name, std::string_view value) {
    const auto first = std::ranges::find_if(entries_, [&](const Entry& entry) {
        return iequals(view(entry.name_begin, entry.name_size), name);
    });
    if (first == entries_.end()) {
        return add(name, value);
    }
    const auto index = static_cast<std::size_t>(first - entries_.begin());
    DEGITX_TRY_ASSIGN(const Entry entry, store(name, value));
    entries_[index] = entry;
    // Later fields of that name go; the replaced text stays behind in text_ until clear().
    const auto later = std::remove_if(
        entries_.begin() + static_cast<std::ptrdiff_t>(index) + 1, entries_.end(),
        [&](const Entry& other) { return iequals(view(other.name_begin, other.name_size), name); });
    entries_.erase(later, entries_.end());
    return {};
}

std::size_t Headers::remove(std::string_view name) noexcept {
    return std::erase_if(entries_, [&](const Entry& entry) {
        return iequals(view(entry.name_begin, entry.name_size), name);
    });
}

void Headers::clear() noexcept {
    text_.clear();
    entries_.clear();
}

bool Headers::equals(const Headers& other) const noexcept {
    if (size() != other.size()) {
        return false;
    }
    for (std::size_t i = 0; i < size(); ++i) {
        const Field x = (*this)[i];
        const Field y = other[i];
        if (!iequals(x.name, y.name) || x.value != y.value) {
            return false;
        }
    }
    return true;
}

} // namespace degitx::http
