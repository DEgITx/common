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
// Size: a Value is 16 bytes: its memory_resource and kind in one word (the kind in the pointer's
// low bits where the resource's alignment leaves three free, beside it on 32-bit targets), and
// the scalar or a pointer to the string / array / object node.
//
// Destruction, copying, comparison and writing recurse over nesting; the parser limits depth
// (ParseOptions::max_depth), documents built by hand should stay similarly shallow.
// Thread-safety: like std containers (concurrent const access is safe).

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/hash.hpp>

#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

// A Value's memory resource and kind. Packed into one word where memory_resource objects leave
// the three low bits of their address free (alignment 8: every 64-bit target), side by side
// otherwise (there a pointer is 4 bytes and the Value is 16 bytes either way).
// Builds values and objects in place for the DOM parser (parse.cpp).
struct DomAccess;

template <bool Packed = (alignof(std::pmr::memory_resource) >= 8)>
class ResourceKind {
public:
    ResourceKind(std::pmr::memory_resource* resource, Kind kind) noexcept
        // NOLINTNEXTLINE(performance-no-int-to-ptr): tagged pointer, see the class comment
        : bits_(reinterpret_cast<std::uintptr_t>(resource) | static_cast<std::uintptr_t>(kind)) {}

    [[nodiscard]] std::pmr::memory_resource* resource() const noexcept {
        // NOLINTNEXTLINE(performance-no-int-to-ptr): tagged pointer, see the class comment
        return reinterpret_cast<std::pmr::memory_resource*>(bits_ & ~kKindMask);
    }
    [[nodiscard]] Kind kind() const noexcept { return static_cast<Kind>(bits_ & kKindMask); }
    void set_kind(Kind kind) noexcept {
        bits_ = (bits_ & ~kKindMask) | static_cast<std::uintptr_t>(kind);
    }

private:
    static constexpr std::uintptr_t kKindMask = 7;
    static_assert(static_cast<std::uintptr_t>(Kind::object) <= kKindMask);

    std::uintptr_t bits_;
};

template <>
class ResourceKind<false> {
public:
    ResourceKind(std::pmr::memory_resource* resource, Kind kind) noexcept
        : resource_(resource), kind_(kind) {}

    [[nodiscard]] std::pmr::memory_resource* resource() const noexcept { return resource_; }
    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    void set_kind(Kind kind) noexcept { kind_ = kind; }

private:
    std::pmr::memory_resource* resource_;
    Kind kind_;
};

} // namespace detail

class Value {
public:
    using allocator_type = std::pmr::polymorphic_allocator<>;

    // null
    Value() noexcept : Value(allocator_type{}) {}
    explicit Value(const allocator_type& alloc) noexcept : header_(alloc.resource(), Kind::null) {}
    Value(std::nullptr_t, const allocator_type& alloc = {}) noexcept
        : header_(alloc.resource(), Kind::null) {}

    // A template so that pointers and other types convertible to bool do not select it.
    template <std::same_as<bool> B>
    Value(B value, const allocator_type& alloc = {}) noexcept
        : header_(alloc.resource(), Kind::boolean) {
        payload_.boolean = value;
    }

    template <detail::NumberInteger I>
    Value(I value, const allocator_type& alloc = {}) noexcept
        : header_(alloc.resource(), Kind::int64) {
        if constexpr (std::is_signed_v<I>) {
            payload_.int64 = value;
        } else if (static_cast<std::uint64_t>(value) <=
                   static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
            payload_.int64 = static_cast<std::int64_t>(value);
        } else {
            header_.set_kind(Kind::uint64);
            payload_.uint64 = value;
        }
    }

