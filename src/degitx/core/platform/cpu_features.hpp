#pragma once

// Private: the few CPU features core dispatches on (CRC, later hashing/UTF-8 fast paths).
// The full CPU description (topology, caches, all ISA extensions) belongs to sys::cpu_info().

namespace degitx::detail {

struct CpuFeatures {
    bool sse42 = false;     // x86/x64: CRC32 (Castagnoli) instruction, SSE4.2 string ops
    bool pclmul = false;    // x86/x64: carry-less multiply
    bool arm_crc32 = false; // arm64, ARMv8 in AArch32: CRC32 / CRC32C instructions
};

// Detected once, on first use; thread-safe.
[[nodiscard]] const CpuFeatures& cpu_features() noexcept;

} // namespace degitx::detail
