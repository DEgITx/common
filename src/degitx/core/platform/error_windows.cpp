#include <degitx/core/platform/error_platform.hpp>

#include <windows.h>

#include <array>

namespace degitx::detail {
namespace {

struct Win32Entry {
    DWORD from;
    Errc to;
};

constexpr Win32Entry win32_entry(DWORD from, Errc to) {
    return Win32Entry{.from = from, .to = to};
}

} // namespace

Errc platform_errc_from_win32(std::uint32_t error) noexcept {
    static constexpr std::array kTable{
        win32_entry(ERROR_FILE_NOT_FOUND, Errc::not_found),
        win32_entry(ERROR_PATH_NOT_FOUND, Errc::not_found),
        win32_entry(ERROR_INVALID_DRIVE, Errc::not_found),
        win32_entry(ERROR_BAD_NETPATH, Errc::not_found),
        win32_entry(ERROR_BAD_NET_NAME, Errc::not_found),
        win32_entry(ERROR_MOD_NOT_FOUND, Errc::not_found),
        win32_entry(ERROR_PROC_NOT_FOUND, Errc::not_found),
        win32_entry(ERROR_NOT_FOUND, Errc::not_found),
        win32_entry(WSAHOST_NOT_FOUND, Errc::not_found),
        win32_entry(WSANO_DATA, Errc::not_found),
        win32_entry(ERROR_FILE_EXISTS, Errc::already_exists),
        win32_entry(ERROR_ALREADY_EXISTS, Errc::already_exists),
        win32_entry(ERROR_ACCESS_DENIED, Errc::permission_denied),
        win32_entry(ERROR_WRITE_PROTECT, Errc::permission_denied),
        win32_entry(ERROR_PRIVILEGE_NOT_HELD, Errc::permission_denied),
        win32_entry(WSAEACCES, Errc::permission_denied),
        win32_entry(ERROR_INVALID_PARAMETER, Errc::invalid_argument),
        win32_entry(ERROR_INVALID_HANDLE, Errc::invalid_argument),
        win32_entry(ERROR_INVALID_NAME, Errc::invalid_argument),
        win32_entry(ERROR_BAD_PATHNAME, Errc::invalid_argument),
        win32_entry(ERROR_DIRECTORY, Errc::invalid_argument),
        win32_entry(WSAEINVAL, Errc::invalid_argument),
        win32_entry(WSAEFAULT, Errc::invalid_argument),
        win32_entry(WSAENOTSOCK, Errc::invalid_argument),
        win32_entry(ERROR_NO_UNICODE_TRANSLATION, Errc::parse_error),
        win32_entry(ERROR_NOT_SUPPORTED, Errc::unsupported),
        win32_entry(ERROR_CALL_NOT_IMPLEMENTED, Errc::unsupported),
        win32_entry(WSAEOPNOTSUPP, Errc::unsupported),
        win32_entry(WSAEAFNOSUPPORT, Errc::unsupported),
        win32_entry(WSAEPROTONOSUPPORT, Errc::unsupported),
        win32_entry(ERROR_DIR_NOT_EMPTY, Errc::invalid_state),
        win32_entry(WSAEISCONN, Errc::invalid_state),
        win32_entry(ERROR_INVALID_DATA, Errc::data_corrupted),
        win32_entry(ERROR_CRC, Errc::data_corrupted),
        win32_entry(ERROR_FILENAME_EXCED_RANGE, Errc::limit_exceeded),
        win32_entry(ERROR_BUFFER_OVERFLOW, Errc::limit_exceeded),
        win32_entry(ERROR_INSUFFICIENT_BUFFER, Errc::limit_exceeded),
        win32_entry(WSAEMSGSIZE, Errc::limit_exceeded),
        win32_entry(ERROR_NOT_ENOUGH_MEMORY, Errc::resource_exhausted),
        win32_entry(ERROR_OUTOFMEMORY, Errc::resource_exhausted),
        win32_entry(ERROR_DISK_FULL, Errc::resource_exhausted),
        win32_entry(ERROR_HANDLE_DISK_FULL, Errc::resource_exhausted),
        win32_entry(ERROR_TOO_MANY_OPEN_FILES, Errc::resource_exhausted),
        win32_entry(WSAEMFILE, Errc::resource_exhausted),
        win32_entry(WSAENOBUFS, Errc::resource_exhausted),
        win32_entry(ERROR_SHARING_VIOLATION, Errc::busy),
        win32_entry(ERROR_LOCK_VIOLATION, Errc::busy),
        win32_entry(ERROR_BUSY, Errc::busy),
        win32_entry(ERROR_PIPE_BUSY, Errc::busy),
        win32_entry(WSAEWOULDBLOCK, Errc::busy),
        win32_entry(WSAEINPROGRESS, Errc::busy),
        win32_entry(WSAEALREADY, Errc::busy),
        win32_entry(WSATRY_AGAIN, Errc::busy),
        win32_entry(ERROR_IO_DEVICE, Errc::io_error),
        win32_entry(ERROR_READ_FAULT, Errc::io_error),
        win32_entry(ERROR_WRITE_FAULT, Errc::io_error),
        win32_entry(ERROR_GEN_FAILURE, Errc::io_error),
        win32_entry(ERROR_CONNECTION_REFUSED, Errc::connection_refused),
        win32_entry(WSAECONNREFUSED, Errc::connection_refused),
        win32_entry(ERROR_BROKEN_PIPE, Errc::connection_reset),
        win32_entry(ERROR_NO_DATA, Errc::connection_reset),
        win32_entry(ERROR_NETNAME_DELETED, Errc::connection_reset),
        win32_entry(WSAECONNRESET, Errc::connection_reset),
        win32_entry(WSAENETRESET, Errc::connection_reset),
        win32_entry(ERROR_CONNECTION_ABORTED, Errc::connection_aborted),
        win32_entry(WSAECONNABORTED, Errc::connection_aborted),
        win32_entry(WSAENOTCONN, Errc::not_connected),
        win32_entry(WSAEADDRINUSE, Errc::address_in_use),
        win32_entry(WSAEADDRNOTAVAIL, Errc::address_not_available),
        win32_entry(ERROR_NETWORK_UNREACHABLE, Errc::network_unreachable),
        win32_entry(WSAENETUNREACH, Errc::network_unreachable),
        win32_entry(WSAENETDOWN, Errc::network_unreachable),
        win32_entry(ERROR_HOST_UNREACHABLE, Errc::host_unreachable),
        win32_entry(WSAEHOSTUNREACH, Errc::host_unreachable),
        win32_entry(ERROR_TIMEOUT, Errc::timed_out),
        win32_entry(ERROR_SEM_TIMEOUT, Errc::timed_out),
        win32_entry(WAIT_TIMEOUT, Errc::timed_out),
        win32_entry(WSAETIMEDOUT, Errc::timed_out),
        win32_entry(ERROR_OPERATION_ABORTED, Errc::cancelled),
        win32_entry(ERROR_CANCELLED, Errc::cancelled),
        win32_entry(WSAEINTR, Errc::cancelled),
        win32_entry(WSA_E_CANCELLED, Errc::cancelled),
    };
    for (const Win32Entry& entry : kTable) {
        if (entry.from == error) {
            return entry.to;
        }
    }
    return Errc::unknown;
}

namespace {

std::wstring format_system_message(DWORD error, DWORD language) {
    wchar_t* buffer = nullptr;
    const DWORD length = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, language,
        reinterpret_cast<wchar_t*>(&buffer), // ALLOCATE_BUFFER takes a pointer to the pointer
        0, nullptr);
    if (length == 0 || buffer == nullptr) {
        return {};
    }
    std::wstring text{buffer, length};
    ::LocalFree(buffer);
    return text;
}

} // namespace

std::string platform_win32_message(std::uint32_t error) {
    // English first: messages end up in logs read by developers. Fall back to the user's
    // language when the English resources are not installed.
    std::wstring text = format_system_message(error, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
    if (text.empty()) {
        text = format_system_message(error, 0);
    }
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ' ||
                             text.back() == L'.')) {
        text.pop_back();
    }
    if (text.empty()) {
        return {};
    }
    const int wide_length = static_cast<int>(text.size());
    const int length =
        ::WideCharToMultiByte(CP_UTF8, 0, text.data(), wide_length, nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(length), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), wide_length, utf8.data(), length, nullptr,
                          nullptr);
    return utf8;
}

} // namespace degitx::detail
