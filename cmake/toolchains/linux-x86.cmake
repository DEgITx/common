# 32-bit x86 Linux on an x64 host (linux-gcc-x86-* presets), chainloaded by vcpkg.cmake.
# Needs the multilib packages (Ubuntu: g++-14-multilib). Dependencies come from vcpkg's x86-linux
# triplet, which builds them with -m32 the same way.
#
# Deliberately no CMAKE_SYSTEM_NAME / CMAKE_SYSTEM_PROCESSOR: setting the system name makes CMake
# treat the build as a cross build, and cross-built tests are not registered with ctest
# (DegitxComponent.cmake), while these binaries run on the host. CMAKE_SIZEOF_VOID_P (4) and the
# library architecture (i386-linux-gnu) come from the compiler with -m32.
set(CMAKE_C_FLAGS_INIT "-m32")
set(CMAKE_CXX_FLAGS_INIT "-m32")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-m32")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-m32")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-m32")
