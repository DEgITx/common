#include <degitx/sys/dynamic_library.hpp>
#include <degitx/sys/platform/posix.hpp>

#include <dlfcn.h>

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::sys {

Result<DynamicLibrary> DynamicLibrary::open(std::string_view name) {
    DEGITX_TRY_ASSIGN(const std::string c_name, detail::to_c_path(name));
    void* handle = ::dlopen(c_name.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        // dlopen gives only a message (thread-local in every libc we support).
        const char* message = ::dlerror(); // NOLINT(concurrency-mt-unsafe)
        const std::string_view text = message != nullptr ? message : "unknown error";
        // glibc and bionic: "No such file"; Apple dyld: "(no such file)".
        const bool missing = text.find("No such file") != std::string_view::npos ||
                             text.find("no such file") != std::string_view::npos ||
                             text.find("not found") != std::string_view::npos;
        return Error{missing ? Errc::not_found : Errc::invalid_argument,
                     std::format("loading '{}': {}", name, text)};
    }
    return DynamicLibrary(handle);
}

Result<void*> DynamicLibrary::symbol(std::string_view name) const {
    const std::string c_name(name);
    static_cast<void>(::dlerror()); // NOLINT(concurrency-mt-unsafe): clears a stale error
    // NOLINTNEXTLINE(misc-const-correctness): returned as void*
    void* address = ::dlsym(handle_, c_name.c_str());
    if (address == nullptr && ::dlerror() != nullptr) { // NOLINT(concurrency-mt-unsafe)
        return Error{Errc::not_found, std::format("symbol '{}' not found", name)};
    }
    return address;
}

void DynamicLibrary::close() noexcept {
    if (handle_ != nullptr) {
        ::dlclose(std::exchange(handle_, nullptr));
    }
}

} // namespace degitx::sys
