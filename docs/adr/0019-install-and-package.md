# 0019. Install and the CMake package: one export set, public headers as file sets, embed or find but never both

Status: Accepted
Date: 2026-12-16

## Context
Until now common was consumed only with `add_subdirectory` from a submodule, and had no install
rules (open question 8). librats changes that:
- librats installs its library and headers, and they include `<degitx/...>`, so its consumers need
  common's headers and libraries installed too;
- librats is packaged for Conan, vcpkg, npm, PyPI, crates.io, CocoaPods and as an xcframework,
  each of which builds librats with an install step;
- an application may embed both dxdemon and librats, each of which brings common.

The layout keeps headers and sources together (ARCHITECTURE §4.1), so "what is public" is a rule,
not a directory: `platform/` is private, everything else under `src/degitx/<component>/` is
installed. One exception already existed: `tls/detail/openssl.hpp` is outside `platform/` but
includes OpenSSL's headers, and only the component's `.cpp` files use it.

## Decision
1. **One package, `degitx`, with components.**
   `find_package(degitx 0.1 REQUIRED COMPONENTS net json)` imports `degitx::<component>` and
   `degitx::common`, the same target names as an embedded build, so consumer CMake code does not
   depend on how common got there. A requested component that the package lacks (an optional one
   built without its dependency) fails a `REQUIRED` find; `OPTIONAL_COMPONENTS` report it through
   `degitx_<component>_FOUND`.
   - One export set for all components: the dependency graph between them is internal, and per
     component packages would only add files.
   - `find_dependency(OpenSSL 3.0)` / `find_dependency(ZLIB)` when the package contains `tls` /
     `compress`. The libraries are static, so their private dependencies are part of the
     consumer's link.
   - Layout: `<libdir>/cmake/degitx/`, libraries in `<libdir>`, headers in `<includedir>/degitx/`,
     including the generated `config.hpp`.
2. **Public headers are the component's `HEADERS` file set.**
   `degitx_add_component()` puts every `*.hpp` except `platform/` and a new `PRIVATE_HEADERS`
   list into it. The file set is the install list and its base directories (`src/` and the
   generated-header directory) are the include root, so the build and the installed tree cannot
   disagree about what is public. `tls/detail/openssl.hpp` moves to `PRIVATE_HEADERS`; the header
   check still compiles it.
3. **Versioning: `SameMinorVersion` while the version is 0.x.**
   A minor release may break the API (CHANGELOG.md), so `find_package(degitx 0.1)` accepts 0.1.x
   only. The version file also rejects a package built for another pointer size. At 1.0 this
   becomes `SameMajorVersion`.
4. **Install rules are on when common is the top-level project** (`DEGITX_INSTALL`), off as a
   subproject. A consumer that embeds common and installs a target linking it turns it on: its own
   export set then refers to common's targets, which CMake requires to be exported too. That
   consumer's package config calls `find_dependency(degitx <version>)`.
5. **One common per binary.** Two copies of common in one link are ODR violations (two event loops
   with the same names, two log registries). A consumer therefore takes common from the outside
   when someone else already provided it:
   ```cmake
   if(NOT TARGET degitx::core)
       add_subdirectory(external/common)   # or find_package(degitx 0.1 REQUIRED)
   endif()
   ```
   The top-level project decides which common is used; a library such as librats never adds its
   own copy when the targets exist.
6. **Proven by a test.** `install.stage` installs the build into `<build>/install-test/prefix`;
   `install.consumer` configures, builds and runs `tests/install` against it with the same
   compiler and vcpkg setup:
   - the version and component checks reject `99` and an unknown component;
   - the imported include directory is `<prefix>/include` and nothing else;
   - only public headers were installed, none includes OpenSSL or zlib, and all of them compile
     in one translation unit with the consumer's flags, not common's;
   - the program links `degitx::common` (the platform libraries, OpenSSL and zlib come from the
     exported targets) and checks that headers and library come from one build.
   It runs in every native, non-sanitizer CI preset. Sanitizer and fuzz builds are excluded (their
   libraries need the sanitizer runtime at the consumer's link), cross builds too (the consumer
   cannot run on the host).

## Consequences
- Public headers must compile with the consumer's flags, not ours. The first run of the consumer
  test found one that did not: `U'<U+FFFD>'` written as the character itself in `core/utf8.hpp`
  is several characters to MSVC without `/utf-8`, which common sets privately and consumers
  usually do not. Headers spell non-ASCII characters in code as escapes; comments may stay UTF-8.
- Warnings in installed headers are invisible to consumers (imported include directories are
  system directories); the header check in common's own build keeps them warning-free.
- Debug and release builds installed into one prefix overwrite each other's libraries (no debug
  postfix). Package managers install each configuration into its own prefix; add a postfix only
  if a consumer needs both side by side.
- A vcpkg port is still left until a consumer needs one; it would reuse these rules unchanged.