    template <std::floating_point F>
    Value(F value, const allocator_type& alloc = {}) noexcept
        : header_(alloc.resource(), Kind::float64) {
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
    Value(Value&& other) noexcept : header_(other.header_), payload_(other.payload_) {
        other.header_.set_kind(Kind::null);
    }
    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): steals or copies
    Value(Value&& other, const allocator_type& alloc) : header_(alloc.resource(), Kind::null) {
        if (resource() == other.resource()) {
            steal(other);
        } else {
            take_from_other_resource(other);
        }
    }
    DEGITX_API Value& operator=(const Value& other);
    // Not noexcept: between different memory resources a move copies (std::pmr semantics).
    // NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
    Value& operator=(Value&& other) {
        if (resource() != other.resource()) {
            move_between_resources(other);
            return *this;
        }
        // Taken out first: `other` may be a descendant of this value (or this value itself).
        const Payload payload = other.payload_;
        const Kind kind = other.kind();
        other.header_.set_kind(Kind::null);
        destroy();
        payload_ = payload;
        header_.set_kind(kind);
        return *this;
    }
    ~Value() { destroy(); }

    [[nodiscard]] allocator_type get_allocator() const noexcept { return resource(); }

    // --- Kind ----------------------------------------------------------------------------------
    [[nodiscard]] Kind kind() const noexcept { return header_.kind(); }
    [[nodiscard]] bool is_null() const noexcept { return kind() == Kind::null; }
    [[nodiscard]] bool is_bool() const noexcept { return kind() == Kind::boolean; }
    [[nodiscard]] bool is_number() const noexcept {
        return kind() == Kind::int64 || kind() == Kind::uint64 || kind() == Kind::float64;
    }
    [[nodiscard]] bool is_integer() const noexcept {
        return kind() == Kind::int64 || kind() == Kind::uint64;
    }
    [[nodiscard]] bool is_string() const noexcept { return kind() == Kind::string; }
    [[nodiscard]] bool is_array() const noexcept { return kind() == Kind::array; }
    [[nodiscard]] bool is_object() const noexcept { return kind() == Kind::object; }

    // --- Checked-free access: empty for another kind ----------------------------------------
    [[nodiscard]] std::optional<bool> get_bool() const noexcept {
        return is_bool() ? std::optional<bool>(payload_.boolean) : std::nullopt;
    }
    // Integers that fit the type; doubles are not converted.
    [[nodiscard]] std::optional<std::int64_t> get_int64() const noexcept {
        return kind() == Kind::int64 ? std::optional<std::int64_t>(payload_.int64) : std::nullopt;
    }
    [[nodiscard]] std::optional<std::uint64_t> get_uint64() const noexcept {
        if (kind() == Kind::uint64) {
            return payload_.uint64;
        }
        if (kind() == Kind::int64 && payload_.int64 >= 0) {
            return static_cast<std::uint64_t>(payload_.int64);
        }
        return std::nullopt;
    }
    // Any number (integers are converted, possibly rounded above 2^53).
    [[nodiscard]] std::optional<double> get_double() const noexcept {
        switch (kind()) {
        case Kind::int64:
            return static_cast<double>(payload_.int64);
        case Kind::uint64:
            return static_cast<double>(payload_.uint64);
        case Kind::float64:
            return payload_.float64;
        default:
            return std::nullopt;
        }
    }
    [[nodiscard]] std::optional<std::string_view> get_string() const noexcept {
        return is_string() ? std::optional<std::string_view>(*payload_.string) : std::nullopt;
    }
    [[nodiscard]] const Array* get_array() const noexcept {
        return is_array() ? payload_.array : nullptr;
    }
    // NOLINTNEXTLINE(readability-make-member-function-const): mutable access to the node
    [[nodiscard]] Array* get_array() noexcept { return is_array() ? payload_.array : nullptr; }
    [[nodiscard]] const Object* get_object() const noexcept {
        return is_object() ? payload_.object : nullptr;
    }
    // NOLINTNEXTLINE(readability-make-member-function-const): mutable access to the node
    [[nodiscard]] Object* get_object() noexcept { return is_object() ? payload_.object : nullptr; }

