# 0020. Shared library: one degitx library, DEGITX_API on out-of-line functions, a shared preset that proves it

Status: Accepted
Date: 2026-12-16

## Context
common is built as static libraries, one per component, and so far every consumer links them
statically. A shared build will be wanted later: librats ships to package managers that prefer
shared libraries, and a process that loads several modules using common needs one copy of its
process-wide state (log sinks, the metrics registry, ADR 0019 §5). A shared build needs every
public function marked for export: `__declspec(dllexport)` / `dllimport` on Windows, default
visibility where the library is compiled with `-fvisibility=hidden`. Adding the markup only when
the first shared build is needed means touching every header at once, under pressure, without a
check that it is complete; a missing mark shows up only as a link error in whichever consumer
first calls that function.

## Decision
1. **One shared library, `degitx`, with every enabled component.** Not one per component: a
   single `DEGITX_API` macro cannot be right for a set of DLLs (the headers of `core` must say
   `dllimport` inside `net.dll`), per-component macros would make every annotation depend on the
   DAG, and a dozen DLLs per application buys nothing. The component targets keep their names:
   `degitx::<component>` becomes an interface target that links the shared library.
2. **`<degitx/core/export.hpp>`** defines `DEGITX_API` and `DEGITX_API_FRIEND`. `DEGITX_SHARED` comes
   from the generated `<degitx/config.hpp>`, so a consumer's compile flags cannot disagree with
   the library it links. `DEGITX_BUILDING_LIBRARY` (private to the library's own sources) selects
   export over import on Windows. Elsewhere the macro is `visibility("default")`, and the shared
   library is compiled with hidden visibility, so ELF and Mach-O builds check the same markup as
   Windows. In a static build the macros are empty.
3. **What is marked** (the rules are in `export.hpp`):
   - every function a public header declares and a `.cpp` defines, including private members and
     `detail` functions, since inline code and templates may call them. Inline, `constexpr`,
     defaulted, deleted and pure virtual functions and templates are not marked;
   - per member, not per class. Exporting a class on Windows also exports its inline members and
     warns (C4251) about each standard-library member of an exported class. The exception is a polymorphic class
     whose vtable and type_info consumers need, because they derive from it or construct it, and
     whose key function is out of line: `async::Clock` is exported as a whole;
   - a friend declaration that redeclares an exported function carries `DEGITX_API_FRIEND`: MSVC
     requires the same linkage on every declaration (C4273), and GCC ignores visibility on friends.
     The namespace-scope declaration with `DEGITX_API` comes first, so
     `compress::compress`/`decompress` are now declared before `Inflater`/`Deflater`. Hidden
     friends defined out of line became inline friends that call an exported member
     (`json::Value`/`Object` `operator==` → `equals`);
   - members of the explicitly instantiated `metrics::Family<T>` are marked inside the template;
     `extern template` in the header and the instantiation in `registry.cpp` stay as they were.
     Such a template defines no member inline: GCC at `-O0` does not instantiate inline members
     of an `extern template` in the consumer and calls the library's copy, which
     `-fvisibility-inlines-hidden` hides (`Family::with(initializer_list)` failed to link in
     `linux-gcc-shared-debug` and moved to `registry.cpp`). Beyond that, GCC and Clang give
     every member of an instantiation the instantiation's visibility, hidden, whatever the
     members' own attributes say. The `extern template` declarations therefore carry
     `DEGITX_API_EXTERN_TEMPLATE` (`visibility("default")` on both) and the instantiations in
     `registry.cpp` `DEGITX_API_INSTANTIATION` (the same for Clang; GCC takes it from the
     declaration) — the scheme of libc++'s `_LIBCPP_EXTERN_TEMPLATE_TYPE_VIS` and
     `_LIBCPP_CLASS_TEMPLATE_INSTANTIATION_VIS`. Both are empty on Windows, where the members'
     own dllexport/dllimport suffice and exporting the whole instantiation would export its
     inline members. Seen in `linux-gcc-shared-debug` and in a shared build with the Android
     NDK, which has no preset.
   - no data. Process-wide state is behind functions, and public headers hold no inline variables
     or function-local statics, which every module would otherwise get its own copy of.
4. **`DEGITX_SHARED` (experimental) and two presets prove it.** In that mode every component is an
   object library and `src/CMakeLists.txt` links them all into `degitx_shared` (output name
   `degitx`). Components refer to each other by target name (`degitx_<name>`) inside `src/`, so
   the object libraries never link the shared library that contains them.
   `windows-msvc-shared-debug` (local and CI) and `linux-gcc-shared-debug` (CI) build the library
   and run every test and fuzz replay against it. On Windows, executables go to
   `<build>/bin` beside `degitx.dll`. The shared mode has no install rules yet:
   `DEGITX_SHARED` with `DEGITX_INSTALL` is a configure error.
5. **Completeness was audited once**, beyond what the tests call: every external non-inline
   symbol defined in the library's object files was compared with the DLL's export table. The
   symbols that are not exported are all declared only in private places: `platform/`
   headers, `tls/detail/openssl.hpp`, classes defined inside a `.cpp`
   (`http::detail::ServerConnection`, ...). Two member declarations without a definition
   (`ThreadPool::start_workers`, `ParserCore::parse_trailers`) were removed.

## Consequences
- A new out-of-line function in a public header needs `DEGITX_API`. The static presets do not
  notice a missing one. The shared presets catch it when a test calls the function, and every
  public function is expected to have a test.
- Exporting private members and `detail` functions makes the export table larger than the
  public API (about 660 symbols). In exchange the rule has no exceptions to argue about, and
  inline code can change what it calls.
- Coroutines and `Task<T>` live in headers and are not affected. Classes defined only in `.cpp`
  files stay invisible.
- Consumers that define a `DEGITX_LOG_CATEGORY` in a header included by several of their own
  shared modules get one category object per module. That is the consumer's layout, not common's.
- Still open: install rules and the package config for the shared mode (when a consumer ships
  one), and a macOS shared preset (Mach-O follows the ELF rules, not checked in CI yet).
