#pragma once

// JSON document model.
//
//   Result<json::Value> doc = json::parse(text);
//   auto title = doc->get("items").get(0).get("title").get<std::string_view>(); // optional
//   int port = doc->value("port", 8080);                     // absent or not an int: 8080
//   for (const auto& [key, value] : doc->get("headers").items()) ...
//
//   json::Value reply = {{"id", 7}, {"tags", {"a", "b"}}};   // literals as in nlohmann/json
//   reply["user"]["name"] = "x";                              // nested objects appear on write
//   reply["tags"].push_back("c");
//
// Kinds: null, boolean, int64, uint64, float64, string, array, object. Integers are int64 when
// they fit and uint64 only above INT64_MAX, so each number has one representation.
//
// Reading never fails and never changes the document: get(key) / get(index), operator[] on a
// const value, value(key, fallback), items() / elements() and find() give null / empty / nullptr
// for anything absent; get<T>() / get_X() return an empty std::optional for another kind or an
// out-of-range number. as<T>() / as_X() are for callers that know the kind: anything else is a
// checked failure (DEGITX_CHECK).
//
// Writing builds structure like nlohmann/json: on a mutable value, a null becomes an object on
// operator[](key) and an array on operator[](index) / push_back, and arrays grow with nulls up to
// an index. Values of other kinds never change kind implicitly (a checked failure instead).
//
// Objects keep insertion order and unique keys; lookup is a linear scan up to 16 members and a
// hash index above. Equality is structural: object member order does not matter, numbers compare
// by value across kinds (1 == 1.0, int64 vs uint64).
//
// Allocators: Value, Array, Object and String follow the std::pmr conventions. Every node
// allocates from its allocator's memory_resource, containers pass theirs to their elements,
// copies take the default resource unless an allocator is given, and moves between different
// resources copy. Parsing with an arena allocator (json::parse(text, {}, &arena)) builds the
// whole document there.
//
// Destruction, copying, comparison and writing recurse over nesting; the parser limits depth
// (ParseOptions::max_depth), documents built by hand should stay similarly shallow.
// Thread-safety: like std containers (concurrent const access is safe).