    // --- Checked access: DEGITX_CHECK failure for another kind -------------------------------
    [[nodiscard]] bool as_bool() const {
        expect(is_bool(), "boolean");
        return payload_.boolean;
    }
    [[nodiscard]] std::int64_t as_int64() const { // int64 kind only
        expect(kind() == Kind::int64, "int64");
        return payload_.int64;
    }
    [[nodiscard]] std::uint64_t as_uint64() const { // non-negative integers
        const std::optional<std::uint64_t> value = get_uint64();
        expect(value.has_value(), "a non-negative integer");
        return value.value_or(0);
    }
    [[nodiscard]] double as_double() const { // any number
        const std::optional<double> value = get_double();
        expect(value.has_value(), "a number");
        return value.value_or(0);
    }
    [[nodiscard]] const String& as_string() const {
        expect(is_string(), "string");
        return *payload_.string;
    }
    [[nodiscard]] String& as_string() {
        expect(is_string(), "string");
        return *payload_.string;
    }
    [[nodiscard]] const Array& as_array() const {
        expect(is_array(), "array");
        return *payload_.array;
    }
    [[nodiscard]] Array& as_array() {
        expect(is_array(), "array");
        return *payload_.array;
    }
    [[nodiscard]] const Object& as_object() const {
        expect(is_object(), "object");
        return *payload_.object;
    }
    [[nodiscard]] Object& as_object() {
        expect(is_object(), "object");
        return *payload_.object;
    }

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
                         to_string(kind()));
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
    friend struct detail::DomAccess;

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

    [[nodiscard]] std::pmr::memory_resource* resource() const noexcept {
        return header_.resource();
    }

    // A checked failure unless `ok`, naming the kind the caller expected.
    void expect(bool ok, const char* expected) const {
        DEGITX_CHECK_MSG(ok, "json::Value is {}, not {}", to_string(kind()), expected);
    }

    // Frees a string / array / object node and leaves the value null; scalars stay inline.
    void destroy() noexcept {
        if (kind() >= Kind::string) {
            destroy_node();
        }
    }
    DEGITX_API void destroy_node() noexcept;
    DEGITX_API void copy_payload(const Value& other); // other's payload into this, our resource
    void steal(Value& other) noexcept {               // takes other's payload, leaves it null
        payload_ = other.payload_;
        header_.set_kind(other.kind());
        other.header_.set_kind(Kind::null);
    }
    DEGITX_API void move_between_resources(Value& other);
    DEGITX_API void take_from_other_resource(Value& other); // steals if equal, else copies

    detail::ResourceKind<> header_;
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

static_assert(sizeof(Value) == 16);

