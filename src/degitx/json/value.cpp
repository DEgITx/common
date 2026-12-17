#include <degitx/core/hash.hpp>
#include <degitx/json/value.hpp>

#include <algorithm>
#include <bit>
#include <cstring>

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
    : header_(alloc.resource(), Kind::null) {
    payload_.string = get_allocator().new_object<String>(text.data(), text.size());
    header_.set_kind(Kind::string);
}

// Sink parameters, moved into the new node (the analyzer does not see through new_object).
// NOLINTNEXTLINE(performance-unnecessary-value-param)
Value::Value(Array array, const allocator_type& alloc) : header_(alloc.resource(), Kind::null) {
    payload_.array = get_allocator().new_object<Array>(std::move(array));
    header_.set_kind(Kind::array);
}

// NOLINTNEXTLINE(performance-unnecessary-value-param)
Value::Value(Object object, const allocator_type& alloc) : header_(alloc.resource(), Kind::null) {
    payload_.object = get_allocator().new_object<Object>(std::move(object));
    header_.set_kind(Kind::object);
}

Value::Value(const Value& other, const allocator_type& alloc)
    : header_(alloc.resource(), Kind::null) {
    copy_payload(other);
}

void Value::take_from_other_resource(Value& other) {
    if (resource()->is_equal(*other.resource())) {
        steal(other);
    } else {
        copy_payload(other);
    }
}

Value& Value::operator=(const Value& other) {
    if (this != &other) {
        // Through a temporary: `other` may be a descendant of this value.
        Value copy(other, get_allocator());
        destroy();
        steal(copy);
    }
    return *this;
}

void Value::move_between_resources(Value& other) {
    // `other` may be a descendant of this value: take it out before destroying this one.
    Value taken(std::move(other), get_allocator());
    destroy();
    steal(taken);
}

void Value::destroy_node() noexcept {
    switch (kind()) {
    case Kind::string:
        get_allocator().delete_object(payload_.string);
        break;
    case Kind::array:
        get_allocator().delete_object(payload_.array);
        break;
    case Kind::object:
        get_allocator().delete_object(payload_.object);
        break;
    default:
        break;
    }
    header_.set_kind(Kind::null);
}

void Value::copy_payload(const Value& other) {
    switch (other.kind()) {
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
        payload_.string = get_allocator().new_object<String>(*other.payload_.string);
        break;
    case Kind::array:
        payload_.array = get_allocator().new_object<Array>(*other.payload_.array);
        break;
    case Kind::object:
        payload_.object = get_allocator().new_object<Object>(*other.payload_.object);
        break;
    }
    header_.set_kind(other.kind());
}

// --- Value: access -----------------------------------------------------------------------------

const Value* Value::find(std::string_view key) const noexcept {
    return kind() == Kind::object ? payload_.object->find_key(key) : nullptr;
}

// NOLINTNEXTLINE(readability-make-member-function-const): mutable access to the node
Value* Value::find(std::string_view key) noexcept {
    return kind() == Kind::object ? payload_.object->find_key(key) : nullptr;
}

Value::Value(std::initializer_list<Value> elements, const allocator_type& alloc)
    : header_(alloc.resource(), Kind::null) {
    const bool is_object =
        elements.size() != 0 && std::ranges::all_of(elements, [](const Value& element) {
            return element.is_array() && element.size() == 2 &&
                   element.payload_.array->front().is_string();
        });
    if (is_object) {
        Object object(get_allocator());
        object.reserve(elements.size());
        for (const Value& pair : elements) {
            const Array& entry = *pair.payload_.array;
            object.insert_or_assign(*entry[0].payload_.string, entry[1]);
        }
        *this = Value(std::move(object), get_allocator());
    } else {
        Array array(get_allocator());
        array.reserve(elements.size());
        for (const Value& element : elements) {
            array.push_back(element);
        }
        *this = Value(std::move(array), get_allocator());
    }
}

Value& Value::operator[](std::string_view key) {
    if (kind() == Kind::null) {
        *this = Value(Object(get_allocator()), get_allocator());
    }
    return as_object().subscript(key);
}

// NOLINTNEXTLINE(readability-make-member-function-const): mutable access to the node
bool Value::erase(std::string_view key) {
    return kind() == Kind::object && payload_.object->erase(key);
}

std::span<const Member> Value::items() const noexcept {
    return kind() == Kind::object
               ? std::span<const Member>(payload_.object->begin(), payload_.object->end())
               : std::span<const Member>();
}

// NOLINTNEXTLINE(readability-make-member-function-const): mutable access to the node
std::span<Member> Value::items() noexcept {
    return kind() == Kind::object
               ? std::span<Member>(payload_.object->begin(), payload_.object->end())
               : std::span<Member>();
}