#include <degitx/core/assert.hpp>
#include <degitx/core/export.hpp>

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace degitx::json {

class Value;
class Object;
class Member;

using String = std::pmr::string;
using Array = std::pmr::vector<Value>;

enum class Kind : std::uint8_t {
    null,
    boolean,
    int64,
    uint64,
    float64,
    string,
    array,
    object
};

[[nodiscard]] DEGITX_API std::string_view to_string(Kind kind) noexcept;

namespace detail {

// Integer types a Value holds as a number: not bool, not character types.
template <class T>
concept NumberInteger = std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> &&
                        !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> &&
                        !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

// Strings other than const char* (std::string, std::pmr::string, std::string_view).
template <class T>
concept StringLike =
    std::convertible_to<const T&, std::string_view> && !std::convertible_to<const T&, const char*>;

} // namespace detail

class Value {
public:
    using allocator_type = std::pmr::polymorphic_allocator<>;

    // null
    Value() noexcept = default;
    explicit Value(const allocator_type& alloc) noexcept : alloc_(alloc) {}
    Value(std::nullptr_t, const allocator_type& alloc = {}) noexcept : alloc_(alloc) {}

    // A template so that pointers and other types convertible to bool do not select it.
    template <std::same_as<bool> B>
    Value(B value, const allocator_type& alloc = {}) noexcept
        : alloc_(alloc), kind_(Kind::boolean) {
        payload_.boolean = value;
    }

    template <detail::NumberInteger I>
    Value(I value, const allocator_type& alloc = {}) noexcept : alloc_(alloc) {
        if constexpr (std::is_signed_v<I>) {
            kind_ = Kind::int64;
            payload_.int64 = value;
        } else if (static_cast<std::uint64_t>(value) <=
                   static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
            kind_ = Kind::int64;
            payload_.int64 = static_cast<std::int64_t>(value);
        } else {
            kind_ = Kind::uint64;
            payload_.uint64 = value;
        }
    }

    template <std::floating_point F>
    Value(F value, const allocator_type& alloc = {}) noexcept
        : alloc_(alloc), kind_(Kind::float64) {
        payload_.float64 = static_cast<double>(value);
    }

    DEGITX_API Value(std::string_view text, const allocator_type& alloc = {});
    Value(const char* text, const allocator_type& alloc = {}) // text must not be null
        : Value(std::string_view(text), alloc) {}
    template <detail::StringLike S>
    Value(const S& text, const allocator_type& alloc = {}) : Value(std::string_view(text), alloc) {}

    DEGITX_API Value(Array array, const allocator_type& alloc = {});
    DEGITX_API Value(Object object, const allocator_type& alloc = {});

    // Literals, as in nlohmann/json: a list whose elements are all two-element arrays starting
    // with a string is an object, any other list is an array.
    //   json::Value reply = {{"id", 7}, {"tags", {"a", "b"}}};  // {"id":7,"tags":["a","b"]}
    //   json::Value list = {1, "two", nullptr};                // [1,"two",null]
    // Braces always mean a list: Value{5} is [5], write Value(5) or `= 5` for a scalar. When the
    // guess is wrong ({{"a", 1}} meant as an array of pairs), say it with json::array().
    DEGITX_API Value(std::initializer_list<Value> elements, const allocator_type& alloc = {});

    Value(const Value& other) : Value(other, allocator_type{}) {}
    DEGITX_API Value(const Value& other, const allocator_type& alloc);
    DEGITX_API Value(Value&& other) noexcept;
    DEGITX_API Value(Value&& other, const allocator_type& alloc);
    DEGITX_API Value& operator=(const Value& other);
    // Not noexcept: between different memory resources a move copies (std::pmr semantics).
    // NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
    DEGITX_API Value& operator=(Value&& other);
    ~Value() { destroy(); }

    [[nodiscard]] allocator_type get_allocator() const noexcept { return alloc_; }

    // --- Kind ----------------------------------------------------------------------------------
    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    [[nodiscard]] bool is_null() const noexcept { return kind_ == Kind::null; }
    [[nodiscard]] bool is_bool() const noexcept { return kind_ == Kind::boolean; }
    [[nodiscard]] bool is_number() const noexcept {
        return kind_ == Kind::int64 || kind_ == Kind::uint64 || kind_ == Kind::float64;
    }
    [[nodiscard]] bool is_integer() const noexcept {
        return kind_ == Kind::int64 || kind_ == Kind::uint64;
    }
    [[nodiscard]] bool is_string() const noexcept { return kind_ == Kind::string; }
    [[nodiscard]] bool is_array() const noexcept { return kind_ == Kind::array; }
    [[nodiscard]] bool is_object() const noexcept { return kind_ == Kind::object; }

    // --- Checked-free access: empty for another kind ----------------------------------------
    [[nodiscard]] DEGITX_API std::optional<bool> get_bool() const noexcept;
    // Integers that fit the type; doubles are not converted.
    [[nodiscard]] DEGITX_API std::optional<std::int64_t> get_int64() const noexcept;
    [[nodiscard]] DEGITX_API std::optional<std::uint64_t> get_uint64() const noexcept;
    // Any number (integers are converted, possibly rounded above 2^53).
    [[nodiscard]] DEGITX_API std::optional<double> get_double() const noexcept;
    [[nodiscard]] DEGITX_API std::optional<std::string_view> get_string() const noexcept;
    [[nodiscard]] DEGITX_API const Array* get_array() const noexcept;
    [[nodiscard]] DEGITX_API Array* get_array() noexcept;
    [[nodiscard]] DEGITX_API const Object* get_object() const noexcept;
    [[nodiscard]] DEGITX_API Object* get_object() noexcept;

    // --- Checked access: DEGITX_CHECK failure for another kind -------------------------------
    [[nodiscard]] DEGITX_API bool as_bool() const;
    [[nodiscard]] DEGITX_API std::int64_t as_int64() const;   // int64 kind only
    [[nodiscard]] DEGITX_API std::uint64_t as_uint64() const; // non-negative integers
    [[nodiscard]] DEGITX_API double as_double() const;        // any number
    [[nodiscard]] DEGITX_API const String& as_string() const;
    [[nodiscard]] DEGITX_API String& as_string();
    [[nodiscard]] DEGITX_API const Array& as_array() const;
    [[nodiscard]] DEGITX_API Array& as_array();
    [[nodiscard]] DEGITX_API const Object& as_object() const;
    [[nodiscard]] DEGITX_API Object& as_object();

    // --- Typed access: empty for another kind or out of range -------------------------------
    // T is bool; any integer type (range-checked: an int8_t from 300 is empty; doubles are not
    // truncated); float / double (from any number in range); std::string_view; std::string (a
    // copy). Struct binding (bind.hpp) covers user types, containers and enums.
    template <class T>
    [[nodiscard]] std::optional<T> get() const;

    // The value as T (see get<T>), when the caller knows the kind; anything else is a checked
    // failure (DEGITX_CHECK). For untrusted input use get<T>() or value(key, fallback).
    template <class T>
    [[nodiscard]] T as() const {
        std::optional<T> result = get<T>();
        DEGITX_CHECK_MSG(result.has_value(),
                         "json::Value ({}) does not hold the requested type or is out of range",
                         to_string(kind_));
        return *std::move(result);
    }

    // --- Total lookup: never fails, so lookups chain ------------------------------------------
    // The member / element, or a null value when it is absent or this is not an object / array:
    //   doc.get("items").get(0).get("title").get<std::string_view>()   // optional
    [[nodiscard]] DEGITX_API const Value& get(std::string_view key) const noexcept;
    template <detail::NumberInteger I>
    [[nodiscard]] const Value& get(I index) const noexcept;
    [[nodiscard]] bool contains(std::string_view key) const noexcept {
        return find(key) != nullptr;
    }

    // The member `key` as T, or `fallback` when it is absent or not a T (see get<T>):
    //   int port = config.value("port", 8080);
    // A string literal fallback gives std::string_view (into the document or the literal).
    template <class T>
    [[nodiscard]] T value(std::string_view key, T fallback) const {
        return get(key).get<T>().value_or(std::move(fallback));
    }
    [[nodiscard]] std::string_view value(std::string_view key,
                                         const char* fallback) const noexcept {
        return get(key).get_string().value_or(fallback);
    }

    // --- Containers ------------------------------------------------------------------------------
    // The member `key` of an object; nullptr if absent or this is not an object.
    [[nodiscard]] DEGITX_API const Value* find(std::string_view key) const noexcept;
    [[nodiscard]] DEGITX_API Value* find(std::string_view key) noexcept;
    // Writing builds structure the way nlohmann/json does: a null becomes an object on
    // operator[](key) and an array on operator[](index) / push_back, so
    //   json::Value doc;  doc["user"]["name"] = "x";  doc["tags"].push_back("a");
    // works. Other kinds never change: operator[](key) on a number is a checked failure.

    // The member `key`, inserted as null if absent. A null becomes an object first.
    DEGITX_API Value& operator[](std::string_view key);
    // Element `index`; an array grows with nulls to reach it, a null becomes an array first.
    // Checked: not another kind, index >= 0.
    template <detail::NumberInteger I>
    Value& operator[](I index) {
        return element_or_grow(checked_index(index));
    }
    // Reading through a const value never fails, like get(): an absent member or element, or
    // another kind, gives null.
    [[nodiscard]] const Value& operator[](std::string_view key) const noexcept { return get(key); }
    template <detail::NumberInteger I>
    [[nodiscard]] const Value& operator[](I index) const noexcept {
        return get(index);
    }
    // Appends to an array; a null becomes an array first. Checked: not another kind.
    DEGITX_API Value& push_back(Value value);
    // Removes the member `key` of an object; false if absent or this is not an object.
    DEGITX_API bool erase(std::string_view key);

    // Members of an object / elements of an array, empty for any other kind, so iteration needs
    // no kind check:  for (const auto& [key, value] : doc.get("headers").items()) ...
    [[nodiscard]] DEGITX_API std::span<const Member> items() const noexcept;
    [[nodiscard]] DEGITX_API std::span<Member> items() noexcept;
    [[nodiscard]] DEGITX_API std::span<const Value> elements() const noexcept;
    [[nodiscard]] DEGITX_API std::span<Value> elements() noexcept;
    // Elements of an array, members of an object, 0 otherwise.
    [[nodiscard]] DEGITX_API std::size_t size() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    friend bool operator==(const Value& a, const Value& b) noexcept { return a.equals(b); }

private:
    // Out of line behind an inline friend, so the operator needs no export of its own
    // (<degitx/core/export.hpp>).
    [[nodiscard]] DEGITX_API bool equals(const Value& rhs) const noexcept;

    template <detail::NumberInteger I>
    static std::size_t checked_index(I index) {
        DEGITX_CHECK_MSG(std::in_range<std::size_t>(index), "json array index {} is negative",
                         index);
        return static_cast<std::size_t>(index);
    }
    [[nodiscard]] DEGITX_API Value& element_or_grow(std::size_t index);
    // The shared immutable null returned by total lookups.
    [[nodiscard]] DEGITX_API static const Value& null_value() noexcept;

    DEGITX_API void destroy() noexcept;
    DEGITX_API void copy_payload(const Value& other); // other's payload into this, using alloc_
    DEGITX_API void steal(Value& other) noexcept;     // takes other's payload, leaves it null

    allocator_type alloc_;
    Kind kind_ = Kind::null;
    union Payload {
        bool boolean;
        std::int64_t int64 = 0;
        std::uint64_t uint64;
        double float64;
        String* string;
        Array* array;
        Object* object;
    } payload_;
};

template <class T>
std::optional<T> Value::get() const {
    if constexpr (std::same_as<T, bool>) {
        return get_bool();
    } else if constexpr (detail::NumberInteger<T>) {
        if (kind_ == Kind::int64 && std::in_range<T>(payload_.int64)) {
            return static_cast<T>(payload_.int64);
        }
        if (kind_ == Kind::uint64 && std::in_range<T>(payload_.uint64)) {
            return static_cast<T>(payload_.uint64);
        }
        return std::nullopt;
    } else if constexpr (std::floating_point<T>) {
        const std::optional<double> number = get_double();
        if (!number) {
            return std::nullopt;
        }
        if constexpr (sizeof(T) < sizeof(double)) {
            // Converting a finite double beyond the range of float is undefined behaviour.
            constexpr auto kMax = static_cast<double>((std::numeric_limits<T>::max)());
            if (std::isfinite(*number) && (*number > kMax || *number < -kMax)) {
                return std::nullopt;
            }
        }
        return static_cast<T>(*number);
    } else if constexpr (std::same_as<T, std::string_view>) {
        return get_string();
    } else if constexpr (std::same_as<T, std::string>) {
        return kind_ == Kind::string ? std::optional<T>(std::in_place, *payload_.string)
                                     : std::nullopt;
    } else {
        static_assert(sizeof(T) == 0, "json::Value::get<T>: unsupported type");
    }
}

template <detail::NumberInteger I>
const Value& Value::get(I index) const noexcept {
    if (kind_ == Kind::array && std::in_range<std::size_t>(index) &&
        static_cast<std::size_t>(index) < payload_.array->size()) {
        return (*payload_.array)[static_cast<std::size_t>(index)];
    }
    return null_value();
}

// An object member: an immutable key and a mutable value.
class Member {
public:
    using allocator_type = std::pmr::polymorphic_allocator<>;

    Member(std::string_view key, Value value, const allocator_type& alloc = {})
        : key_(key, alloc), value_(std::move(value), alloc) {}
    Member(const Member& other, const allocator_type& alloc = {})
        : key_(other.key_, alloc), value_(other.value_, alloc) {}
    Member(Member&& other) noexcept = default;
    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): moves the members
    Member(Member&& other, const allocator_type& alloc)
        : key_(std::move(other.key_), alloc), value_(std::move(other.value_), alloc) {}
    Member& operator=(const Member& other) = default;
    // NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
    Member& operator=(Member&& other) = default; // may copy between memory resources
    ~Member() = default;

    [[nodiscard]] const String& key() const noexcept { return key_; }
    [[nodiscard]] const Value& value() const noexcept { return value_; }
    [[nodiscard]] Value& value() noexcept { return value_; }

    // Structured bindings: for (auto& [key, value] : object) ...; the key stays const.
    template <std::size_t I>
    [[nodiscard]] const auto& get() const noexcept {
        if constexpr (I == 0) {
            return key_;
        } else {
            return value_;
        }
    }
    template <std::size_t I>
    [[nodiscard]] auto& get() noexcept {
        if constexpr (I == 0) {
            return std::as_const(key_);
        } else {
            return value_;
        }
    }

private:
    String key_;
    Value value_;
};

