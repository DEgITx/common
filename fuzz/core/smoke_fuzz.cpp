// Plumbing check for the fuzzing setup (libFuzzer build and corpus replay). It exercises nothing
// interesting; stage 1 replaces it with real targets (UTF-8, base64, time parsing).

#include <degitx/core/version.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace {
// Keeps the comparison observable, so the instrumented build has a branch to explore.
volatile bool g_matched = false;
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    g_matched = input == degitx::library_version_string();
    return 0;
}
