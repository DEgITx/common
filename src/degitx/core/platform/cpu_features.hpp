#pragma once

// Private: the few CPU features libdegitx dispatches on (CRC in core, SHA and ChaCha20 in crypto).
// The full CPU description (topology, caches, all ISA extensions) belongs to sys::cpu_info().

namespace degitx::detail {

struct CpuFeatures {
    bool sse42 = false;     // x86/x64: CRC32 (Castagnoli) instruction, SSE4.2 string ops
    bool pclmul = false;    // x86/x64: carry-less multiply
    bool ssse3 = false;     // x86/x64: byte shuffle (the SHA kernels' big-endian loads)
    bool sse41 = false;     // x86/x64: blends and lane extracts (the SHA kernels' state layout)
    bool sha = false;       // x86/x64: SHA-1 and SHA-256 instructions (SHA-NI)
    bool avx2 = false;      // x86/x64: 256-bit integer vectors, saved by the OS (ChaCha20)
    bool arm_crc32 = false; // arm64, ARMv8 in AArch32: CRC32 / CRC32C instructions
    bool arm_sha1 = false;  // arm64, ARMv8 in AArch32: SHA-1 instructions
    bool arm_sha2 = false;  // arm64, ARMv8 in AArch32: SHA-256 instructions
};

// Detected once, on first use; thread-safe.
[[nodiscard]] const CpuFeatures& cpu_features() noexcept;

} // namespace degitx::detail
