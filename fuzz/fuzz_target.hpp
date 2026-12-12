#pragma once

// Entry point implemented by every fuzz target (libFuzzer contract). Declared here so that the
// definitions have a prior declaration (-Wmissing-declarations) and replay_main.cpp can call it.

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);