template <class T>
std::optional<T> Value::get() const {
    if constexpr (std::same_as<T, bool>) {
        return get_bool();
    } else if constexpr (detail::NumberInteger<T>) {
        if (kind() == Kind::int64 && std::in_range<T>(payload_.int64)) {
            return static_cast<T>(payload_.int64);
        }
        if (kind() == Kind::uint64 && std::in_range<T>(payload_.uint64)) {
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
        return kind() == Kind::string ? std::optional<T>(std::in_place, *payload_.string)
                                      : std::nullopt;
    } else {
        static_assert(sizeof(T) == 0, "json::Value::get<T>: unsupported type");
    }
}

template <detail::NumberInteger I>
const Value& Value::get(I index) const noexcept {
    if (kind() == Kind::array && std::in_range<std::size_t>(index) &&
        static_cast<std::size_t>(index) < payload_.array->size()) {
        return (*payload_.array)[static_cast<std::size_t>(index)];
    }
    return null_value();
}

namespace detail {

// An object member's key: up to kInline bytes in place, a longer one allocated from the
// member's memory resource. The key does not store the resource: its Member passes it in, and
// releases the key.
class Key {
public:
    static constexpr std::size_t kInline = 20;

    Key() noexcept = default;
    Key(std::string_view text, std::pmr::memory_resource* resource) { assign(text, resource); }
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    // Takes other's characters (both in the same resource); `other` is left empty.
    Key(Key&& other) noexcept : bytes_(other.bytes_), size_(std::exchange(other.size_, 0)) {}
    Key& operator=(Key&&) = delete; // the owner releases first, then take()s
    ~Key() = default;               // the owner releases

    [[nodiscard]] std::string_view view() const noexcept {
        return {size_ <= kInline ? bytes_.data() : heap(), size_};
    }

    // Requires an empty key.
    void assign(std::string_view text, std::pmr::memory_resource* resource) {
        const char* const data = text.data();
        const std::size_t size = text.size();
        DEGITX_CHECK_MSG(size <= (std::numeric_limits<std::uint32_t>::max)(),
                         "json object key of {} bytes", size);
        if (size <= kInline) {
            if (size != 0) { // an empty view may have a null data(): memcpy from null is UB
                std::memcpy(bytes_.data(), data, size);
            }
        } else {
            auto* const copy = static_cast<char*>(resource->allocate(size, 1));
            std::memcpy(copy, data, size);
            std::memcpy(bytes_.data(), static_cast<const void*>(&copy), sizeof copy);
        }
        size_ = static_cast<std::uint32_t>(size);
    }
    // Requires an empty key.
    void take(Key& other) noexcept {
        bytes_ = other.bytes_;
        size_ = std::exchange(other.size_, 0);
    }
    void release(std::pmr::memory_resource* resource) noexcept {
        if (size_ > kInline) {
            resource->deallocate(heap(), size_, 1);
        }
        size_ = 0;
    }

private:
    [[nodiscard]] char* heap() const noexcept {
        char* copy = nullptr;
        std::memcpy(static_cast<void*>(&copy), bytes_.data(), sizeof copy);
        return copy;
    }

    std::array<char, kInline> bytes_{}; // the characters, or a pointer to them
    std::uint32_t size_ = 0;
};

} // namespace detail

// An object member: an immutable key and a mutable value. Its value's memory resource holds
// the key too.
class Member {
public:
    using allocator_type = std::pmr::polymorphic_allocator<>;

    Member(std::string_view key, Value value, const allocator_type& alloc = {})
        : value_(std::move(value), alloc), key_(key, alloc.resource()) {}
    // A member whose value is null.
    Member(std::string_view key, const allocator_type& alloc)
        : value_(alloc), key_(key, alloc.resource()) {}
    Member(const Member& other, const allocator_type& alloc = {})
        : value_(other.value_, alloc), key_(other.key(), alloc.resource()) {}
    Member(Member&& other) noexcept
        : value_(std::move(other.value_)), key_(std::move(other.key_)) {}
    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): moves or copies
    Member(Member&& other, const allocator_type& alloc) : value_(std::move(other.value_), alloc) {
        if (same_resource(resource(), other.resource())) {
            key_.take(other.key_);
        } else {
            key_.assign(other.key(), resource());
        }
    }
    Member& operator=(const Member& other) {
        if (this != &other) {
            value_ = other.value_;
            replace_key(other.key());
        }
        return *this;
    }
    // May copy between memory resources.
    // NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
    Member& operator=(Member&& other) {
        if (this != &other) {
            value_ = std::move(other.value_);
            if (same_resource(resource(), other.resource())) {
                key_.release(resource());
                key_.take(other.key_);
            } else {
                replace_key(other.key());
            }
        }
        return *this;
    }
    ~Member() { key_.release(resource()); }

    [[nodiscard]] std::string_view key() const noexcept { return key_.view(); }
    [[nodiscard]] const Value& value() const noexcept { return value_; }
    [[nodiscard]] Value& value() noexcept { return value_; }

    // Structured bindings: for (auto& [key, value] : object) ...; the key is a string_view.
    template <std::size_t I>
    [[nodiscard]] decltype(auto) get() const noexcept {
        if constexpr (I == 0) {
            return key();
        } else {
            return (value_);
        }
    }
    template <std::size_t I>
    [[nodiscard]] decltype(auto) get() noexcept {
        if constexpr (I == 0) {
            return key();
        } else {
            return (value_);
        }
    }

private:
    [[nodiscard]] std::pmr::memory_resource* resource() const noexcept {
        return value_.get_allocator().resource();
    }
    static bool same_resource(std::pmr::memory_resource* a, std::pmr::memory_resource* b) noexcept {
        return a == b || a->is_equal(*b);
    }
    void replace_key(std::string_view key) {
        detail::Key replacement(key, resource());
        key_.release(resource());
        key_.take(replacement);
    }

    Value value_;
    detail::Key key_;
};

