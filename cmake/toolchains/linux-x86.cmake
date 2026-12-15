# 32-bit x86 Linux on an x64 host (linux-gcc-x86-* presets), chainloaded by vcpkg.cmake.
# Needs the multilib packages (Ubuntu: g++-14-multilib). Dependencies come from vcpkg's x86-linux
# triplet, which builds them with -m32 the same way.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i686)
set(CMAKE_C_FLAGS_INIT "-m32")
set(CMAKE_CXX_FLAGS_INIT "-m32")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-m32")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-m32")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-m32")
