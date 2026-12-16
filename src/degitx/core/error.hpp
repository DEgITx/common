#pragma once

// degitx::Error: the single error type of the library (ARCHITECTURE §6.1).
//
// An Error is 16 bytes (12 on 32-bit targets): a portable category (Errc), the domain of an
// optional native code (errno, Win32, OpenSSL, SQLite, ...), that native code, and an optional
// immutable, ref-counted chain of context strings. Creating an Error without text does not
// allocate; copying one bumps a reference count; adding context is O(1).
//
// Errors are values: compare them with `error == Errc::not_found` (category) or `==` between
// errors (category, domain and native code; the text is not compared).
//
// Thread-safety: an Error may be copied, read and destroyed concurrently from several threads
// (the chain is immutable and its reference count is atomic).

#include <degitx/core/compiler.hpp>
#include <degitx/core/export.hpp>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace degitx {

// Portable error categories. Callers branch on these; the native code is for diagnostics.
enum class Errc : std::uint8_t {
    unknown,               // no better category (unmapped native code)
    invalid_argument,      // the caller passed a value the operation cannot accept
    out_of_range,          // a value or index lies outside its permitted range
    not_found,             // file, key, host, ... does not exist
    already_exists,        // the target exists and the operation requires it not to
    permission_denied,     // the OS or a peer refused access
    unsupported,           // not available on this platform or in this build
    invalid_state,         // not allowed in the object's current state
    parse_error,           // malformed input data
    protocol_error,        // a peer violated a protocol
    data_corrupted,        // stored or received data failed an integrity check
    limit_exceeded,        // a configured limit (size, depth, count) was hit
    resource_exhausted,    // memory, disk, file descriptors, quota, ...
    busy,                  // the resource is in use (locked file, busy database)
    io_error,              // a lower-level I/O failure without a better category
    connection_refused,    // the remote end actively refused the connection
    connection_reset,      // the connection was reset or the pipe broken by the peer
    connection_aborted,    // the connection was aborted locally
    not_connected,         // the socket is not connected
    address_in_use,        // the local address is already bound
    address_not_available, // the local address cannot be assigned
    network_unreachable,   // no route to the network
    host_unreachable,      // no route to the host
    closed,                // the object or the stream has been closed
    timed_out,             // a deadline expired
    cancelled,             // the operation was cancelled
    internal,              // a bug or an unexpected condition inside the library
};

// The meaning of Error::native_code().
enum class ErrorDomain : std::uint8_t {
    none,    // no native code
    posix,   // errno values (also produced by the C runtime on Windows)
    win32,   // GetLastError() / WSAGetLastError() values
    openssl, // ERR_get_error() (low 32 bits)
    sqlite,  // SQLite extended result codes
    zlib,    // zlib return codes
};

// Stable lowercase descriptions: "not found", "timed out", ...
[[nodiscard]] DEGITX_API std::string_view to_string(Errc code) noexcept;
[[nodiscard]] DEGITX_API std::string_view to_string(ErrorDomain domain) noexcept;

// Category of an errno value (for ErrorDomain::posix).
[[nodiscard]] DEGITX_API Errc errc_from_errno(int error) noexcept;
// Category of a Win32 or WinSock error code. Win32 codes only occur on Windows; elsewhere
// this returns Errc::unknown.
[[nodiscard]] DEGITX_API Errc errc_from_win32(std::uint32_t error) noexcept;

namespace detail {

// One immutable link of an error's context chain. Ref-counted manually (not shared_ptr) to keep
// Error at 16 bytes.
class ErrorContext;

DEGITX_API void retain(const ErrorContext* node) noexcept;
DEGITX_API void release(const ErrorContext* node) noexcept;

// Owning handle of a chain head. constexpr where the chain is empty, so that a text-less
// Error is a literal type (usable in constant expressions).
class ErrorContextPtr {
public:
    constexpr ErrorContextPtr() noexcept = default;
    // Adopts one reference to `node`.
    constexpr explicit ErrorContextPtr(const ErrorContext* node) noexcept : node_(node) {}
    constexpr ErrorContextPtr(const ErrorContextPtr& other) noexcept : node_(other.node_) {
        if (node_ != nullptr) {
            retain(node_);
        }
    }
    constexpr ErrorContextPtr(ErrorContextPtr&& other) noexcept
        : node_(std::exchange(other.node_, nullptr)) {}
    constexpr ErrorContextPtr& operator=(const ErrorContextPtr& other) noexcept {
        ErrorContextPtr copy{other};
        std::swap(node_, copy.node_);
        return *this;
    }
    constexpr ErrorContextPtr& operator=(ErrorContextPtr&& other) noexcept {
        ErrorContextPtr moved{std::move(other)};
        std::swap(node_, moved.node_);
        return *this;
    }
    constexpr ~ErrorContextPtr() {
        if (node_ != nullptr) {
            release(node_);
        }
    }