std::span<const Value> Value::elements() const noexcept {
    return kind() == Kind::array ? std::span<const Value>(*payload_.array)
                                 : std::span<const Value>();
}

// NOLINTNEXTLINE(readability-make-member-function-const): mutable access to the node
std::span<Value> Value::elements() noexcept {
    return kind() == Kind::array ? std::span<Value>(*payload_.array) : std::span<Value>();
}

Value& Value::element_or_grow(std::size_t index) {
    if (kind() == Kind::null) {
        *this = Value(Array(get_allocator()), get_allocator());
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
    const Value* member = kind() == Kind::object ? payload_.object->find_key(key) : nullptr;
    return member != nullptr ? *member : null_value();
}

// NOLINTNEXTLINE(performance-unnecessary-value-param): moved into the array
Value& Value::push_back(Value value) {
    if (kind() == Kind::null) {
        *this = Value(Array(get_allocator()), get_allocator());
    }
    Array& array = as_array();
    if (array.size() == array.capacity()) {
        array.reserve((std::max)(std::size_t{4}, array.size() * 2)); // as Object::add
    }
    return array.emplace_back(std::move(value));
}

std::size_t Value::size() const noexcept {
    switch (kind()) {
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
    if (a.kind() != b.kind()) {
        return false;
    }
    switch (a.kind()) {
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

// --- KeyIndex ----------------------------------------------------------------------------------

namespace detail {

void KeyIndex::allocate(std::size_t members, std::pmr::memory_resource* resource) {
    DEGITX_ASSERT(slots_ == nullptr);
    const std::size_t size = std::bit_ceil(members * 2);
    slots_ = static_cast<Slot*>(resource->allocate(size * sizeof(Slot), alignof(Slot)));
    std::memset(static_cast<void*>(slots_), 0, size * sizeof(Slot));
    size_ = size;
}

void KeyIndex::grow(std::pmr::memory_resource* resource) {
    KeyIndex bigger;
    bigger.allocate(size_, resource); // twice the members the current table allows
    for (std::size_t i = 0; i < size_; ++i) {
        if (slots_[i].position != 0) {
            bigger.place(slots_[i].position - 1, slots_[i].hash);
        }
    }
    release(resource);
    *this = std::move(bigger);
}

void KeyIndex::remove(std::size_t position, std::size_t members,
                      std::pmr::memory_resource* resource) {
    if (members <= Object::kIndexThreshold) {
        release(resource);
        return;
    }
    KeyIndex rebuilt;
    rebuilt.allocate(members, resource);
    for (std::size_t i = 0; i < size_; ++i) {
        const std::size_t entry = slots_[i].position;
        if (entry == 0 || entry - 1 == position) {
            continue;
        }
        rebuilt.place(entry - 1 > position ? entry - 2 : entry - 1, slots_[i].hash);
    }
    release(resource);
    *this = std::move(rebuilt);
}

void KeyIndex::copy_from(const KeyIndex& other, std::pmr::memory_resource* resource) {
    DEGITX_ASSERT(slots_ == nullptr);
    if (other.slots_ == nullptr) {
        return;
    }
    slots_ = static_cast<Slot*>(resource->allocate(other.size_ * sizeof(Slot), alignof(Slot)));
    std::memcpy(static_cast<void*>(slots_), other.slots_, other.size_ * sizeof(Slot));
    size_ = other.size_;
}

void KeyIndex::release(std::pmr::memory_resource* resource) noexcept {
    if (slots_ != nullptr) {
        resource->deallocate(slots_, size_ * sizeof(Slot), alignof(Slot));
        slots_ = nullptr;
        size_ = 0;
    }
}

} // namespace detail

// --- Object ------------------------------------------------------------------------------------

using detail::KeyIndex;

Object::Object(const Object& other, const allocator_type& alloc) : members_(other.members_, alloc) {
    index_.copy_from(other.index_, resource());
}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): moves the members
Object::Object(Object&& other, const allocator_type& alloc)
    : members_(std::move(other.members_), alloc) {
    if (members_.get_allocator() == other.members_.get_allocator()) {
        index_ = std::move(other.index_); // the members moved with their storage
    } else {
        index_.copy_from(other.index_, resource());
    }
}

Object::~Object() {
    index_.release(resource());
}

Object& Object::operator=(const Object& other) {
    if (this != &other) {
        std::pmr::vector<Member> members(other.members_, members_.get_allocator());
        KeyIndex index;
        index.copy_from(other.index_, resource());
        members_.swap(members);
        index_.release(resource());
        index_ = std::move(index);
    }
    return *this;
}

// NOLINTNEXTLINE(cppcoreguidelines-noexcept-move-operations,performance-noexcept-move-constructor)
Object& Object::operator=(Object&& other) {
    if (this == &other) {
        return *this;
    }
    if (members_.get_allocator() == other.members_.get_allocator()) {
        index_.release(resource());
        members_ = std::move(other.members_);
        index_ = std::move(other.index_);
        return *this;
    }
    // Different resources: the members move one by one, the index is copied.
    KeyIndex index;
    index.copy_from(other.index_, resource());
    members_ = std::move(other.members_);
    index_.release(resource());
    index_ = std::move(index);
    return *this;
}

DEGITX_FORCEINLINE KeyIndex::Probe Object::locate(const std::string_view& key,
                                                  std::uint32_t& hash) const noexcept {
    // Read as two scalars: MSVC copies a whole string_view with one 16-byte load, which stalls
    // when the caller has just stored the view as two 8-byte halves.
    const char* const data = key.data();
    const std::size_t size = key.size();
    if (index_.empty()) {
        for (std::size_t i = 0; i < members_.size(); ++i) {
            if (detail::same_key(members_[i].key(), std::string_view(data, size))) {
                return {.slot = 0, .position = i};
            }
        }
        return {.slot = 0, .position = KeyIndex::kAbsent};
    }
    hash = KeyIndex::hash(std::string_view(data, size));
    return index_.find(hash, [this, data, size](std::size_t position) {
        return detail::same_key(members_[position].key(), std::string_view(data, size));
    });
}

Value& Object::add(std::size_t slot, std::uint32_t hash, const std::string_view& key) {
    const std::size_t position = members_.size();
    DEGITX_CHECK_MSG(position < std::numeric_limits<std::uint32_t>::max(),
                     "json::Object is too large");
    bool slot_known = true;
    if (!index_.empty() && !index_.fits(position + 1)) {
        index_.grow(resource());
        slot_known = false;
    }
    if (position == members_.capacity()) {
        // Objects built member by member grow by doubling from 4 rather than by the library's
        // factor from 1: each growth moves every member.
        members_.reserve((std::max)(std::size_t{4}, position * 2));
    }
    Member& member = members_.emplace_back(key);
    if (!index_.empty()) {
        if (slot_known) {
            index_.insert(slot, position, hash);
        } else {
            index_.place(position, hash);
        }
    } else if (members_.size() > kIndexThreshold) {
        index_.build(
            members_.size(),
            [this](std::size_t at) -> std::string_view { return members_[at].key(); }, resource());
    }
    return member.value();
}

DEGITX_FORCEINLINE const Value* Object::find_key(const std::string_view& key) const noexcept {
    std::uint32_t hash = 0;
    const KeyIndex::Probe probe = locate(key, hash);
    return probe.position == KeyIndex::kAbsent ? nullptr : &members_[probe.position].value();
}

DEGITX_FORCEINLINE Value* Object::find_key(const std::string_view& key) noexcept {
    std::uint32_t hash = 0;
    const KeyIndex::Probe probe = locate(key, hash);
    return probe.position == KeyIndex::kAbsent ? nullptr : &members_[probe.position].value();
}

DEGITX_FORCEINLINE Value& Object::subscript(const std::string_view& key) {
    std::uint32_t hash = 0;
    const KeyIndex::Probe probe = locate(key, hash);
    if (probe.position != KeyIndex::kAbsent) {
        return members_[probe.position].value();
    }
    return add(probe.slot, hash, key);
}

const Value* Object::find(std::string_view key) const noexcept {
    return find_key(key);
}

Value* Object::find(std::string_view key) noexcept {
    return find_key(key);
}

Value& Object::operator[](std::string_view key) {
    return subscript(key);
}

std::pair<Value&, bool> Object::insert(std::string_view key, Value value) {
    std::uint32_t hash = 0;
    const KeyIndex::Probe probe = locate(key, hash);
    if (probe.position != KeyIndex::kAbsent) {
        return {members_[probe.position].value(), false};
    }
    Value& added = add(probe.slot, hash, key);
    added = std::move(value);
    return {added, true};
}

Value& Object::insert_or_assign(std::string_view key, Value value) {
    Value& member = subscript(key);
    member = std::move(value);
    return member;
}

bool Object::erase(std::string_view key) {
    std::uint32_t hash = 0;
    const KeyIndex::Probe probe = locate(key, hash);
    if (probe.position == KeyIndex::kAbsent) {
        return false;
    }
    members_.erase(members_.begin() + static_cast<std::ptrdiff_t>(probe.position));
    if (!index_.empty()) {
        index_.remove(probe.position, members_.size(), resource());
    }
    return true;
}

void Object::clear() noexcept {
    members_.clear();
    index_.release(resource());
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