namespace detail {

// Whether two keys are equal. Keys are mostly short: up to 16 bytes they are compared with two
// overlapping loads each instead of a call to memcmp.
[[nodiscard]] DEGITX_FORCEINLINE bool same_key(std::string_view a, std::string_view b) noexcept {
    const std::size_t size = a.size();
    if (size != b.size()) {
        return false;
    }
    const char* x = a.data();
    const char* y = b.data();
    if (size > 16) {
        return std::memcmp(x, y, size) == 0;
    }
    if (size >= 8) {
        return ((read_le<std::uint64_t>(x) ^ read_le<std::uint64_t>(y)) |
                (read_le<std::uint64_t>(x + size - 8) ^ read_le<std::uint64_t>(y + size - 8))) == 0;
    }
    if (size >= 4) {
        return ((read_le<std::uint32_t>(x) ^ read_le<std::uint32_t>(y)) |
                (read_le<std::uint32_t>(x + size - 4) ^ read_le<std::uint32_t>(y + size - 4))) == 0;
    }
    for (std::size_t i = 0; i < size; ++i) {
        if (x[i] != y[i]) {
            return false;
        }
    }
    return true;
}

// The hash index of a large Object: open addressing with linear probing over member positions,
// load factor at most 1/2. Each slot keeps 32 bits of the key's hash, which pick the slot and are
// compared before the key, so a probe reads a member only when its hash matches and growing the
// table never hashes a key again. The memory comes from the owner's resource, passed in.
class KeyIndex {
public:
    struct Slot {
        std::uint32_t position; // member position + 1; 0 = empty slot
        std::uint32_t hash;
    };
    // Where a key is, or the empty slot where it would go.
    struct Probe {
        std::size_t slot;
        std::size_t position; // kAbsent if the key is not there
    };
    static constexpr std::size_t kAbsent = (std::numeric_limits<std::size_t>::max)();

    KeyIndex() noexcept = default;
    KeyIndex(const KeyIndex&) = delete;
    KeyIndex& operator=(const KeyIndex&) = delete;
    KeyIndex(KeyIndex&& other) noexcept
        : slots_(std::exchange(other.slots_, nullptr)), size_(std::exchange(other.size_, 0)) {}
    KeyIndex& operator=(KeyIndex&& other) noexcept {
        std::swap(slots_, other.slots_);
        std::swap(size_, other.size_);
        return *this;
    }
    ~KeyIndex() { DEGITX_ASSERT_MSG(slots_ == nullptr, "json KeyIndex not released"); }

    [[nodiscard]] DEGITX_FORCEINLINE static std::uint32_t hash(std::string_view key) noexcept {
        return static_cast<std::uint32_t>(hash_bytes(key) >> 32U);
    }

    [[nodiscard]] bool empty() const noexcept { return slots_ == nullptr; }

    // Finds the key whose hash() is `hash`; matches(position) says whether a member has it.
    template <class Matches>
    [[nodiscard]] DEGITX_FORCEINLINE Probe find(std::uint32_t hash,
                                                const Matches& matches) const noexcept {
        const std::size_t mask = size_ - 1;
        for (std::size_t slot = hash & mask;; slot = (slot + 1) & mask) {
            const Slot& entry = slots_[slot];
            if (entry.position == 0) {
                return {.slot = slot, .position = kAbsent};
            }
            if (entry.hash == hash && matches(entry.position - 1)) {
                return {.slot = slot, .position = entry.position - 1};
            }
        }
    }
    // Records a member at an empty slot found by find(), with room for it (fits()).
    void insert(std::size_t slot, std::size_t position, std::uint32_t hash) noexcept {
        // Field by field: a Slot built first and copied makes MSVC store two halves and load
        // the whole, which stalls.
        slots_[slot].position = static_cast<std::uint32_t>(position + 1);
        slots_[slot].hash = hash;
    }
    // Records a member at the first free slot for its hash, with room for it (fits()).
    void place(std::size_t position, std::uint32_t hash) noexcept {
        const std::size_t mask = size_ - 1;
        std::size_t slot = hash & mask;
        while (slots_[slot].position != 0) {
            slot = (slot + 1) & mask;
        }
        insert(slot, position, hash);
    }
    // Whether `members` members keep the load factor at most 1/2.
    [[nodiscard]] bool fits(std::size_t members) const noexcept { return members * 2 <= size_; }

