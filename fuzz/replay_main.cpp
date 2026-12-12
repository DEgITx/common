// Replays fuzz corpus files through LLVMFuzzerTestOneInput without libFuzzer.
//
// Built for every non-fuzz test configuration, so seed inputs and crash reproducers committed to
// fuzz/corpus/ run as regression tests on every platform and compiler, not only under Clang.
// Usage: degitx_fuzz_replay_<name> <file-or-directory>...

#include <fuzz_target.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <system_error>
#include <vector>

namespace {

bool replay_file(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    std::ifstream in(path, std::ios::binary);
    if (ec || !in) {
        std::fprintf(stderr, "replay: cannot open %s\n", path.string().c_str());
        return false;
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
        std::fprintf(stderr, "replay: cannot read %s\n", path.string().c_str());
        return false;
    }
    // A null pointer for empty input matches what libFuzzer may pass.
    LLVMFuzzerTestOneInput(data.empty() ? nullptr : data.data(), data.size());
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file-or-directory>...\n", argv[0]);
        return 2;
    }

    std::vector<std::filesystem::path> files;
    for (int i = 1; i < argc; ++i) {
        const std::filesystem::path arg(argv[i]);
        std::error_code ec;
        if (std::filesystem::is_directory(arg, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(arg, ec)) {
                if (entry.is_regular_file(ec)) {
                    files.push_back(entry.path());
                }
            }
        } else if (std::filesystem::is_regular_file(arg, ec)) {
            files.push_back(arg);
        }
        if (ec) {
            std::fprintf(stderr, "replay: cannot read %s: %s\n", arg.string().c_str(),
                         ec.message().c_str());
            return 1;
        }
    }
    if (files.empty()) {
        std::fprintf(stderr, "replay: no input files\n");
        return 1;
    }

    // Deterministic order makes a failing input easy to identify from the log.
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        std::fprintf(stderr, "replay: %s\n", file.string().c_str());
        if (!replay_file(file)) {
            return 1;
        }
    }
    std::fprintf(stderr, "replay: %zu input(s) ok\n", files.size());
    return 0;
}
