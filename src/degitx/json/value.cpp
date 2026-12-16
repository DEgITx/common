#include <degitx/core/hash.hpp>
#include <degitx/json/value.hpp>

#include <algorithm>
#include <bit>

namespace degitx::json {

std::string_view to_string(Kind kind) noexcept {
    switch (kind) {
    case Kind::null:
        return "null";
    case Kind::boolean:
        return "boolean";
    case Kind::int64:
        return "int64";
    case Kind::uint64:
        return "uint64";
    case Kind::float64:
        return "float64";
    case Kind::string:
        return "string";
    case Kind::array:
        return "array";
    case Kind::object:
        return "object";
    }
    return "unknown";
}

// --- Value: lifetime -------------------------------------------------------------------------

Value::Value(std::string_view text, const allocator_type& alloc)
    : alloc_(alloc), kind_(Kind::string) {
    payload_.string = alloc_.new_object<String>(text);
}

// Sink parameters, moved into the new node (the analyzer does not see through new_object).
// NOLINTNEXTLINE(performance-unnecessary-value-param)
Value::Value(Array array, const allocator_type& alloc) : alloc_(alloc), kind_(Kind::array) {
    payload_.array = alloc_.new_object<Array>(std::move(array));
}

// NOLINTNEXTLINE(performance-unnecessary-value-param)
Value::Value(Object object, const allocator_type& alloc) : alloc_(alloc), kind_(Kind::object) {
    payload_.object = alloc_.new_object<Object>(std::move(object));
}

Value::Value(const Value& other, const allocator_type& alloc) : alloc_(alloc) {
    copy_payload(other);
}

Value::Value(Value&& other) noexcept : alloc_(other.alloc_) {
    steal(other);
}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): steals or copies the payload
Value::Value(Value&& other, const allocator_type& alloc) : alloc_(alloc) {
    if (alloc_ == other.alloc_) {
        steal(other);
    } else {
        copy_payload(other);
    }
}

Value& Value::operator=(const Value& other) {
    if (this != &other) {
        // Through a temporary: `other` may be a descendant of this value.
        Value copy(other, alloc_);
        destroy();
        steal(copy);
    }
    return *this;
}

// NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
Value& Value::operator=(Value&& other) {
    if (this != &other) {
        Value taken(std::move(other), alloc_);
        destroy();
        steal(taken);
    }
    return *this;
}

void Value::destroy() noexcept {
    switch (kind_) {
    case Kind::string:
        alloc_.delete_object(payload_.string);
        break;
    case Kind::array:
        alloc_.delete_object(payload_.array);
        break;
    case Kind::object:
        alloc_.delete_object(payload_.object);
        break;
    default:
        break;
    }
    kind_ = Kind::null;
}

void Value::copy_payload(const Value& other) {
    switch (other.kind_) {
    case Kind::null:
        break;
    case Kind::boolean:
        payload_.boolean = other.payload_.boolean;
        break;
    case Kind::int64:
        payload_.int64 = other.payload_.int64;
        break;
    case Kind::uint64:
        payload_.uint64 = other.payload_.uint64;
        break;
    case Kind::float64:
        payload_.float64 = other.payload_.float64;
        break;
    case Kind::string:
        payload_.string = alloc_.new_object<String>(*other.payload_.string);
        break;
    case Kind::array:
        payload_.array = alloc_.new_object<Array>(*other.payload_.array);
        break;
    case Kind::object:
        payload_.object = alloc_.new_object<Object>(*other.payload_.object);
        break;
    }
    kind_ = other.kind_;
}

void Value::steal(Value& other) noexcept {
    switch (other.kind_) {
    case Kind::null:
        break;
    case Kind::boolean:
        payload_.boolean = other.payload_.boolean;
        break;
    case Kind::int64:
        payload_.int64 = other.payload_.int64;
        break;
    case Kind::uint64:
        payload_.uint64 = other.payload_.uint64;
        break;
    case Kind::float64:
        payload_.float64 = other.payload_.float64;
        break;
    case Kind::string:
        payload_.string = other.payload_.string;
        break;
    case Kind::array:
        payload_.array = other.payload_.array;
        break;
    case Kind::object:
        payload_.object = other.payload_.object;
        break;
    }
    kind_ = other.kind_;
    other.kind_ = Kind::null;
}

// --- Value: access -----------------------------------------------------------------------------

