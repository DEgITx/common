#pragma once

// Type identity without RTTI: type_name<T>() and type_id<T>(), computed at compile time.
//
//   type_name<net::Address>()   "degitx::net::Address"
//   type_id<net::Address>()     a 64-bit key: the hash of that name
//
// For registries keyed by type: an in-process bus (one topic per event type), a service
// registry, ECS component tables. std::type_index needs RTTI, which some consumers turn off,
// and the address of a per-type static differs between a program and its shared libraries; a
// hash of the name is the same in every module of a process.
//
// The name comes from the compiler's function signature (__PRETTY_FUNCTION__ / __FUNCSIG__) and
// is normalized, so that GCC, Clang, MSVC and clang-cl agree on ordinary types: MSVC's
// `struct`/`class`/`enum`/`union` keywords are dropped, integer types are spelled the way Clang
// does (`unsigned long long`, not GCC's `long long unsigned int` or MSVC's `unsigned __int64`),
// spaces next to `<`, `>`, `,`, `*` and `&` are removed. They still disagree where the types
// themselves differ (std::uint64_t is `unsigned long` on 64-bit Linux, `unsigned long long` on
// Windows) and where standard library internals show (`std::__cxx11::basic_string<char>` against
// MSVC's spelled-out defaults). So a TypeId is an in-process key, not a persistence or wire format:
// write explicit names there (ADR 0022).
//
// Two distinct types with the same name collide: types in anonymous namespaces of different
// translation units, and local classes of different functions. Give registry keys a unique,
// namespace-scope name.

#include <degitx/core/hash.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace degitx {

// The key of a type. Zero is "no type" and never equals a real one.
class TypeId {
public:
    constexpr TypeId() noexcept = default;
    constexpr explicit TypeId(std::uint64_t value) noexcept : value_(value) {}

    [[nodiscard]] constexpr std::uint64_t value() const noexcept { return value_; }
    [[nodiscard]] constexpr bool is_null() const noexcept { return value_ == 0; }

    [[nodiscard]] friend constexpr bool operator==(TypeId, TypeId) noexcept = default;
    // Ordered by hash value: stable within a build, not alphabetical.
    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(TypeId,
                                                                    TypeId) noexcept = default;

private:
    std::uint64_t value_ = 0;
};

