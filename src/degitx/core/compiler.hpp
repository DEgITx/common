#pragma once

// Compiler abstraction macros: inlining control, attributes with compiler-specific spellings,
// debugger break and identifier helpers. Branch hints use the standard [[likely]] / [[unlikely]].

#include <degitx/core/platform.hpp>

// DEGITX_FORCEINLINE: inline even in unoptimized builds; for tiny hot helpers only.
// DEGITX_NOINLINE: keep cold paths (failure reporting, slow fallbacks) out of callers.
#if DEGITX_COMPILER_MSVC
#define DEGITX_FORCEINLINE __forceinline
#define DEGITX_NOINLINE __declspec(noinline)
#else
#define DEGITX_FORCEINLINE inline __attribute__((always_inline))
#define DEGITX_NOINLINE __attribute__((noinline))
#endif

// DEGITX_COLD: the function is unlikely to be called; GCC/Clang move it and its callers' paths
// out of the hot section. No MSVC equivalent.
#if DEGITX_COMPILER_MSVC
#define DEGITX_COLD
#else
#define DEGITX_COLD __attribute__((cold))
#endif

// [[no_unique_address]] is accepted but ignored by the MSVC ABI (cl.exe and clang-cl); both
// honour the vendor spelling instead.
#if DEGITX_COMPILER_MSVC_ABI
#define DEGITX_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#define DEGITX_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif

// Stops in an attached debugger (or crashes with a breakpoint trap when there is none).
#if DEGITX_COMPILER_MSVC_ABI
#define DEGITX_DEBUG_BREAK() __debugbreak()
#elif DEGITX_COMPILER_CLANG
#define DEGITX_DEBUG_BREAK() __builtin_debugtrap()
#elif DEGITX_ARCH_X64
#define DEGITX_DEBUG_BREAK() __asm__ volatile("int3")
#else
#define DEGITX_DEBUG_BREAK() __asm__ volatile("brk #0xf000")
#endif

// Optimizer hint that control never reaches this point (C++23 std::unreachable). Undefined
// behaviour if it does: use DEGITX_UNREACHABLE() from assert.hpp, which checks in debug builds.
#if DEGITX_COMPILER_MSVC
#define DEGITX_ASSUME_UNREACHABLE() __assume(0)
#else
#define DEGITX_ASSUME_UNREACHABLE() __builtin_unreachable()
#endif

#define DEGITX_CONCAT_IMPL(a, b) a##b
#define DEGITX_CONCAT(a, b) DEGITX_CONCAT_IMPL(a, b)

// A name unique within the translation unit, so several macro expansions on one line (or in
// one scope) never collide.
#define DEGITX_UNIQUE_NAME(prefix) DEGITX_CONCAT(prefix, __COUNTER__)