std::optional<bool> Value::get_bool() const noexcept {
    return kind_ == Kind::boolean ? std::optional<bool>(payload_.boolean) : std::nullopt;
}

std::optional<std::int64_t> Value::get_int64() const noexcept {
    return kind_ == Kind::int64 ? std::optional<std::int64_t>(payload_.int64) : std::nullopt;
}

std::optional<std::uint64_t> Value::get_uint64() const noexcept {
    if (kind_ == Kind::uint64) {
        return payload_.uint64;
    }
    if (kind_ == Kind::int64 && payload_.int64 >= 0) {
        return static_cast<std::uint64_t>(payload_.int64);
    }
    return std::nullopt;
}

std::optional<double> Value::get_double() const noexcept {
    switch (kind_) {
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

std::optional<std::string_view> Value::get_string() const noexcept {
    return kind_ == Kind::string ? std::optional<std::string_view>(*payload_.string) : std::nullopt;
}

const Array* Value::get_array() const noexcept {
    return kind_ == Kind::array ? payload_.array : nullptr;
}

Array* Value::get_array() noexcept {
    return kind_ == Kind::array ? payload_.array : nullptr;
}

const Object* Value::get_object() const noexcept {
    return kind_ == Kind::object ? payload_.object : nullptr;
}

Object* Value::get_object() noexcept {
    return kind_ == Kind::object ? payload_.object : nullptr;
}

namespace {

void check_kind(bool ok, Kind actual, std::string_view expected) {
    DEGITX_CHECK_MSG(ok, "json::Value is {}, not {}", to_string(actual), expected);
}

} // namespace

bool Value::as_bool() const {
    check_kind(kind_ == Kind::boolean, kind_, "boolean");
    return payload_.boolean;
}

std::int64_t Value::as_int64() const {
    check_kind(kind_ == Kind::int64, kind_, "int64");
    return payload_.int64;
}

std::uint64_t Value::as_uint64() const {
    const std::optional<std::uint64_t> value = get_uint64();
    check_kind(value.has_value(), kind_, "a non-negative integer");
    return value.value_or(0);
}

double Value::as_double() const {
    const std::optional<double> value = get_double();
    check_kind(value.has_value(), kind_, "a number");
    return value.value_or(0);
}

const String& Value::as_string() const {
    check_kind(kind_ == Kind::string, kind_, "string");
    return *payload_.string;
}

String& Value::as_string() {
    check_kind(kind_ == Kind::string, kind_, "string");
    return *payload_.string;
}

const Array& Value::as_array() const {
    check_kind(kind_ == Kind::array, kind_, "array");
    return *payload_.array;
}

Array& Value::as_array() {
    check_kind(kind_ == Kind::array, kind_, "array");
    return *payload_.array;
}

const Object& Value::as_object() const {
    check_kind(kind_ == Kind::object, kind_, "object");
    return *payload_.object;
}

Object& Value::as_object() {
    check_kind(kind_ == Kind::object, kind_, "object");
    return *payload_.object;
}

const Value* Value::find(std::string_view key) const noexcept {
    return kind_ == Kind::object ? payload_.object->find(key) : nullptr;
}

Value* Value::find(std::string_view key) noexcept {
    return kind_ == Kind::object ? payload_.object->find(key) : nullptr;
}

Value::Value(std::initializer_list<Value> elements, const allocator_type& alloc) : alloc_(alloc) {
    const bool is_object =
        elements.size() != 0 && std::ranges::all_of(elements, [](const Value& element) {
            return element.is_array() && element.size() == 2 &&
                   element.payload_.array->front().is_string();
        });
    if (is_object) {
        Object object(alloc_);
        object.reserve(elements.size());
        for (const Value& pair : elements) {
            const Array& entry = *pair.payload_.array;
            object.insert_or_assign(*entry[0].payload_.string, entry[1]);
        }
        *this = Value(std::move(object), alloc_);
    } else {
        Array array(alloc_);
        array.reserve(elements.size());
        for (const Value& element : elements) {
            array.push_back(element);
        }
        *this = Value(std::move(array), alloc_);
    }
}

Value& Value::operator[](std::string_view key) {
    if (kind_ == Kind::null) {
        *this = Value(Object(alloc_), alloc_);
    }
    return as_object()[key];
}

bool Value::erase(std::string_view key) {
    return kind_ == Kind::object && payload_.object->erase(key);
}

std::span<const Member> Value::items() const noexcept {
    return kind_ == Kind::object
               ? std::span<const Member>(payload_.object->begin(), payload_.object->end())
               : std::span<const Member>();
}

std::span<Member> Value::items() noexcept {
    return kind_ == Kind::object
               ? std::span<Member>(payload_.object->begin(), payload_.object->end())
               : std::span<Member>();
}

std::span<const Value> Value::elements() const noexcept {
    return kind_ == Kind::array ? std::span<const Value>(*payload_.array)
                                : std::span<const Value>();
}

std::span<Value> Value::elements() noexcept {
    return kind_ == Kind::array ? std::span<Value>(*payload_.array) : std::span<Value>();
}

Value& Value::element_or_grow(std::size_t index) {
    if (kind_ == Kind::null) {
        *this = Value(Array(alloc_), alloc_);
    }
    Array& array = as_array();
    if (index >= array.size()) {
        array.resize(index + 1);
    }
    return array[index];
}

const Value& Value::null_value() noexcept {
    static const Value kNull(nullptr);
    return kNull;
}

const Value& Value::get(std::string_view key) const noexcept {
    const Value* member = find(key);
    return member != nullptr ? *member : null_value();
}

// NOLINTNEXTLINE(performance-unnecessary-value-param): moved into the array
Value& Value::push_back(Value value) {
    if (kind_ == Kind::null) {
        *this = Value(Array(alloc_), alloc_);
    }
    return as_array().emplace_back(std::move(value));
}

std::size_t Value::size() const noexcept {
    switch (kind_) {
    case Kind::array:
        return payload_.array->size();
    case Kind::object:
        return payload_.object->size();
    default:
        return 0;
    }
}

namespace {

// Numbers compare by value across int64 / uint64 / float64. The kinds are checked first, so
// value_or never supplies its fallback.
bool numbers_equal(const Value& a, const Value& b) noexcept {
    if (a.kind() != Kind::float64 && b.kind() != Kind::float64) {
        // Integers have one representation each: int64 below 2^63, uint64 above.
        if (a.kind() != b.kind()) {
            return false;
        }
        return a.kind() == Kind::int64 ? a.get_int64().value_or(0) == b.get_int64().value_or(0)
                                       : a.get_uint64().value_or(0) == b.get_uint64().value_or(0);
    }
    if (a.kind() == Kind::float64 && b.kind() == Kind::float64) {
        return a.get_double().value_or(0) == b.get_double().value_or(0);
    }
    // Integer vs double: equal only if the double is exactly that integer.
    const Value& real = a.kind() == Kind::float64 ? a : b;
    const Value& integer = a.kind() == Kind::float64 ? b : a;
    const double d = real.get_double().value_or(0);
    if (integer.kind() == Kind::int64) {
        return d >= -0x1p63 && d < 0x1p63 &&
               static_cast<double>(static_cast<std::int64_t>(d)) == d &&
               static_cast<std::int64_t>(d) == integer.get_int64().value_or(0);
    }
    return d >= 0 && d < 0x1p64 && static_cast<double>(static_cast<std::uint64_t>(d)) == d &&
           static_cast<std::uint64_t>(d) == integer.get_uint64().value_or(0);
}

} // namespace

bool Value::equals(const Value& rhs) const noexcept {
    const Value& a = *this;
    const Value& b = rhs;
    if (a.is_number() && b.is_number()) {
        return numbers_equal(a, b);
    }
    if (a.kind_ != b.kind_) {
        return false;
    }
    switch (a.kind_) {
    case Kind::null:
        return true;
    case Kind::boolean:
        return a.payload_.boolean == b.payload_.boolean;
    case Kind::string:
        return *a.payload_.string == *b.payload_.string;
    case Kind::array:
        return *a.payload_.array == *b.payload_.array;
    case Kind::object:
        return *a.payload_.object == *b.payload_.object;
    default:
        return false; // numbers handled above
    }
}

// --- Object ------------------------------------------------------------------------------------

Object::Object(const Object& other, const allocator_type& alloc)
    : members_(other.members_, alloc), index_(other.index_, alloc) {}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): moves the members
Object::Object(Object&& other, const allocator_type& alloc)
    : members_(std::move(other.members_), alloc), index_(std::move(other.index_), alloc) {}

Object& Object::operator=(const Object& other) {
    if (this != &other) {
        members_ = other.members_;
        index_ = other.index_;
    }
    return *this;
}

// NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
Object& Object::operator=(Object&& other) {
    if (this != &other) {
        members_ = std::move(other.members_);
        index_ = std::move(other.index_);
    }
    return *this;
}

std::size_t Object::find_position(std::string_view key) const noexcept {
    if (index_.empty()) {
        for (std::size_t i = 0; i < members_.size(); ++i) {
            if (members_[i].key() == key) {
                return i;
            }
        }
        return kNotFound;
    }
    const std::size_t mask = index_.size() - 1;
    for (std::size_t slot = static_cast<std::size_t>(hash_bytes(key)) & mask;;
         slot = (slot + 1) & mask) {
        const std::uint32_t entry = index_[slot];
        if (entry == 0) {
            return kNotFound;
        }
        if (members_[entry - 1].key() == key) {
            return entry - 1;
        }
    }
}

const Value* Object::find(std::string_view key) const noexcept {
    const std::size_t position = find_position(key);
    return position == kNotFound ? nullptr : &members_[position].value();
}

Value* Object::find(std::string_view key) noexcept {
    const std::size_t position = find_position(key);
    return position == kNotFound ? nullptr : &members_[position].value();
}

void Object::index_position(std::size_t position) noexcept {
    const std::size_t mask = index_.size() - 1;
    std::size_t slot = static_cast<std::size_t>(hash_bytes(members_[position].key())) & mask;
    while (index_[slot] != 0) {
        slot = (slot + 1) & mask;
    }
    index_[slot] = static_cast<std::uint32_t>(position + 1);
}

void Object::rebuild_index() {
    if (members_.size() <= kIndexThreshold) {
        index_.clear();
        index_.shrink_to_fit();
        return;
    }
    // Load factor at most 1/2.
    const std::size_t slots = std::bit_ceil(members_.size() * 2);
    index_.assign(slots, 0);
    for (std::size_t i = 0; i < members_.size(); ++i) {
        index_position(i);
    }
}

// NOLINTNEXTLINE(performance-unnecessary-value-param): moved into the member
Value& Object::append(std::string_view key, Value value) {
    DEGITX_CHECK_MSG(members_.size() < std::numeric_limits<std::uint32_t>::max(),
                     "json::Object is too large");
    Member& member = members_.emplace_back(key, std::move(value));
    if (!index_.empty() && members_.size() * 2 <= index_.size()) {
        index_position(members_.size() - 1);
    } else if (members_.size() > kIndexThreshold) {
        rebuild_index();
    }
    return member.value();
}

Value& Object::operator[](std::string_view key) {
    if (Value* existing = find(key)) {
        return *existing;
    }
    return append(key, Value(nullptr));
}

std::pair<Value&, bool> Object::insert(std::string_view key, Value value) {
    if (Value* existing = find(key)) {
        return {*existing, false};
    }
    return {append(key, std::move(value)), true};
}

Value& Object::insert_or_assign(std::string_view key, Value value) {
    if (Value* existing = find(key)) {
        *existing = std::move(value);
        return *existing;
    }
    return append(key, std::move(value));
}

bool Object::erase(std::string_view key) {
    const std::size_t position = find_position(key);
    if (position == kNotFound) {
        return false;
    }
    members_.erase(members_.begin() + static_cast<std::ptrdiff_t>(position));
    rebuild_index();
    return true;
}

void Object::clear() noexcept {
    members_.clear();
    index_.clear();
}

bool Object::equals(const Object& rhs) const noexcept {
    const Object& a = *this;
    const Object& b = rhs;
    if (a.size() != b.size()) {
        return false;
    }
    return std::ranges::all_of(a, [&b](const Member& member) {
        const Value* other = b.find(member.key());
        return other != nullptr && *other == member.value();
    });
}

// --- Builders ------------------------------------------------------------------------------------

Value array(std::initializer_list<Value> elements, const Value::allocator_type& alloc) {
    Array result(alloc);
    result.reserve(elements.size());
    for (const Value& element : elements) {
        result.push_back(element);
    }
    return {std::move(result), alloc};
}

Value object(std::initializer_list<std::pair<std::string_view, Value>> members,
             const Value::allocator_type& alloc) {
    Object result(alloc);
    result.reserve(members.size());
    for (const auto& [key, value] : members) {
        result.insert_or_assign(key, value);
    }
    return {std::move(result), alloc};
}

} // namespace degitx::json
