#include <degitx/core/assert.hpp>
#include <degitx/core/platform/strtod.hpp>

// newlocale / locale_t (POSIX) and strtod_l (glibc, bionic, Apple) are declared by the C headers
// behind these; Apple keeps the *_l functions in <xlocale.h>.
#include <clocale>
#include <cstdlib>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace degitx::detail {
namespace {

locale_t c_locale() noexcept {
    // Created on first use and never freed: immutable once created, so sharing it between
    // threads is safe, and freeing it at exit could race with late parsers. Not declared const:
    // locale_t is a pointer typedef, so const would apply to the pointer (misc-misplaced-const).
    static locale_t cached = newlocale(LC_NUMERIC_MASK, "C", static_cast<locale_t>(nullptr));
    DEGITX_CHECK_MSG(cached != static_cast<locale_t>(nullptr), "newlocale(\"C\") failed");
    return cached;
}

} // namespace

double strtod_c_locale(const char* text, char** end) noexcept {
    return strtod_l(text, end, c_locale());
}

} // namespace degitx::detail