    [[nodiscard]] constexpr const ErrorContext* get() const noexcept { return node_; }
    // Gives up ownership of the reference without releasing it.
    [[nodiscard]] constexpr const ErrorContext* detach() noexcept {
        return std::exchange(node_, nullptr);
    }

private:
    const ErrorContext* node_ = nullptr;
};

} // namespace detail

class Error {
public:
    // A bare category, e.g. Error{Errc::timed_out}. Does not allocate.
    constexpr explicit Error(Errc code) noexcept : code_(code) {}

    // A category with a description of this particular failure, e.g.
    // Error{Errc::parse_error, "unexpected '}' at 3:5"}. The description replaces the generic
    // category text in message(). Allocates.
    DEGITX_API Error(Errc code, std::string_view description);

    // A native error code. Does not allocate; the OS text is looked up by message().
    constexpr Error(Errc code, ErrorDomain domain, std::int32_t native_code) noexcept
        : code_(code), domain_(domain), native_(native_code) {}

    // errno value, categorized with errc_from_errno().
    [[nodiscard]] DEGITX_API static Error from_errno(int error) noexcept;
    // GetLastError() / WSAGetLastError() value, categorized with errc_from_win32().
    [[nodiscard]] DEGITX_API static Error from_win32(std::uint32_t error) noexcept;

    [[nodiscard]] constexpr Errc code() const noexcept { return code_; }
    [[nodiscard]] constexpr ErrorDomain domain() const noexcept { return domain_; }
    // 0 when domain() is ErrorDomain::none.
    [[nodiscard]] constexpr std::int32_t native_code() const noexcept { return native_; }

    // Prepends "what: " to the message, e.g. what = "reading config 'x.jsonc'". O(1), allocates
    // one node; the rvalue overload reuses this error's chain without copying it.
    [[nodiscard]] DEGITX_API Error with_context(std::string_view what) &&;
    [[nodiscard]] DEGITX_API Error with_context(std::string_view what) const&;

    template <class... Args>
        requires(sizeof...(Args) > 0)
    [[nodiscard]] Error with_context(std::format_string<Args...> format, Args&&... args) && {
        return std::move(*this).with_context(
            std::string_view{std::format(format, std::forward<Args>(args)...)});
    }
    template <class... Args>
        requires(sizeof...(Args) > 0)
    [[nodiscard]] Error with_context(std::format_string<Args...> format, Args&&... args) const& {
        return Error{*this}.with_context(format, std::forward<Args>(args)...);
    }

    // The full human-readable text, outermost context first:
    //   "loading config: open 'x.jsonc': No such file or directory (posix 2)"
    // The innermost part is the description, else the native code's text, else to_string(code).
    [[nodiscard]] DEGITX_API std::string message() const;

    friend constexpr bool operator==(const Error& a, const Error& b) noexcept {
        return a.code_ == b.code_ && a.domain_ == b.domain_ && a.native_ == b.native_;
    }
    friend constexpr bool operator==(const Error& error, Errc code) noexcept {
        return error.code_ == code;
    }

private:
    DEGITX_API Error(const Error& base, detail::ErrorContextPtr context) noexcept;

    Errc code_;
    ErrorDomain domain_ = ErrorDomain::none;
    std::int32_t native_ = 0;
    detail::ErrorContextPtr context_;
};

static_assert(sizeof(Error) == 8 + sizeof(void*)); // 16 bytes on 64-bit targets

} // namespace degitx

// format() is a template over the context, as the standard's Formatter requirements expect:
// libc++ (NDK r28) checks formattability with a context other than std::format_context and
// rejects a formatter that accepts only std::format_context.
template <>
struct std::formatter<degitx::Error> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(const degitx::Error& error, FormatContext& context) const {
        return std::formatter<std::string_view>::format(error.message(), context);
    }
};

template <>
struct std::formatter<degitx::Errc> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(degitx::Errc code, FormatContext& context) const {
        return std::formatter<std::string_view>::format(degitx::to_string(code), context);
    }
};
