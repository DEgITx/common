#include <degitx/sys/dynamic_library.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/platform/windows.hpp>

#include <format>
#include <string>
#include <string_view>

namespace degitx::sys {

Result<DynamicLibrary> DynamicLibrary::open(std::string_view name) {
    DEGITX_TRY_ASSIGN(std::u16string wide, detail::to_wide(name));
    DWORD flags = 0; // a bare name: the standard search order
    if (name.find_first_of("/\\") != std::string_view::npos) {
        // A path: dependencies next to it first. These flags need an absolute path.
        const DWORD size = ::GetFullPathNameW(detail::wide_ptr(wide), 0, nullptr, nullptr);
        std::u16string full(size, u'\0');
        const DWORD length =
            ::GetFullPathNameW(detail::wide_ptr(wide), size, detail::wide_ptr(full), nullptr);
        if (size == 0 || length == 0 || length >= size) {
            return last_os_error().with_context("loading '{}'", name);
        }
        full.resize(length);
        wide = std::move(full);
        flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    }
    // No "missing DLL" message box, whatever the process error mode is.
    DWORD previous_mode = 0;
    ::SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previous_mode);
    HMODULE module = ::LoadLibraryExW(detail::wide_ptr(wide), nullptr, flags);
    const Error error = last_os_error();
    ::SetThreadErrorMode(previous_mode, nullptr);
    if (module == nullptr) {
        return error.with_context("loading '{}'", name);
    }
    return DynamicLibrary(static_cast<void*>(module));
}

Result<void*> DynamicLibrary::symbol(std::string_view name) const {
    const std::string c_name(name);
    FARPROC address = ::GetProcAddress(static_cast<HMODULE>(handle_), c_name.c_str());
    if (address == nullptr) {
        return Error{Errc::not_found, std::format("symbol '{}' not found", name)};
    }
    return reinterpret_cast<void*>(address); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
}

void DynamicLibrary::close() noexcept {
    if (handle_ != nullptr) {
        ::FreeLibrary(static_cast<HMODULE>(std::exchange(handle_, nullptr)));
    }
}

} // namespace degitx::sys