namespace detail::type_name {

template <class T>
[[nodiscard]] constexpr std::string_view signature() noexcept {
#if defined(__clang__) || defined(__GNUC__)
    return __PRETTY_FUNCTION__;
#elif defined(_MSC_VER)
    return __FUNCSIG__;
#else
#error "degitx/core/type_id.hpp: no way to obtain a type name without RTTI on this compiler"
#endif
}

// The part of the signature that names T.
template <class T>
[[nodiscard]] constexpr std::string_view raw() noexcept {
    constexpr std::string_view kSignature = signature<T>();
#if defined(__clang__) || defined(__GNUC__)
    // Clang: "... signature() [T = int]"; GCC: "... signature() [with T = int; ...]".
    constexpr std::size_t kMarker = kSignature.find("T = ");
    static_assert(kMarker != std::string_view::npos, "unexpected function signature format");
    const std::string_view tail = kSignature.substr(kMarker + 4);
    const std::size_t semicolon = tail.find(';');
    const std::size_t bracket = tail.rfind(']');
    return tail.substr(0, semicolon < bracket ? semicolon : bracket);
#else
    // MSVC: "class std::basic_string_view<...> __cdecl
    // degitx::detail::type_name::signature<int>(void)".
    constexpr std::string_view kMarker = "signature<";
    constexpr std::size_t kBegin = kSignature.find(kMarker);
    static_assert(kBegin != std::string_view::npos, "unexpected function signature format");
    const std::size_t end = kSignature.rfind('>');
    return kSignature.substr(kBegin + kMarker.size(), end - kBegin - kMarker.size());
#endif
}

[[nodiscard]] constexpr bool is_identifier_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

struct Respelling {
    std::string_view from;
    std::string_view to;
};

// Integer types as GCC and MSVC spell them -> as Clang does. Longest first: a prefix of an entry
// must come after it.
inline constexpr Respelling kRespellings[] = {
    {.from = "long long unsigned int", .to = "unsigned long long"},
    {.from = "long long int", .to = "long long"},
    {.from = "long unsigned int", .to = "unsigned long"},
    {.from = "long int", .to = "long"},
    {.from = "short unsigned int", .to = "unsigned short"},
    {.from = "short int", .to = "short"},
    {.from = "__int64", .to = "long long"},
};

// Normalizes `name` into `out` (or only counts when `out` is null): the same code measures and
// writes, so the storage size cannot disagree with its contents.
constexpr std::size_t normalize(std::string_view name, char* out) noexcept {
    constexpr std::string_view kDropped[] = {"struct ", "class ", "enum ", "union "};
    std::size_t written = 0;
    char previous = '\0'; // the last character written
    const auto emit = [&](char c) {
        if (out != nullptr) {
            out[written] = c;
        }
        ++written;
        previous = c;
    };
    for (std::size_t i = 0; i < name.size();) {
        const std::string_view rest = name.substr(i);
        const bool word_start = written == 0 || !is_identifier_char(previous);
        if (word_start && (i == 0 || !is_identifier_char(name[i - 1]))) {
            bool skipped = false;
            for (const std::string_view keyword : kDropped) {
                if (rest.starts_with(keyword)) {
                    i += keyword.size();
                    skipped = true;
                    break;
                }
            }
            if (skipped) {
                continue;
            }
            for (const Respelling& respelling : kRespellings) {
                const std::size_t length = respelling.from.size();
                if (rest.starts_with(respelling.from) &&
                    (rest.size() == length || !is_identifier_char(rest[length]))) {
                    for (const char c : respelling.to) {
                        emit(c);
                    }
                    i += length;
                    skipped = true;
                    break;
                }
            }
            if (skipped) {
                continue;
            }
        }
        const char c = name[i];
        if (c == ' ') {
            // A space matters only between two words ("unsigned int"); next to punctuation it is
            // a matter of compiler taste.
            const char next = i + 1 < name.size() ? name[i + 1] : '\0';
            if (written == 0 || !is_identifier_char(previous) || !is_identifier_char(next)) {
                ++i;
                continue;
            }
        }
        emit(c);
        ++i;
    }
    return written;
}

template <std::size_t N>
struct Storage {
    char text[N + 1] = {};
};

template <class T>
[[nodiscard]] constexpr auto make() noexcept {
    constexpr std::size_t kLength = normalize(raw<T>(), nullptr);
    Storage<kLength> storage;
    normalize(raw<T>(), &storage.text[0]);
    return storage;
}

template <class T>
inline constexpr auto kStorage = make<T>();

} // namespace detail::type_name

// The normalized name of T, e.g. "degitx::net::Address" or "std::vector<int>" (where the
// standard library prints no defaults). Null-terminated, in static storage.
template <class T>
[[nodiscard]] constexpr std::string_view type_name() noexcept {
    constexpr const auto& kText = detail::type_name::kStorage<T>;
    return std::string_view(&kText.text[0], sizeof(kText.text) - 1);
}

// The key of T: hash_bytes() of type_name<T>(), never zero.
template <class T>
[[nodiscard]] constexpr TypeId type_id() noexcept {
    constexpr std::uint64_t kHash = hash_bytes(type_name<T>());
    return TypeId(kHash != 0 ? kHash : 1);
}

template <>
struct Hash<TypeId> {
    using is_avalanching = void;
    [[nodiscard]] constexpr std::size_t operator()(TypeId id) const noexcept {
        return static_cast<std::size_t>(id.value());
    }
};

} // namespace degitx