// Insertion-ordered map with unique keys. Lookup takes std::string_view.
class Object {
public:
    using allocator_type = std::pmr::polymorphic_allocator<>;
    using iterator = std::pmr::vector<Member>::iterator;
    using const_iterator = std::pmr::vector<Member>::const_iterator;

    // Members up to which lookup scans linearly; larger objects keep a hash index.
    static constexpr std::size_t kIndexThreshold = 16;

    Object() noexcept = default;
    explicit Object(const allocator_type& alloc) noexcept : members_(alloc), index_(alloc) {}
    Object(const Object& other) : Object(other, allocator_type{}) {}
    DEGITX_API Object(const Object& other, const allocator_type& alloc);
    Object(Object&& other) noexcept = default;
    DEGITX_API Object(Object&& other, const allocator_type& alloc);
    DEGITX_API Object& operator=(const Object& other);
    // NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
    DEGITX_API Object& operator=(Object&& other); // may copy between memory resources
    ~Object() = default;

    [[nodiscard]] allocator_type get_allocator() const noexcept { return members_.get_allocator(); }

    [[nodiscard]] std::size_t size() const noexcept { return members_.size(); }
    [[nodiscard]] bool empty() const noexcept { return members_.empty(); }
    [[nodiscard]] iterator begin() noexcept { return members_.begin(); }
    [[nodiscard]] iterator end() noexcept { return members_.end(); }
    [[nodiscard]] const_iterator begin() const noexcept { return members_.begin(); }
    [[nodiscard]] const_iterator end() const noexcept { return members_.end(); }