    // A table for `members` members, from their keys (key_at(0) .. key_at(members - 1)).
    template <class KeyAt>
    void build(std::size_t members, const KeyAt& key_at, std::pmr::memory_resource* resource) {
        allocate(members, resource);
        for (std::size_t position = 0; position < members; ++position) {
            place(position, hash(key_at(position)));
        }
    }
    // Doubles the table (keeps the hashes, rehashes nothing).
    void grow(std::pmr::memory_resource* resource);
    // After the member at `position` was removed from `members` remaining ones.
    void remove(std::size_t position, std::size_t members, std::pmr::memory_resource* resource);
    void copy_from(const KeyIndex& other, std::pmr::memory_resource* resource);
    void release(std::pmr::memory_resource* resource) noexcept;

private:
    // An empty table sized for `members` (this one must have none).
    void allocate(std::size_t members, std::pmr::memory_resource* resource);

    Slot* slots_ = nullptr;
    std::size_t size_ = 0; // a power of two; 0 without a table
};

} // namespace detail

// Insertion-ordered map with unique keys. Lookup takes std::string_view.
class Object {
public:
    using allocator_type = std::pmr::polymorphic_allocator<>;
    using iterator = std::pmr::vector<Member>::iterator;
    using const_iterator = std::pmr::vector<Member>::const_iterator;

    // Members up to which lookup scans linearly; larger objects keep a hash index.
    static constexpr std::size_t kIndexThreshold = 16;

    Object() noexcept = default;
    explicit Object(const allocator_type& alloc) noexcept : members_(alloc) {}
    Object(const Object& other) : Object(other, allocator_type{}) {}
    DEGITX_API Object(const Object& other, const allocator_type& alloc);
    Object(Object&& other) noexcept
        : members_(std::move(other.members_)), index_(std::move(other.index_)) {}
    DEGITX_API Object(Object&& other, const allocator_type& alloc);
    DEGITX_API Object& operator=(const Object& other);
    // NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
    DEGITX_API Object& operator=(Object&& other); // may copy between memory resources
    DEGITX_API ~Object();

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
    friend class Value;
    friend struct detail::DomAccess;

    // The implementations behind the members taking a key. They take it by reference, inlined:
    // a key passed on by value is copied through memory, and on MSVC that copy stalls (the
    // caller stores the view in two 8-byte halves, the copy loads it in one 16-byte load).
    // Where `key` is, or where it would be inserted (slot of the index, if there is one).
    [[nodiscard]] detail::KeyIndex::Probe locate(const std::string_view& key,
                                                 std::uint32_t& hash) const noexcept;
    [[nodiscard]] const Value* find_key(const std::string_view& key) const noexcept;
    [[nodiscard]] Value* find_key(const std::string_view& key) noexcept;
    Value& subscript(const std::string_view& key);
    // Adds a member known to be absent; `slot` and `hash` come from locate().
    Value& add(std::size_t slot, std::uint32_t hash, const std::string_view& key);
    [[nodiscard]] std::pmr::memory_resource* resource() const noexcept {
        return members_.get_allocator().resource();
    }
    [[nodiscard]] DEGITX_API bool equals(const Object& rhs) const noexcept;

    std::pmr::vector<Member> members_;
    detail::KeyIndex index_; // empty up to kIndexThreshold members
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
    using type = const std::string_view;
};
template <>
struct std::tuple_element<1, degitx::json::Member> {
    using type = degitx::json::Value;
};
// NOLINTEND(readability-identifier-naming)