    [[nodiscard]] DEGITX_API const Value* find(std::string_view key) const noexcept;
    [[nodiscard]] DEGITX_API Value* find(std::string_view key) noexcept;
    [[nodiscard]] bool contains(std::string_view key) const noexcept {
        return find(key) != nullptr;
    }

    // The value of `key`, inserted as null if absent.
    DEGITX_API Value& operator[](std::string_view key);
    // Inserts if absent. Returns the member's value and whether it was inserted.
    DEGITX_API std::pair<Value&, bool> insert(std::string_view key, Value value);
    // Inserts, or replaces the value of an existing member (keeping its position).
    DEGITX_API Value& insert_or_assign(std::string_view key, Value value);
    // Removes the member `key`, preserving the order of the others. O(size).
    DEGITX_API bool erase(std::string_view key);

    void reserve(std::size_t members) { members_.reserve(members); }
    DEGITX_API void clear() noexcept;

    friend bool operator==(const Object& a, const Object& b) noexcept { return a.equals(b); }

private:
    [[nodiscard]] DEGITX_API bool equals(const Object& rhs) const noexcept;

    static constexpr std::size_t kNotFound = (std::numeric_limits<std::size_t>::max)();

    [[nodiscard]] DEGITX_API std::size_t find_position(std::string_view key) const noexcept;
    DEGITX_API Value& append(std::string_view key, Value value); // key known to be absent
    DEGITX_API void rebuild_index();
    DEGITX_API void index_position(std::size_t position) noexcept;

    std::pmr::vector<Member> members_;
    // Open addressing over member positions + 1 (0 = empty slot); empty below the threshold.
    std::pmr::vector<std::uint32_t> index_;
};

// An array value from a list of elements: json::array({1, "two", nullptr}).
[[nodiscard]] DEGITX_API Value array(std::initializer_list<Value> elements = {},
                                     const Value::allocator_type& alloc = {});

// An object value from key/value pairs; a repeated key keeps the last value:
// json::object({{"id", 7}, {"name", "x"}}).
[[nodiscard]] DEGITX_API Value
object(std::initializer_list<std::pair<std::string_view, Value>> members = {},
       const Value::allocator_type& alloc = {});

} // namespace degitx::json

// Standard customization points keep their standard names.
// NOLINTBEGIN(readability-identifier-naming)
template <>
struct std::tuple_size<degitx::json::Member> : std::integral_constant<std::size_t, 2> {};
template <>
struct std::tuple_element<0, degitx::json::Member> {
    using type = const degitx::json::String;
};
template <>
struct std::tuple_element<1, degitx::json::Member> {
    using type = degitx::json::Value;
};
// NOLINTEND(readability-identifier-naming)
